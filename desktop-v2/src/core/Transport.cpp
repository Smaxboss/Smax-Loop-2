#include "Transport.hpp"

#include <algorithm>
#include <cmath>

namespace smax::v2 {

void Transport::setTempo(const double bpm) noexcept {
    if (std::isfinite(bpm)) bpm_ = std::clamp(bpm, 40.0, 240.0);
}

void Transport::setLoop(const std::int64_t startTick, const std::int64_t endTick) noexcept {
    if (startTick < 0 || endTick <= startTick) return;
    loopStart_ = startTick;
    loopEnd_ = endTick;
    if (position_ < loopStart_ || position_ >= loopEnd_) position_ = loopStart_;
}

void Transport::play() noexcept {
    if (position_ < loopStart_ || position_ >= loopEnd_) position_ = loopStart_;
    playing_ = true;
}

void Transport::pause() noexcept {
    playing_ = false;
}

void Transport::stop() noexcept {
    playing_ = false;
    position_ = loopStart_;
}

void Transport::seek(const std::int64_t tick) noexcept {
    position_ = std::clamp(tick, loopStart_, loopEnd_ - 1);
}

void Transport::advanceTicks(const std::int64_t ticks) noexcept {
    if (!playing_ || ticks <= 0) return;
    const auto length = loopEnd_ - loopStart_;
    const auto offset = position_ - loopStart_;
    const auto step = ticks % length;
    const auto ticksUntilWrap = length - offset;

    // Avoid offset + ticks overflow for very long timelines.
    if (step >= ticksUntilWrap)
        position_ = loopStart_ + (step - ticksUntilWrap);
    else
        position_ += step;
}

} // namespace smax::v2
