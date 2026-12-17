#define TSF_IMPLEMENTATION
#include "tsf.h"
#include "BsendorferMicDSP.h"
#include "SoundFontEngine.h"

constexpr float PI_OVER_2 = 1.5707963267948966f;

BsendorferMicDSP::BsendorferMicDSP() = default;

BsendorferMicDSP::~BsendorferMicDSP()
{
    if (gSoundFont != nullptr)
    {
        tsf_close(gSoundFont);
        gSoundFont = nullptr;
    }
}

void BsendorferMicDSP::prepare(const juce::dsp::ProcessSpec& spec)
{
    sampleRate   = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
    maxBlockSize = juce::jmax(1, static_cast<int>(spec.maximumBlockSize));

    if (gSoundFont != nullptr)
        tsf_set_output(gSoundFont, TSF_STEREO_INTERLEAVED, static_cast<int>(sampleRate), 0.0f);

    // Prepare convolution engines
    bassConvolution.prepare(spec);
    trebleConvolution.prepare(spec);

    // Allocate scratch processing buffers (2 channels each)
    bassBuffer.setSize(2, maxBlockSize);
    trebleBuffer.setSize(2, maxBlockSize);
    voiceBuffer.setSize(2, maxBlockSize);
    interleavedVoiceBuffer.resize(static_cast<size_t>(maxBlockSize) * 2, 0.0f);

    smoothedCrossfeed.reset(sampleRate, 0.012);
    smoothedCrossfeed.setCurrentAndTargetValue(crossfeedAmount.load(std::memory_order_relaxed));

    reset();
}

void BsendorferMicDSP::reset()
{
    bassConvolution.reset();
    trebleConvolution.reset();
    bassBuffer.clear();
    trebleBuffer.clear();
    voiceBuffer.clear();
    std::fill(interleavedVoiceBuffer.begin(), interleavedVoiceBuffer.end(), 0.0f);
}

void BsendorferMicDSP::setSplitParameters(float centerMidiNote, float overlapSemitones) noexcept
{
    splitCenterNote.store(centerMidiNote, std::memory_order_relaxed);
    overlapWidth.store(std::max(1.0f, overlapSemitones), std::memory_order_relaxed);
}

bool BsendorferMicDSP::loadSoundfont(const void* data, int sizeInBytes)
{
    if (gSoundFont != nullptr)
    {
        tsf_close(gSoundFont);
        gSoundFont = nullptr;
    }

    gSoundFont = tsf_load_memory(data, sizeInBytes);
    if (!gSoundFont)
        return false;

    tsf_set_output(gSoundFont, TSF_STEREO_INTERLEAVED, static_cast<int>(sampleRate), 0.0f);
    tsf_set_max_voices(gSoundFont, 256);
    return true;
}

void BsendorferMicDSP::loadBassIR(const void* wavData, size_t dataSize)
{
    bassConvolution.loadImpulseResponse(
        wavData,
        dataSize,
        juce::dsp::Convolution::Stereo::yes,
        juce::dsp::Convolution::Trim::yes,
        1024, // Keep kernel short to prevent latency/smear
        juce::dsp::Convolution::Normalise::yes
    );
}

void BsendorferMicDSP::loadTrebleIR(const void* wavData, size_t dataSize)
{
    trebleConvolution.loadImpulseResponse(
        wavData,
        dataSize,
        juce::dsp::Convolution::Stereo::yes,
        juce::dsp::Convolution::Trim::yes,
        1024,
        juce::dsp::Convolution::Normalise::yes
    );
}

inline void BsendorferMicDSP::calculateGainsForNote(int midiNote, float& outBassGain, float& outTrebleGain) const noexcept
{
    const float center  = splitCenterNote.load(std::memory_order_relaxed);
    const float overlap = overlapWidth.load(std::memory_order_relaxed);
    const float half    = overlap * 0.5f;

    const float note = static_cast<float>(midiNote);

    // Normalized progress across the crossover band [0.0 = pure bass, 1.0 = pure treble]
    const float t = std::clamp((note - (center - half)) / overlap, 0.0f, 1.0f);

    // Equal-power crossfade (cos^2 + sin^2 = 1.0 energy preservation)
    outBassGain   = std::cos(t * PI_OVER_2);
    outTrebleGain = std::sin(t * PI_OVER_2);
}

