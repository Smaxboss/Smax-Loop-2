#include "ProjectState.hpp"

#include <algorithm>
#include <cmath>

namespace smax::v2 {

ProjectState::ProjectState()
    : channels_{{
          {1, "Track 1", ChannelKind::Audio, false, 0.0f},
          {2, "Track 2", ChannelKind::Audio, false, 0.0f},
          {3, "Track 3", ChannelKind::Audio, false, 0.0f},
      }} {}

bool ProjectState::setMuted(const std::uint32_t channelId, const bool muted) noexcept {
    const auto it = std::find_if(channels_.begin(), channels_.end(),
        [channelId](const Channel& channel) { return channel.id == channelId; });
    if (it == channels_.end()) return false;
    it->muted = muted;
    return true;
}

bool ProjectState::setGainDb(const std::uint32_t channelId, const float gainDb) noexcept {
    if (!std::isfinite(gainDb)) return false;
    const auto it = std::find_if(channels_.begin(), channels_.end(),
        [channelId](const Channel& channel) { return channel.id == channelId; });
    if (it == channels_.end()) return false;
    it->gainDb = std::clamp(gainDb, -20.0f, 20.0f);
    return true;
}

} // namespace smax::v2
