#pragma once

#include "AudioProcessor.h"
#include "../transport/TransportClock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

namespace smax::audio
{
// Single-track, four-bar mono capture with stereo playback. All storage is
// allocated in prepare(); process() is allocation-free and lock-free.
class TrackOneProcessor final : public AudioProcessor
{
public:
    explicit TrackOneProcessor(transport::TransportClock& clock) noexcept : transportClock(clock) {}

    bool prepare(const AudioProcessSpec& spec) override
    {
        if (!spec.isValid()) return false;
        sampleRateHz = spec.sampleRateHz;
        // Allocate enough for four 4/4 bars at the slowest supported tempo (40 BPM).
        const auto capacity = static_cast<std::size_t>(
            std::ceil(spec.sampleRateHz * 60.0 * 16.0 / 40.0)) + 8;
        try { samples.assign(capacity, 0.0f); }
        catch (...) { samples.clear(); return false; }
        clipLength.store(0, std::memory_order_relaxed);
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        clipReady.store(false, std::memory_order_release);
        recording.store(false, std::memory_order_release);
        prepared = true;
        return true;
    }

    void process(const AudioBlockView& block) noexcept override
    {
        if (!prepared || !block.hasValidShape() || block.numSamples <= 0) return;
        const auto snapshot = transportClock.getSnapshot();
        if (!snapshot || !snapshot->isPlaying) return;

        const auto loopLength = transportClock.getLoopLengthSamples();
        if (loopLength == 0 || loopLength > samples.size()) return;
        const auto endPosition = snapshot->samplePosition;
        const auto startPosition = endPosition >= static_cast<std::uint64_t>(block.numSamples)
            ? endPosition - static_cast<std::uint64_t>(block.numSamples)
            : loopLength - (static_cast<std::uint64_t>(block.numSamples) - endPosition);

        const bool isCapturing = recording.load(std::memory_order_acquire);
        if (isCapturing)
        {
            const auto* input = block.numInputChannels > 0 && block.inputChannels != nullptr
                ? block.inputChannels[0] : nullptr;
            if (input != nullptr)
            {
                for (int i = 0; i < block.numSamples; ++i)
                {
                    const auto position = (startPosition + static_cast<std::uint64_t>(i)) % loopLength;
                    samples[static_cast<std::size_t>(position)] = input[i];
                    const auto bin = static_cast<std::size_t>(position * waveform.size() / loopLength);
                    const float magnitude = std::abs(input[i]);
                    auto previous = waveform[std::min(bin, waveform.size() - 1)].load(std::memory_order_relaxed);
                    while (magnitude > previous
                           && !waveform[std::min(bin, waveform.size() - 1)].compare_exchange_weak(
                               previous, magnitude, std::memory_order_relaxed)) {}
                }
            }
            else
            {
                recording.store(false, std::memory_order_release);
                return;
            }

            if (startPosition + static_cast<std::uint64_t>(block.numSamples) >= loopLength)
            {
                clipLength.store(loopLength, std::memory_order_release);
                clipReady.store(true, std::memory_order_release);
                recording.store(false, std::memory_order_release);
            }
            return;
        }

        if (!clipReady.load(std::memory_order_acquire)) return;

        const float gain = std::pow(10.0f, volumeDb.load(std::memory_order_relaxed) / 20.0f);
        const float p = std::clamp(pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
        const float leftGain = gain * std::sqrt(0.5f * (1.0f - p));
        const float rightGain = gain * std::sqrt(0.5f * (1.0f + p));
        const bool isMuted = muted.load(std::memory_order_relaxed);
        if (isMuted) return;

        const auto length = clipLength.load(std::memory_order_acquire);
        if (length == 0) return;
        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto position = (startPosition + static_cast<std::uint64_t>(i)) % length;
            const float value = samples[static_cast<std::size_t>(position)];
            if (block.numOutputChannels > 0 && block.outputChannels[0] != nullptr)
                block.outputChannels[0][i] += value * leftGain;
            if (block.numOutputChannels > 1 && block.outputChannels[1] != nullptr)
                block.outputChannels[1][i] += value * rightGain;
            for (int channel = 2; channel < block.numOutputChannels; ++channel)
                if (block.outputChannels[channel] != nullptr)
                    block.outputChannels[channel][i] += value * gain * 0.5f;
        }
    }

    void release() noexcept override
    {
        recording.store(false, std::memory_order_release);
        clipReady.store(false, std::memory_order_release);
        clipLength.store(0, std::memory_order_release);
        samples.clear();
        samples.shrink_to_fit();
        prepared = false;
        sampleRateHz = 0.0;
    }

    void armRecording() noexcept
    {
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        clipReady.store(false, std::memory_order_release);
        clipLength.store(0, std::memory_order_release);
        recording.store(true, std::memory_order_release);
    }

    void setVolumeDb(float value) noexcept
    {
        volumeDb.store(std::clamp(value, -20.0f, 20.0f), std::memory_order_relaxed);
    }
    [[nodiscard]] float getVolumeDb() const noexcept { return volumeDb.load(std::memory_order_relaxed); }

    void setPan(float value) noexcept { pan.store(std::clamp(value, -1.0f, 1.0f), std::memory_order_relaxed); }
    [[nodiscard]] float getPan() const noexcept { return pan.load(std::memory_order_relaxed); }

    void setMuted(bool value) noexcept { muted.store(value, std::memory_order_relaxed); }
    [[nodiscard]] bool isMuted() const noexcept { return muted.load(std::memory_order_relaxed); }
    [[nodiscard]] bool isRecording() const noexcept { return recording.load(std::memory_order_acquire); }
    [[nodiscard]] bool hasClip() const noexcept { return clipReady.load(std::memory_order_acquire); }
    [[nodiscard]] float getWaveformLevel(std::size_t index) const noexcept
    {
        return index < waveform.size() ? waveform[index].load(std::memory_order_relaxed) : 0.0f;
    }
    [[nodiscard]] static constexpr std::size_t getWaveformBinCount() noexcept { return 128; }

private:
    transport::TransportClock& transportClock;
    std::vector<float> samples;
    std::array<std::atomic<float>, 128> waveform {};
    std::atomic<std::uint64_t> clipLength { 0 };
    std::atomic<float> volumeDb { 0.0f };
    std::atomic<float> pan { 0.0f };
    std::atomic<bool> muted { false };
    std::atomic<bool> recording { false };
    std::atomic<bool> clipReady { false };
    double sampleRateHz = 0.0;
    bool prepared = false;
};
} // namespace smax::audio
