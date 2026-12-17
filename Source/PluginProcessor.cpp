#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "IRShieldLoader.h"
#include "BinaryData.h"

namespace
{
    void getMicImpulseResource(int index, const void*& data, size_t& size)
    {
        switch (juce::jlimit(0, 3, index))
        {
            case 0:
                data = BinaryData::Mic_Neumann_KM184_bin;
                size = static_cast<size_t>(BinaryData::Mic_Neumann_KM184_binSize);
                return;
            case 1:
                data = BinaryData::Mic_Neumann_TLM103_bin;
                size = static_cast<size_t>(BinaryData::Mic_Neumann_TLM103_binSize);
                return;
            case 2:
                data = BinaryData::Mic_Neumann_U87_bin;
                size = static_cast<size_t>(BinaryData::Mic_Neumann_U87_binSize);
                return;
            case 3:
            default:
                data = BinaryData::RCA_44BX_NEVE_bin;
                size = static_cast<size_t>(BinaryData::RCA_44BX_NEVE_binSize);
                return;
        }
    }
}

BosendorferAudioProcessor::BosendorferAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", createParameterLayout())
{
    // Cache raw atomic parameter pointers once (zero string lookups on audio thread)
    paramBassMicType        = apvts.getRawParameterValue(IDs::bassMicType.getParamID());
    paramBassMicGain        = apvts.getRawParameterValue(IDs::bassMicGain.getParamID());
    paramTrebleMicType      = apvts.getRawParameterValue(IDs::trebleMicType.getParamID());
    paramTrebleMicGain      = apvts.getRawParameterValue(IDs::trebleMicGain.getParamID());
    paramMicSectionBypassed = apvts.getRawParameterValue(IDs::micSectionBypassed.getParamID());
    paramSplitCenter        = apvts.getRawParameterValue(IDs::splitCenter.getParamID());
    paramSplitWidth         = apvts.getRawParameterValue(IDs::splitWidth.getParamID());
    paramMicCrossfeed       = apvts.getRawParameterValue(IDs::micCrossfeed.getParamID());
    paramRoomIrType         = apvts.getRawParameterValue(IDs::roomIrType.getParamID());
    paramRoomMix            = apvts.getRawParameterValue(IDs::roomMix.getParamID());
    paramMasterGain         = apvts.getRawParameterValue(IDs::masterGain.getParamID());
    paramVelCurve           = apvts.getRawParameterValue(IDs::velCurve.getParamID());
    paramLidPosition        = apvts.getRawParameterValue(IDs::lidPosition.getParamID());
    paramTuningSt           = apvts.getRawParameterValue(IDs::tuningSt.getParamID());
    paramKeyNoise           = apvts.getRawParameterValue(IDs::keyNoise.getParamID());
    paramPedalNoise         = apvts.getRawParameterValue(IDs::pedalNoise.getParamID());

    LicenseManager::getInstance().checkStoredLicense();
    trialExpiredAtLaunch.store(LicenseManager::getInstance().isTrialExpiredNow(), std::memory_order_relaxed);
    loadEmbeddedSoundFont(EmbeddedBank::Standard);
}

BosendorferAudioProcessor::~BosendorferAudioProcessor() = default;

const juce::String BosendorferAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool BosendorferAudioProcessor::acceptsMidi() const { return true; }
bool BosendorferAudioProcessor::producesMidi() const { return false; }
bool BosendorferAudioProcessor::isMidiEffect() const { return false; }
double BosendorferAudioProcessor::getTailLengthSeconds() const { return 3.5; }

int BosendorferAudioProcessor::getNumPrograms()
{
    return juce::jmax(1, sfEngine.getPresetCount());
}

int BosendorferAudioProcessor::getCurrentProgram()
{
    return sfEngine.getPresetIndex();
}

void BosendorferAudioProcessor::setCurrentProgram(int index)
{
    selectPreset(index);
}

const juce::String BosendorferAudioProcessor::getProgramName(int index)
{
    const auto presets = sfEngine.getPresetNames();
    if (juce::isPositiveAndBelow(index, presets.size()))
        return presets[index];
    return "Vienna Imperial Stage";
}

void BosendorferAudioProcessor::changeProgramName(int, const juce::String&) {}

