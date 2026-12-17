#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include "tsf.h"
#include "AssetShield.h"
#include <vector>
#include <atomic>
#include <algorithm>
#include <cmath>

class SoundFontEngine
{
public:
    SoundFontEngine() = default;
    ~SoundFontEngine()
    {
        close();
    }

    bool loadFromMemory(const void* data, int sizeBytes, const juce::String& sourceLabel = "Vienna_290_Full.sf2")
    {
        tsf* newFont = AssetShield::loadSoundFont(data, sizeBytes);
        if (!newFont)
            newFont = tsf_load_memory(data, sizeBytes);
        if (!newFont)
            return false;

        configureNewInstance(newFont);
        swapSoundFont(newFont, sourceLabel, juce::File());
        return true;
    }

    bool loadFromFile(const juce::File& sf2File)
    {
        if (!sf2File.existsAsFile())
            return false;

        tsf* newFont = tsf_load_filename(sf2File.getFullPathName().toRawUTF8());
        if (!newFont)
            return false;

        configureNewInstance(newFont);
        swapSoundFont(newFont, sf2File.getFileName(), sf2File);
        return true;
    }

    void prepare(double sampleRate, int maxBlockSize)
    {
        const juce::SpinLock::ScopedLockType lock(renderLock);
        currentSampleRate = static_cast<float>(sampleRate > 0.0 ? sampleRate : 44100.0);
        if (soundFont)
        {
            tsf_reset(soundFont);
            tsf_set_output(soundFont, TSF_STEREO_INTERLEAVED, static_cast<int>(currentSampleRate), 0.0f);
            activeVoiceCount.store(0, std::memory_order_relaxed);
        }
        const size_t cap = static_cast<size_t>(juce::jmax(512, maxBlockSize) * 2);
        interleavedBuffer.resize(cap, 0.0f);
        voiceScratchBuffer.resize(cap, 0.0f);
    }

