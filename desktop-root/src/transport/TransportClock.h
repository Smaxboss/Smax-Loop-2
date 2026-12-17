#pragma once

#include "MusicalTimebase.h"
#include "ProjectTimelineSizing.h"
#include "audio/AudioProcessor.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

namespace smax::transport
{
struct TransportSnapshot
{
    bool isPlaying = false;
    std::uint64_t samplePosition = 0;
    std::uint64_t blockStartPosition = 0;
    std::uint64_t tickPosition = 0;
    BarBeatTick musicalPosition {};
};

// Realtime transport clock. Commands are queued from the control thread and
// applied at the next audio block boundary; the audio callback owns the
// advancing sample counter.
class TransportClock final : public audio::AudioProcessor
{
public:
    enum class Command : std::uint8_t
    {
        None,
        StartFromBeginning,
        Resume,
        ResumeFromSeek,
        Pause,
        StopAndReset,
        Seek
    };

    [[nodiscard]] bool prepare(const audio::AudioProcessSpec& spec) override
    {
        if (!spec.isValid() || isPlaying())
            return false;

        timebase.sampleRateHz = spec.sampleRateHz;
        if (!timebase.isValid() || !updateBaseLength())
            return false;

        // The empty arrangement is four bars long; the playback boundary must
        // follow the project timeline, not stop after the first bar. A one-bar
        // playback range is an explicit user/test setting via setPlaybackEndSamples().
        playbackEndSamples.store(projectLengthSamples.load(std::memory_order_relaxed),
                                 std::memory_order_relaxed);
        samplePosition.store(0, std::memory_order_relaxed);
        blockStartPosition.store(0, std::memory_order_relaxed);
        checkpointPosition.store(0, std::memory_order_relaxed);
        command.store(Command::None, std::memory_order_release);
        prepared = true;
        return true;
    }

    void process(const audio::AudioBlockView& block) noexcept override
    {
        if (!prepared || !block.hasValidShape())
            return;

        switch (command.exchange(Command::None, std::memory_order_acq_rel))
        {
            case Command::StartFromBeginning:
                samplePosition.store(0, std::memory_order_relaxed);
                checkpointPosition.store(0, std::memory_order_relaxed);
                checkpointSelected.store(true, std::memory_order_release);
                playing.store(true, std::memory_order_release);
                break;
            case Command::Resume:
            case Command::ResumeFromSeek:
                if (checkpointSelected.load(std::memory_order_acquire))
                    samplePosition.store(checkpointPosition.load(std::memory_order_relaxed),
                                         std::memory_order_relaxed);
                playing.store(true, std::memory_order_release);
                break;
            case Command::Pause:
                playing.store(false, std::memory_order_release);
                if (checkpointSelected.load(std::memory_order_acquire))
                    samplePosition.store(checkpointPosition.load(std::memory_order_relaxed),
                                         std::memory_order_relaxed);
                break;
            case Command::StopAndReset:
                playing.store(false, std::memory_order_release);
                samplePosition.store(0, std::memory_order_relaxed);
                checkpointPosition.store(0, std::memory_order_relaxed);
                checkpointSelected.store(false, std::memory_order_relaxed);
                break;
            case Command::Seek:
                samplePosition.store(requestedPosition.load(std::memory_order_relaxed), std::memory_order_relaxed);
                checkpointPosition.store(requestedPosition.load(std::memory_order_relaxed), std::memory_order_relaxed);
                checkpointSelected.store(true, std::memory_order_release);
                break;
            case Command::None:
                break;
        }

        blockStartPosition.store(samplePosition.load(std::memory_order_relaxed), std::memory_order_release);
        if (playing.load(std::memory_order_acquire) && block.numSamples > 0)
        {
            const auto current = samplePosition.load(std::memory_order_relaxed);
            const auto next = current + static_cast<std::uint64_t>(block.numSamples);
            const auto loopStart = loopStartSamples.load(std::memory_order_relaxed);
            const auto loopEnd = loopEndSamples.load(std::memory_order_relaxed);
            if (loopEnd > loopStart && next >= loopEnd)
            {
                samplePosition.store(loopStart + ((next - loopStart) % (loopEnd - loopStart)),
                                     std::memory_order_relaxed);
            }
            else
            {
                const auto playbackEnd = playbackEndSamples.load(std::memory_order_relaxed);
                if (playbackEnd > 0 && next >= playbackEnd)
                {
                    playing.store(false, std::memory_order_release);
                    samplePosition.store(0, std::memory_order_relaxed);
                    checkpointPosition.store(0, std::memory_order_relaxed);
                    checkpointSelected.store(false, std::memory_order_release);
                }
                else
                {
                    samplePosition.store(next, std::memory_order_relaxed);
                }
            }
        }
    }

    void release() noexcept override
    {
        command.store(Command::None, std::memory_order_release);
        playing.store(false, std::memory_order_release);
        samplePosition.store(0, std::memory_order_relaxed);
        blockStartPosition.store(0, std::memory_order_relaxed);
        checkpointPosition.store(0, std::memory_order_relaxed);
        checkpointSelected.store(false, std::memory_order_relaxed);
        projectLengthSamples.store(0, std::memory_order_relaxed);
        playbackEndSamples.store(0, std::memory_order_relaxed);
        baseLengthSamples.store(0, std::memory_order_relaxed);
        prepared = false;
    }

