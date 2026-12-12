#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace smax::transport
{
inline constexpr std::uint64_t ticksPerQuarterNote = 960;

struct TimeSignature
{
    int numerator = 4;
    int denominator = 4;

    [[nodiscard]] bool isValid() const noexcept
    {
        if (numerator < 1 || numerator > 32)
            return false;

        switch (denominator)
        {
            case 1:
            case 2:
            case 4:
            case 8:
            case 16:
            case 32:
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] std::uint64_t ticksPerBeat() const noexcept
    {
        return isValid()
            ? ticksPerQuarterNote * 4 / static_cast<std::uint64_t>(denominator)
            : 0;
    }

    [[nodiscard]] std::uint64_t ticksPerBar() const noexcept
    {
        return isValid()
            ? ticksPerBeat() * static_cast<std::uint64_t>(numerator)
            : 0;
    }
};

struct BarBeatTick
{
    // Musical positions are one-based for bars and beats; ticks are zero-based.
    std::uint64_t bar = 1;
    std::uint32_t beat = 1;
    std::uint64_t tick = 0;
};

class MusicalTimebase final
{
public:
    double tempoBpm = 120.0;
    double sampleRateHz = 48000.0;
    TimeSignature timeSignature {};

    [[nodiscard]] bool isValid() const noexcept
    {
        return std::isfinite(tempoBpm) && tempoBpm >= 1.0 && tempoBpm <= 1000.0
            && std::isfinite(sampleRateHz) && sampleRateHz >= 8000.0
            && sampleRateHz <= 384000.0 && timeSignature.isValid();
    }

    [[nodiscard]] std::optional<std::uint64_t> samplesToTicks(
        std::uint64_t samplePosition) const noexcept
    {
        if (!isValid())
            return std::nullopt;

        const long double ticks = static_cast<long double>(samplePosition)
            * static_cast<long double>(tempoBpm)
            * static_cast<long double>(ticksPerQuarterNote)
            / (static_cast<long double>(sampleRateHz) * 60.0L);

        return roundedToUint64(ticks, false);
    }

    [[nodiscard]] std::optional<std::uint64_t> ticksToSamples(
        std::uint64_t tickPosition) const noexcept
    {
        if (!isValid())
            return std::nullopt;

        const long double samples = static_cast<long double>(tickPosition)
            * static_cast<long double>(sampleRateHz) * 60.0L
            / (static_cast<long double>(tempoBpm)
               * static_cast<long double>(ticksPerQuarterNote));

        return roundedToUint64(samples, true);
    }

    [[nodiscard]] std::optional<BarBeatTick> toBarBeatTick(
        std::uint64_t tickPosition) const noexcept
    {
        if (!isValid())
            return std::nullopt;

        const auto ticksPerBeatValue = timeSignature.ticksPerBeat();
        const auto ticksPerBarValue = timeSignature.ticksPerBar();
        const auto zeroBasedBar = tickPosition / ticksPerBarValue;
        const auto ticksIntoBar = tickPosition % ticksPerBarValue;

        return BarBeatTick {
            zeroBasedBar + 1,
            static_cast<std::uint32_t>(ticksIntoBar / ticksPerBeatValue + 1),
            ticksIntoBar % ticksPerBeatValue
        };
    }

    [[nodiscard]] std::optional<std::uint64_t> fromBarBeatTick(
        const BarBeatTick& position) const noexcept
    {
        if (!isValid() || position.bar == 0 || position.beat == 0
            || position.beat > static_cast<std::uint32_t>(timeSignature.numerator))
            return std::nullopt;

        const auto ticksPerBeatValue = timeSignature.ticksPerBeat();
        if (position.tick >= ticksPerBeatValue)
            return std::nullopt;

        constexpr auto max = std::numeric_limits<std::uint64_t>::max();
        const auto zeroBasedBar = position.bar - 1;
        const auto ticksPerBarValue = timeSignature.ticksPerBar();

        if (zeroBasedBar > max / ticksPerBarValue)
            return std::nullopt;

        const auto barTicks = zeroBasedBar * ticksPerBarValue;
        const auto beatOffset = static_cast<std::uint64_t>(position.beat - 1)
            * ticksPerBeatValue;

        if (barTicks > max - beatOffset || barTicks + beatOffset > max - position.tick)
            return std::nullopt;

        return barTicks + beatOffset + position.tick;
    }

private:
    [[nodiscard]] static std::optional<std::uint64_t> roundedToUint64(
        long double value, bool roundToNearest) noexcept
    {
        if (!std::isfinite(value) || value < 0.0L)
            return std::nullopt;

        const long double adjusted = roundToNearest ? value + 0.5L : value;
        const long double maximum =
            static_cast<long double>(std::numeric_limits<std::uint64_t>::max());

        if (adjusted > maximum)
            return std::nullopt;

        return static_cast<std::uint64_t>(adjusted);
    }
};
} // namespace smax::transport
