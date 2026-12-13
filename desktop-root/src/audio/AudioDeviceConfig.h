#pragma once

#include <cmath>
#include <string>

namespace smax::audio
{
struct AudioDeviceConfig
{
    std::string inputDeviceId;
    std::string outputDeviceId;
    double sampleRateHz = 48000.0;
    int bufferSizeSamples = 512;
    int inputChannels = 1;
    int outputChannels = 2;

    enum class ValidationError
    {
        None,
        InvalidSampleRate,
        InvalidBufferSize,
        InvalidInputChannelCount,
        InvalidOutputChannelCount
    };

    [[nodiscard]] ValidationError validate() const noexcept
    {
        if (!std::isfinite(sampleRateHz) || std::abs(sampleRateHz - 48000.0) > 0.5)
            return ValidationError::InvalidSampleRate;

        if (bufferSizeSamples < 144 || bufferSizeSamples > 2048)
            return ValidationError::InvalidBufferSize;

        if (inputChannels < 0 || inputChannels > 64)
            return ValidationError::InvalidInputChannelCount;

        if (outputChannels < 1 || outputChannels > 64)
            return ValidationError::InvalidOutputChannelCount;

        return ValidationError::None;
    }

    [[nodiscard]] bool isValid() const noexcept
    {
        return validate() == ValidationError::None;
    }
};
} // namespace smax::audio
