#include "AudioDeviceSetupService.h"

#include <utility>
#include <vector>

namespace smax::audio
{
namespace
{
std::vector<AudioDeviceOption> scanAvailableDevices(juce::AudioDeviceManager& manager)
{
    std::vector<AudioDeviceOption> result;
    auto& types = manager.getAvailableDeviceTypes();
    result.reserve(static_cast<std::size_t>(types.size()));

    for (auto* type : types)
    {
        if (type == nullptr)
            continue;

        type->scanForDevices();

        AudioDeviceOption option;
        option.typeName = type->getTypeName().toStdString();

        const auto inputs = type->getDeviceNames(true);
        const auto outputs = type->getDeviceNames(false);

        option.inputDevices.reserve(static_cast<std::size_t>(inputs.size()));
        option.outputDevices.reserve(static_cast<std::size_t>(outputs.size()));

        for (const auto& name : inputs)
            option.inputDevices.push_back(name.toStdString());

        for (const auto& name : outputs)
            option.outputDevices.push_back(name.toStdString());

        const auto defaultInput = type->getDefaultDeviceIndex(true);
        const auto defaultOutput = type->getDefaultDeviceIndex(false);

        if (juce::isPositiveAndBelow(defaultInput, inputs.size()))
            option.defaultInputDevice = inputs[defaultInput].toStdString();

        if (juce::isPositiveAndBelow(defaultOutput, outputs.size()))
            option.defaultOutputDevice = outputs[defaultOutput].toStdString();

        result.push_back(std::move(option));
    }

    return result;
}
} // namespace

AudioDeviceSetupResult AudioDeviceSetupService::apply(
    const AudioDeviceSelection& selection,
    const AudioDeviceConfig& config)
{
    if (!config.isValid())
        return {AudioDeviceSetupResult::Error::InvalidConfiguration,
                "Audio device configuration is invalid."};

    auto selectionToValidate = selection;
    if (config.inputChannels == 0)
        selectionToValidate.inputDeviceName.clear();
    else if (selectionToValidate.inputDeviceName.empty())
        return {AudioDeviceSetupResult::Error::DeviceNotAvailable,
                "An input device must be selected when input channels are enabled."};

    const auto availableDevices = scanAvailableDevices(deviceManager);
    if (selectionToValidate.validateAgainst(availableDevices) != AudioDeviceSelection::ValidationError::None)
        return {AudioDeviceSetupResult::Error::DeviceNotAvailable,
                "The selected audio backend or device is no longer available."};

    deviceManager.setCurrentAudioDeviceType(juce::String(selection.deviceTypeName), false);

    juce::AudioDeviceManager::AudioDeviceSetup setup = deviceManager.getAudioDeviceSetup();
    setup.inputDeviceName = config.inputChannels > 0
        ? juce::String(selection.inputDeviceName) : juce::String();
    setup.outputDeviceName = juce::String(selection.outputDeviceName);
    setup.sampleRate = config.sampleRateHz;
    setup.bufferSize = config.bufferSizeSamples;

    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    if (config.inputChannels > 0)
        setup.inputChannels.setRange(0, config.inputChannels, true);

    setup.useDefaultOutputChannels = false;
    setup.outputChannels.clear();
    setup.outputChannels.setRange(0, config.outputChannels, true);

    const auto error = deviceManager.setAudioDeviceSetup(setup, true);
    if (error.isNotEmpty())
        return {AudioDeviceSetupResult::Error::DeviceOpenFailed, error.toStdString()};

    return {};
}

AudioDeviceSetupResult AudioDeviceSetupService::applySystemDefaults(
    AudioDeviceSelection& resolvedSelection,
    AudioDeviceConfig& resolvedConfig)
{
    if (!resolvedConfig.isValid())
        return {AudioDeviceSetupResult::Error::InvalidConfiguration,
                "Audio device configuration is invalid."};

    // With no saved device state and selectDefaultDeviceOnFailure enabled,
    // JUCE asks the platform backend to select its current default devices.
    const auto error = deviceManager.initialise(
        resolvedConfig.inputChannels,
        resolvedConfig.outputChannels,
        nullptr,
        true);

    if (error.isNotEmpty())
        return {AudioDeviceSetupResult::Error::DeviceOpenFailed, error.toStdString()};

    auto setup = deviceManager.getAudioDeviceSetup();
    setup.sampleRate = resolvedConfig.sampleRateHz;
    setup.bufferSize = resolvedConfig.bufferSizeSamples;
    const auto configureError = deviceManager.setAudioDeviceSetup(setup, true);
    if (configureError.isNotEmpty())
    {
        deviceManager.closeAudioDevice();
        return {AudioDeviceSetupResult::Error::DeviceOpenFailed,
                "The selected device cannot run at 48,000 Hz with the requested buffer: "
                    + configureError.toStdString()};
    }
    setup = deviceManager.getAudioDeviceSetup();
    const auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || setup.outputDeviceName.isEmpty())
    {
        deviceManager.closeAudioDevice();
        return {AudioDeviceSetupResult::Error::DeviceNotAvailable,
                "Windows did not provide a usable default output device."};
    }

    resolvedSelection.deviceTypeName = deviceManager.getCurrentAudioDeviceType().toStdString();
    resolvedSelection.inputDeviceName = setup.inputDeviceName.toStdString();
    resolvedSelection.outputDeviceName = setup.outputDeviceName.toStdString();

    // The project standard is fixed at 48 kHz. Never silently adopt another rate.
    if (std::abs(setup.sampleRate - 48000.0) > 0.5)
    {
        deviceManager.closeAudioDevice();
        return {AudioDeviceSetupResult::Error::DeviceOpenFailed,
                "The selected audio device did not accept the required 48,000 Hz sample rate."};
    }
    resolvedConfig.sampleRateHz = 48000.0;
    resolvedConfig.bufferSizeSamples = setup.bufferSize;

    if (resolvedConfig.inputChannels > 0 && resolvedSelection.inputDeviceName.empty())
    {
        deviceManager.closeAudioDevice();
        return {AudioDeviceSetupResult::Error::DeviceNotAvailable,
                "Windows did not provide a usable default input device."};
    }

    return {};
}

void AudioDeviceSetupService::close() noexcept
{
    deviceManager.closeAudioDevice();
}

bool AudioDeviceSetupService::isOpen() const noexcept
{
    return deviceManager.getCurrentAudioDevice() != nullptr;
}
} // namespace smax::audio
