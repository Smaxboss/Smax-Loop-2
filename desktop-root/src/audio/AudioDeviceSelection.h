#pragma once

#include <string>
#include <vector>

namespace smax::audio
{
// A plain-data view of one backend's selectable devices.
// Kept independent from JUCE so selection rules can be tested without audio hardware.
struct AudioDeviceOption
{
    std::string typeName;
    std::vector<std::string> inputDevices;
    std::vector<std::string> outputDevices;
    std::string defaultInputDevice;
    std::string defaultOutputDevice;
};

struct AudioDeviceSelection
{
    std::string deviceTypeName;
    std::string inputDeviceName;  // Empty means input is intentionally disabled.
    std::string outputDeviceName;

    enum class ValidationError
    {
        None,
        MissingDeviceType,
        UnknownDeviceType,
        InputDeviceNotAvailable,
        OutputDeviceNotAvailable
    };

    [[nodiscard]] static AudioDeviceSelection fromDefaults(
        const std::vector<AudioDeviceOption>& availableDevices)
    {
        for (const auto& device : availableDevices)
        {
            if (device.outputDevices.empty())
                continue;

            AudioDeviceSelection selection;
            selection.deviceTypeName = device.typeName;
            selection.outputDeviceName = contains(device.outputDevices, device.defaultOutputDevice)
                ? device.defaultOutputDevice : device.outputDevices.front();

            if (contains(device.inputDevices, device.defaultInputDevice))
                selection.inputDeviceName = device.defaultInputDevice;

            return selection;
        }

        return {};
    }

    [[nodiscard]] ValidationError validateAgainst(
        const std::vector<AudioDeviceOption>& availableDevices) const
    {
        if (deviceTypeName.empty())
            return ValidationError::MissingDeviceType;

        for (const auto& device : availableDevices)
        {
            if (device.typeName != deviceTypeName)
                continue;

            if (!inputDeviceName.empty() && !contains(device.inputDevices, inputDeviceName))
                return ValidationError::InputDeviceNotAvailable;

            if (outputDeviceName.empty() || !contains(device.outputDevices, outputDeviceName))
                return ValidationError::OutputDeviceNotAvailable;

            return ValidationError::None;
        }

        return ValidationError::UnknownDeviceType;
    }

private:
    [[nodiscard]] static bool contains(const std::vector<std::string>& values,
                                       const std::string& value)
    {
        for (const auto& candidate : values)
            if (candidate == value)
                return true;

        return false;
    }
};
} // namespace smax::audio
