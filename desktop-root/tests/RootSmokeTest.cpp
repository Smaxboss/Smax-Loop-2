#include "audio/AudioDeviceConfig.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace
{
void expect(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}
}

int main()
{
    using Config = smax::audio::AudioDeviceConfig;

    const Config defaults;
    expect(defaults.isValid(), "default device configuration should be valid");

    auto config = defaults;
    config.sampleRateHz = std::numeric_limits<double>::quiet_NaN();
    expect(config.validate() == Config::ValidationError::InvalidSampleRate,
           "NaN sample rate should be rejected");

    config = defaults;
    config.bufferSizeSamples = 0;
    expect(config.validate() == Config::ValidationError::InvalidBufferSize,
           "zero buffer size should be rejected");

    config = defaults;
    config.inputChannels = -1;
    expect(config.validate() == Config::ValidationError::InvalidInputChannelCount,
           "negative input channel count should be rejected");

    config = defaults;
    config.outputChannels = 0;
    expect(config.validate() == Config::ValidationError::InvalidOutputChannelCount,
           "zero output channel count should be rejected");

    std::cout << "AudioDeviceConfig validation tests passed.\n";
    return EXIT_SUCCESS;
}