bool BosendorferAudioProcessor::loadEmbeddedSoundFont(EmbeddedBank bank)
{
    const void* data = (bank == EmbeddedBank::Bright)
                           ? static_cast<const void*>(BinaryData::Vienna_290_Brite_bin)
                           : static_cast<const void*>(BinaryData::Vienna_290_Full_bin);
    const int size = (bank == EmbeddedBank::Bright)
                         ? BinaryData::Vienna_290_Brite_binSize
                         : BinaryData::Vienna_290_Full_binSize;
    const juce::String label = (bank == EmbeddedBank::Bright)
                                   ? "Vienna_290_Brite.sf2"
                                   : "Vienna_290_Full.sf2";

    const bool ok = sfEngine.loadFromMemory(data, size, label);

    if (ok)
    {
        usingExternalSf2.store(false, std::memory_order_relaxed);
        currentEmbeddedBank.store(bank, std::memory_order_relaxed);
        externalSf2Path.clear();
        apvts.state.setProperty("externalSf2Path", "", nullptr);
        apvts.state.setProperty("embeddedBank", static_cast<int>(bank), nullptr);
        apvts.state.setProperty("presetIndex", sfEngine.getPresetIndex(), nullptr);
    }
    return ok;
}

bool BosendorferAudioProcessor::loadExternalSoundFont(const juce::File& sf2File)
{
    if (!sfEngine.loadFromFile(sf2File))
        return false;

    usingExternalSf2.store(true, std::memory_order_relaxed);
    externalSf2Path = sf2File.getFullPathName();
    apvts.state.setProperty("externalSf2Path", externalSf2Path, nullptr);
    apvts.state.setProperty("presetIndex", sfEngine.getPresetIndex(), nullptr);
    return true;
}

void BosendorferAudioProcessor::selectPreset(int presetIndex)
{
    sfEngine.setPresetIndex(presetIndex);
    apvts.state.setProperty("presetIndex", sfEngine.getPresetIndex(), nullptr);
}

void BosendorferAudioProcessor::setSustainPedalFromUI(bool down)
{
    sustainPedalDown.store(down, std::memory_order_relaxed);
    pendingSustainEvent.store(true, std::memory_order_relaxed);
}

void BosendorferAudioProcessor::setSoftPedalFromUI(bool down)
{
    softPedalDown.store(down, std::memory_order_relaxed);
}

void BosendorferAudioProcessor::resetDcBlocker() noexcept
{
    dcPrevIn  = { 0.0f, 0.0f };
    dcPrevOut = { 0.0f, 0.0f };
}

void BosendorferAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    preparedBlockSize = juce::jmax(1, samplesPerBlock);
    pedalWasDown = sustainPedalDown.load(std::memory_order_relaxed);
    pedalDownTimestamp = 0.0;
    damperClunk.prepare(currentSampleRate);

    // 1st-order DC-blocking HPF coefficient (~7 Hz)
    dcCoeff = static_cast<float>(std::exp(-juce::MathConstants<double>::twoPi * 7.0 / currentSampleRate));
    resetDcBlocker();

    // Initialize parameter smoothers (12-15 ms anti-click ramps)
    const float initialMasterDb = paramMasterGain != nullptr ? paramMasterGain->load(std::memory_order_relaxed) : 0.0f;
    const float initialUnaCorda = softPedalDown.load(std::memory_order_relaxed) ? -2.5f : 0.0f;
    const bool mutedAtStart = !LicenseManager::getInstance().isLicensed()
                           && trialExpiredAtLaunch.load(std::memory_order_relaxed);
    smoothedMasterGain.reset(currentSampleRate, 0.012);
    smoothedMasterGain.setCurrentAndTargetValue(mutedAtStart ? 0.0f : juce::Decibels::decibelsToGain(initialMasterDb + initialUnaCorda));

    smoothedSplitCenter.reset(currentSampleRate, 0.012);
    smoothedSplitCenter.setCurrentAndTargetValue(paramSplitCenter != nullptr ? paramSplitCenter->load(std::memory_order_relaxed) : 61.0f);

    smoothedSplitWidth.reset(currentSampleRate, 0.012);
    smoothedSplitWidth.setCurrentAndTargetValue(paramSplitWidth != nullptr ? paramSplitWidth->load(std::memory_order_relaxed) : 16.0f);

    smoothedTuningSt.reset(currentSampleRate, 0.015);
    smoothedTuningSt.setCurrentAndTargetValue(paramTuningSt != nullptr ? paramTuningSt->load(std::memory_order_relaxed) : 0.0f);

    sfEngine.prepare(currentSampleRate, preparedBlockSize);

    if (!sfEngine.isLoaded())
        loadEmbeddedSoundFont(currentEmbeddedBank.load(std::memory_order_relaxed));

    bufferBass.setSize(2, preparedBlockSize);
    bufferTreble.setSize(2, preparedBlockSize);
    bufferDryBypass.setSize(2, preparedBlockSize);
    bufferBass.clear();
    bufferTreble.clear();
    bufferDryBypass.clear();

    juce::dsp::ProcessSpec spec;
    spec.sampleRate = currentSampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(preparedBlockSize);
    spec.numChannels = 2;

    acousticEngine.prepare(spec);
    updateImpulses(true);
}