void BsendorferMicDSP::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = juce::jmin(buffer.getNumSamples(), maxBlockSize);
    if (numSamples <= 0 || gSoundFont == nullptr || buffer.getNumChannels() <= 0)
        return;

    const size_t requiredInterleaved = static_cast<size_t>(numSamples) * 2;
    if (interleavedVoiceBuffer.size() < requiredInterleaved)
        return;

    // 1. Process MIDI Events into tsf
    for (const auto metadata : midiMessages)
    {
        const auto msg = metadata.getMessage();
        const int ch = juce::jlimit(0, 15, msg.getChannel() - 1);
        if (msg.isNoteOn())
        {
            tsf_channel_note_on(gSoundFont, ch, msg.getNoteNumber(), msg.getFloatVelocity());
        }
        else if (msg.isNoteOff())
        {
            tsf_channel_note_off(gSoundFont, ch, msg.getNoteNumber());
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
        {
            tsf_note_off_all(gSoundFont);
        }
        else if (msg.isPitchWheel())
        {
            tsf_channel_set_pitchwheel(gSoundFont, ch, msg.getPitchWheelValue());
        }
        else if (msg.isController())
        {
            tsf_channel_midi_control(gSoundFont, ch, msg.getControllerNumber(), msg.getControllerValue());
        }
    }

    // 2. Fast Path: If Mic Section is Bypassed, render tsf directly into destination buffer
    if (micSectionBypassed.load(std::memory_order_relaxed))
    {
        tsf_render_float(gSoundFont, interleavedVoiceBuffer.data(), numSamples, 0);

        float* leftChannel  = buffer.getWritePointer(0);
        float* rightChannel = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

        for (int i = 0; i < numSamples; ++i)
        {
            leftChannel[i] = interleavedVoiceBuffer[static_cast<size_t>(i * 2)];
            if (rightChannel)
                rightChannel[i] = interleavedVoiceBuffer[static_cast<size_t>(i * 2 + 1)];
        }
        return;
    }

    // 3. Clear accumulation buffers for the crossover (pre-allocated in prepare())
    if (bassBuffer.getNumSamples() < numSamples || trebleBuffer.getNumSamples() < numSamples)
        return;

    bassBuffer.clear(0, numSamples);
    trebleBuffer.clear(0, numSamples);

    // Iterate through active tsf voices to route per-note into Bass / Treble sub-mixes
    struct tsf_voice* voice = gSoundFont->voices;
    const int totalVoices   = gSoundFont->voiceNum;

    for (int v = 0; v < totalVoices; ++v, ++voice)
    {
        // Skip inactive or finished voices
        if (voice->playingPreset == -1)
            continue;

        const int noteNumber = voice->playingKey; // Bösendorfer range: 12 (C0) to 108 (C8)

        float bassGain = 0.0f;
        float trebleGain = 0.0f;
        calculateGainsForNote(noteNumber, bassGain, trebleGain);

        // Render only this active voice into temporary interleaved storage
        std::fill(interleavedVoiceBuffer.begin(),
                  interleavedVoiceBuffer.begin() + static_cast<ptrdiff_t>(requiredInterleaved),
                  0.0f);
        tsf_voice_render(gSoundFont, voice, interleavedVoiceBuffer.data(), numSamples);

        // De-interleave and accumulate directly into Bass and Treble buffers scaled by equal-power gains
        float* bassL   = bassBuffer.getWritePointer(0);
        float* bassR   = bassBuffer.getWritePointer(1);
        float* trebleL = trebleBuffer.getWritePointer(0);
        float* trebleR = trebleBuffer.getWritePointer(1);

        for (int i = 0; i < numSamples; ++i)
        {
            const float sampleL = interleavedVoiceBuffer[static_cast<size_t>(i * 2)];
            const float sampleR = interleavedVoiceBuffer[static_cast<size_t>(i * 2 + 1)];

            if (bassGain > 0.0001f)
            {
                bassL[i] += sampleL * bassGain;
                bassR[i] += sampleR * bassGain;
            }

            if (trebleGain > 0.0001f)
            {
                trebleL[i] += sampleL * trebleGain;
                trebleR[i] += sampleR * trebleGain;
            }
        }
    }

    // 4. Run through Convolution Blocks
    juce::dsp::AudioBlock<float> bassBlock(bassBuffer);
    juce::dsp::AudioBlock<float> trebleBlock(trebleBuffer);

    auto bassSubBlock   = bassBlock.getSubBlock(0, static_cast<size_t>(numSamples));
    auto trebleSubBlock = trebleBlock.getSubBlock(0, static_cast<size_t>(numSamples));

    juce::dsp::ProcessContextReplacing<float> bassContext(bassSubBlock);
    juce::dsp::ProcessContextReplacing<float> trebleContext(trebleSubBlock);

    bassConvolution.process(bassContext);
    trebleConvolution.process(trebleContext);

    // 5. Sum Both Engines into the Output Buffer with Smoothed Stereo Crossfeed Bleed
    smoothedCrossfeed.setTargetValue(juce::jlimit(0.0f, 0.5f, crossfeedAmount.load(std::memory_order_relaxed)));

    float* outL = buffer.getWritePointer(0);
    float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : outL;

    const float* bL = bassBuffer.getReadPointer(0);
    const float* bR = bassBuffer.getReadPointer(1);
    const float* tL = trebleBuffer.getReadPointer(0);
    const float* tR = trebleBuffer.getReadPointer(1);

    for (int i = 0; i < numSamples; ++i)
    {
        const float xfeed = smoothedCrossfeed.getNextValue();
        const float directGain = 1.0f - (xfeed * 0.5f);

        // Direct sum of both microphone zones
        const float sumL = bL[i] + tL[i];
        const float sumR = bR[i] + tR[i];

        // Apply acoustic crossfeed between left/right soundboard zones
        outL[i] = (sumL * directGain) + (sumR * xfeed);
        outR[i] = (sumR * directGain) + (sumL * xfeed);
    }
}

