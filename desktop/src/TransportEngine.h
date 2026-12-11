#pragma once

// UI-independent, sample-clock transport. One shared clock drives all arrangement lanes.
#include "../ProjectModel.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace smax {

class TransportEngine {
public:
    struct AdvanceResult {
        std::int64_t tick{0};
        bool looped{false};
    };

    void setTempo(int bpm) noexcept { bpm_ = std::clamp(bpm, 40, 240); }
    int tempo() const noexcept { return bpm_; }

    void setTimeSignature(int numerator, int denominator) noexcept {
        if (MusicalTimebase::ticksPerBar(numerator, denominator) <= 0) return;
        numerator_ = numerator;
        denominator_ = denominator;
        fractionalTicks_ = 0.0L;
    }

    bool setLoop(const ArrangementLoop& loop) noexcept {
        if (loop.enabled && !loop.isValid()) return false;
        loop_ = loop;
        if (loop_.enabled && playing_ && tick_ < loopStartTick()) tick_ = loopStartTick();
        return true;
    }

    const ArrangementLoop& loop() const noexcept { return loop_; }
    std::int64_t positionTicks() const noexcept { return tick_; }
    long double positionTicksExact() const noexcept {
        return static_cast<long double>(tick_) + fractionalTicks_;
    }
    std::int64_t positionBar() const noexcept {
        const auto perBar = ticksPerBar();
        return perBar > 0 ? tick_ / perBar : 0;
    }
    bool isPlaying() const noexcept { return playing_; }

    void play() noexcept {
        if (loop_.enabled && loop_.isValid() && tick_ < loopStartTick())
            tick_ = loopStartTick();
        playing_ = true;
    }
    void pause() noexcept { playing_ = false; }
    void stop() noexcept {
        playing_ = false;
        tick_ = loop_.enabled && loop_.isValid() ? loopStartTick() : 0;
        fractionalTicks_ = 0.0;
    }

    void seek(std::int64_t tick) noexcept {
        tick_ = std::max<std::int64_t>(0, tick);
        fractionalTicks_ = 0.0;
        if (loop_.enabled && loop_.isValid()) {
            const auto start = loopStartTick();
            const auto end = loopEndTick();
            if (tick_ < start || tick_ >= end) tick_ = start;
        }
    }

    // Preferred real-time entry point: convert audio frames to musical ticks with
    // fractional carry so small callback blocks do not accumulate timing drift.
    AdvanceResult advanceFrames(std::int64_t frames, double sampleRate) noexcept {
        if (!playing_ || frames <= 0 || sampleRate <= 0.0) return {tick_, false};
        const long double ticksPerFrame = static_cast<long double>(bpm_) *
            static_cast<long double>(MusicalTimebase::ticksPerQuarter) /
            (60.0L * static_cast<long double>(sampleRate));
        const long double exactTicks = fractionalTicks_ +
            static_cast<long double>(frames) * ticksPerFrame;
        // A tiny tolerance prevents mathematically integral callback totals from
        // landing one tick short due solely to floating-point representation.
        const auto wholeTicks = static_cast<std::int64_t>(std::floor(exactTicks + 1.0e-12L));
        fractionalTicks_ = std::max(0.0L, exactTicks - static_cast<long double>(wholeTicks));
        return advance(wholeTicks);
    }

    AdvanceResult advance(std::int64_t ticks) noexcept {
        if (!playing_ || ticks <= 0) return {tick_, false};
        tick_ += ticks;
        bool looped = false;
        if (loop_.enabled && loop_.isValid()) {
            const auto start = loopStartTick();
            const auto end = loopEndTick();
            if (tick_ >= end) {
                const auto length = end - start;
                tick_ = start + ((tick_ - start) % length);
                looped = true;
            } else if (tick_ < start) {
                tick_ = start;
            }
        }
        return {tick_, looped};
    }

    std::int64_t patternLocalTick(int patternLengthBars) const noexcept {
        return MusicalTimebase::patternLocalTick(tick_, patternLengthBars,
                                                   numerator_, denominator_);
    }
    std::int64_t ticksPerBar() const noexcept {
        return MusicalTimebase::ticksPerBar(numerator_, denominator_);
    }

private:
    std::int64_t loopStartTick() const noexcept {
        return MusicalTimebase::barToTick(loop_.startBar, numerator_, denominator_);
    }
    std::int64_t loopEndTick() const noexcept {
        return MusicalTimebase::barToTick(loop_.endBarExclusive, numerator_, denominator_);
    }

    int bpm_{120};
    int numerator_{4};
    int denominator_{4};
    std::int64_t tick_{0};
    long double fractionalTicks_{0.0L};
    bool playing_{false};
    ArrangementLoop loop_{};
};

} // namespace smax
