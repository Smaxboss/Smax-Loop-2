#include "AudioCallbackBridge.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace smax::audio
{
AudioCallbackBridge::AudioCallbackBridge(juce::AudioDeviceManager& manager) noexcept
    : deviceManager(manager)
{
}

AudioCallbackBridge::~AudioCallbackBridge()
{
    detach();
}

void AudioCallbackBridge::attach()
{
    if (attached)
        return;

    deviceManager.addAudioCallback(this);
    attached = true;
}

void AudioCallbackBridge::detach()
{
    if (!attached)
        return;

    deviceManager.removeAudioCallback(this);
    attached = false;
}

void AudioCallbackBridge::audioDeviceIOCallbackWithContext(
    const float* const*,
    int,
    float* const* outputChannelData,
    int numOutputChannels,
    int numSamples,
    const juce::AudioIODeviceCallbackContext&)
{
    // Always initialise every available output channel to avoid stale data/noise.
    if (outputChannelData == nullptr || numSamples <= 0)
        return;

    for (int channel = 0; channel < numOutputChannels; ++channel)
    {
        if (auto* output = outputChannelData[channel])
            juce::FloatVectorOperations::clear(output, numSamples);
    }

    callbackCount.fetch_add(1, std::memory_order_relaxed);
    framesProcessed.fetch_add(static_cast<std::uint64_t>(numSamples),
                              std::memory_order_relaxed);
}

void AudioCallbackBridge::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    if (device == nullptr)
    {
        sampleRateHz.store(0.0, std::memory_order_relaxed);
        blockSizeSamples.store(0, std::memory_order_relaxed);
        running.store(false, std::memory_order_relaxed);
        return;
    }

    sampleRateHz.store(device->getCurrentSampleRate(), std::memory_order_relaxed);
    blockSizeSamples.store(device->getCurrentBufferSizeSamples(),
                           std::memory_order_relaxed);
    running.store(true, std::memory_order_release);
}

void AudioCallbackBridge::audioDeviceStopped()
{
    running.store(false, std::memory_order_release);
    sampleRateHz.store(0.0, std::memory_order_relaxed);
    blockSizeSamples.store(0, std::memory_order_relaxed);
}
} // namespace smax::audio
