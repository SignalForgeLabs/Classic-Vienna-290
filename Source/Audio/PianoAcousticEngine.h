#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "DamperClunkModel.h"
#include "AssetShield.h"
#include <atomic>
#include <cmath>

class PianoAcousticEngine
{
public:
    PianoAcousticEngine() = default;

    void prepare(const juce::dsp::ProcessSpec& spec)
    {
        sampleRate = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
        maxBlockSize = juce::jmax(1u, spec.maximumBlockSize);

        juce::dsp::ProcessSpec stereoSpec { sampleRate, maxBlockSize, 2 };

        bassMicConv.prepare(stereoSpec);
        trebleMicConv.prepare(stereoSpec);
        roomConv.prepare(stereoSpec);

        lidFilter.prepare(stereoSpec);
        lidFilter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        lidFilter.setResonance(0.70710678f);
        lidFilter.reset();

        roomSendBuffer.setSize(2, static_cast<int>(maxBlockSize));
        roomSendBuffer.clear();

        // Initialize parameter smoothers (10-15 ms anti-click ramps)
        smoothedBassGain.reset(sampleRate, 0.012);
        smoothedBassGain.setCurrentAndTargetValue(1.0f);

        smoothedTrebleGain.reset(sampleRate, 0.012);
        smoothedTrebleGain.setCurrentAndTargetValue(1.0f);

        smoothedCrossfeed.reset(sampleRate, 0.012);
        smoothedCrossfeed.setCurrentAndTargetValue(0.15f);

        smoothedRoomMix.reset(sampleRate, 0.015);
        smoothedRoomMix.setCurrentAndTargetValue(0.0f);

        smoothedMicBypass.reset(sampleRate, 0.010);
        smoothedMicBypass.setCurrentAndTargetValue(micSectionBypassed.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        smoothedLidCutoff.reset(sampleRate, 0.015);
        const float initialCutoff = computeLidCutoffHz(lidPosition, softPedalActive);
        smoothedLidCutoff.setCurrentAndTargetValue(initialCutoff);
        lidFilter.setCutoffFrequency(initialCutoff);

        damperClunkModel.prepare(sampleRate);
        synthesizeMechanicalSamples();
        reset();
    }

    void reset()
    {
        bassMicConv.reset();
        trebleMicConv.reset();
        roomConv.reset();
        lidFilter.reset();
        roomSendBuffer.clear();

        damperClunkModel.reset();
        liftPlaybackPos.store(-1, std::memory_order_relaxed);
        keyNoisePlaybackPos.store(-1, std::memory_order_relaxed);
        liftRetriggerTailL = liftRetriggerTailR = 0.0f;
        keyRetriggerTailL  = keyRetriggerTailR  = 0.0f;
    }

    static float applyVelocityCurve(float velocityIn, float curveExponent) noexcept
    {
        const float clampedVel = juce::jlimit(0.0f, 1.0f, velocityIn);
        const float clampedCurve = juce::jlimit(0.25f, 3.0f, curveExponent);
        return juce::jlimit(0.005f, 1.0f, std::pow(clampedVel, clampedCurve));
    }

    // Triggered on fast sustain pedal release (CC64 drops >=64 to <64 in <100 ms)
    void triggerMechanicalClunkSample(float velocityScalar, float masterPedalNoiseGain) noexcept
    {
        damperClunkModel.trigger(velocityScalar, masterPedalNoiseGain);
    }

    void triggerMechanicalClunkSample(float gain) noexcept
    {
        damperClunkModel.trigger(1.0f, gain);
    }

    // Triggered on sustain pedal press (CC64 rises <64 to >=64):
    // Soft 97-damper felt lift whoosh + faint sympathetic string harmonic ring
    void triggerPedalLiftSample(float gain) noexcept
    {
        const int curPos = liftPlaybackPos.load(std::memory_order_relaxed);
        if (curPos >= 0 && curPos < damperLiftWhooshSample.getNumSamples())
        {
            const float curG = liftPlaybackGain.load(std::memory_order_relaxed);
            liftRetriggerTailL += damperLiftWhooshSample.getSample(0, curPos) * curG;
            if (damperLiftWhooshSample.getNumChannels() > 1)
                liftRetriggerTailR += damperLiftWhooshSample.getSample(1, curPos) * curG;
        }
        liftPlaybackGain.store(juce::jlimit(0.0f, 2.0f, gain), std::memory_order_relaxed);
        liftPlaybackPos.store(0, std::memory_order_relaxed);
    }

    // Triggered on key strike when Key Noise knob > 0.05
    void triggerKeyNoiseSample(float gain) noexcept
    {
        const int curPos = keyNoisePlaybackPos.load(std::memory_order_relaxed);
        if (curPos >= 0 && curPos < keybedThumpSample.getNumSamples())
        {
            const float curG = keyNoisePlaybackGain.load(std::memory_order_relaxed);
            keyRetriggerTailL += keybedThumpSample.getSample(0, curPos) * curG;
            if (keybedThumpSample.getNumChannels() > 1)
                keyRetriggerTailR += keybedThumpSample.getSample(1, curPos) * curG;
        }
        keyNoisePlaybackGain.store(juce::jlimit(0.0f, 1.5f, gain), std::memory_order_relaxed);
        keyNoisePlaybackPos.store(0, std::memory_order_relaxed);
    }

    void setMicSectionBypassed(bool bypassed) noexcept
    {
        micSectionBypassed.store(bypassed, std::memory_order_relaxed);
        smoothedMicBypass.setTargetValue(bypassed ? 1.0f : 0.0f);
    }

    bool isMicSectionBypassed() const noexcept
    {
        return micSectionBypassed.load(std::memory_order_relaxed);
    }

    bool needsMicConvolutionPath() const noexcept
    {
        return !micSectionBypassed.load(std::memory_order_relaxed)
            || smoothedMicBypass.isSmoothing()
            || smoothedMicBypass.getCurrentValue() < 0.9999f;
    }

    bool needsDryBypassBuffer() const noexcept
    {
        return micSectionBypassed.load(std::memory_order_relaxed)
            || smoothedMicBypass.isSmoothing()
            || smoothedMicBypass.getCurrentValue() > 0.0001f;
    }

    void setRoomDryBypass(bool dryBypass) noexcept
    {
        roomDryBypass.store(dryBypass, std::memory_order_relaxed);
    }

    void setLidPosition(float normalizedLid, bool softPedal = false) noexcept
    {
        const float clamped = juce::jlimit(0.0f, 1.0f, normalizedLid);
        if (std::abs(clamped - lidPosition) > 1.0e-4f || softPedal != softPedalActive)
        {
            lidPosition = clamped;
            softPedalActive = softPedal;
            smoothedLidCutoff.setTargetValue(computeLidCutoffHz(lidPosition, softPedalActive));
        }
    }

    static void normaliseBufferEnergy(juce::AudioBuffer<float>& buf, float targetGain) noexcept
    {
        const int numCh = buf.getNumChannels();
        const int numSamples = buf.getNumSamples();
        float maxSumSq = 0.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float* ptr = buf.getReadPointer(ch);
            float sumSq = 0.0f;
            for (int i = 0; i < numSamples; ++i)
                sumSq += ptr[i] * ptr[i];
            if (sumSq > maxSumSq)
                maxSumSq = sumSq;
        }

        if (maxSumSq > 1.0e-8f)
        {
            const float factor = targetGain / std::sqrt(maxSumSq);
            buf.applyGain(factor);
        }
    }

