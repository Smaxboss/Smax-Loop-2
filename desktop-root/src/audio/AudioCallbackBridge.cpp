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

bool AudioCallbackBridge::setProcessorChain(AudioProcessorChain* chain) noexcept
{
    if (running.load(std::memory_order_acquire) || chainPrepared)
        return false;

    processorChain = chain;
    return true;
}

void AudioCallbackBridge::audioDeviceIOCallbackWithContext(
    const float* const* inputChannelData,
    int numInputChannels,
    float* const* outputChannelData,
    int numOutputChannels,
    int numSamples,
    const juce::AudioIODeviceCallbackContext&)
{
    if (outputChannelData != nullptr && numSamples > 0)
    {
        // Initialise every available output before processors write their block.
        for (int channel = 0; channel < numOutputChannels; ++channel)
            if (auto* output = outputChannelData[channel])
                juce::FloatVectorOperations::clear(output, numSamples);

        if (chainPrepared && processorChain != nullptr)
        {
            const AudioBlockView block {
                inputChannelData,
                numInputChannels,
                outputChannelData,
                numOutputChannels,
                numSamples
            };
            processorChain->process(block);
        }
    }

    callbackCount.fetch_add(1, std::memory_order_relaxed);
    if (numSamples > 0)
        framesProcessed.fetch_add(static_cast<std::uint64_t>(numSamples),
                                  std::memory_order_relaxed);
}

void AudioCallbackBridge::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    if (chainPrepared && processorChain != nullptr)
    {
        processorChain->release();
        chainPrepared = false;
    }

    if (device == nullptr)
    {
        sampleRateHz.store(0.0, std::memory_order_relaxed);
        blockSizeSamples.store(0, std::memory_order_relaxed);
        running.store(false, std::memory_order_release);
        return;
    }

    const auto sampleRate = device->getCurrentSampleRate();
    const auto blockSize = device->getCurrentBufferSizeSamples();
    sampleRateHz.store(sampleRate, std::memory_order_relaxed);
    blockSizeSamples.store(blockSize, std::memory_order_relaxed);

    if (processorChain != nullptr)
    {
        const AudioProcessSpec spec {
            sampleRate,
            blockSize,
            device->getActiveInputChannels().countNumberOfSetBits(),
            device->getActiveOutputChannels().countNumberOfSetBits()
        };
        chainPrepared = processorChain->prepare(spec);
    }

    running.store(true, std::memory_order_release);
}

void AudioCallbackBridge::audioDeviceStopped()
{
    running.store(false, std::memory_order_release);

    if (chainPrepared && processorChain != nullptr)
    {
        processorChain->release();
        chainPrepared = false;
    }

    sampleRateHz.store(0.0, std::memory_order_relaxed);
    blockSizeSamples.store(0, std::memory_order_relaxed);
}
} // namespace smax::audio
