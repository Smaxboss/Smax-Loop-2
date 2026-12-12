#pragma once

#include "AudioDeviceConfig.h"
#include "AudioDeviceSelection.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <string>

namespace smax::audio
{
struct AudioDeviceSetupResult
{
    enum class Error
    {
        None,
        InvalidConfiguration,
        DeviceNotAvailable,
        DeviceOpenFailed
    };

    Error error = Error::None;
    std::string message;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return error == Error::None;
    }
};

// Owns the JUCE device manager. All methods must be called from a non-realtime
// thread (normally the message thread), because applying a setup may open/close devices.
class AudioDeviceSetupService final
{
public:
    AudioDeviceSetupService() = default;
    ~AudioDeviceSetupService() = default;

    AudioDeviceSetupService(const AudioDeviceSetupService&) = delete;
    AudioDeviceSetupService& operator=(const AudioDeviceSetupService&) = delete;

    [[nodiscard]] AudioDeviceSetupResult apply(
        const AudioDeviceSelection& selection,
        const AudioDeviceConfig& config);

    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] juce::AudioDeviceManager& getDeviceManager() noexcept
    {
        return deviceManager;
    }

private:
    juce::AudioDeviceManager deviceManager;
};
} // namespace smax::audio
