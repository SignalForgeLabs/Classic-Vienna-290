#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "Parameters.h"
#include "SoundFontEngine.h"
#include "PianoAcousticEngine.h"
#include "DamperClunkModel.h"
#include "LicenseManager.h"
#include "MicAssetLoader.h"
#include <atomic>
#include <array>
#include <utility>

class BosendorferAudioProcessor : public juce::AudioProcessor
{
public:
    enum class EmbeddedBank
    {
        Standard = 0, // assets/BOSENDRF.SF2
        Bright   = 1  // assets/BOSENBRI.SF2
    };

    BosendorferAudioProcessor();
    ~BosendorferAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    using juce::AudioProcessor::processBlock;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // SoundFont management (Embedded BOSENDRF.SF2 / BOSENBRI.SF2 + External file loader)
    bool loadEmbeddedSoundFont(EmbeddedBank bank = EmbeddedBank::Standard);
    bool loadExternalSoundFont(const juce::File& sf2File);
    bool isUsingExternalSoundFont() const noexcept { return usingExternalSf2.load(std::memory_order_relaxed); }
    EmbeddedBank getCurrentEmbeddedBank() const noexcept { return currentEmbeddedBank.load(std::memory_order_relaxed); }

    void selectPreset(int presetIndex);
    int getSelectedPreset() const noexcept { return sfEngine.getPresetIndex(); }
    juce::StringArray getAvailablePresets() const { return sfEngine.getPresetNames(); }
    juce::String getCurrentSoundFontName() const { return sfEngine.getCurrentSourceName(); }
    int getActiveVoiceCount() const noexcept { return sfEngine.getActiveVoiceCount(); }

    void setSustainPedalFromUI(bool down);
    void setSoftPedalFromUI(bool down);
    bool isSustainPedalDown() const noexcept { return sustainPedalDown.load(std::memory_order_relaxed); }
    bool isSoftPedalDown() const noexcept { return softPedalDown.load(std::memory_order_relaxed); }

    float getOutputRmsLeft() const noexcept { return rmsLeft.load(std::memory_order_relaxed); }
    float getOutputRmsRight() const noexcept { return rmsRight.load(std::memory_order_relaxed); }

    static constexpr int kScopeBufferSize = 128;
    uint32_t getNoteHitCounter() const noexcept { return noteHitCounter.load(std::memory_order_relaxed); }
    float getLastNoteVelocity() const noexcept { return lastNoteVelocity.load(std::memory_order_relaxed); }
    int getScopeWriteIndex() const noexcept { return scopeWriteIndex.load(std::memory_order_relaxed); }
    std::pair<float, float> getScopeSample(int index) const noexcept
    {
        const int idx = index & (kScopeBufferSize - 1);
        return { scopeRingL[static_cast<size_t>(idx)].load(std::memory_order_relaxed),
                 scopeRingR[static_cast<size_t>(idx)].load(std::memory_order_relaxed) };
    }

    bool isTrialAudioMuted() const noexcept
    {
        return !LicenseManager::getInstance().isLicensed() && trialExpiredAtLaunch.load(std::memory_order_relaxed);
    }

    juce::AudioProcessorValueTreeState apvts;
    juce::MidiKeyboardState keyboardState;

private:
    void processChunk(juce::AudioBuffer<float>& chunkBuffer,
                      const juce::MidiBuffer& midiMessages,
                      int midiWindowStart,
                      int midiWindowLength) noexcept;
    void renderSoundFontBlock(juce::AudioBuffer<float>& buffer,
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
                              float endSplitWidth) noexcept;
    void handleSustainPedalCc64(int ccVal) noexcept;
    void updateImpulses(bool forceReload) noexcept;
    void resetDcBlocker() noexcept;

    SoundFontEngine sfEngine;
    PianoAcousticEngine acousticEngine;
    AuthenticDamperClunk damperClunk;
    MicAssetLoader micLoader { acousticEngine };

    juce::AudioBuffer<float> bufferBass;
    juce::AudioBuffer<float> bufferTreble;
    juce::AudioBuffer<float> bufferDryBypass;

    // Cached atomic parameter pointers (zero string lookups on audio thread)
    std::atomic<float>* paramBassMicType        { nullptr };
    std::atomic<float>* paramBassMicGain        { nullptr };
    std::atomic<float>* paramTrebleMicType      { nullptr };
    std::atomic<float>* paramTrebleMicGain      { nullptr };
    std::atomic<float>* paramMicSectionBypassed { nullptr };
    std::atomic<float>* paramSplitCenter        { nullptr };
    std::atomic<float>* paramSplitWidth         { nullptr };
    std::atomic<float>* paramMicCrossfeed       { nullptr };
    std::atomic<float>* paramRoomIrType         { nullptr };
    std::atomic<float>* paramRoomMix            { nullptr };
    std::atomic<float>* paramMasterGain         { nullptr };
    std::atomic<float>* paramVelCurve           { nullptr };
    std::atomic<float>* paramLidPosition        { nullptr };
    std::atomic<float>* paramTuningSt           { nullptr };
    std::atomic<float>* paramKeyNoise           { nullptr };
    std::atomic<float>* paramPedalNoise         { nullptr };

    // Audio-thread parameter smoothers (10-15 ms anti-click ramps)
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedMasterGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedSplitCenter;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedSplitWidth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedTuningSt;

    // 1st-order DC-blocking high-pass filter (~7 Hz) state for stereo output
    float dcCoeff { 0.999f };
    std::array<float, 2> dcPrevIn  { 0.0f, 0.0f };
    std::array<float, 2> dcPrevOut { 0.0f, 0.0f };

    int activeBassMicIndex { -1 };
    int activeTrebleMicIndex { -1 };
    int activeRoomIndex { -1 };

    double currentSampleRate { 44100.0 };
    int preparedBlockSize { 512 };
    std::atomic<bool> trialExpiredAtLaunch { false };
    bool pedalWasDown { false };
    double pedalDownTimestamp { 0.0 };

    std::atomic<bool> usingExternalSf2 { false };
    std::atomic<EmbeddedBank> currentEmbeddedBank { EmbeddedBank::Standard };
    std::atomic<bool> sustainPedalDown { false };
    std::atomic<bool> softPedalDown { false };
    std::atomic<bool> pendingSustainEvent { false };
    std::atomic<float> rmsLeft { 0.0f };
    std::atomic<float> rmsRight { 0.0f };
    std::atomic<float> lastNoteVelocity { 0.0f };
    std::atomic<uint32_t> noteHitCounter { 0 };
    std::array<std::atomic<float>, kScopeBufferSize> scopeRingL {};
    std::array<std::atomic<float>, kScopeBufferSize> scopeRingR {};
    std::atomic<int> scopeWriteIndex { 0 };
    juce::String externalSf2Path;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BosendorferAudioProcessor)
};
