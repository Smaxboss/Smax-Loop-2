#pragma once

#include "AudioProcessor.h"
#include "ChunkedAudioBuffer.h"
#include "../transport/TransportClock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

namespace smax::audio
{
// Reusable independent track recorder. Mono inputs are duplicated to L/R; stereo inputs
// retain independent channels. process() is allocation-free and lock-free.
class TrackAudioProcessor final : public AudioProcessor
{
public:
    explicit TrackAudioProcessor(transport::TransportClock& clock) noexcept : transportClock(clock) {}

    bool prepare(const AudioProcessSpec& spec) override
    {
        if (!spec.isValid()) return false;
        const auto currentMaximum = transportClock.getMaximumProjectLengthSamples();
        const auto tempo = std::max(40.0, transportClock.getTempoBpm());
        const auto worstCaseSamples = static_cast<std::uint64_t>(
            std::ceil(static_cast<long double>(currentMaximum) * tempo / 40.0L));
        if (!audioStorage.prepare(worstCaseSamples)) return false;
        clipLength.store(0, std::memory_order_relaxed);
        clipIsStereo.store(false, std::memory_order_relaxed);
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        clipReady.store(false, std::memory_order_release);
        recording.store(false, std::memory_order_release);
        countInArmed.store(false, std::memory_order_release);
        stopRecordingRequested.store(false, std::memory_order_release);
        recordingCapacityExceeded.store(false, std::memory_order_release);
        recordingMemoryAllocationFailed.store(false, std::memory_order_release);
        publishedRecordingSamples.store(0, std::memory_order_relaxed);
        waitingForLoopBoundary.store(false, std::memory_order_release);
        nextLoopAfterCountIn.store(false, std::memory_order_release);
        countInElapsedSamples.store(0, std::memory_order_relaxed);
        recordingStarted = false;
        recordingSamplesCaptured = 0;
        clickSamplesRemaining.store(0, std::memory_order_relaxed);
        prepared = true;
        return true;
    }