    // Load 1024-tap zero-latency FIR WAV from embedded binary memory (or file)
    // juce::dsp::Convolution loads asynchronously on its internal background thread
    void loadBassMicImpulse(juce::AudioBuffer<float>&& irBuffer, double irSampleRate)
    {
        normaliseBufferEnergy(irBuffer, 0.85f);
        bassMicConv.loadImpulseResponse(
            std::move(irBuffer),
            irSampleRate,
            juce::dsp::Convolution::Stereo::yes,
            juce::dsp::Convolution::Trim::no,
            juce::dsp::Convolution::Normalise::no);
    }

    void loadTrebleMicImpulse(juce::AudioBuffer<float>&& irBuffer, double irSampleRate)
    {
        normaliseBufferEnergy(irBuffer, 0.85f);
        trebleMicConv.loadImpulseResponse(
            std::move(irBuffer),
            irSampleRate,
            juce::dsp::Convolution::Stereo::yes,
            juce::dsp::Convolution::Trim::no,
            juce::dsp::Convolution::Normalise::no);
    }

    // Called exclusively on background thread (MicAssetLoader)
    void loadRoomImpulse(const void* data, size_t size)
    {
        if (data == nullptr || size < 12)
            return;

        const auto* bytes = static_cast<const uint8_t*>(data);
        const bool isPlainWav = (bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F');

        if (isPlainWav)
        {
            juce::WavAudioFormat wavFormat;
            auto memStream = std::make_unique<juce::MemoryInputStream>(data, size, false);
            std::unique_ptr<juce::AudioFormatReader> reader(wavFormat.createReaderFor(memStream.release(), true));
            if (reader != nullptr && reader->lengthInSamples > 0)
            {
                const int numCh = juce::jlimit(1, 2, static_cast<int>(reader->numChannels));
                const int numSamples = static_cast<int>(reader->lengthInSamples);
                const double irRate = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;

                juce::AudioBuffer<float> irBuffer(numCh, numSamples);
                reader->read(&irBuffer, 0, numSamples, 0, true, numCh > 1);
                reader.reset();

                normaliseBufferEnergy(irBuffer, 1.15f);

                roomConv.loadImpulseResponse(
                    std::move(irBuffer),
                    irRate,
                    juce::dsp::Convolution::Stereo::yes,
                    juce::dsp::Convolution::Trim::yes,
                    juce::dsp::Convolution::Normalise::no);
            }
            return;
        }

        AssetShield::loadImpulseResponse(
            roomConv,
            data,
            size,
            juce::dsp::Convolution::Stereo::yes,
            juce::dsp::Convolution::Trim::yes,
            0);
    }

    // Process split Bass (Mic A) and Treble (Mic B) buffers with de-click bypass crossfade,
    // smoothed parameter ramps, TPT lid filter, and smoothed room convolution send.
    // Caller must guarantee numSamples <= maxBlockSize (via processBlock chunking).
    void processSplit(juce::AudioBuffer<float>& outputBuffer,
                      juce::AudioBuffer<float>& bufferBass,
                      juce::AudioBuffer<float>& bufferTreble,
                      const juce::AudioBuffer<float>* dryBypassBuffer,
                      float bassGainDb,
                      float trebleGainDb,
                      float crossfeed,
                      float roomWet) noexcept
    {
        juce::ScopedNoDenormals noDenormals;

        const int numSamples = juce::jmin(outputBuffer.getNumSamples(), static_cast<int>(maxBlockSize));
        const int numChannels = outputBuffer.getNumChannels();
        if (numSamples <= 0 || numChannels < 1)
            return;

        const bool isStereo = (numChannels >= 2);
        const float clampedCrossfeed = juce::jlimit(0.0f, 0.5f, crossfeed);
        const float clampedRoomWet = roomDryBypass.load(std::memory_order_relaxed)
                                         ? 0.0f
                                         : juce::jlimit(0.0f, 1.0f, roomWet);

        smoothedBassGain.setTargetValue(juce::Decibels::decibelsToGain(juce::jlimit(-24.0f, 6.0f, bassGainDb)));
        smoothedTrebleGain.setTargetValue(juce::Decibels::decibelsToGain(juce::jlimit(-24.0f, 6.0f, trebleGainDb)));
        smoothedCrossfeed.setTargetValue(clampedCrossfeed);
        smoothedRoomMix.setTargetValue(clampedRoomWet);

        const bool runMicPath = isStereo && needsMicConvolutionPath()
                             && bufferBass.getNumChannels() >= 2 && bufferBass.getNumSamples() >= numSamples
                             && bufferTreble.getNumChannels() >= 2 && bufferTreble.getNumSamples() >= numSamples;

        if (runMicPath)
        {
            // Feed any pre-convolution mechanical signal in outputBuffer (e.g. DamperClunkModel)
            // into the Bass (Left/Center rail) and Treble mic channels so it reflects through both Mic IRs and Hall IR
            bufferBass.addFrom(0, 0, outputBuffer, 0, 0, numSamples, 0.75f);
            bufferBass.addFrom(1, 0, outputBuffer, 1, 0, numSamples, 0.75f);
            bufferTreble.addFrom(0, 0, outputBuffer, 0, 0, numSamples, 0.25f);
            bufferTreble.addFrom(1, 0, outputBuffer, 1, 0, numSamples, 0.25f);

            // 1. Convolve Bass Zone (bufferBass) through Mic A FIR
            {
                juce::dsp::AudioBlock<float> bassBlock(bufferBass);
                auto subBlock = bassBlock.getSubBlock(0, static_cast<size_t>(numSamples));
                juce::dsp::ProcessContextReplacing<float> ctx(subBlock);
                bassMicConv.process(ctx);
            }

            // 2. Convolve Treble Zone (bufferTreble) through Mic B FIR
            {
                juce::dsp::AudioBlock<float> trebleBlock(bufferTreble);
                auto subBlock = trebleBlock.getSubBlock(0, static_cast<size_t>(numSamples));
                juce::dsp::ProcessContextReplacing<float> ctx(subBlock);
                trebleMicConv.process(ctx);
            }

            const float* bassL = bufferBass.getReadPointer(0);
            const float* bassR = bufferBass.getReadPointer(1);
            const float* trebL = bufferTreble.getReadPointer(0);
            const float* trebR = bufferTreble.getReadPointer(1);

            const bool hasDryBypass = (dryBypassBuffer != nullptr
                                       && dryBypassBuffer->getNumChannels() >= 2
                                       && dryBypassBuffer->getNumSamples() >= numSamples);
            const float* bypassL = hasDryBypass ? dryBypassBuffer->getReadPointer(0) : nullptr;
            const float* bypassR = hasDryBypass ? dryBypassBuffer->getReadPointer(1) : nullptr;

            float* outL = outputBuffer.getWritePointer(0);
            float* outR = outputBuffer.getWritePointer(1);

            // 3. Sum bufferBass + bufferTreble with per-sample smoothed gains, crossfeed, and bypass crossfade
            for (int i = 0; i < numSamples; ++i)
            {
                const float gBass   = smoothedBassGain.getNextValue();
                const float gTreble = smoothedTrebleGain.getNextValue();
                const float xfeed   = smoothedCrossfeed.getNextValue();
                const float bpMix   = smoothedMicBypass.getNextValue();
                const float directGain = 1.0f - (xfeed * 0.5f);

                const float dryL = bassL[i] * gBass + trebL[i] * gTreble;
                const float dryR = bassR[i] * gBass + trebR[i] * gTreble;

                const float micL = (dryL * directGain) + (dryR * xfeed);
                const float micR = (dryR * directGain) + (dryL * xfeed);

                if (hasDryBypass && bpMix > 1.0e-5f)
                {
                    // Equal-power / smooth linear crossfade between convolved mics and dry signal
                    const float invBp = 1.0f - bpMix;
                    // outputBuffer[i] currently contains pre-conv clunk; dryBypassBuffer has dry synth
                    outL[i] = micL * invBp + (bypassL[i] + outL[i]) * bpMix;
                    outR[i] = micR * invBp + (bypassR[i] + outR[i]) * bpMix;
                }
                else
                {
                    outL[i] = micL;
                    outR[i] = micR;
                }
            }
        }
        else
        {
            // Advance smoothers while bypassed so values stay in sync when re-engaged
            smoothedBassGain.skip(numSamples);
            smoothedTrebleGain.skip(numSamples);
            smoothedCrossfeed.skip(numSamples);
            smoothedMicBypass.skip(numSamples);
        }

        // 3.5 Synthesize & Mix Physical Mechanical Damper Clunk, Damper Lift Whoosh, and Keybed Thump
        // Added directly into the stereo buffer prior to the lid filter & room convolution stage
        damperClunkModel.processAndAdd(outputBuffer, numSamples);
        mixActiveSample(outputBuffer, damperLiftWhooshSample, liftPlaybackPos, liftPlaybackGain,
                        liftRetriggerTailL, liftRetriggerTailR, sampleRate, numSamples);
        mixActiveSample(outputBuffer, keybedThumpSample, keyNoisePlaybackPos, keyNoisePlaybackGain,
                        keyRetriggerTailL, keyRetriggerTailR, sampleRate, numSamples);

        // 4. Apply Lid Position & Una Corda acoustic contour via allocation-free TPT SVF
        if (smoothedLidCutoff.isSmoothing())
        {
            float* outL = outputBuffer.getWritePointer(0);
            float* outR = isStereo ? outputBuffer.getWritePointer(1) : nullptr;
            for (int i = 0; i < numSamples; ++i)
            {
                lidFilter.setCutoffFrequency(smoothedLidCutoff.getNextValue());
                outL[i] = lidFilter.processSample(0, outL[i]);
                if (outR != nullptr)
                    outR[i] = lidFilter.processSample(1, outR[i]);
            }
        }
        else
        {
            lidFilter.setCutoffFrequency(smoothedLidCutoff.getCurrentValue());
            juce::dsp::AudioBlock<float> lidBlock(outputBuffer);
            auto lidSubBlock = lidBlock.getSubBlock(0, static_cast<size_t>(numSamples));
            juce::dsp::ProcessContextReplacing<float> lidCtx(lidSubBlock);
            lidFilter.process(lidCtx);
        }

        // 5. Global Room Stage Convolution Send (smoothed dry/wet, click-free bypass transitions)
        const bool roomActive = isStereo
                             && (smoothedRoomMix.isSmoothing() || smoothedRoomMix.getCurrentValue() > 1.0e-5f)
                             && roomSendBuffer.getNumSamples() >= numSamples;
        if (roomActive)
        {
            roomSendBuffer.copyFrom(0, 0, outputBuffer, 0, 0, numSamples);
            roomSendBuffer.copyFrom(1, 0, outputBuffer, 1, 0, numSamples);

            juce::dsp::AudioBlock<float> roomBlock(roomSendBuffer);
            auto roomSubBlock = roomBlock.getSubBlock(0, static_cast<size_t>(numSamples));
            juce::dsp::ProcessContextReplacing<float> roomContext(roomSubBlock);
            roomConv.process(roomContext);

            float* outL = outputBuffer.getWritePointer(0);
            float* outR = outputBuffer.getWritePointer(1);
            const float* wetL = roomSendBuffer.getReadPointer(0);
            const float* wetR = roomSendBuffer.getReadPointer(1);

            for (int i = 0; i < numSamples; ++i)
            {
                const float wet = smoothedRoomMix.getNextValue();
                const float dryScale = 1.0f - 0.35f * wet;
                const float wetScale = wet * 1.35f;
                outL[i] = outL[i] * dryScale + wetL[i] * wetScale;
                outR[i] = outR[i] * dryScale + wetR[i] * wetScale;
            }
        }
        else
        {
            smoothedRoomMix.skip(numSamples);
        }
    }

private:
    float computeLidCutoffHz(float normalizedLid, bool softPedal) const noexcept
    {
        float effectiveLid = juce::jlimit(0.0f, 1.0f, normalizedLid);
        if (softPedal)
            effectiveLid *= 0.65f;

        const float minCutoff = 1600.0f;
        const float maxCutoff = static_cast<float>(juce::jmin(20000.0, sampleRate * 0.45));
        const float cutoffHz = minCutoff * std::pow(maxCutoff / minCutoff, effectiveLid);
        return juce::jlimit(200.0f, maxCutoff, cutoffHz);
    }

    static void mixActiveSample(juce::AudioBuffer<float>& dest,
                                const juce::AudioBuffer<float>& sampleBuf,
                                std::atomic<int>& posAtomic,
                                const std::atomic<float>& gainAtomic,
                                float& tailL,
                                float& tailR,
                                double sr,
                                int numSamples) noexcept
    {
        if (dest.getNumChannels() <= 0 || numSamples <= 0)
            return;

        // Smooth 3 ms de-click decay tail if sample was re-triggered mid-playback
        if (std::abs(tailL) > 1.0e-6f || std::abs(tailR) > 1.0e-6f)
        {
            const float decay = std::exp(-1.0f / static_cast<float>(juce::jmax(1.0, sr * 0.003)));
            float* outL = dest.getWritePointer(0);
            float* outR = dest.getNumChannels() > 1 ? dest.getWritePointer(1) : nullptr;
            for (int i = 0; i < numSamples; ++i)
            {
                outL[i] += tailL;
                if (outR != nullptr)
                    outR[i] += tailR;
                tailL *= decay;
                tailR *= decay;
            }
            if (std::abs(tailL) <= 1.0e-6f) tailL = 0.0f;
            if (std::abs(tailR) <= 1.0e-6f) tailR = 0.0f;
        }

        int pos = posAtomic.load(std::memory_order_relaxed);
        if (pos < 0)
            return;

        const int sampleLen = sampleBuf.getNumSamples();
        if (pos >= sampleLen)
        {
            posAtomic.store(-1, std::memory_order_relaxed);
            return;
        }

        const float gain = gainAtomic.load(std::memory_order_relaxed);
        const int toCopy = juce::jmin(numSamples, sampleLen - pos);

        dest.addFrom(0, 0, sampleBuf, 0, pos, toCopy, gain);
        if (dest.getNumChannels() > 1 && sampleBuf.getNumChannels() > 1)
            dest.addFrom(1, 0, sampleBuf, 1, pos, toCopy, gain);

        pos += toCopy;
        posAtomic.store(pos < sampleLen ? pos : -1, std::memory_order_relaxed);
    }

    static void applyMicroFadeEdges(juce::AudioBuffer<float>& buf, double sr) noexcept
    {
        const int len = buf.getNumSamples();
        const int fadeLen = juce::jmin(len / 4, static_cast<int>(juce::jmax(1.0, sr * 0.002)));
        if (fadeLen <= 1)
            return;

        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            float* data = buf.getWritePointer(ch);
            for (int i = 0; i < fadeLen; ++i)
            {
                const float g = static_cast<float>(i) / static_cast<float>(fadeLen);
                data[i] *= g;
                data[len - 1 - i] *= g;
            }
        }
    }

