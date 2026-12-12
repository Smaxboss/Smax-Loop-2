#pragma once

#include "AudioCallbackBridge.h"
#include "AudioDeviceConfig.h"
#include "AudioDeviceSelection.h"
#include "AudioDeviceSetupService.h"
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

    // Call periodically from the control/message thread. Returns true when a
    // device error was consumed and the engine was safely moved to Failed.
    [[nodiscard]] bool servicePendingDeviceError();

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

private:
    AudioDeviceSetupService deviceSetup;
    AudioCallbackBridge callbackBridge;
    AudioProcessorChain processorChain;
    AudioEngineState state;
};
} // namespace smax::audio
