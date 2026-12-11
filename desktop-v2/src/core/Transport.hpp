#pragma once

#include <cstdint>

namespace smax::v2 {

class Transport final {
public:
    static constexpr std::int64_t ticksPerQuarter = 960;
    static constexpr std::int64_t beatsPerBar = 4;

    void setTempo(double bpm) noexcept;
    [[nodiscard]] double tempo() const noexcept { return bpm_; }

    void setLoop(std::int64_t startTick, std::int64_t endTick) noexcept;
    void play() noexcept;
    void pause() noexcept;
    void stop() noexcept;
    void seek(std::int64_t tick) noexcept;
    void advanceTicks(std::int64_t ticks) noexcept;

    [[nodiscard]] bool isPlaying() const noexcept { return playing_; }
    [[nodiscard]] std::int64_t position() const noexcept { return position_; }
    [[nodiscard]] std::int64_t loopStart() const noexcept { return loopStart_; }
    [[nodiscard]] std::int64_t loopEnd() const noexcept { return loopEnd_; }

private:
    double bpm_{120.0};
    std::int64_t position_{0};
    std::int64_t loopStart_{0};
    std::int64_t loopEnd_{ticksPerQuarter * beatsPerBar * 4};
    bool playing_{false};
};

} // namespace smax::v2