    void process(const AudioBlockView& block) noexcept override
    {
        if (!prepared || !block.hasValidShape() || block.numSamples <= 0
            || exportCopying.load(std::memory_order_acquire)) return;
        activeProcessCount.fetch_add(1, std::memory_order_acq_rel);
        if (exportCopying.load(std::memory_order_acquire))
        {
            activeProcessCount.fetch_sub(1, std::memory_order_release);
            return;
        }
        [[maybe_unused]] const ProcessActivityGuard processActivity { activeProcessCount };
        if (countInArmed.load(std::memory_order_acquire))
        {
            const auto samplesPerBeat = std::max<std::uint64_t>(1, transportClock.getSamplesPerBeat());
            const auto total = samplesPerBeat * 4;
            for (int i = 0; i < block.numSamples; ++i)
            {
                if (countInElapsedSamples.load(std::memory_order_relaxed) % samplesPerBeat == 0)
                    clickSamplesRemaining.store(hiHatTickLengthSamples, std::memory_order_relaxed);
                renderClick(block, i);
                countInElapsedSamples.fetch_add(1, std::memory_order_relaxed);
            }
            if (countInArmed.load(std::memory_order_acquire)
                && countInElapsedSamples.load(std::memory_order_relaxed) >= total)
            {
                countInElapsedSamples.store(0, std::memory_order_relaxed);
                countInArmed.store(false, std::memory_order_release);
                if (nextLoopAfterCountIn.exchange(false, std::memory_order_acq_rel))
                {
                    recording.store(false, std::memory_order_release);
                    waitingForLoopBoundary.store(true, std::memory_order_release);
                }
                else
                {
                    recording.store(true, std::memory_order_release);
                }
                (void) transportClock.resume();
            }
            return;
        }

        const bool transportPlaying = transportClock.isPlaying();
        const bool captureActive = recording.load(std::memory_order_acquire)
            || waitingForLoopBoundary.load(std::memory_order_acquire);
        if (!transportPlaying && !captureActive) return;
        const auto snapshot = transportClock.getSnapshot();
        if (!snapshot) return;

        const auto loopLength = transportClock.getMaximumProjectLengthSamples();
        if (loopLength == 0) return;

        const auto startPosition = snapshot->blockStartPosition;
        const auto customLoopStart = transportClock.getLoopStartSamples();
        const auto customLoopEnd = transportClock.getLoopEndSamples();
        const auto positionAt = [startPosition, customLoopStart, customLoopEnd](std::uint64_t offset) noexcept
        {
            const auto raw = startPosition + offset;
            if (customLoopEnd > customLoopStart && raw >= customLoopEnd)
                return customLoopStart + ((raw - customLoopStart) % (customLoopEnd - customLoopStart));
            return raw;
        };
        const auto samplesPerBeat = std::max<std::uint64_t>(1, transportClock.getSamplesPerBeat());
        const auto metronomeOn = metronomeEnabled.load(std::memory_order_acquire);
        if (metronomeOn)
        {
            for (int i = 0; i < block.numSamples; ++i)
            {
                const auto position = positionAt(static_cast<std::uint64_t>(i));
                if (position % samplesPerBeat == 0)
                    clickSamplesRemaining = hiHatTickLengthSamples;
                renderClick(block, i);
            }
        }

        int captureOffset = 0;
        if (waitingForLoopBoundary.load(std::memory_order_acquire))
        {
            const auto boundary = customLoopEnd > customLoopStart ? customLoopStart : 0;
            bool boundaryFound = false;
            for (int i = 0; i < block.numSamples; ++i)
            {
                if (positionAt(static_cast<std::uint64_t>(i)) == boundary)
                {
                    captureOffset = i;
                    boundaryFound = true;
                    break;
                }
            }
            if (boundaryFound)
            {
                waitingForLoopBoundary.store(false, std::memory_order_release);
                recording.store(true, std::memory_order_release);
                recordingStarted.store(false, std::memory_order_release);
            }
        }

        if (recording.load(std::memory_order_acquire))
        {
            const auto* inputLeft = block.numInputChannels > 0 && block.inputChannels != nullptr
                ? block.inputChannels[0] : nullptr;
            const auto* inputRight = block.numInputChannels > 1 && block.inputChannels != nullptr
                ? block.inputChannels[1] : nullptr;
            if (inputLeft == nullptr)
            {
                recording.store(false, std::memory_order_release);
                stopRecordingRequested.store(false, std::memory_order_release);
                return;
            }

            const bool stereoInput = inputRight != nullptr;
            clipIsStereo.store(stereoInput, std::memory_order_relaxed);

            // Loop recordings are one pass. Without a Loop Region, capture
            // continues from the current playhead until Stop or the 1000-bar limit.
            const bool hasCustomLoop = customLoopEnd > customLoopStart;
            if (!recordingStarted.exchange(true, std::memory_order_acq_rel))
            {
                recordingStartPosition = hasCustomLoop ? customLoopStart : startPosition;
                publishedRecordingStartPosition.store(recordingStartPosition, std::memory_order_release);
                recordingSamplesCaptured = 0;
                publishedRecordingSamples.store(0, std::memory_order_release);
            }

            const auto captureLength = hasCustomLoop
                ? customLoopEnd - customLoopStart
                : (recordingStartPosition < loopLength ? loopLength - recordingStartPosition : 0);
            if (captureLength == 0)
            {
                recordingCapacityExceeded.store(true, std::memory_order_release);
                stopRecordingRequested.store(true, std::memory_order_release);
            }

            const auto samplesRemaining = captureLength > recordingSamplesCaptured
                ? captureLength - recordingSamplesCaptured : 0;
            const auto availableInBlock = static_cast<std::uint64_t>(block.numSamples - captureOffset);
            const auto samplesToAttempt = static_cast<int>(std::min(availableInBlock, samplesRemaining));
            int samplesWritten = 0;
            for (int i = 0; i < samplesToAttempt; ++i)
            {
                const auto index = recordingSamplesCaptured + static_cast<std::uint64_t>(i);
                const float left = inputLeft[captureOffset + i];
                const float right = stereoInput ? inputRight[captureOffset + i] : left;
                if (!audioStorage.write(index, left, right))
                {
                    recordingMemoryAllocationFailed.store(true, std::memory_order_release);
                    break;
                }
                ++samplesWritten;
            }

            recordingSamplesCaptured += static_cast<std::uint64_t>(samplesWritten);
            publishedRecordingSamples.store(recordingSamplesCaptured, std::memory_order_release);
            const bool reachedProjectLimit = !hasCustomLoop
                && recordingStartPosition + recordingSamplesCaptured >= loopLength;
            const bool memoryFailed = recordingMemoryAllocationFailed.load(std::memory_order_acquire);
            if (reachedProjectLimit)
                recordingCapacityExceeded.store(true, std::memory_order_release);
            if (recordingSamplesCaptured >= captureLength
                || stopRecordingRequested.exchange(false, std::memory_order_acq_rel)
                || memoryFailed)
            {
                const auto captured = recordingSamplesCaptured;
                recordingStarted.store(false, std::memory_order_release);
                clipStartPosition.store(recordingStartPosition, std::memory_order_release);
                clipLength.store(captured, std::memory_order_release);
                clipReady.store(captured > 0, std::memory_order_release);
                if (captured > 0)
                    completedTakeGeneration.fetch_add(1, std::memory_order_release);
                recording.store(false, std::memory_order_release);
            }
            return;
        }

        if (!transportPlaying || !clipReady.load(std::memory_order_acquire)) return;
        if (muted.load(std::memory_order_relaxed)) return;

        const float volume = volumeDb.load(std::memory_order_relaxed);
        const float gain = volume <= -50.5f ? 0.0f : std::pow(10.0f, volume / 20.0f);
        const float p = std::clamp(pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
        const bool stereo = clipIsStereo.load(std::memory_order_relaxed);
        // Positive pan moves right and negative pan moves left. Mono uses constant-power
        // panning; stereo keeps its image and attenuates the opposite channel.
        const float leftGain = gain * (stereo ? (p > 0.0f ? 1.0f - p : 1.0f)
                                               : std::sqrt(0.5f * (1.0f - p)));
        const float rightGain = gain * (stereo ? (p < 0.0f ? 1.0f + p : 1.0f)
                                                : std::sqrt(0.5f * (1.0f + p)));
        const auto length = clipLength.load(std::memory_order_acquire);
        if (length == 0) return;

        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto position = positionAt(static_cast<std::uint64_t>(i));
            const auto clipStart = clipStartPosition.load(std::memory_order_acquire);
            if (position < clipStart) continue;
            const auto relative = position - clipStart;
            if (relative >= length) continue;
            float sampleLeft = 0.0f, sampleRight = 0.0f;
            if (!audioStorage.read(relative, sampleLeft, sampleRight)) continue;
            const float left = sampleLeft * leftGain;
            const float right = sampleRight * rightGain;

            if (block.numOutputChannels > 0 && block.outputChannels[0] != nullptr)
                block.outputChannels[0][i] += left;
            if (block.numOutputChannels > 1 && block.outputChannels[1] != nullptr)
                block.outputChannels[1][i] += right;
            for (int channel = 2; channel < block.numOutputChannels; ++channel)
                if (block.outputChannels[channel] != nullptr)
                    block.outputChannels[channel][i] += 0.5f * (left + right);
        }
    }