void BosendorferAudioProcessor::handleSustainPedalCc64(int ccVal) noexcept
{
    const bool isDown = (ccVal >= 64);
    const float pedalNoiseSetting = paramPedalNoise != nullptr ? paramPedalNoise->load(std::memory_order_relaxed) : 0.0f;

    if (isDown && !pedalWasDown)
    {
        pedalDownTimestamp = juce::Time::getMillisecondCounterHiRes();
        if (pedalNoiseSetting > 0.01f)
            acousticEngine.triggerPedalLiftSample(pedalNoiseSetting);
    }
    else if (!isDown && pedalWasDown)
    {
        const double durationHeldMs = juce::Time::getMillisecondCounterHiRes() - pedalDownTimestamp;
        juce::ignoreUnused(durationHeldMs);

        if (pedalNoiseSetting > 0.01f)
        {
            // Rapid foot release: full velocity thump
            damperClunk.trigger(1.0f, pedalNoiseSetting);
        }
    }

    pedalWasDown = isDown;
    sustainPedalDown.store(isDown, std::memory_order_relaxed);
}

void BosendorferAudioProcessor::releaseResources()
{
    sfEngine.allNotesOff();
    damperClunk.reset();
    acousticEngine.reset();
    resetDcBlocker();
}

bool BosendorferAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void BosendorferAudioProcessor::updateImpulses(bool forceReload) noexcept
{
    const int currentBassMic   = paramBassMicType   != nullptr ? static_cast<int>(paramBassMicType->load(std::memory_order_relaxed)) : 1;
    const int currentTrebleMic = paramTrebleMicType != nullptr ? static_cast<int>(paramTrebleMicType->load(std::memory_order_relaxed)) : 0;
    const int currentRoom      = paramRoomIrType    != nullptr ? static_cast<int>(paramRoomIrType->load(std::memory_order_relaxed)) : 1;

    if (forceReload || currentBassMic != activeBassMicIndex)
    {
        const void* data = nullptr;
        size_t size = 0;
        getMicImpulseResource(currentBassMic, data, size);
        if (micLoader.queueMemoryLoad(MicSlot::Bass, data, size))
            activeBassMicIndex = currentBassMic;
    }

    if (forceReload || currentTrebleMic != activeTrebleMicIndex)
    {
        const void* data = nullptr;
        size_t size = 0;
        getMicImpulseResource(currentTrebleMic, data, size);
        if (micLoader.queueMemoryLoad(MicSlot::Treble, data, size))
            activeTrebleMicIndex = currentTrebleMic;
    }

    if (forceReload || currentRoom != activeRoomIndex)
    {
        acousticEngine.setRoomDryBypass(currentRoom == 0);

        const void* rawData = nullptr;
        size_t rawSize = 0;

        switch (currentRoom)
        {
            case 0: // Dry (blank IR - no change to dry sound)
                rawData = BinaryData::venue_dry_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::venue_dry_enc_wavSize);
                break;

            case 1: // Vienna Konzerthaus (ConradPrebysConcertHallSeatF111.wav)
                rawData = BinaryData::vienna_konzerthaus_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::vienna_konzerthaus_enc_wavSize);
                break;

            case 2: // Maple Stage 40ft (MillsGreekTheater.wav)
                rawData = BinaryData::maple_stage_40ft_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::maple_stage_40ft_enc_wavSize);
                break;

            case 3: // Naumburg Band Shell (NaumburgBandshell.wav)
                rawData = BinaryData::naumburg_bandshell_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::naumburg_bandshell_enc_wavSize);
                break;

            case 4: // Scoring Studio Hall (SteinmanHall.wav)
                rawData = BinaryData::scoring_studio_hall_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::scoring_studio_hall_enc_wavSize);
                break;

            case 5: // Art Gallery (Space4ArtGallery.wav)
                rawData = BinaryData::art_gallery_enc_wav;
                rawSize = static_cast<size_t>(BinaryData::art_gallery_enc_wavSize);
                break;

            default:
                break;
        }

        // Lock-free, zero-allocation handoff to background MicAssetLoader thread
        if (rawData != nullptr && rawSize > 0)
        {
            if (micLoader.queueMemoryLoad(MicSlot::Room, rawData, rawSize))
                activeRoomIndex = currentRoom;
        }
        else
        {
            activeRoomIndex = currentRoom;
        }
    }
}

