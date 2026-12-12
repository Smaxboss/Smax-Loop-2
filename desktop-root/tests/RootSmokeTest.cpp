#include "audio/AudioDeviceConfig.h"
#include "audio/AudioDeviceSelection.h"
#include "audio/AudioProcessor.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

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
    using Selection = smax::audio::AudioDeviceSelection;
    using DeviceOption = smax::audio::AudioDeviceOption;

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

    const std::vector<DeviceOption> devices{
        {"Backend without output", {"Input A"}, {}, "Input A", ""},
        {"USB Audio", {"Mic 1", "Mic 2"}, {"Speakers", "Headphones"}, "Mic 2", "Headphones"}
    };

    auto selection = Selection::fromDefaults(devices);
    expect(selection.deviceTypeName == "USB Audio", "default selection should skip backends without output");
    expect(selection.inputDeviceName == "Mic 2", "default input should be selected when available");
    expect(selection.outputDeviceName == "Headphones", "default output should be selected when available");
    expect(selection.validateAgainst(devices) == Selection::ValidationError::None,
           "default selection should validate");

    selection.inputDeviceName.clear();
    expect(selection.validateAgainst(devices) == Selection::ValidationError::None,
           "input may be intentionally disabled");

    selection.inputDeviceName = "Missing Mic";
    expect(selection.validateAgainst(devices) == Selection::ValidationError::InputDeviceNotAvailable,
           "unavailable input should be rejected");

    selection.inputDeviceName = "Mic 1";
    selection.outputDeviceName = "Missing Output";
    expect(selection.validateAgainst(devices) == Selection::ValidationError::OutputDeviceNotAvailable,
           "unavailable output should be rejected");

    selection.deviceTypeName = "Unknown Backend";
    expect(selection.validateAgainst(devices) == Selection::ValidationError::UnknownDeviceType,
           "unknown backend should be rejected");

    selection.deviceTypeName.clear();
    expect(selection.validateAgainst(devices) == Selection::ValidationError::MissingDeviceType,
           "missing backend should be rejected");

    const auto noDevices = Selection::fromDefaults({});
    expect(noDevices.validateAgainst({}) == Selection::ValidationError::MissingDeviceType,
           "empty device catalog should produce an unselected state");

    std::cout << "Audio device configuration and selection tests passed.\n";
    return EXIT_SUCCESS;
}
