#pragma once

#include "AudioProcessor.h"
#include "AudioPatternModel.h"
#include "../transport/TransportClock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace smax::audio
{
// Real-time playback for independent Audio Pattern clips. The UI publishes
// immutable source pointers and scalar clip metadata before the audio callback
// reads them. Source storage must remain alive for the processor's lifetime.
class AudioPatternPlaybackProcessor final : public AudioProcessor
{
public:
    explicit AudioPatternPlaybackProcessor(transport::TransportClock& clock) noexcept
        : transportClock(clock) {}

    bool prepare(const AudioProcessSpec& spec) override
    {
        prepared = spec.isValid();
        return prepared;
    }

    void release() noexcept override { prepared = false; }

    void setPatterns(const AudioPatternModel& model) noexcept
    {
        const auto& clips = model.allClips();
        const auto count = std::min(clips.size(), slots.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& clip = clips[i];
            slots[i].timelineStart.store(clip.timelineStart, std::memory_order_relaxed);
            slots[i].sourceStart.store(clip.sourceStart, std::memory_order_relaxed);
            slots[i].sourceEnd.store(clip.sourceEnd, std::memory_order_relaxed);
            slots[i].visibleLength.store(clip.visibleLength, std::memory_order_relaxed);
            slots[i].source.store(clip.source.get(), std::memory_order_release);
        }
        activeCount.store(count, std::memory_order_release);
    }

    void setVolumeDb(float value) noexcept
    {
        volumeDb.store(std::clamp(value, -51.0f, 20.0f), std::memory_order_relaxed);
    }
    void setPan(float value) noexcept
    {
        pan.store(std::clamp(value, -1.0f, 1.0f), std::memory_order_relaxed);
    }
    void setMuted(bool value) noexcept { muted.store(value, std::memory_order_relaxed); }
    [[nodiscard]] float getVolumeDb() const noexcept { return volumeDb.load(std::memory_order_relaxed); }
    [[nodiscard]] float getPan() const noexcept { return pan.load(std::memory_order_relaxed); }
    [[nodiscard]] bool isMuted() const noexcept { return muted.load(std::memory_order_relaxed); }

    void process(const AudioBlockView& block) noexcept override
    {
        if (!prepared || !block.hasValidShape() || block.numSamples <= 0
            || muted.load(std::memory_order_relaxed))
            return;

        const auto snapshot = transportClock.getSnapshot();
        if (!snapshot || !snapshot->isPlaying) return;

        const auto projectLength = transportClock.getLoopLengthSamples();
        if (projectLength == 0) return;

        const auto loopStart = transportClock.getLoopStartSamples();
        const auto loopEnd = transportClock.getLoopEndSamples();
        const bool customLoop = loopEnd > loopStart;
        const auto blockStart = snapshot->blockStartPosition;
        const auto positionAt = [blockStart, projectLength, loopStart, loopEnd, customLoop](std::uint64_t offset) noexcept
        {
            const auto raw = blockStart + offset;
            if (customLoop && raw >= loopEnd)
                return loopStart + ((raw - loopStart) % (loopEnd - loopStart));
            return raw % projectLength;
        };

        const float volume = volumeDb.load(std::memory_order_relaxed);
        const float gain = volume <= -50.5f ? 0.0f : std::pow(10.0f, volume / 20.0f);
        if (gain == 0.0f) return;
        const float p = pan.load(std::memory_order_relaxed);
        const auto count = activeCount.load(std::memory_order_acquire);

        for (std::size_t clipIndex = 0; clipIndex < count; ++clipIndex)
        {
            const auto* source = slots[clipIndex].source.load(std::memory_order_acquire);
            if (source == nullptr || !source->isValid()) continue;

            const auto timelineStart = slots[clipIndex].timelineStart.load(std::memory_order_relaxed);
            const auto sourceStart = slots[clipIndex].sourceStart.load(std::memory_order_relaxed);
            const auto sourceEnd = slots[clipIndex].sourceEnd.load(std::memory_order_relaxed);
            const auto visibleLength = slots[clipIndex].visibleLength.load(std::memory_order_relaxed);
            if (sourceEnd <= sourceStart || sourceEnd > source->lengthSamples() || visibleLength == 0)
                continue;

            const bool stereo = source->stereo;
            const float leftGain = gain * (stereo ? (p > 0.0f ? 1.0f - p : 1.0f)
                                                   : std::sqrt(0.5f * (1.0f - p)));
            const float rightGain = gain * (stereo ? (p < 0.0f ? 1.0f + p : 1.0f)
                                                    : std::sqrt(0.5f * (1.0f + p)));
            const auto audibleLength = sourceEnd - sourceStart;

            for (int sample = 0; sample < block.numSamples; ++sample)
            {
                const auto position = positionAt(static_cast<std::uint64_t>(sample));
                std::uint64_t relative = 0;
                if (position >= timelineStart && position - timelineStart < visibleLength)
                {
                    relative = position - timelineStart;
                }
                else if (!customLoop && timelineStart < projectLength
                         && timelineStart + visibleLength > projectLength
                         && position < timelineStart + visibleLength - projectLength)
                {
                    relative = projectLength - timelineStart + position;
                }
                else
                {
                    continue;
                }
                if (relative >= audibleLength) continue;

                const auto sourceIndex = static_cast<std::size_t>(sourceStart + relative);
                const float left = source->left[sourceIndex] * leftGain;
                const float right = source->right[sourceIndex] * rightGain;
                if (block.numOutputChannels > 0 && block.outputChannels[0] != nullptr)
                    block.outputChannels[0][sample] += left;
                if (block.numOutputChannels > 1 && block.outputChannels[1] != nullptr)
                    block.outputChannels[1][sample] += right;
                for (int channel = 2; channel < block.numOutputChannels; ++channel)
                    if (block.outputChannels[channel] != nullptr)
                        block.outputChannels[channel][sample] += 0.5f * (left + right);
            }
        }
    }

private:
    struct ClipSlot
    {
        std::atomic<const AudioPatternSource*> source { nullptr };
        std::atomic<std::uint64_t> timelineStart { 0 };
        std::atomic<std::uint64_t> sourceStart { 0 };
        std::atomic<std::uint64_t> sourceEnd { 0 };
        std::atomic<std::uint64_t> visibleLength { 0 };
    };

    transport::TransportClock& transportClock;
    std::array<ClipSlot, 512> slots {};
    std::atomic<std::size_t> activeCount { 0 };
    std::atomic<float> volumeDb { 0.0f };
    std::atomic<float> pan { 0.0f };
    std::atomic<bool> muted { false };
    bool prepared = false;
};
} // namespace smax::audio
