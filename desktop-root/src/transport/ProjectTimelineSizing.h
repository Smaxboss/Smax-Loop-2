#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace smax::transport
{
inline constexpr std::uint64_t maximumProjectBars = 1000;

// Arrangement sizing rule:
// - keep at least the initial four-bar project length;
// - round the furthest playable-content endpoint up to its containing bar;
// - reserve four complete bars after that content;
// - if a Loop Region is farther out, include it without adding another reserve.
[[nodiscard]] inline constexpr std::uint64_t calculateProjectLengthSamples(
    std::uint64_t minimumLength,
    std::uint64_t samplesPerBar,
    std::uint64_t furthestContentEnd,
    std::uint64_t loopEnd,
    std::uint64_t maximumBars = maximumProjectBars) noexcept
{
    auto desiredLength = minimumLength;
    if (furthestContentEnd > 0 && samplesPerBar > 0)
    {
        const auto remainder = furthestContentEnd % samplesPerBar;
        const auto paddingToBar = remainder == 0 ? 0 : samplesPerBar - remainder;
        const auto maximum = std::numeric_limits<std::uint64_t>::max();
        const auto barEnd = furthestContentEnd > maximum - paddingToBar
            ? maximum : furthestContentEnd + paddingToBar;
        const auto contentReserve = barEnd > maximum - minimumLength
            ? maximum : barEnd + minimumLength;
        desiredLength = std::max(desiredLength, contentReserve);
    }
    const auto maximumLength = samplesPerBar > 0
        && maximumBars <= std::numeric_limits<std::uint64_t>::max() / samplesPerBar
        ? samplesPerBar * maximumBars : std::numeric_limits<std::uint64_t>::max();
    return std::min(std::max(desiredLength, loopEnd), maximumLength);
}
} // namespace smax::transport
