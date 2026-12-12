#include "AudioDeviceDiscovery.h"

namespace smax::audio
{
std::vector<AudioDeviceTypeSnapshot> AudioDeviceDiscovery::refresh()
{
    std::vector<AudioDeviceTypeSnapshot> result;
    auto& deviceTypes = deviceManager.getAvailableDeviceTypes();
    result.reserve(static_cast<std::size_t>(deviceTypes.size()));

    for (auto* deviceType : deviceTypes)
    {
        if (deviceType == nullptr)
            continue;

        deviceType->scanForDevices();

        AudioDeviceTypeSnapshot snapshot;
        snapshot.typeName = deviceType->getTypeName();
        snapshot.inputDevices = deviceType->getDeviceNames(true);
        snapshot.outputDevices = deviceType->getDeviceNames(false);

        const auto inputIndex = deviceType->getDefaultDeviceIndex(true);
        const auto outputIndex = deviceType->getDefaultDeviceIndex(false);

        if (juce::isPositiveAndBelow(inputIndex, snapshot.inputDevices.size()))
            snapshot.defaultInputDevice = snapshot.inputDevices[inputIndex];

        if (juce::isPositiveAndBelow(outputIndex, snapshot.outputDevices.size()))
            snapshot.defaultOutputDevice = snapshot.outputDevices[outputIndex];

        result.push_back(std::move(snapshot));
    }

    return result;
}
} // namespace smax::audio
