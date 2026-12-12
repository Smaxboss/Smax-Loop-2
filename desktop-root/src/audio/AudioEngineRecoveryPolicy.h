#pragma once

#include <cstdint>

namespace smax::audio
{
// Deterministic retry budget for device recovery. The application control
// loop should call AudioEngine::serviceRecovery() approximately every 500 ms.
class AudioEngineRecoveryPolicy final
{
public:
    static constexpr std::uint8_t maximumAttempts = 5;

    void reset() noexcept { attempts = 0; }

    [[nodiscard]] bool beginAttempt() noexcept
    {
        if (attempts >= maximumAttempts)
            return false;

        ++attempts;
        return true;
    }

    [[nodiscard]] std::uint8_t getAttempts() const noexcept { return attempts; }

    [[nodiscard]] bool hasAttemptsRemaining() const noexcept
    {
        return attempts < maximumAttempts;
    }

private:
    std::uint8_t attempts = 0;
};
} // namespace smax::audio