    void synthesizeMechanicalSamples()
    {
        const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
        const double twoPi = juce::MathConstants<double>::twoPi;
        uint32_t rng = 0x9E3779B9u;

        // 1. Damper Lift Whoosh + Sympathetic String Resonance Wash (~520 ms stereo)
        const int liftSamples = static_cast<int>(sr * 0.52);
        damperLiftWhooshSample.setSize(2, liftSamples);
        damperLiftWhooshSample.clear();

        float* liftL = damperLiftWhooshSample.getWritePointer(0);
        float* liftR = damperLiftWhooshSample.getWritePointer(1);
        float whooshLpL = 0.0f;
        float whooshLpR = 0.0f;

        for (int i = 0; i < liftSamples; ++i)
        {
            const double t = static_cast<double>(i) / sr;
            const double whooshEnv = (1.0 - std::exp(-t / 0.032)) * std::exp(-t / 0.130);
            const double ringEnv   = (1.0 - std::exp(-t / 0.055)) * std::exp(-t / 0.240);

            rng = rng * 1664525u + 1013904223u;
            const float nL = (static_cast<float>(rng & 0xFFFFu) / 32768.0f) - 1.0f;
            rng = rng * 1664525u + 1013904223u;
            const float nR = (static_cast<float>(rng & 0xFFFFu) / 32768.0f) - 1.0f;

            whooshLpL += 0.035f * (nL - whooshLpL);
            whooshLpR += 0.035f * (nR - whooshLpR);

            // Faint open-string sympathetic harmonic wash
            const double sympL = 0.35 * std::sin(twoPi * 55.0 * t)
                               + 0.28 * std::sin(twoPi * 110.0 * t + 0.6)
                               + 0.20 * std::sin(twoPi * 165.0 * t + 1.3)
                               + 0.14 * std::sin(twoPi * 220.0 * t + 2.1);
            const double sympR = 0.32 * std::sin(twoPi * 55.0 * t + 0.3)
                               + 0.28 * std::sin(twoPi * 110.2 * t + 1.1)
                               + 0.22 * std::sin(twoPi * 220.0 * t + 0.4)
                               + 0.15 * std::sin(twoPi * 330.0 * t + 1.8);

            liftL[i] = static_cast<float>(0.18 * static_cast<double>(whooshLpL) * whooshEnv + 0.09 * sympL * ringEnv);
            liftR[i] = static_cast<float>(0.18 * static_cast<double>(whooshLpR) * whooshEnv + 0.09 * sympR * ringEnv);
        }
        applyMicroFadeEdges(damperLiftWhooshSample, sr);

        // 2. Keybed Action Felt Thump (~85 ms stereo)
        const int keySamples = static_cast<int>(sr * 0.085);
        keybedThumpSample.setSize(2, keySamples);
        keybedThumpSample.clear();

        float* keyL = keybedThumpSample.getWritePointer(0);
        float* keyR = keybedThumpSample.getWritePointer(1);
        for (int i = 0; i < keySamples; ++i)
        {
            const double t = static_cast<double>(i) / sr;
            const double env = (1.0 - std::exp(-t / 0.0012)) * std::exp(-t / 0.018);
            const double thump = 0.65 * std::sin(twoPi * 88.0 * t) + 0.35 * std::sin(twoPi * 154.0 * t + 0.5);
            const float sampleVal = static_cast<float>(thump * env * 0.16);
            keyL[i] = sampleVal;
            keyR[i] = sampleVal * 0.95f;
        }
        applyMicroFadeEdges(keybedThumpSample, sr);
    }