// ============================================================================
// SoundFontEngine Implementation (shares TSF_IMPLEMENTATION translation unit)
// ============================================================================
void SoundFontEngine::sanitizeRegionBounds(tsf* instance)
{
    if (!instance || !instance->presets)
        return;

    for (int p = 0; p < instance->presetNum; ++p)
    {
        auto& preset = instance->presets[p];
        if (!preset.regions || preset.regionNum <= 0)
            continue;

        for (int r = 0; r < preset.regionNum; ++r)
        {
            auto& reg = preset.regions[r];
            if (reg.end < reg.offset)
                reg.end = reg.offset;

            if (reg.loop_start < reg.offset || reg.loop_start > reg.end)
                reg.loop_start = reg.offset;
            if (reg.loop_end > reg.end)
                reg.loop_end = reg.end;
            if (reg.loop_end < reg.loop_start)
                reg.loop_end = reg.loop_start;

            // Enforce minimum 3 ms amplitude release to eliminate zero-crossing truncation clicks
            if (reg.ampenv.release < 0.003f)
                reg.ampenv.release = 0.003f;
        }
    }
}

void SoundFontEngine::extendSubContraRegister(tsf* instance)
{
    if (!instance || !instance->presets)
        return;

    for (int p = 0; p < instance->presetNum; ++p)
    {
        auto& preset = instance->presets[p];
        if (!preset.regions || preset.regionNum <= 0)
            continue;

        unsigned char minLoKey = 127;
        for (int r = 0; r < preset.regionNum; ++r)
        {
            const auto& reg = preset.regions[r];
            if (reg.lokey <= reg.hikey && reg.lokey < minLoKey)
                minLoKey = reg.lokey;
        }

        if (minLoKey > 12 && minLoKey <= 36)
        {
            for (int r = 0; r < preset.regionNum; ++r)
            {
                if (preset.regions[r].lokey == minLoKey)
                    preset.regions[r].lokey = 0;
            }
        }
    }
}

void SoundFontEngine::configureNewInstance(tsf* instance)
{
    if (!instance)
        return;

    sanitizeRegionBounds(instance);
    extendSubContraRegister(instance);
    tsf_set_output(instance, TSF_STEREO_INTERLEAVED, static_cast<int>(currentSampleRate), 0.0f);
    tsf_set_max_voices(instance, maxVoicesLimit);

    const int presetCount = tsf_get_presetcount(instance);
    int presetIdx = currentPresetIndex.load(std::memory_order_relaxed);
    if (presetIdx >= presetCount)
    {
        presetIdx = 0;
        currentPresetIndex.store(0, std::memory_order_relaxed);
    }

    for (int ch = 0; ch < 16; ++ch)
    {
        tsf_channel_set_presetindex(instance, ch, presetIdx);
        tsf_channel_set_pitchrange(instance, ch, 2.0f);
        tsf_channel_set_tuning(instance, ch, currentTuningSemitones);
    }
}

