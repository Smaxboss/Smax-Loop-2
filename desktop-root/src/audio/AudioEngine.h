#pragma once

#include "AudioCallbackBridge.h"
#include "AudioDeviceConfig.h"
#include "AudioDeviceSelection.h"
#include "AudioDeviceSetupService.h"
#include "AudioEngineRecoveryPolicy.h"
#include "AudioEngineState.h"
#include "AudioProcessorChain.h"

#include <string>

namespace smax::audio
{
struct AudioEngineStartResult
{
    AudioEngineState::Error error = AudioEngineState::Error::None;
    std::string message;

    [[nodiscard]] bool succeeded() const noexcept
    {
        return error == AudioEngineState::Error::None;
    }
};

enum class AudioEngineRecoveryResult
{
    NoChange,
    RecoveryStarted,
    RetryPending,
    Recovered,
    Failed
};

// Owns the device setup service, callback bridge, and processor-chain container.
// All lifecycle and topology methods must be called from a non-realtime thread.
class AudioEngine final
{
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Processors are non-owning: each processor must outlive the engine or be
    // removed in a future API before its object is destroyed.
    [[nodiscard]] bool addProcessor(AudioProcessor& processor) noexcept;

    [[nodiscard]] AudioEngineStartResult start(
        const AudioDeviceSelection& selection,
        const AudioDeviceConfig& config);

    // Starts with the operating-system default devices, without requiring a
    // device picker. The actual backend rate/buffer are adopted automatically.
    [[nodiscard]] AudioEngineStartResult startWithSystemDefaults(
        const AudioDeviceConfig& config = {});

    // Applies a user-selected device/buffer setup and updates recovery state.
    [[nodiscard]] AudioDeviceSetupResult applyConfiguration(
        const AudioDeviceSelection& selection,
        const AudioDeviceConfig& config);

    // Call from the message/control thread approximately every 500 ms.
    // Device errors are detected via the callback bridge; reconnect attempts
    // are bounded and always open/close devices off the realtime thread.
    [[nodiscard]] AudioEngineRecoveryResult serviceRecovery();

    void stop() noexcept;

    [[nodiscard]] AudioEngineState::Status getStatus() const noexcept
    {
        return state.getStatus();
    }

    [[nodiscard]] AudioEngineState::Error getLastError() const noexcept
    {
        return state.getLastError();
    }

    [[nodiscard]] bool isRunning() const noexcept { return state.isRunning(); }

    // Settings UI calls this on the message thread, never from the audio callback.
    [[nodiscard]] juce::AudioDeviceManager& getDeviceManager() noexcept
    {
        return deviceSetup.getDeviceManager();
    }
    [[nodiscard]] std::uint8_t getRecoveryAttempts() const noexcept
    {
        return recoveryPolicy.getAttempts();
    }

private:
    [[nodiscard]] AudioEngineStartResult startInternal(
        const AudioDeviceSelection& selection,
        const AudioDeviceConfig& config,
        bool useSystemDefaults);

    [[nodiscard]] AudioEngineRecoveryResult failRecovery(
        AudioEngineState::Error error) noexcept;

    AudioDeviceSetupService deviceSetup;
    AudioCallbackBridge callbackBridge;
    AudioProcessorChain processorChain;
    AudioEngineState state;
    AudioEngineRecoveryPolicy recoveryPolicy;
    AudioDeviceSelection activeSelection;
    AudioDeviceConfig activeConfig;
    bool hasActiveConfiguration = false;
    bool followsSystemDefaults = false;
};
} // namespace smax::audio