void BosendorferAudioProcessor::renderSoundFontBlock(juce::AudioBuffer<float>& buffer,
                                                     const juce::MidiBuffer& midiMessages,
                                                     int midiWindowStart,
                                                     int midiWindowLength,
                                                     float velocityCurve,
                                                     float keyNoiseGain,
                                                     float pedalNoiseGain,
                                                     bool useMicPath,
                                                     bool captureDryBypass,
                                                     float startSplitCenter,
                                                     float endSplitCenter,
                                                     float startSplitWidth,
                                                     float endSplitWidth) noexcept
{
    const int totalSamples = juce::jmin(buffer.getNumSamples(), midiWindowLength);
    if (totalSamples <= 0)
        return;

    const int midiWindowEnd = midiWindowStart + totalSamples;
    int currentSample = 0;

    if (useMicPath)
    {
        bufferBass.clear(0, totalSamples);
        bufferTreble.clear(0, totalSamples);
        if (captureDryBypass)
            bufferDryBypass.clear(0, totalSamples);
    }

    auto renderSegment = [&](int segStart, int segLen) noexcept
    {
        if (segLen <= 0)
            return;

        if (!useMicPath)
        {
            juce::AudioBuffer<float> subBuffer(
                buffer.getArrayOfWritePointers(),
                buffer.getNumChannels(),
                segStart,
                segLen);
            sfEngine.renderBlock(subBuffer);
        }
        else
        {
            const float frac0 = static_cast<float>(segStart) / static_cast<float>(totalSamples);
            const float frac1 = static_cast<float>(segStart + segLen) / static_cast<float>(totalSamples);
            const float segCenter0 = startSplitCenter + (endSplitCenter - startSplitCenter) * frac0;
            const float segCenter1 = startSplitCenter + (endSplitCenter - startSplitCenter) * frac1;
            const float segWidth0  = startSplitWidth  + (endSplitWidth  - startSplitWidth)  * frac0;
            const float segWidth1  = startSplitWidth  + (endSplitWidth  - startSplitWidth)  * frac1;

            sfEngine.renderSplitBlock(bufferBass,
                                      bufferTreble,
                                      captureDryBypass ? &bufferDryBypass : nullptr,
                                      segStart,
                                      segLen,
                                      segCenter0,
                                      segCenter1,
                                      segWidth0,
                                      segWidth1);
        }
    };

    for (const auto metadata : midiMessages)
    {
        const int absPos = metadata.samplePosition;
        if (absPos < midiWindowStart)
            continue;
        if (absPos >= midiWindowEnd)
            break;

        const auto message = metadata.getMessage();
        const int messageSample = juce::jlimit(0, totalSamples, absPos - midiWindowStart);

        if (messageSample > currentSample)
        {
            renderSegment(currentSample, messageSample - currentSample);
            currentSample = messageSample;
        }

        const int channel0 = juce::jlimit(0, 15, message.getChannel() - 1);

        if (message.isNoteOn())
        {
            const float rawVel = message.getFloatVelocity();
            lastNoteVelocity.store(rawVel, std::memory_order_relaxed);
            noteHitCounter.fetch_add(1, std::memory_order_relaxed);

            const float curvedVel = PianoAcousticEngine::applyVelocityCurve(rawVel, velocityCurve);
            sfEngine.noteOn(channel0, message.getNoteNumber(), curvedVel);

            if (keyNoiseGain > 0.05f)
                acousticEngine.triggerKeyNoiseSample(keyNoiseGain * rawVel);
        }
        else if (message.isNoteOff())
        {
            sfEngine.noteOff(channel0, message.getNoteNumber());
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            sfEngine.allNotesOff(channel0);
        }
        else if (message.isPitchWheel())
        {
            sfEngine.pitchBend(channel0, message.getPitchWheelValue());
        }
        else if (message.isController())
        {
            const int cc = message.getControllerNumber();
            const int val = message.getControllerValue();
            if (cc == 64)
            {
                juce::ignoreUnused(pedalNoiseGain);
                handleSustainPedalCc64(val);
            }
            else if (cc == 67)
            {
                softPedalDown.store(val >= 64, std::memory_order_relaxed);
            }

            sfEngine.controlChange(channel0, cc, val);
        }
        else if (message.isProgramChange())
        {
            // Lock-free / non-blocking realtime preset switch (no ValueTree mutation on audio thread)
            sfEngine.setPresetIndexRealtime(message.getProgramChangeNumber());
        }
    }

    if (currentSample < totalSamples)
        renderSegment(currentSample, totalSamples - currentSample);
}

