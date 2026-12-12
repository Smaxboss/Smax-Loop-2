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

    using ProcessSpec = smax::audio::AudioProcessSpec;
    using AudioBlock = smax::audio::AudioBlockView;

    const ProcessSpec processDefaults;
    expect(processDefaults.isValid(), "default audio process spec should be valid");

    auto processSpec = processDefaults;
    processSpec.sampleRateHz = std::numeric_limits<double>::infinity();
    expect(!processSpec.isValid(), "non-finite process sample rate should be rejected");

    processSpec = processDefaults;
    processSpec.maximumBlockSizeSamples = 0;
    expect(!processSpec.isValid(), "zero maximum block size should be rejected");

    processSpec = processDefaults;
    processSpec.inputChannels = -1;
    expect(!processSpec.isValid(), "negative process input channel count should be rejected");

    processSpec = processDefaults;
    processSpec.outputChannels = 0;
    expect(!processSpec.isValid(), "zero process output channel count should be rejected");

    const AudioBlock emptyBlock;
    expect(emptyBlock.hasValidShape(), "empty audio block view should be valid");

    AudioBlock malformedBlock;
    malformedBlock.numOutputChannels = 2;
    expect(!malformedBlock.hasValidShape(), "output channels require a pointer array");

    float outputLeft[16] {};
    float outputRight[16] {};
    float* outputs[] { outputLeft, outputRight };
    AudioBlock validBlock;
    validBlock.outputChannels = outputs;
    validBlock.numOutputChannels = 2;
    validBlock.numSamples = 16;
    expect(validBlock.hasValidShape(), "well-formed output block should be valid");

    std::cout << "Audio foundation tests passed.\n";
    return EXIT_SUCCESS;
}
