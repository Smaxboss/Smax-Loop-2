#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace smax::v2 {

enum class ChannelKind : std::uint8_t { Audio };

struct Channel {
    std::uint32_t id{};
    std::string name;
    ChannelKind kind{ChannelKind::Audio};
    bool muted{false};
    float gainDb{0.0f};
};

class ProjectState final {
public:
    static constexpr std::size_t channelCount = 3;

    ProjectState();

    [[nodiscard]] const std::array<Channel, channelCount>& channels() const noexcept {
        return channels_;
    }

    [[nodiscard]] bool setMuted(std::uint32_t channelId, bool muted) noexcept;
    [[nodiscard]] bool setGainDb(std::uint32_t channelId, float gainDb) noexcept;

private:
    std::array<Channel, channelCount> channels_{};
};

} // namespace smax::v2