void BosendorferAudioProcessor::processChunk(juce::AudioBuffer<float>& chunkBuffer,
                                             const juce::MidiBuffer& midiMessages,
                                             int midiWindowStart,
                                             int midiWindowLength) noexcept
{
    const int numSamples = chunkBuffer.getNumSamples();
    const int numChannels = chunkBuffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0)
        return;

    const float velCurve       = paramVelCurve           != nullptr ? paramVelCurve->load(std::memory_order_relaxed) : 1.0f;
    const float keyNoiseGain   = paramKeyNoise           != nullptr ? paramKeyNoise->load(std::memory_order_relaxed) : 0.35f;
    const float pedalNoiseGain = paramPedalNoise         != nullptr ? paramPedalNoise->load(std::memory_order_relaxed) : 0.65f;
    const float lidPos         = paramLidPosition        != nullptr ? paramLidPosition->load(std::memory_order_relaxed) : 1.0f;
    const float tuningSt       = paramTuningSt           != nullptr ? paramTuningSt->load(std::memory_order_relaxed) : 0.0f;
    const bool  micBypassed    = paramMicSectionBypassed != nullptr && (paramMicSectionBypassed->load(std::memory_order_relaxed) > 0.5f);
    const float splitCenter    = paramSplitCenter        != nullptr ? paramSplitCenter->load(std::memory_order_relaxed) : 61.0f;
    const float splitWidth     = paramSplitWidth         != nullptr ? paramSplitWidth->load(std::memory_order_relaxed) : 16.0f;

    if (pendingSustainEvent.exchange(false, std::memory_order_relaxed))
    {
        const int ccVal = sustainPedalDown.load(std::memory_order_relaxed) ? 127 : 0;
        handleSustainPedalCc64(ccVal);
        for (int ch = 0; ch < 16; ++ch)
            sfEngine.controlChange(ch, 64, ccVal);
    }

    // Smooth fine tuning & split zone parameters
    smoothedTuningSt.setTargetValue(juce::jlimit(-12.0f, 12.0f, tuningSt));
    const float smoothedTuningVal = smoothedTuningSt.skip(numSamples);
    sfEngine.setTuningSemitones(smoothedTuningVal);

    smoothedSplitCenter.setTargetValue(juce::jlimit(21.0f, 108.0f, splitCenter));
    smoothedSplitWidth.setTargetValue(juce::jlimit(1.0f, 24.0f, splitWidth));
    const float splitCenterStart = smoothedSplitCenter.getCurrentValue();
    const float splitWidthStart  = smoothedSplitWidth.getCurrentValue();
    const float splitCenterEnd   = smoothedSplitCenter.skip(numSamples);
    const float splitWidthEnd    = smoothedSplitWidth.skip(numSamples);

    acousticEngine.setMicSectionBypassed(micBypassed);
    acousticEngine.setLidPosition(lidPos, softPedalDown.load(std::memory_order_relaxed));

    const bool useMicPath       = (numChannels >= 2) && acousticEngine.needsMicConvolutionPath();
    const bool captureDryBypass = useMicPath && acousticEngine.needsDryBypassBuffer();

    // 1. Render TSF sample voices into chunkBuffer (or bufferBass/bufferTreble + optional bufferDryBypass)
    renderSoundFontBlock(chunkBuffer, midiMessages, midiWindowStart, midiWindowLength,
                         velCurve, keyNoiseGain, pedalNoiseGain,
                         useMicPath, captureDryBypass,
                         splitCenterStart, splitCenterEnd,
                         splitWidthStart, splitWidthEnd);

    // 2. Synthesize damper clunk into chunkBuffer (reflects through mic & hall IRs)
    damperClunk.processAndAdd(chunkBuffer, numSamples);

    // 3. Queue any pending IR changes lock-free to background thread & run acousticEngine
    updateImpulses(false);

    const float bassGain   = paramBassMicGain   != nullptr ? paramBassMicGain->load(std::memory_order_relaxed) : 0.0f;
    const float trebleGain = paramTrebleMicGain != nullptr ? paramTrebleMicGain->load(std::memory_order_relaxed) : 0.0f;
    const float crossfeed  = paramMicCrossfeed  != nullptr ? paramMicCrossfeed->load(std::memory_order_relaxed) : 0.15f;
    const float roomMix    = paramRoomMix       != nullptr ? paramRoomMix->load(std::memory_order_relaxed) : 0.25f;
    const float masterGain = paramMasterGain    != nullptr ? paramMasterGain->load(std::memory_order_relaxed) : 0.0f;

    acousticEngine.processSplit(chunkBuffer,
                                bufferBass,
                                bufferTreble,
                                captureDryBypass ? &bufferDryBypass : nullptr,
                                bassGain, trebleGain, crossfeed, roomMix);

    // 4. Apply Smoothed Master Volume (with Una Corda -2.5 dB attenuation) + 7 Hz DC Blocker + NaN/Inf Guard
    const float unaCordaDb = softPedalDown.load(std::memory_order_relaxed) ? -2.5f : 0.0f;
    const float targetMasterLinear = juce::Decibels::decibelsToGain(juce::jlimit(-48.0f, 12.0f, masterGain + unaCordaDb));
    smoothedMasterGain.setTargetValue(targetMasterLinear);

    float* outL = chunkBuffer.getWritePointer(0);
    float* outR = numChannels > 1 ? chunkBuffer.getWritePointer(1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        const float gain = smoothedMasterGain.getNextValue();

        // Left channel: gain -> soft-knee headroom protection -> DC blocker -> NaN/Inf guard
        float sL = outL[i] * gain;
        if (!std::isfinite(sL)) sL = 0.0f;
        const float absL = std::abs(sL);
        if (absL > 0.90f)
            sL = (sL >= 0.0f ? 1.0f : -1.0f) * (0.90f + 0.095f * std::tanh((absL - 0.90f) / 0.095f));
        const float yL = sL - dcPrevIn[0] + dcCoeff * dcPrevOut[0];
        dcPrevIn[0] = sL;
        dcPrevOut[0] = std::isfinite(yL) ? yL : 0.0f;
        outL[i] = dcPrevOut[0];

        if (outR != nullptr)
        {
            float sR = outR[i] * gain;
            if (!std::isfinite(sR)) sR = 0.0f;
            const float absR = std::abs(sR);
            if (absR > 0.90f)
                sR = (sR >= 0.0f ? 1.0f : -1.0f) * (0.90f + 0.095f * std::tanh((absR - 0.90f) / 0.095f));
            const float yR = sR - dcPrevIn[1] + dcCoeff * dcPrevOut[1];
            dcPrevIn[1] = sR;
            dcPrevOut[1] = std::isfinite(yR) ? yR : 0.0f;
            outR[i] = dcPrevOut[1];
        }
    }
}

void BosendorferAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    // 1. Check license & 7-day trial state (audio stays active if trial expires mid-session; muted on next launch)
    const bool licensed = LicenseManager::getInstance().isLicensed();

    if (!licensed && trialExpiredAtLaunch.load(std::memory_order_relaxed))
    {
        buffer.clear();
        smoothedMasterGain.setCurrentAndTargetValue(0.0f);
        rmsLeft.store(0.0f, std::memory_order_relaxed);
        rmsRight.store(0.0f, std::memory_order_relaxed);
        return;
    }

    // 2. Standard TSF MIDI & convolution processing continues below...
    buffer.clear();

    if (numSamples <= 0 || numChannels <= 0 || !sfEngine.isLoaded())
        return;

    // Merge on-screen 97-key keyboard state with incoming hardware MIDI
    keyboardState.processNextMidiBuffer(midiMessages, 0, numSamples, true);

    // Chunk oversized host blocks to <= preparedBlockSize so scratch buffers & Convolution
    // never reallocate or exceed their prepared maximumBlockSize on the audio thread.
    const int maxChunk = juce::jmax(1, preparedBlockSize);
    int offset = 0;
    while (offset < numSamples)
    {
        const int chunkLen = juce::jmin(maxChunk, numSamples - offset);
        juce::AudioBuffer<float> chunkView(buffer.getArrayOfWritePointers(), numChannels, offset, chunkLen);
        processChunk(chunkView, midiMessages, offset, chunkLen);
        offset += chunkLen;
    }

    rmsLeft.store(buffer.getRMSLevel(0, 0, numSamples), std::memory_order_relaxed);
    rmsRight.store(numChannels > 1 ? buffer.getRMSLevel(1, 0, numSamples) : rmsLeft.load(std::memory_order_relaxed),
                   std::memory_order_relaxed);

    // Push post-convolution stereo samples into lock-free ring buffer for CenterMonitorView goniometer
    const float* outL = buffer.getReadPointer(0);
    const float* outR = numChannels > 1 ? buffer.getReadPointer(1) : outL;
    const int step = juce::jmax(1, numSamples / 32);
    for (int i = 0; i < numSamples; i += step)
    {
        const int writeIdx = scopeWriteIndex.fetch_add(1, std::memory_order_relaxed) & (kScopeBufferSize - 1);
        scopeRingL[static_cast<size_t>(writeIdx)].store(outL[i], std::memory_order_relaxed);
        scopeRingR[static_cast<size_t>(writeIdx)].store(outR[i], std::memory_order_relaxed);
    }
}

