#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <queue>
#include <mutex>
#include "BsendorferMicDSP.h"
#include "PianoAcousticEngine.h"
#include "AssetShield.h"
#include "IRShieldLoader.h"

enum class MicSlot
{
    Bass,
    Treble,
    Room
};

struct MicLoadJob
{
    MicSlot slot { MicSlot::Bass };
    juce::File irFile;
};

struct MemoryIrJob
{
    MicSlot slot { MicSlot::Bass };
    const void* rawData { nullptr };
    size_t rawDataSize { 0 };
};

class MicAssetLoader : private juce::Thread
{
public:
    explicit MicAssetLoader(BsendorferMicDSP& dspEngine)
        : juce::Thread("MicAssetLoaderThread"),
          dsp(&dspEngine),
          acoustic(nullptr)
    {
        formatManager.registerBasicFormats();
        startThread(juce::Thread::Priority::normal);
    }

    explicit MicAssetLoader(PianoAcousticEngine& acousticEngine)
        : juce::Thread("MicAssetLoaderThread"),
          dsp(nullptr),
          acoustic(&acousticEngine)
    {
        formatManager.registerBasicFormats();
        startThread(juce::Thread::Priority::normal);
    }

    ~MicAssetLoader() override
    {
        signalThreadShouldExit();
        notify();
        stopThread(2000);
    }

    // Message-thread only: queues a file-based IR load
    void queueLoad(MicSlot slot, const juce::File& file)
    {
        {
            const std::lock_guard<std::mutex> lock(fileQueueMutex);
            pendingFileJobs.push({ slot, file });
        }
        notify();
    }

    // Real-time audio-thread safe: lock-free, zero-allocation push to fixed FIFO
    bool queueMemoryLoad(MicSlot slot, const void* wavData, size_t dataSize) noexcept
    {
        if (wavData == nullptr || dataSize == 0)
            return false;

        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        memoryFifo.prepareToWrite(1, start1, size1, start2, size2);
        if (size1 > 0)
        {
            memoryRing[static_cast<size_t>(start1)] = { slot, wavData, dataSize };
            memoryFifo.finishedWrite(1);
            hasPendingMemoryJob.store(true, std::memory_order_release);
            return true;
        }
        return false;
    }

private:
    static constexpr int kMemoryFifoCapacity = 32;

    void run() override
    {
        while (!threadShouldExit())
        {
            bool didWork = false;

            // 1. Drain lock-free memory IR queue (Bass, Treble, Room)
            int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
            memoryFifo.prepareToRead(1, start1, size1, start2, size2);
            if (size1 > 0)
            {
                const MemoryIrJob job = memoryRing[static_cast<size_t>(start1)];
                memoryFifo.finishedRead(1);
                processMemoryJob(job);
                didWork = true;
            }
            else
            {
                hasPendingMemoryJob.store(false, std::memory_order_relaxed);
            }

            // 2. Drain UI file IR queue
            MicLoadJob fileJob;
            bool hasFileJob = false;
            {
                const std::lock_guard<std::mutex> lock(fileQueueMutex);
                if (!pendingFileJobs.empty())
                {
                    fileJob = pendingFileJobs.front();
                    pendingFileJobs.pop();
                    hasFileJob = true;
                }
            }

            if (hasFileJob)
            {
                processFileJob(fileJob);
                didWork = true;
            }

            if (!didWork)
            {
                // Short poll interval so audio-thread lock-free pushes are picked up
                // promptly without requiring WaitableEvent signalling on the audio thread.
                wait(15);
            }
        }
    }

    void processMemoryJob(const MemoryIrJob& job)
    {
        if (job.rawData == nullptr || job.rawDataSize == 0)
            return;

        if (job.slot == MicSlot::Room)
        {
            if (acoustic != nullptr)
            {
                auto decryptedBlock = IRShieldLoader::decryptIR(job.rawData, job.rawDataSize);
                acoustic->loadRoomImpulse(decryptedBlock.getData(), decryptedBlock.getSize());
                decryptedBlock.fillWith(0);
            }
            return;
        }

        juce::MemoryBlock decryptedBlock = AssetShield::descramble(job.rawData, job.rawDataSize);
        auto memInput = std::make_unique<juce::MemoryInputStream>(decryptedBlock.getData(), decryptedBlock.getSize(), false);
        std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(std::move(memInput)));

        if (!reader)
        {
            decryptedBlock.fillWith(0);
            return;
        }

        loadMicFromReader(job.slot, *reader);
        reader.reset();
        decryptedBlock.fillWith(0);
    }

    void processFileJob(const MicLoadJob& job)
    {
        if (!job.irFile.existsAsFile())
            return;

        std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(job.irFile));
        if (!reader)
            return;

        loadMicFromReader(job.slot, *reader);
    }

    void loadMicFromReader(MicSlot slot, juce::AudioFormatReader& reader)
    {
        // Read up to 2048 samples (minimum-phase mic FIR filter)
        const int samplesToRead = static_cast<int>(std::min<juce::int64>(reader.lengthInSamples, 2048));
        if (samplesToRead <= 0)
            return;

        const double irSampleRate = reader.sampleRate > 0.0 ? reader.sampleRate : 44100.0;
        const int numCh = juce::jlimit(1, 2, static_cast<int>(reader.numChannels));
        juce::AudioBuffer<float> tempBuffer(numCh, samplesToRead);
        reader.read(&tempBuffer, 0, samplesToRead, 0, true, numCh > 1);

        // Strip leading dead air to sample 0 to guarantee perfect alignment
        int firstNonZeroSample = 0;
        const float threshold = 0.0001f;
        for (int i = 0; i < samplesToRead; ++i)
        {
            float maxSample = 0.0f;
            for (int ch = 0; ch < tempBuffer.getNumChannels(); ++ch)
                maxSample = std::max(maxSample, std::abs(tempBuffer.getSample(ch, i)));

            if (maxSample > threshold)
            {
                firstNonZeroSample = i;
                break;
            }
        }

        const int trimmedLength = juce::jmin(1024, samplesToRead - firstNonZeroSample);
        if (trimmedLength <= 0)
            return;

        juce::AudioBuffer<float> trimmedBuffer(numCh, trimmedLength);
        for (int ch = 0; ch < numCh; ++ch)
            trimmedBuffer.copyFrom(ch, 0, tempBuffer, ch, firstNonZeroSample, trimmedLength);

        if (acoustic != nullptr)
        {
            if (slot == MicSlot::Bass)
                acoustic->loadBassMicImpulse(std::move(trimmedBuffer), irSampleRate);
            else if (slot == MicSlot::Treble)
                acoustic->loadTrebleMicImpulse(std::move(trimmedBuffer), irSampleRate);
        }
    }

    BsendorferMicDSP* dsp { nullptr };
    PianoAcousticEngine* acoustic { nullptr };
    juce::AudioFormatManager formatManager;

    juce::AbstractFifo memoryFifo { kMemoryFifoCapacity };
    std::array<MemoryIrJob, kMemoryFifoCapacity> memoryRing {};
    std::atomic<bool> hasPendingMemoryJob { false };

    std::queue<MicLoadJob> pendingFileJobs;
    std::mutex fileQueueMutex;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MicAssetLoader)
};
