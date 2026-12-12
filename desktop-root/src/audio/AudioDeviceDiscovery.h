#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <vector>

namespace smax::audio
{
struct AudioDeviceTypeSnapshot
{
    juce::String typeName;
    juce::StringArray inputDevices;
    juce::StringArray outputDevices;
    juce::String defaultInputDevice;
    juce::String defaultOutputDevice;
};

class AudioDeviceDiscovery final
{
public:
    AudioDeviceDiscovery() = default;

    // Call from the message thread or another non-real-time thread.
    // Device scanning may query operating-system audio backends.
    [[nodiscard]] std::vector<AudioDeviceTypeSnapshot> refresh();

private:
    juce::AudioDeviceManager deviceManager;
};
} // namespace smax::audio