bool BosendorferAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* BosendorferAudioProcessor::createEditor()
{
    return new BosendorferAudioProcessorEditor(*this);
}

void BosendorferAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty("externalSf2Path", externalSf2Path, nullptr);
    state.setProperty("embeddedBank", static_cast<int>(currentEmbeddedBank.load(std::memory_order_relaxed)), nullptr);
    state.setProperty("presetIndex", sfEngine.getPresetIndex(), nullptr);

    if (std::unique_ptr<juce::XmlElement> xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void BosendorferAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
    {
        auto restoredState = juce::ValueTree::fromXml(*xmlState);
        apvts.replaceState(restoredState);

        const juce::String savedPath = restoredState.getProperty("externalSf2Path", "").toString();
        const int savedBankInt = static_cast<int>(restoredState.getProperty("embeddedBank", 0));
        const auto savedBank = (savedBankInt == 1) ? EmbeddedBank::Bright : EmbeddedBank::Standard;
        const int savedPreset = static_cast<int>(restoredState.getProperty("presetIndex", 0));

        if (savedPath.isNotEmpty())
        {
            juce::File extFile(savedPath);
            if (!loadExternalSoundFont(extFile))
                loadEmbeddedSoundFont(savedBank);
        }
        else
        {
            loadEmbeddedSoundFont(savedBank);
        }

        selectPreset(savedPreset);
        updateImpulses(true);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BosendorferAudioProcessor();
}

#if JUCE_LINUX
// Provide local definitions for ALSA 1.2.10+ / 1.2.13+ UMP symbols so the linker
// resolves JUCE 9's weak UMP declarations internally rather than binding to
// ALSA_1.2.10 / ALSA_1.2.13 version nodes in the build container's libasound.so.2.
// This ensures the binary launches on any Linux distro with ALSA >= 1.0 (MIDI 1.0 sequencer).
extern "C"
{
    struct _snd_seq_port_info;
    unsigned int snd_seq_port_info_get_capability(const _snd_seq_port_info*);

    int snd_seq_client_info_get_midi_version(const void*) { return 0; }
    int snd_seq_set_client_midi_version(void*, int) { return -38; }
    int snd_seq_set_client_ump_conversion(void*, int) { return -38; }
    int snd_seq_ump_event_input(void*, void**) { return -38; }
    int snd_seq_ump_event_output_direct(void*, void*) { return -38; }
    int snd_seq_port_info_get_ump_is_midi1(const void*) { return 1; }
    int snd_seq_port_info_get_ump_group(const void*) { return 0; }
    int snd_seq_create_ump_endpoint(void*, const void*, unsigned int) { return -38; }
    int snd_seq_create_ump_block(void*, int, const void*) { return -38; }
    int snd_seq_set_ump_block_info(void*, int, const void*) { return -38; }
    int snd_seq_get_ump_block_info(void*, int, int, void*) { return -38; }
    int snd_seq_get_ump_endpoint_info(void*, int, void*) { return -38; }

    const char* snd_ump_endpoint_info_get_product_id(const void*) { return ""; }
    const unsigned char* snd_ump_endpoint_info_get_sw_revision(const void*)
    {
        static const unsigned char rev[4] = { 0, 0, 0, 0 };
        return rev;
    }
    unsigned int snd_ump_endpoint_info_get_family_id(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_flags(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_manufacturer_id(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_model_id(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_num_blocks(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_protocol(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_protocol_caps(const void*) { return 0; }
    unsigned int snd_ump_endpoint_info_get_version(const void*) { return 0; }

    void snd_ump_endpoint_info_set_product_id(void*, const char*) {}
    void snd_ump_endpoint_info_set_sw_revision(void*, const unsigned char*) {}
    void snd_ump_endpoint_info_set_family_id(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_flags(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_manufacturer_id(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_model_id(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_name(void*, const char*) {}
    void snd_ump_endpoint_info_set_num_blocks(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_protocol(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_protocol_caps(void*, unsigned int) {}
    void snd_ump_endpoint_info_set_version(void*, unsigned int) {}

    const char* snd_ump_block_info_get_name(const void*) { return ""; }
    unsigned int snd_ump_block_info_get_active(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_direction(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_first_group(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_flags(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_num_groups(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_sysex8_streams(const void*) { return 0; }
    unsigned int snd_ump_block_info_get_ui_hint(const void*) { return 0; }

    void snd_ump_block_info_set_name(void*, const char*) {}
    void snd_ump_block_info_set_active(void*, unsigned int) {}
    void snd_ump_block_info_set_direction(void*, unsigned int) {}
    void snd_ump_block_info_set_first_group(void*, unsigned int) {}
    void snd_ump_block_info_set_flags(void*, unsigned int) {}
    void snd_ump_block_info_set_num_groups(void*, unsigned int) {}
    void snd_ump_block_info_set_sysex8_streams(void*, unsigned int) {}
    void snd_ump_block_info_set_ui_hint(void*, unsigned int) {}
    void snd_ump_block_info_set_block_id(void*, unsigned int) {}

    int snd_seq_port_info_get_direction(const _snd_seq_port_info* port)
    {
        if (port == nullptr)
            return 0;
        const unsigned int caps = snd_seq_port_info_get_capability(port);
        const bool canRead  = (caps & (1u << 0)) != 0; // SND_SEQ_PORT_CAP_READ
        const bool canWrite = (caps & (1u << 1)) != 0; // SND_SEQ_PORT_CAP_WRITE
        if (canRead && canWrite) return 3;             // SND_SEQ_PORT_DIR_BIDIRECTION
        if (canRead)             return 1;             // SND_SEQ_PORT_DIR_INPUT
        if (canWrite)            return 2;             // SND_SEQ_PORT_DIR_OUTPUT
        return 0;
    }

    size_t snd_ump_block_info_sizeof(void) { return 64; }
    size_t snd_ump_endpoint_info_sizeof(void) { return 64; }
}
#endif
