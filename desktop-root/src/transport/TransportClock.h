#pragma once

#include "MusicalTimebase.h"
#include "audio/AudioProcessor.h"

#include <atomic>
#include <cstdint>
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
        Pause,
        StopAndReset,
        Seek
    };

    [[nodiscard]] bool prepare(const audio::AudioProcessSpec& spec) override
    {
        if (!spec.isValid() || isPlaying())
            return false;

        timebase.sampleRateHz = spec.sampleRateHz;
        if (!timebase.isValid() || !updateLoopLength())
            return false;

        samplePosition.store(0, std::memory_order_relaxed);
        blockStartPosition.store(0, std::memory_order_relaxed);
        checkpointPosition.store(0, std::memory_order_relaxed);
        loopStartSamples.store(0, std::memory_order_relaxed);
        loopEndSamples.store(0, std::memory_order_relaxed);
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
                checkpointSelected.store(false, std::memory_order_relaxed);
                playing.store(true, std::memory_order_release);
                break;
            case Command::Resume:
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
            const auto length = loopLengthSamples.load(std::memory_order_relaxed);
            const auto current = samplePosition.load(std::memory_order_relaxed);
            const auto next = current + static_cast<std::uint64_t>(block.numSamples);
            const auto loopStart = loopStartSamples.load(std::memory_order_relaxed);
            const auto loopEnd = loopEndSamples.load(std::memory_order_relaxed);
            if (loopEnd > loopStart && next >= loopEnd)
                samplePosition.store(loopStart + ((next - loopStart) % (loopEnd - loopStart)), std::memory_order_relaxed);
            else
                samplePosition.store(length > 0 ? next % length : next, std::memory_order_relaxed);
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
        loopLengthSamples.store(0, std::memory_order_relaxed);
        loopStartSamples.store(0, std::memory_order_relaxed);
        loopEndSamples.store(0, std::memory_order_relaxed);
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
        const auto length = loopLengthSamples.load(std::memory_order_acquire);
        if (length == 0) return false;
        const auto snappedPosition = position % length;
        requestedPosition.store(snappedPosition, std::memory_order_relaxed);
        checkpointPosition.store(snappedPosition, std::memory_order_relaxed);
        checkpointSelected.store(true, std::memory_order_release);
        return enqueue(Command::Seek);
    }

    [[nodiscard]] bool setLoopRegionSamples(std::uint64_t start, std::uint64_t end) noexcept
    {
        if (!prepared) return false;
        const auto length = loopLengthSamples.load(std::memory_order_acquire);
        if (length == 0 || end <= start || end > length) return false;
        loopStartSamples.store(start, std::memory_order_release);
        loopEndSamples.store(end, std::memory_order_release);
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

    [[nodiscard]] std::uint64_t getLoopStartSamples() const noexcept { return loopStartSamples.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t getLoopEndSamples() const noexcept { return loopEndSamples.load(std::memory_order_acquire); }

    [[nodiscard]] std::uint64_t getCheckpointSamples() const noexcept
    {
        return checkpointPosition.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool resume() noexcept
    {
        return enqueue(Command::Resume);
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
        const auto previousLength = loopLengthSamples.load(std::memory_order_acquire);
        timebase.tempoBpm = bpm;
        if (!timebase.isValid() || !updateLoopLength())
        {
            timebase.tempoBpm = previous;
            (void) updateLoopLength();
            return false;
        }
        rescaleLoopRegion(previousLength, loopLengthSamples.load(std::memory_order_acquire));
        return true;
    }

    [[nodiscard]] bool setTimeSignature(TimeSignature signature) noexcept
    {
        const auto pendingCommand = command.load(std::memory_order_acquire);
        if (isPlaying() || pendingCommand == Command::StartFromBeginning || pendingCommand == Command::Resume
            || !signature.isValid())
            return false;

        const auto previous = timebase.timeSignature;
        const auto previousLength = loopLengthSamples.load(std::memory_order_acquire);
        timebase.timeSignature = signature;
        if (!updateLoopLength())
        {
            timebase.timeSignature = previous;
            (void) updateLoopLength();
            return false;
        }
        rescaleLoopRegion(previousLength, loopLengthSamples.load(std::memory_order_acquire));
        return true;
    }

    [[nodiscard]] std::uint64_t getLoopLengthSamples() const noexcept
    {
        return loopLengthSamples.load(std::memory_order_acquire);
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
    void rescaleLoopRegion(std::uint64_t oldLength, std::uint64_t newLength) noexcept
    {
        const auto start = loopStartSamples.load(std::memory_order_relaxed);
        const auto end = loopEndSamples.load(std::memory_order_relaxed);
        if (oldLength == 0 || newLength == 0 || end <= start) return;
        const auto scaledStart = start * newLength / oldLength;
        const auto scaledEnd = end * newLength / oldLength;
        if (scaledEnd > scaledStart && scaledEnd <= newLength)
        {
            loopStartSamples.store(scaledStart, std::memory_order_release);
            loopEndSamples.store(scaledEnd, std::memory_order_release);
        }
        else
        {
            loopStartSamples.store(0, std::memory_order_release);
            loopEndSamples.store(0, std::memory_order_release);
        }
    }

    [[nodiscard]] bool updateLoopLength() noexcept
    {
        const auto ticks = timebase.timeSignature.ticksPerBar() * 4;
        const auto length = timebase.ticksToSamples(ticks);
        if (!length || *length == 0) return false;
        loopLengthSamples.store(*length, std::memory_order_release);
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
    std::atomic<std::uint64_t> loopLengthSamples { 0 };
    std::atomic<std::uint64_t> loopStartSamples { 0 };
    std::atomic<std::uint64_t> loopEndSamples { 0 };
    bool prepared = false;
};
} // namespace smax::transport