    void noteOn(int channel, int note, float velocity)
    {
        if (note < 0 || note > 127)
            return;

        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            const int safeChannel = juce::jlimit(0, 15, channel);
            tsf_channel_note_on(soundFont, safeChannel, note, juce::jlimit(0.0f, 1.0f, velocity));
        }
    }

    void noteOff(int channel, int note)
    {
        if (note < 0 || note > 127)
            return;

        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            const int safeChannel = juce::jlimit(0, 15, channel);
            tsf_channel_note_off(soundFont, safeChannel, note);
        }
    }

    void allNotesOff(int channel = -1)
    {
        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            if (channel < 0)
                tsf_note_off_all(soundFont);
            else
                tsf_channel_sounds_off_all(soundFont, juce::jlimit(0, 15, channel));
        }
    }

    void pitchBend(int channel, int midiPitchBendValue)
    {
        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            const int safeChannel = juce::jlimit(0, 15, channel);
            tsf_channel_set_pitchwheel(soundFont, safeChannel, juce::jlimit(0, 16383, midiPitchBendValue));
        }
    }

    void controlChange(int channel, int controller, int value)
    {
        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            const int safeChannel = juce::jlimit(0, 15, channel);
            tsf_channel_midi_control(soundFont, safeChannel, controller, juce::jlimit(0, 127, value));
        }
    }

    // Standard single-buffer stereo render (used when Mic Section is bypassed)
    void renderBlock(juce::AudioBuffer<float>& buffer) noexcept;

    // Per-voice Equal-Power Keyboard Split render into bufferBass (Mic A) and bufferTreble (Mic B)
    // with per-sample split gain interpolation and optional unsplit dryBypassBuffer capture
    void renderSplitBlock(juce::AudioBuffer<float>& bufferBass,
                          juce::AudioBuffer<float>& bufferTreble,
                          juce::AudioBuffer<float>* dryBypassBuffer,
                          int startSample,
                          int numSamples,
                          float startSplitCenter,
                          float endSplitCenter,
                          float startCrossfadeRange,
                          float endCrossfadeRange) noexcept;

    void setPolyphony(int maxVoices)
    {
        maxVoicesLimit = juce::jlimit(16, 512, maxVoices);
        const juce::SpinLock::ScopedLockType lock(renderLock);
        if (soundFont)
            tsf_set_max_voices(soundFont, maxVoicesLimit);
    }

    void setPresetIndex(int presetIndex)
    {
        const juce::SpinLock::ScopedLockType lock(renderLock);
        if (!soundFont)
            return;

        const int count = tsf_get_presetcount(soundFont);
        if (count <= 0)
            return;

        const int clamped = juce::jlimit(0, count - 1, presetIndex);
        currentPresetIndex.store(clamped, std::memory_order_relaxed);
        for (int ch = 0; ch < 16; ++ch)
            tsf_channel_set_presetindex(soundFont, ch, clamped);
    }

    // Non-blocking preset switch safe to call from the audio thread (MIDI Program Change)
    void setPresetIndexRealtime(int presetIndex) noexcept
    {
        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (!lock.isLocked() || !soundFont)
            return;

        const int count = tsf_get_presetcount(soundFont);
        if (count <= 0)
            return;

        const int clamped = juce::jlimit(0, count - 1, presetIndex);
        currentPresetIndex.store(clamped, std::memory_order_relaxed);
        for (int ch = 0; ch < 16; ++ch)
            tsf_channel_set_presetindex(soundFont, ch, clamped);
    }

    int getPresetIndex() const noexcept { return currentPresetIndex.load(std::memory_order_relaxed); }

    int getPresetCount() const
    {
        const juce::SpinLock::ScopedLockType lock(renderLock);
        return soundFont ? tsf_get_presetcount(soundFont) : 0;
    }

    juce::StringArray getPresetNames() const
    {
        static const char* const kStandardViennaPresets[] = {
            "Vienna Imperial Stage",
            "Konzerthaus Ambient Grand",
            "Vienna Scoring Studio",
            "Vienna Intimate Salon"
        };
        static const char* const kBriteViennaPresets[] = {
            "Konzerthaus Ambient Grand",
            "Vienna Imperial Brite",
            "Vienna Concert Stage",
            "Vienna Recital Hall"
        };

        juce::StringArray names;
        const bool isBriteBank = getCurrentSourceName().containsIgnoreCase("Brite");
        const juce::SpinLock::ScopedLockType lock(renderLock);
        if (soundFont)
        {
            const int count = tsf_get_presetcount(soundFont);
            for (int i = 0; i < count; ++i)
            {
                const char* rawName = tsf_get_presetname(soundFont, i);
                juce::String name = rawName ? juce::String::fromUTF8(rawName).trim() : juce::String();

                name = name.replace("Bösendorfer", "Vienna", true)
                           .replace("Bosendorfer", "Vienna", true)
                           .replace("Bosen", "Vienna", true)
                           .trim();

                if (name.isEmpty() || !loadedFile.existsAsFile())
                {
                    if (i < 4)
                        name = isBriteBank ? kBriteViennaPresets[i] : kStandardViennaPresets[i];
                    else if (name.isEmpty())
                        name = "Vienna 290 Preset " + juce::String(i + 1);
                }
                names.add(name);
            }
        }
        return names;
    }

    void setTuningSemitones(float semitones)
    {
        if (std::abs(semitones - currentTuningSemitones) < 1.0e-4f)
            return;

        currentTuningSemitones = semitones;
        const juce::SpinLock::ScopedTryLockType lock(renderLock);
        if (lock.isLocked() && soundFont)
        {
            for (int ch = 0; ch < 16; ++ch)
                tsf_channel_set_tuning(soundFont, ch, currentTuningSemitones);
        }
    }

    int getActiveVoiceCount() const noexcept
    {
        return activeVoiceCount.load(std::memory_order_relaxed);
    }

    bool isLoaded() const noexcept
    {
        return loadedFlag.load(std::memory_order_acquire);
    }

    juce::String getCurrentSourceName() const
    {
        const juce::ScopedLock sl(metadataLock);
        return loadedSourceName;
    }

    juce::File getCurrentFile() const
    {
        const juce::ScopedLock sl(metadataLock);
        return loadedFile;
    }

    void close()
    {
        tsf* oldFont = nullptr;
        {
            const juce::SpinLock::ScopedLockType lock(renderLock);
            oldFont = soundFont;
            soundFont = nullptr;
            loadedFlag.store(false, std::memory_order_release);
            activeVoiceCount.store(0, std::memory_order_relaxed);
        }
        if (oldFont)
            tsf_close(oldFont);
    }

private:
    void configureNewInstance(tsf* instance);
    static void extendSubContraRegister(tsf* instance);
    static void sanitizeRegionBounds(tsf* instance);

    void swapSoundFont(tsf* newFont, const juce::String& sourceLabel, const juce::File& sourceFile)
    {
        tsf* oldFont = nullptr;
        {
            const juce::SpinLock::ScopedLockType lock(renderLock);
            oldFont = soundFont;
            soundFont = newFont;
            loadedFlag.store(newFont != nullptr, std::memory_order_release);
            activeVoiceCount.store(0, std::memory_order_relaxed);
        }
        {
            const juce::ScopedLock sl(metadataLock);
            loadedSourceName = sourceLabel;
            loadedFile = sourceFile;
        }
        if (oldFont)
            tsf_close(oldFont);
    }

    mutable juce::SpinLock renderLock;
    mutable juce::CriticalSection metadataLock;
    tsf* soundFont { nullptr };
    std::atomic<bool> loadedFlag { false };
    float currentSampleRate { 44100.0f };
    int maxVoicesLimit { 256 };
    std::atomic<int> currentPresetIndex { 0 };
    float currentTuningSemitones { 0.0f };
    std::atomic<int> activeVoiceCount { 0 };
    std::vector<float> interleavedBuffer;
    std::vector<float> voiceScratchBuffer;
    juce::String loadedSourceName { "None" };
    juce::File loadedFile;
};
