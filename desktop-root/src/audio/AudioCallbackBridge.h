#pragma once

#include "AudioProcessorChain.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <cstdint>

namespace smax::audio
{
class AudioCallbackBridge final : public juce::AudioIODeviceCallback
{
public:
    enum class StartupStatus : std::uint8_t
    {
        NoDevice,
        Ready,
        ProcessorPreparationFailed
    };

    explicit AudioCallbackBridge(juce::AudioDeviceManager& manager) noexcept;
    ~AudioCallbackBridge() override;

    AudioCallbackBridge(const AudioCallbackBridge&) = delete;
    AudioCallbackBridge& operator=(const AudioCallbackBridge&) = delete;

    // Attach/detach and processor-chain changes belong on a non-realtime thread.
    void attach();
    void detach();

    // The control thread consumes this event and performs device shutdown.
    // The device callback only sets an atomic flag; it never closes the device.
    [[nodiscard]] bool consumeDeviceError() noexcept
    {
        return deviceErrorPending.exchange(false, std::memory_order_acq_rel);
    }

    // The chain is non-owning and must outlive this bridge. Change it only while
    // the device is stopped; the bridge prepares/releases it with device changes.
    [[nodiscard]] bool setProcessorChain(AudioProcessorChain* chain) noexcept;

    [[nodiscard]] bool isAttached() const noexcept { return attached; }
    [[nodiscard]] bool isRunning() const noexcept
    {
        return running.load(std::memory_order_acquire);
    }
    [[nodiscard]] StartupStatus getStartupStatus() const noexcept
    {
        return startupStatus.load(std::memory_order_acquire);
    }
    [[nodiscard]] double getSampleRateHz() const noexcept
    {
        return sampleRateHz.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int getBlockSizeSamples() const noexcept
    {
        return blockSizeSamples.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t getCallbackCount() const noexcept
    {
        return callbackCount.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t getFramesProcessed() const noexcept
    {
        return framesProcessed.load(std::memory_order_relaxed);
    }

    void audioDeviceIOCallbackWithContext(
        const float* const* inputChannelData,
        int numInputChannels,
        float* const* outputChannelData,
        int numOutputChannels,
        int numSamples,
        const juce::AudioIODeviceCallbackContext& context) override;

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceError(const juce::String& errorMessage) override;

private:
    juce::AudioDeviceManager& deviceManager;
    AudioProcessorChain* processorChain = nullptr;
    bool chainPrepared = false;
    bool attached = false;

    // A failed chain prepare leaves the device callback silent and not running.
    // Device errors are reported atomically and handled by the engine owner on
    // a non-realtime thread.
    std::atomic<bool> deviceErrorPending { false };
    std::atomic<StartupStatus> startupStatus { StartupStatus::NoDevice };
    std::atomic<bool> running { false };
    std::atomic<double> sampleRateHz { 0.0 };
    std::atomic<int> blockSizeSamples { 0 };
    std::atomic<std::uint64_t> callbackCount { 0 };
    std::atomic<std::uint64_t> framesProcessed { 0 };
};
} // namespace smax::audio