    void release() noexcept override
    {
        // A device/buffer reconfiguration stops and restarts the callback.
        // Keep the completed project clip and waveform intact across that
        // lifecycle transition; prepare() only reallocates when the sample
        // rate changes enough to require a different storage capacity.
        recording.store(false, std::memory_order_release);
        countInArmed.store(false, std::memory_order_release);
        waitingForLoopBoundary.store(false, std::memory_order_release);
        countInElapsedSamples.store(0, std::memory_order_relaxed);
        recordingStarted.store(false, std::memory_order_release);
        stopRecordingRequested.store(false, std::memory_order_release);
        clickSamplesRemaining.store(0, std::memory_order_relaxed);
        prepared = false;
    }

    void armRecording() noexcept { armRecording(false); }

    void armRecording(bool useCountIn) noexcept
    {
        bool expected = false;
        if (!exportCopying.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
        waitForAudioCallbackToExit();
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        clipReady.store(false, std::memory_order_release);
        clipLength.store(0, std::memory_order_release);
        recordingSamplesCaptured = 0;
        publishedRecordingSamples.store(0, std::memory_order_release);
        publishedRecordingStartPosition.store(0, std::memory_order_release);
        clipIsStereo.store(false, std::memory_order_relaxed);
        countInElapsedSamples.store(0, std::memory_order_relaxed);
        clickSamplesRemaining.store(0, std::memory_order_relaxed);
        recordingStarted.store(false, std::memory_order_release);
        stopRecordingRequested.store(false, std::memory_order_release);
        recordingCapacityExceeded.store(false, std::memory_order_release);
        recordingMemoryAllocationFailed.store(false, std::memory_order_release);
        waitingForLoopBoundary.store(false, std::memory_order_release);
        nextLoopAfterCountIn.store(false, std::memory_order_release);
        if (!audioStorage.ensureCapacity(ChunkedAudioBuffer::chunkSamples * 4))
        {
            recordingMemoryAllocationFailed.store(true, std::memory_order_release);
            exportCopying.store(false, std::memory_order_release);
            return;
        }
        if (useCountIn)
        {
            recording.store(false, std::memory_order_release);
            countInArmed.store(true, std::memory_order_release);
        }
        else
        {
            countInArmed.store(false, std::memory_order_release);
            recording.store(true, std::memory_order_release);
        }
        exportCopying.store(false, std::memory_order_release);
    }

    void armRecordingNextLoop(bool useCountIn = false) noexcept
    {
        bool expected = false;
        if (!exportCopying.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
        waitForAudioCallbackToExit();
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        clipReady.store(false, std::memory_order_release);
        clipLength.store(0, std::memory_order_release);
        recordingSamplesCaptured = 0;
        publishedRecordingSamples.store(0, std::memory_order_release);
        publishedRecordingStartPosition.store(0, std::memory_order_release);
        clipIsStereo.store(false, std::memory_order_relaxed);
        recordingStarted.store(false, std::memory_order_release);
        recordingSamplesCaptured = 0;
        stopRecordingRequested.store(false, std::memory_order_release);
        recordingCapacityExceeded.store(false, std::memory_order_release);
        recordingMemoryAllocationFailed.store(false, std::memory_order_release);
        if (!audioStorage.ensureCapacity(ChunkedAudioBuffer::chunkSamples * 4))
        {
            recordingMemoryAllocationFailed.store(true, std::memory_order_release);
            exportCopying.store(false, std::memory_order_release);
            return;
        }
        countInArmed.store(useCountIn, std::memory_order_release);
        nextLoopAfterCountIn.store(useCountIn, std::memory_order_release);
        waitingForLoopBoundary.store(!useCountIn, std::memory_order_release);
        recording.store(false, std::memory_order_release);
        countInElapsedSamples.store(0, std::memory_order_relaxed);
        exportCopying.store(false, std::memory_order_release);
    }

    void ensureRecordingCapacityAhead()
    {
        if (!isRecording()) return;
        const auto captured = publishedRecordingSamples.load(std::memory_order_acquire);
        const auto ahead = static_cast<std::uint64_t>(ChunkedAudioBuffer::chunkSamples) * 4;
        const auto target = captured > std::numeric_limits<std::uint64_t>::max() - ahead
            ? std::numeric_limits<std::uint64_t>::max() : captured + ahead;
        if (!audioStorage.ensureCapacity(target))
        {
            recordingMemoryAllocationFailed.store(true, std::memory_order_release);
            stopRecordingRequested.store(true, std::memory_order_release);
        }
    }

    [[nodiscard]] std::uint64_t getRecordingSamplesCaptured() const noexcept
    {
        return publishedRecordingSamples.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t getRecordingEndPositionSamples() const noexcept
    {
        return publishedRecordingStartPosition.load(std::memory_order_acquire)
            + publishedRecordingSamples.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool isRecordingMemoryAllocationFailed() const noexcept
    {
        return recordingMemoryAllocationFailed.load(std::memory_order_acquire);
    }

    void requestStopRecording() noexcept
    {
        if (waitingForLoopBoundary.exchange(false, std::memory_order_acq_rel))
        {
            nextLoopAfterCountIn.store(false, std::memory_order_release);
            return;
        }
        if (countInArmed.exchange(false, std::memory_order_acq_rel))
        {
            countInElapsedSamples.store(0, std::memory_order_relaxed);
            nextLoopAfterCountIn.store(false, std::memory_order_release);
            return;
        }
        if (recording.load(std::memory_order_acquire))
            stopRecordingRequested.store(true, std::memory_order_release);
    }

    void cancelRecording() noexcept
    {
        recording.store(false, std::memory_order_release);
        stopRecordingRequested.store(false, std::memory_order_release);
        countInArmed.store(false, std::memory_order_release);
        waitingForLoopBoundary.store(false, std::memory_order_release);
        nextLoopAfterCountIn.store(false, std::memory_order_release);
        countInElapsedSamples.store(0, std::memory_order_relaxed);
        clickSamplesRemaining.store(0, std::memory_order_relaxed);
        recordingStarted.store(false, std::memory_order_release);
    }

    void setMetronomeEnabled(bool enabled) noexcept { metronomeEnabled.store(enabled, std::memory_order_release); }
    [[nodiscard]] bool isMetronomeEnabled() const noexcept { return metronomeEnabled.load(std::memory_order_acquire); }
    [[nodiscard]] bool isCountInActive() const noexcept { return countInArmed.load(std::memory_order_acquire); }
    [[nodiscard]] bool isWaitingForLoopBoundary() const noexcept { return waitingForLoopBoundary.load(std::memory_order_acquire); }

    void setVolumeDb(float value) noexcept
    {
        // -51 dB is the UI's explicit -inf/silence detent; -50 dB remains
        // the lowest finite gain setting.
        volumeDb.store(std::clamp(value, -51.0f, 20.0f), std::memory_order_relaxed);
    }
    [[nodiscard]] float getVolumeDb() const noexcept { return volumeDb.load(std::memory_order_relaxed); }

    void setPan(float value) noexcept { pan.store(std::clamp(value, -1.0f, 1.0f), std::memory_order_relaxed); }
    [[nodiscard]] float getPan() const noexcept { return pan.load(std::memory_order_relaxed); }

    void setMuted(bool value) noexcept { muted.store(value, std::memory_order_relaxed); }
    [[nodiscard]] bool isMuted() const noexcept { return muted.load(std::memory_order_relaxed); }
    [[nodiscard]] bool isRecording() const noexcept
    {
        return recording.load(std::memory_order_acquire) || countInArmed.load(std::memory_order_acquire)
            || waitingForLoopBoundary.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t getClipLengthSamples() const noexcept
    {
        return clipLength.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t getClipStartPositionSamples() const noexcept
    {
        return clipStartPosition.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool hasClip() const noexcept { return clipReady.load(std::memory_order_acquire); }
    [[nodiscard]] std::uint64_t getCompletedTakeGeneration() const noexcept
    {
        return completedTakeGeneration.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool isStereoClip() const noexcept { return clipIsStereo.load(std::memory_order_acquire); }
    [[nodiscard]] bool isRecordingCapacityExceeded() const noexcept
    {
        return recordingCapacityExceeded.load(std::memory_order_acquire);
    }

    // Copy a completed clip away from the realtime callback for offline export.
    [[nodiscard]] bool copyClipSamples(std::vector<float>& left, std::vector<float>& right)
    {
        bool expected = false;
        if (!exportCopying.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return false;
        waitForAudioCallbackToExit();
        const auto releaseFlag = [this] { exportCopying.store(false, std::memory_order_release); };
        if (!clipReady.load(std::memory_order_acquire) || recording.load(std::memory_order_acquire))
        { releaseFlag(); return false; }
        const auto length = clipLength.load(std::memory_order_acquire);
        if (length == 0) { releaseFlag(); return false; }
        if (!audioStorage.copyAndRelease(length, left, right))
        { releaseFlag(); return false; }
        for (auto& level : waveform) level.store(0.0f, std::memory_order_relaxed);
        for (std::uint64_t i = 0; i < length; ++i)
        {
            const auto bin = std::min(static_cast<std::size_t>(i * waveform.size() / length),
                                      waveform.size() - 1);
            const float magnitude = std::max(std::abs(left[static_cast<std::size_t>(i)]),
                                             std::abs(right[static_cast<std::size_t>(i)]));
            auto previous = waveform[bin].load(std::memory_order_relaxed);
            while (magnitude > previous
                   && !waveform[bin].compare_exchange_weak(previous, magnitude,
                                                           std::memory_order_relaxed)) {}
        }
        releaseFlag();
        return true;
    }

    [[nodiscard]] float getWaveformLevel(std::size_t index) const noexcept
    {
        return index < waveform.size() ? waveform[index].load(std::memory_order_relaxed) : 0.0f;
    }
    [[nodiscard]] static constexpr std::size_t getWaveformBinCount() noexcept { return 4096; }

private:
    struct ProcessActivityGuard
    {
        std::atomic<std::uint32_t>& activeCount;
        ~ProcessActivityGuard()
        {
            activeCount.fetch_sub(1, std::memory_order_release);
        }
    };

    void waitForAudioCallbackToExit() const noexcept
    {
        while (activeProcessCount.load(std::memory_order_acquire) != 0)
            std::this_thread::yield();
    }

    void renderClick(const AudioBlockView& block, int sample) noexcept
    {
        const auto remaining = clickSamplesRemaining.load(std::memory_order_relaxed);
        if (remaining <= 0) return;

        // Soft hi-hat: filtered white-noise shimmer with a fast exponential decay.
        // This avoids the harsh broadband impulse used by the previous click sound.
        clickNoiseState = clickNoiseState * 1664525u + 1013904223u;
        const float noise = static_cast<float>((clickNoiseState >> 8) & 0x00ffffffu)
            / 8388607.5f - 1.0f;
        hiHatLowPassState += 0.48f * (noise - hiHatLowPassState);
        const float highPassedNoise = noise - hiHatLowPassState;
        const float envelope = static_cast<float>(remaining)
            / static_cast<float>(hiHatTickLengthSamples);
        const float click = 0.055f * envelope * highPassedNoise;

        if (block.numOutputChannels > 0 && block.outputChannels[0] != nullptr)
            block.outputChannels[0][sample] += click;
        if (block.numOutputChannels > 1 && block.outputChannels[1] != nullptr)
            block.outputChannels[1][sample] += click;

        clickSamplesRemaining.store(remaining - 1, std::memory_order_relaxed);
    }

    static constexpr int hiHatTickLengthSamples = 720; // 15 ms at 48 kHz

    transport::TransportClock& transportClock;
    ChunkedAudioBuffer audioStorage;
    std::array<std::atomic<float>, 4096> waveform {};
    std::atomic<std::uint64_t> clipLength { 0 };
    std::atomic<std::uint64_t> clipStartPosition { 0 };
    std::atomic<float> volumeDb { 0.0f };
    std::atomic<float> pan { 0.0f };
    std::atomic<bool> muted { false };
    std::atomic<bool> recording { false };
    std::atomic<bool> stopRecordingRequested { false };
    std::atomic<bool> countInArmed { false };
    std::atomic<bool> waitingForLoopBoundary { false };
    std::atomic<bool> recordingCapacityExceeded { false };
    std::atomic<bool> recordingMemoryAllocationFailed { false };
    std::atomic<std::uint64_t> publishedRecordingSamples { 0 };
    std::atomic<std::uint64_t> publishedRecordingStartPosition { 0 };
    std::atomic<bool> nextLoopAfterCountIn { false };
    std::atomic<bool> metronomeEnabled { false };
    std::atomic<std::uint64_t> countInElapsedSamples { 0 };
    std::atomic<int> clickSamplesRemaining { 0 };
    std::uint32_t clickNoiseState = 0x51a7c3u;
    float hiHatLowPassState = 0.0f;
    std::atomic<bool> recordingStarted { false };
    std::uint64_t recordingStartPosition = 0;
    std::uint64_t recordingSamplesCaptured = 0;
    std::atomic<bool> clipReady { false };
    std::atomic<bool> clipIsStereo { false };
    std::atomic<std::uint64_t> completedTakeGeneration { 0 };
    mutable std::atomic<bool> exportCopying { false };
    std::atomic<std::uint32_t> activeProcessCount { 0 };
    bool prepared = false;
};
} // namespace smax::audio
