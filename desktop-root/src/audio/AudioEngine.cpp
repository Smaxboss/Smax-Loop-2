#include "AudioEngine.h"

namespace smax::audio
{
AudioEngine::AudioEngine()
    : callbackBridge(deviceSetup.getDeviceManager())
{
    // The engine owns the chain container; processors remain caller-owned.
    (void) callbackBridge.setProcessorChain(&processorChain);
}

AudioEngine::~AudioEngine()
{
    stop();
}

bool AudioEngine::addProcessor(AudioProcessor& processor) noexcept
{
    if (state.getStatus() != AudioEngineState::Status::Stopped
        && state.getStatus() != AudioEngineState::Status::Failed)
        return false;

    return processorChain.addProcessor(processor);
}

AudioEngineStartResult AudioEngine::start(
    const AudioDeviceSelection& selection,
    const AudioDeviceConfig& config)
{
    if (!state.beginStart())
        return {AudioEngineState::Error::InternalError,
                "Audio engine cannot start from its current state."};

    callbackBridge.attach();

    const auto setupResult = deviceSetup.apply(selection, config);
    if (!setupResult.succeeded())
    {
        deviceSetup.close();
        callbackBridge.detach();

        const auto error = setupResult.error == AudioDeviceSetupResult::Error::DeviceOpenFailed
            ? AudioEngineState::Error::DeviceOpenFailed
            : AudioEngineState::Error::InternalError;

        (void) state.markFailed(error);
        return {error, setupResult.message};
    }

    if (callbackBridge.consumeDeviceError())
    {
        deviceSetup.close();
        callbackBridge.detach();

        const auto error = AudioEngineState::Error::DeviceLost;
        (void) state.markFailed(error);
        return {error, "The audio device reported an error during startup."};
    }

    if (callbackBridge.getStartupStatus()
        == AudioCallbackBridge::StartupStatus::ProcessorPreparationFailed)
    {
        // Device closure and callback detachment are deliberately performed
        // here on the control thread, never from the realtime callback.
        deviceSetup.close();
        callbackBridge.detach();

        const auto error = AudioEngineState::Error::ProcessorPreparationFailed;
        (void) state.markFailed(error);
        return {error, "An audio processor failed to prepare; the engine was stopped safely."};
    }

    if (callbackBridge.getStartupStatus() != AudioCallbackBridge::StartupStatus::Ready
        || !deviceSetup.isOpen())
    {
        deviceSetup.close();
        callbackBridge.detach();

        const auto error = AudioEngineState::Error::DeviceOpenFailed;
        (void) state.markFailed(error);
        return {error, "The audio device did not enter the ready state."};
    }

    if (!state.markRunning())
    {
        deviceSetup.close();
        callbackBridge.detach();

        const auto error = AudioEngineState::Error::InternalError;
        (void) state.markFailed(error);
        return {error, "Audio engine lifecycle transition failed after device startup."};
    }

    return {};
}

bool AudioEngine::servicePendingDeviceError()
{
    if (!callbackBridge.consumeDeviceError())
        return false;

    if (state.getStatus() != AudioEngineState::Status::Running)
        return false;

    // Device shutdown and processor release happen on this control thread.
    (void) state.beginRecovery();
    deviceSetup.close();
    callbackBridge.detach();
    (void) state.markFailed(AudioEngineState::Error::DeviceLost);
    return true;
}

void AudioEngine::stop() noexcept
{
    if (state.getStatus() == AudioEngineState::Status::Stopped)
        return;

    // Closing the device notifies the bridge and releases prepared processors.
    deviceSetup.close();
    callbackBridge.detach();
    state.stop();
}
} // namespace smax::audio