void SoundFontEngine::renderBlock(juce::AudioBuffer<float>& buffer) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const int totalSamples = buffer.getNumSamples();
    if (totalSamples <= 0 || buffer.getNumChannels() <= 0)
        return;

    const juce::SpinLock::ScopedTryLockType lock(renderLock);
    if (!lock.isLocked() || !soundFont)
        return;

    const int maxChunk = static_cast<int>(interleavedBuffer.size() / 2);
    if (maxChunk <= 0)
        return;

    auto* leftOut = buffer.getWritePointer(0);
    auto* rightOut = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
    const float stealDecay = std::exp(-1.0f / juce::jmax(1.0f, currentSampleRate * 0.003f));

    int offset = 0;
    while (offset < totalSamples)
    {
        const int chunk = juce::jmin(maxChunk, totalSamples - offset);
        tsf_render_float(soundFont, interleavedBuffer.data(), chunk, 0);

        for (int i = 0; i < chunk; ++i)
        {
            float tailL = 0.0f;
            float tailR = 0.0f;
            if (std::abs(soundFont->stealTailL) > 1.0e-6f || std::abs(soundFont->stealTailR) > 1.0e-6f)
            {
                tailL = soundFont->stealTailL;
                tailR = soundFont->stealTailR;
                soundFont->stealTailL *= stealDecay;
                soundFont->stealTailR *= stealDecay;
            }
            else
            {
                soundFont->stealTailL = 0.0f;
                soundFont->stealTailR = 0.0f;
            }

            leftOut[offset + i] += interleavedBuffer[static_cast<size_t>(i * 2)] + tailL;
            if (rightOut != nullptr)
                rightOut[offset + i] += interleavedBuffer[static_cast<size_t>(i * 2 + 1)] + tailR;
        }
        offset += chunk;
    }

    activeVoiceCount.store(tsf_active_voice_count(soundFont), std::memory_order_relaxed);
}

