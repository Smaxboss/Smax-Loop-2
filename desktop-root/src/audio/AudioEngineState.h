#pragma once

#include <cstdint>

namespace smax::audio
{
// Control-thread lifecycle model for the Audio Engine.
// This type is deliberately independent of JUCE device objects so its
// transition rules can be tested without opening physical audio hardware.
// All methods must be called from the engine's non-realtime control thread.
class AudioEngineState final
{
public:
    enum class Status : std::uint8_t
    {
        Stopped,
        Starting,
        Running,
        Recovering,
        Failed
    };

    enum class Error : std::uint8_t
    {
        None,
        DeviceOpenFailed,
        ProcessorPreparationFailed,
        DeviceLost,
        InternalError
    };

    [[nodiscard]] Status getStatus() const noexcept { return status; }
    [[nodiscard]] Error getLastError() const noexcept { return lastError; }

    [[nodiscard]] bool isRunning() const noexcept
    {
        return status == Status::Running;
    }

    [[nodiscard]] bool beginStart() noexcept
    {
        if (status != Status::Stopped && status != Status::Failed)
            return false;

        status = Status::Starting;
        lastError = Error::None;
        return true;
    }

    [[nodiscard]] bool beginRecovery() noexcept
    {
        if (status != Status::Running)
            return false;

        status = Status::Recovering;
        lastError = Error::DeviceLost;
        return true;
    }

    [[nodiscard]] bool markRunning() noexcept
    {
        if (status != Status::Starting && status != Status::Recovering)
            return false;

        status = Status::Running;
        lastError = Error::None;
        return true;
    }

    [[nodiscard]] bool markFailed(Error error) noexcept
    {
        if (status == Status::Stopped || error == Error::None)
            return false;

        status = Status::Failed;
        lastError = error;
        return true;
    }

    void stop() noexcept
    {
        status = Status::Stopped;
        lastError = Error::None;
    }

private:
    Status status = Status::Stopped;
    Error lastError = Error::None;
};
} // namespace smax::audio