    // These methods enqueue commands; their effect begins at the next audio
    // callback boundary, avoiding control-thread writes to the live counter.
    [[nodiscard]] bool startFromBeginning() noexcept
    {
        return enqueue(Command::StartFromBeginning);
    }

    // Seek to an exact sample position. Callers should snap to musical grid first.
    [[nodiscard]] bool setPositionSamples(std::uint64_t position) noexcept
    {
        if (!prepared) return false;
        const auto length = projectLengthSamples.load(std::memory_order_acquire);
        if (length == 0) return false;
        const auto snappedPosition = std::min(position, length - 1);
        requestedPosition.store(snappedPosition, std::memory_order_relaxed);
        checkpointPosition.store(snappedPosition, std::memory_order_relaxed);
        checkpointSelected.store(true, std::memory_order_release);
        return enqueue(Command::Seek);
    }

    [[nodiscard]] bool setLoopRegionSamples(std::uint64_t start, std::uint64_t end) noexcept
    {
        if (!prepared) return false;
        const auto maximumLength = getMaximumProjectLengthSamples();
        if (maximumLength == 0 || start >= maximumLength || end <= start) return false;
        end = std::min(end, maximumLength);
        if (end <= start) return false;
        loopStartSamples.store(start, std::memory_order_release);
        loopEndSamples.store(end, std::memory_order_release);
        const auto length = projectLengthSamples.load(std::memory_order_acquire);
        if (end > length)
            projectLengthSamples.store(end, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool clearLoopRegion() noexcept
    {
        if (!prepared) return false;
        loopStartSamples.store(0, std::memory_order_release);
        loopEndSamples.store(0, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::uint64_t getSamplesPerBeat() const noexcept
    {
        const auto samples = timebase.ticksToSamples(timebase.timeSignature.ticksPerBeat());
        return samples.value_or(0);
    }

    [[nodiscard]] std::uint64_t getSamplesPerBar() const noexcept
    {
        const auto samples = timebase.ticksToSamples(timebase.timeSignature.ticksPerBar());
        return samples.value_or(0);
    }

    [[nodiscard]] std::uint64_t getMinimumProjectLengthSamples() const noexcept
    {
        return baseLengthSamples.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t getLoopStartSamples() const noexcept { return loopStartSamples.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t getLoopEndSamples() const noexcept { return loopEndSamples.load(std::memory_order_acquire); }

    [[nodiscard]] std::uint64_t getCheckpointSamples() const noexcept
    {
        return checkpointPosition.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool resume() noexcept
    {
        // A seek followed by Play before the next audio callback must retain
        // the selected position instead of overwriting the queued Seek.
        const auto pending = command.load(std::memory_order_acquire);
        return enqueue(pending == Command::Seek ? Command::ResumeFromSeek : Command::Resume);
    }

    [[nodiscard]] bool pause() noexcept
    {
        return enqueue(Command::Pause);
    }

    [[nodiscard]] bool stopAndReset() noexcept
    {
        return enqueue(Command::StopAndReset);
    }

    [[nodiscard]] bool setTempoBpm(double bpm) noexcept
    {
        const auto pendingCommand = command.load(std::memory_order_acquire);
        if (isPlaying() || pendingCommand == Command::StartFromBeginning || pendingCommand == Command::Resume)
            return false;

        const auto previous = timebase.tempoBpm;
        const auto previousBaseLength = baseLengthSamples.load(std::memory_order_acquire);
        const auto previousProjectLength = projectLengthSamples.load(std::memory_order_acquire);
        timebase.tempoBpm = bpm;
        if (!timebase.isValid() || !updateBaseLength())
        {
            timebase.tempoBpm = previous;
            (void) updateBaseLength();
            return false;
        }
        rescaleProjectAndLoop(previousBaseLength, previousProjectLength);
        return true;
    }

    [[nodiscard]] bool setTimeSignature(TimeSignature signature) noexcept
    {
        const auto pendingCommand = command.load(std::memory_order_acquire);
        if (isPlaying() || pendingCommand == Command::StartFromBeginning || pendingCommand == Command::Resume
            || !signature.isValid())
            return false;

        const auto previous = timebase.timeSignature;
        const auto previousBaseLength = baseLengthSamples.load(std::memory_order_acquire);
        const auto previousProjectLength = projectLengthSamples.load(std::memory_order_acquire);
        timebase.timeSignature = signature;
        if (!updateBaseLength())
        {
            timebase.timeSignature = previous;
            (void) updateBaseLength();
            return false;
        }
        rescaleProjectAndLoop(previousBaseLength, previousProjectLength);
        return true;
    }

    // Project length is independent from the optional Loop Region.
    [[nodiscard]] std::uint64_t getProjectLengthSamples() const noexcept
    {
        return projectLengthSamples.load(std::memory_order_acquire);
    }

    // Compatibility alias: this returns arrangement length, not loop duration.
    [[nodiscard]] std::uint64_t getLoopLengthSamples() const noexcept
    {
        return getProjectLengthSamples();
    }

    [[nodiscard]] double getTempoBpm() const noexcept { return timebase.tempoBpm; }

    [[nodiscard]] std::uint64_t getMaximumProjectLengthSamples() const noexcept
    {
        const auto perBar = getSamplesPerBar();
        return perBar > 0 && perBar <= std::numeric_limits<std::uint64_t>::max()
                / maximumProjectBars
            ? perBar * maximumProjectBars : 0;
    }

    [[nodiscard]] bool setProjectLengthSamples(std::uint64_t length) noexcept
    {
        if (!prepared || length == 0) return false;
        const auto maximumLength = getMaximumProjectLengthSamples();
        const auto loopEnd = loopEndSamples.load(std::memory_order_acquire);
        const auto boundedLength = std::min(length, maximumLength);
        projectLengthSamples.store(std::max(boundedLength, std::min(loopEnd, maximumLength)),
                                   std::memory_order_release);
        return true;
    }

    void setPlaybackEndSamples(std::uint64_t end) noexcept
    {
        const auto maximumLength = getMaximumProjectLengthSamples();
        if (maximumLength == 0) return;
        playbackEndSamples.store(std::clamp(end, std::uint64_t(1), maximumLength),
                                 std::memory_order_release);
    }

    [[nodiscard]] bool isPlaying() const noexcept
    {
        return playing.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::optional<TransportSnapshot> getSnapshot() const noexcept
    {
        if (!prepared)
            return std::nullopt;

        const auto samples = samplePosition.load(std::memory_order_acquire);
        const auto ticks = timebase.samplesToTicks(samples);
        if (!ticks)
            return std::nullopt;

        const auto musicalPosition = timebase.toBarBeatTick(*ticks);
        if (!musicalPosition)
            return std::nullopt;

        return TransportSnapshot {
            isPlaying(),
            samples,
            blockStartPosition.load(std::memory_order_acquire),
            *ticks,
            *musicalPosition
        };
    }

private:
    void rescaleProjectAndLoop(std::uint64_t previousBaseLength,
                                std::uint64_t previousProjectLength) noexcept
    {
        const auto nextBaseLength = baseLengthSamples.load(std::memory_order_acquire);
        if (previousBaseLength == 0 || nextBaseLength == 0) return;
        const auto scale = [previousBaseLength, nextBaseLength](std::uint64_t value) noexcept
        {
            const auto scaled = static_cast<long double>(value)
                * static_cast<long double>(nextBaseLength)
                / static_cast<long double>(previousBaseLength);
            return static_cast<std::uint64_t>(std::max<long double>(1.0L, scaled));
        };
        const auto loopStart = loopStartSamples.load(std::memory_order_relaxed);
        const auto loopEnd = loopEndSamples.load(std::memory_order_relaxed);
        const auto maximumLength = getMaximumProjectLengthSamples();
        projectLengthSamples.store(std::min(std::max(scale(previousProjectLength), scale(loopEnd)),
                                             maximumLength),
                                   std::memory_order_release);
        const auto playbackEnd = playbackEndSamples.load(std::memory_order_relaxed);
        if (playbackEnd > 0)
            playbackEndSamples.store(std::min(scale(playbackEnd), maximumLength),
                                     std::memory_order_release);
        if (loopEnd > loopStart)
        {
            loopStartSamples.store(scale(loopStart), std::memory_order_release);
            loopEndSamples.store(scale(loopEnd), std::memory_order_release);
        }
    }

    [[nodiscard]] bool updateBaseLength() noexcept
    {
        const auto ticks = timebase.timeSignature.ticksPerBar() * 4;
        const auto length = timebase.ticksToSamples(ticks);
        if (!length || *length == 0) return false;
        baseLengthSamples.store(*length, std::memory_order_release);
        const auto loopEnd = loopEndSamples.load(std::memory_order_acquire);
        const auto maximumLength = getMaximumProjectLengthSamples();
        projectLengthSamples.store(std::min(std::max(*length, loopEnd), maximumLength),
                                   std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool enqueue(Command next) noexcept
    {
        if (!prepared)
            return false;

        command.store(next, std::memory_order_release);
        return true;
    }

    MusicalTimebase timebase {};
    std::atomic<Command> command { Command::None };
    std::atomic<bool> playing { false };
    std::atomic<std::uint64_t> samplePosition { 0 };
    std::atomic<std::uint64_t> blockStartPosition { 0 };
    std::atomic<std::uint64_t> checkpointPosition { 0 };
    std::atomic<std::uint64_t> requestedPosition { 0 };
    std::atomic<bool> checkpointSelected { false };
    std::atomic<std::uint64_t> projectLengthSamples { 0 };
    std::atomic<std::uint64_t> playbackEndSamples { 0 };
    std::atomic<std::uint64_t> baseLengthSamples { 0 };
    std::atomic<std::uint64_t> loopStartSamples { 0 };
    std::atomic<std::uint64_t> loopEndSamples { 0 };
    bool prepared = false;
};
} // namespace smax::transport