    double sampleRate { 44100.0 };
    juce::uint32 maxBlockSize { 512 };
    float lidPosition { 1.0f };
    bool softPedalActive { false };
    std::atomic<bool> micSectionBypassed { false };
    std::atomic<bool> roomDryBypass { false };

    juce::dsp::Convolution bassMicConv;
    juce::dsp::Convolution trebleMicConv;
    juce::dsp::Convolution roomConv;

    juce::dsp::StateVariableTPTFilter<float> lidFilter;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>         smoothedBassGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>         smoothedTrebleGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>         smoothedCrossfeed;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>         smoothedRoomMix;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>         smoothedMicBypass;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> smoothedLidCutoff;

    juce::AudioBuffer<float> roomSendBuffer;

    // Real-time physical DamperClunkModel + pre-synthesized lift whoosh & keybed samples
    DamperClunkModel damperClunkModel;
    juce::AudioBuffer<float> damperLiftWhooshSample;
    juce::AudioBuffer<float> keybedThumpSample;

    std::atomic<int>   liftPlaybackPos { -1 };
    std::atomic<float> liftPlaybackGain { 0.0f };
    std::atomic<int>   keyNoisePlaybackPos { -1 };
    std::atomic<float> keyNoisePlaybackGain { 0.0f };
    float liftRetriggerTailL { 0.0f };
    float liftRetriggerTailR { 0.0f };
    float keyRetriggerTailL  { 0.0f };
    float keyRetriggerTailR  { 0.0f };
};
