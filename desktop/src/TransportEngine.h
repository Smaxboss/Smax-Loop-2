#pragma once

// UI- and audio-backend-independent musical transport clock.
// The audio callback can advance this clock without depending on JUCE components.
#include "ProjectModel.h"
#include <algorithm>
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
    }

    bool setLoop(const ArrangementLoop& loop) noexcept {
        if (loop.enabled && !loop.isValid()) return false;
        loop_ = loop;
        if (loop_.enabled && playing_ && tick_ < loopStartTick()) tick_ = loopStartTick();
        return true;
    }

    const ArrangementLoop& loop() const noexcept { return loop_; }
    std::int64_t positionTicks() const noexcept { return tick_; }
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
    }

    void seek(std::int64_t tick) noexcept {
        tick_ = std::max<std::int64_t>(0, tick);
        if (loop_.enabled && loop_.isValid()) {
            const auto start = loopStartTick();
            const auto end = loopEndTick();
            if (tick_ < start || tick_ >= end) tick_ = start;
        }
    }

    AdvanceResult advance(std::int64_t ticks) noexcept {
        if (!playing_ || ticks <= 0) return {tick_, false};
        const auto previous = tick_;
        tick_ += ticks;
        bool looped = false;
        if (loop_.enabled && loop_.isValid()) {
            const auto start = loopStartTick();
            const auto end = loopEndTick();
            if (tick_ >= end) {
                const auto length = end - start;
                tick_ = start + ((tick_ - start) % length);
                looped = true;
            }
            if (previous < start) tick_ = std::max(start, tick_);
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
    bool playing_{false};
    ArrangementLoop loop_{};
};

} // namespace smax
