#include "LoopEngine.h"
#include <algorithm>
#include <cmath>

LoopEngine::LoopEngine() {
    for (auto& track : layers)
        for (auto& layer : track)
            layer.store(nullptr, std::memory_order_relaxed);
}

bool LoopEngine::startRecording(int track) {
    if (track < 0 || track >= kTrackCount || recordingTrack.load() >= 0)
        return false;

    const int slot = nextLayer[track].load();
    if (slot >= kMaxLayersPerTrack)
        return false;

    const int loop = loopFrames.load();
    if (track != 0 && loop <= 0)
        return false;

    const int capacity = static_cast<int>(currentSampleRate.load() * kMaxLoopSeconds);
    auto layer = std::make_unique<Layer>(capacity);
    Layer* raw = layer.get();

    {
        const juce::ScopedLock lock(controlLock);
        if (recordingTrack.load() >= 0 || nextLayer[track].load() != slot)
            return false;
        pool[track][slot] = std::move(layer);
        layers[track][slot].store(raw, std::memory_order_release);
        nextLayer[track].store(slot + 1);
        recordFrames.store(0);
        recordStartPosition.store(track == 0 ? 0 : transportPosition.load());
        recordingSlot.store(slot);
        recordingTrack.store(track);
    }
    return true;
}

void LoopEngine::stopRecording() {
    const int track = recordingTrack.exchange(-1);
    if (track < 0) return;

    const int frames = recordFrames.load();
    if (track == 0) {
        if (frames < 128) {
            const int slot = recordingSlot.exchange(-1);
            if (slot >= 0) {
                if (auto* layer = layers[0][slot].load()) layer->active.store(false);
            }
            return;
        }
        loopFrames.store(frames);
        transportPosition.store(0);
    }
    const int slot = recordingSlot.exchange(-1);
    if (slot >= 0) {
        if (auto* layer = layers[track][slot].load(std::memory_order_acquire))
            layer->active.store(frames > 0, std::memory_order_release);
    }
    if (track > 0 && frames < loopFrames.load()) {
        // A short capture is retained at its recorded length; the remainder stays silent.
    }
    playing.store(true);
}

void LoopEngine::togglePlayback() {
    playing.store(!playing.load());
}

void LoopEngine::stopPlayback() {
    playing.store(false);
    transportPosition.store(0);
}

void LoopEngine::clearTrack(int track) {
    if (track < 0 || track >= kTrackCount) return;
    const juce::ScopedLock lock(controlLock);
    for (int i = 0; i < nextLayer[track].load(); ++i) {
        if (auto* layer = layers[track][i].load(std::memory_order_acquire))
            layer->active.store(false, std::memory_order_release);
    }
    if (track == 0) {
        loopFrames.store(0);
        transportPosition.store(0);
        playing.store(false);
        recordingTrack.store(-1);
        recordingSlot.store(-1);
    }
    nextLayer[track].store(0);
    // Keep allocated buffers alive until shutdown so the audio callback can never
    // observe freed memory. A subsequent take reuses the existing pool slot.
}

int LoopEngine::layerCount(int track) const noexcept {
    if (track < 0 || track >= kTrackCount) return 0;
    int count = 0;
    for (int i = 0; i < nextLayer[track].load(); ++i) {
        if (auto* layer = layers[track][i].load(std::memory_order_acquire))
            if (layer->active.load(std::memory_order_acquire)) ++count;
    }
    return count;
}

void LoopEngine::audioDeviceAboutToStart(juce::AudioIODevice* device) {
    if (device != nullptr) {
        currentSampleRate.store(device->getCurrentSampleRate());
        outputChannels.store(device->getActiveOutputChannels().countNumberOfSetBits());
    }
}

void LoopEngine::audioDeviceStopped() {}

void LoopEngine::audioDeviceIOCallbackWithContext(const float* const* inputs,
    int numInputs, float* const* outputs, int numOutputs, int numSamples,
    const juce::AudioIODeviceCallbackContext&) {

    const int track = recordingTrack.load(std::memory_order_acquire);
    const int slot = recordingSlot.load(std::memory_order_acquire);
    Layer* target = (track >= 0 && slot >= 0)
        ? layers[track][slot].load(std::memory_order_acquire) : nullptr;
    const int loop = loopFrames.load(std::memory_order_relaxed);
    const int start = recordStartPosition.load(std::memory_order_relaxed);
    int written = recordFrames.load(std::memory_order_relaxed);
    const float* input = (numInputs > 0 && inputs != nullptr) ? inputs[0] : nullptr;

    if (target != nullptr && input != nullptr) {
        const int maxFrames = static_cast<int>(target->samples.size());
        const int maxToWrite = track == 0 ? maxFrames - written : std::max(0, loop - written);
        const int count = std::min(numSamples, maxToWrite);
        for (int i = 0; i < count; ++i) {
            const int index = track == 0 ? written + i : (start + written + i) % std::max(1, loop);
            target->samples[static_cast<size_t>(index)] = input[i];
        }
        written += count;
        recordFrames.store(written, std::memory_order_release);
        if (track > 0 && written >= loop) {
            target->active.store(true, std::memory_order_release);
            recordingTrack.store(-1, std::memory_order_release);
            recordingSlot.store(-1, std::memory_order_release);
            playing.store(true, std::memory_order_release);
        }
    }

    float blockPeak = 0.0f;
    const bool shouldPlay = playing.load(std::memory_order_relaxed);
    int position = transportPosition.load(std::memory_order_relaxed);
    const int activeLoop = loopFrames.load(std::memory_order_relaxed);

    for (int i = 0; i < numSamples; ++i) {
        float mixed = 0.0f;
        if (shouldPlay && activeLoop > 0) {
            const int frame = (position + i) % activeLoop;
            for (int t = 0; t < kTrackCount; ++t) {
                const int count = nextLayer[t].load(std::memory_order_relaxed);
                for (int l = 0; l < count; ++l) {
                    Layer* layer = layers[t][l].load(std::memory_order_acquire);
                    if (layer != nullptr && layer->active.load(std::memory_order_relaxed)
                        && frame < static_cast<int>(layer->samples.size()))
                        mixed += layer->samples[static_cast<size_t>(frame)];
                }
            }
        }
        mixed = std::clamp(mixed, -1.0f, 1.0f);
        blockPeak = std::max(blockPeak, std::abs(mixed));
        for (int channel = 0; channel < numOutputs; ++channel)
            if (outputs[channel] != nullptr) outputs[channel][i] = mixed;
    }

    if (shouldPlay && activeLoop > 0)
        transportPosition.store((position + numSamples) % activeLoop, std::memory_order_relaxed);
    peak.store(blockPeak, std::memory_order_relaxed);
}