void SoundFontEngine::renderSplitBlock(juce::AudioBuffer<float>& bufferBass,
                                       juce::AudioBuffer<float>& bufferTreble,
                                       juce::AudioBuffer<float>* dryBypassBuffer,
                                       int startSample,
                                       int numSamples,
                                       float startSplitCenter,
                                       float endSplitCenter,
                                       float startCrossfadeRange,
                                       float endCrossfadeRange) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    if (numSamples <= 0 || startSample < 0)
        return;

    if (startSample + numSamples > bufferBass.getNumSamples()
        || startSample + numSamples > bufferTreble.getNumSamples())
        return;

    const juce::SpinLock::ScopedTryLockType lock(renderLock);
    if (!lock.isLocked() || !soundFont)
        return;

    const int maxChunk = static_cast<int>(voiceScratchBuffer.size() / 2);
    if (maxChunk <= 0)
        return;

    const bool writeDry = (dryBypassBuffer != nullptr
                           && startSample + numSamples <= dryBypassBuffer->getNumSamples()
                           && dryBypassBuffer->getNumChannels() > 0);

    // Smoothly decay any 3ms de-click tail from a stolen voice into the split buffers
    if (std::abs(soundFont->stealTailL) > 1.0e-6f || std::abs(soundFont->stealTailR) > 1.0e-6f)
    {
        const float stealDecay = std::exp(-1.0f / juce::jmax(1.0f, currentSampleRate * 0.003f));
        float* bassL = bufferBass.getWritePointer(0, startSample);
        float* bassR = bufferBass.getNumChannels() > 1 ? bufferBass.getWritePointer(1, startSample) : nullptr;
        float* trebL = bufferTreble.getWritePointer(0, startSample);
        float* trebR = bufferTreble.getNumChannels() > 1 ? bufferTreble.getWritePointer(1, startSample) : nullptr;
        float* dryL  = writeDry ? dryBypassBuffer->getWritePointer(0, startSample) : nullptr;
        float* dryR  = (writeDry && dryBypassBuffer->getNumChannels() > 1)
                           ? dryBypassBuffer->getWritePointer(1, startSample) : nullptr;

        for (int i = 0; i < numSamples; ++i)
        {
            const float tL = soundFont->stealTailL;
            const float tR = soundFont->stealTailR;
            bassL[i] += tL * 0.7071f;
            trebL[i] += tL * 0.7071f;
            if (bassR != nullptr) bassR[i] += tR * 0.7071f;
            if (trebR != nullptr) trebR[i] += tR * 0.7071f;
            if (dryL  != nullptr) dryL[i]  += tL;
            if (dryR  != nullptr) dryR[i]  += tR;
            soundFont->stealTailL *= stealDecay;
            soundFont->stealTailR *= stealDecay;
        }
        if (std::abs(soundFont->stealTailL) <= 1.0e-6f) soundFont->stealTailL = 0.0f;
        if (std::abs(soundFont->stealTailR) <= 1.0e-6f) soundFont->stealTailR = 0.0f;
    }

    const float startOverlap = juce::jmax(1.0f, startCrossfadeRange);
    const float endOverlap   = juce::jmax(1.0f, endCrossfadeRange);
    const float startHalf    = startOverlap * 0.5f;
    const float endHalf      = endOverlap * 0.5f;
    const float invLen       = (numSamples > 1) ? (1.0f / static_cast<float>(numSamples - 1)) : 0.0f;

    int activeCount = 0;
    struct tsf_voice* v = soundFont->voices;
    struct tsf_voice* vEnd = v + soundFont->voiceNum;

    for (; v != vEnd; ++v)
    {
        if (v->playingPreset == -1)
            continue;

        const float note = static_cast<float>(v->playingKey);
        const float t0 = std::clamp((note - (startSplitCenter - startHalf)) / startOverlap, 0.0f, 1.0f);
        const float t1 = std::clamp((note - (endSplitCenter - endHalf)) / endOverlap, 0.0f, 1.0f);

        const float bassGain0   = std::cos(t0 * PI_OVER_2);
        const float trebleGain0 = std::sin(t0 * PI_OVER_2);
        const float bassGain1   = std::cos(t1 * PI_OVER_2);
        const float trebleGain1 = std::sin(t1 * PI_OVER_2);

        const float bassStep   = (bassGain1 - bassGain0) * invLen;
        const float trebleStep = (trebleGain1 - trebleGain0) * invLen;

        int offset = 0;
        while (offset < numSamples)
        {
            const int chunk = juce::jmin(maxChunk, numSamples - offset);
            const size_t chunkFloats = static_cast<size_t>(chunk * 2);

            std::fill(voiceScratchBuffer.begin(),
                      voiceScratchBuffer.begin() + static_cast<ptrdiff_t>(chunkFloats),
                      0.0f);
            tsf_voice_render(soundFont, v, voiceScratchBuffer.data(), chunk);

            float* bassL = bufferBass.getWritePointer(0, startSample + offset);
            float* bassR = bufferBass.getNumChannels() > 1 ? bufferBass.getWritePointer(1, startSample + offset) : nullptr;
            float* trebL = bufferTreble.getWritePointer(0, startSample + offset);
            float* trebR = bufferTreble.getNumChannels() > 1 ? bufferTreble.getWritePointer(1, startSample + offset) : nullptr;
            float* dryL  = writeDry ? dryBypassBuffer->getWritePointer(0, startSample + offset) : nullptr;
            float* dryR  = (writeDry && dryBypassBuffer->getNumChannels() > 1)
                               ? dryBypassBuffer->getWritePointer(1, startSample + offset)
                               : nullptr;

            for (int i = 0; i < chunk; ++i)
            {
                const float sL = voiceScratchBuffer[static_cast<size_t>(i * 2)];
                const float sR = voiceScratchBuffer[static_cast<size_t>(i * 2 + 1)];

                const float gBass   = bassGain0 + bassStep * static_cast<float>(offset + i);
                const float gTreble = trebleGain0 + trebleStep * static_cast<float>(offset + i);

                if (gBass > 0.0001f)
                {
                    bassL[i] += sL * gBass;
                    if (bassR != nullptr)
                        bassR[i] += sR * gBass;
                }

                if (gTreble > 0.0001f)
                {
                    trebL[i] += sL * gTreble;
                    if (trebR != nullptr)
                        trebR[i] += sR * gTreble;
                }

                if (dryL != nullptr)
                {
                    dryL[i] += sL;
                    if (dryR != nullptr)
                        dryR[i] += sR;
                }
            }

            offset += chunk;
            if (v->playingPreset == -1)
                break;
        }

        if (v->playingPreset != -1)
            ++activeCount;
    }

    activeVoiceCount.store(activeCount, std::memory_order_relaxed);
}
