#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <cmath>

class AuthenticDamperClunk
{
public:
    AuthenticDamperClunk() = default;

    void prepare(double sampleRate)
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;

        const double maxFreq = currentSampleRate * 0.45;
        const double feltFreq = juce::jmin(2000.0, maxFreq);
        const double woodFreq = juce::jmin(400.0, maxFreq);

        // Low-pass filter for the felt impact transient
        feltFilter.setCoefficients(juce::IIRCoefficients::makeLowPass(currentSampleRate, feltFreq, 0.707));

        // Band-pass filter for the wooden guide-rail knock
        woodFilter.setCoefficients(juce::IIRCoefficients::makeBandPass(currentSampleRate, woodFreq, 1.8));

        // 2 ms anti-click attack ramp on trigger
        attackInc = 1.0f / static_cast<float>(juce::jmax(1.0, currentSampleRate * 0.002));

        reset();
    }

    void reset()
    {
        phaseMode1 = 0.0;
        phaseMode2 = 0.0;
        bodyEnv = 0.0f;
        woodEnv = 0.0f;
        feltEnv = 0.0f;
        attackGain = 0.0f;
        feltFilter.reset();
        woodFilter.reset();
    }

    void trigger(float releaseVelocity, float masterGain) noexcept
    {
        // Scale with release velocity and UI pedal noise knob
        const float baseAmp = juce::jlimit(0.0f, 2.0f, releaseVelocity * masterGain);
        const bool alreadyActive = isActive();

        // Smoothly re-trigger without snapping active envelope/attack to zero during rapid pedal pumping
        bodyEnv = juce::jmax(bodyEnv, 0.70f * baseAmp);
        woodEnv = juce::jmax(woodEnv, 0.45f * baseAmp);
        feltEnv = juce::jmax(feltEnv, 0.25f * baseAmp);
        if (!alreadyActive)
            attackGain = 0.0f;

        // Soundboard modal frequencies (two coupled modes that produce authentic wood beating)
        const float mode1Freq = 72.0f + (random.nextFloat() * 4.0f);
        const float mode2Freq = 84.0f + (random.nextFloat() * 4.0f);

        phaseIncMode1 = (juce::MathConstants<double>::twoPi * mode1Freq) / currentSampleRate;
        phaseIncMode2 = (juce::MathConstants<double>::twoPi * mode2Freq) / currentSampleRate;

        // Exponential decay constants calibrated to real mechanical materials
        bodyDecay = std::exp(-1.0f / static_cast<float>(currentSampleRate * 0.120)); // ~120ms soundboard ring
        woodDecay = std::exp(-1.0f / static_cast<float>(currentSampleRate * 0.028)); // ~28ms wood frame knock
        feltDecay = std::exp(-1.0f / static_cast<float>(currentSampleRate * 0.010)); // ~10ms dull felt slap
    }

    bool isActive() const noexcept { return bodyEnv > 0.0001f; }

    void processAndAdd(juce::AudioBuffer<float>& buffer, int numSamples) noexcept
    {
        if (!isActive() || numSamples <= 0 || buffer.getNumChannels() <= 0)
            return;

        const int safeSamples = juce::jmin(numSamples, buffer.getNumSamples());
        float* left = buffer.getWritePointer(0);
        float* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

        for (int i = 0; i < safeSamples; ++i)
        {
            if (bodyEnv <= 0.0001f)
            {
                bodyEnv = 0.0f;
                break;
            }

            if (attackGain < 1.0f)
                attackGain = juce::jmin(1.0f, attackGain + attackInc);

            // 1. Felt impact slap
            const float rawNoise = random.nextFloat() * 2.0f - 1.0f;
            const float feltSound = feltFilter.processSingleSampleRaw(rawNoise * feltEnv);

            // 2. Hard maple guide-rail knock
            const float woodSound = woodFilter.processSingleSampleRaw(rawNoise * woodEnv);

            // 3. Soundboard dual-mode resonant thump
            const float bodySound = static_cast<float>(std::sin(phaseMode1) * 0.6 + std::sin(phaseMode2) * 0.4) * bodyEnv;

            // Advance phases
            phaseMode1 += phaseIncMode1;
            if (phaseMode1 >= juce::MathConstants<double>::twoPi)
                phaseMode1 -= juce::MathConstants<double>::twoPi;

            phaseMode2 += phaseIncMode2;
            if (phaseMode2 >= juce::MathConstants<double>::twoPi)
                phaseMode2 -= juce::MathConstants<double>::twoPi;

            // Advance envelope decays
            bodyEnv *= bodyDecay;
            woodEnv *= woodDecay;
            feltEnv *= feltDecay;

            // Sum mechanical layers with micro-attack envelope
            float clunkSample = (bodySound + woodSound + feltSound) * attackGain;
            if (!std::isfinite(clunkSample))
                clunkSample = 0.0f;

            // Inject into stereo spread before convolution
            left[i] += clunkSample * 0.65f;
            if (right != nullptr)
                right[i] += clunkSample * 0.50f;
        }
    }

private:
    double currentSampleRate { 44100.0 };
    double phaseMode1 { 0.0 };
    double phaseMode2 { 0.0 };
    double phaseIncMode1 { 0.0 };
    double phaseIncMode2 { 0.0 };

    float bodyEnv { 0.0f };
    float woodEnv { 0.0f };
    float feltEnv { 0.0f };
    float attackGain { 0.0f };
    float attackInc { 0.01f };

    float bodyDecay { 0.999f };
    float woodDecay { 0.985f };
    float feltDecay { 0.970f };

    juce::IIRFilter feltFilter;
    juce::IIRFilter woodFilter;
    juce::Random random;
};

using DamperClunkModel = AuthenticDamperClunk;
