#include "AudioEngine.h"

namespace smax::audio
{
AudioEngine::AudioEngine()
    : callbackBridge(deviceSetup.getDeviceManager())
{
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
    return startInternal(selection, config, false);
}

AudioEngineStartResult AudioEngine::startWithSystemDefaults(
    const AudioDeviceConfig& config)
{
    return startInternal({}, config, true);
}

AudioEngineStartResult AudioEngine::startInternal(
    const AudioDeviceSelection& selection,
    const AudioDeviceConfig& config,
    bool useSystemDefaults)
{
    if (!state.beginStart())
        return {AudioEngineState::Error::InternalError,
                "Audio engine cannot start from its current state."};

    activeSelection = selection;
    activeConfig = config;
    hasActiveConfiguration = true;
    followsSystemDefaults = useSystemDefaults;
    recoveryPolicy.reset();

    callbackBridge.attach();

    const auto setupResult = followsSystemDefaults
        ? deviceSetup.applySystemDefaults(activeSelection, activeConfig)
        : deviceSetup.apply(activeSelection, activeConfig);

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

AudioDeviceSetupResult AudioEngine::applyConfiguration(
    const AudioDeviceSelection& selection,
    const AudioDeviceConfig& config)
{
    if (state.getStatus() != AudioEngineState::Status::Running)
        return {AudioDeviceSetupResult::Error::DeviceOpenFailed,
                "Audio engine must be running before settings can be applied."};

    const auto result = deviceSetup.apply(selection, config);
    if (!result.succeeded()) return result;

    activeSelection = selection;
    activeConfig = config;
    hasActiveConfiguration = true;
    followsSystemDefaults = false;
    recoveryPolicy.reset();
    return {};
}

AudioEngineRecoveryResult AudioEngine::failRecovery(
    AudioEngineState::Error error) noexcept
{
    deviceSetup.close();
    callbackBridge.detach();
    (void) state.markFailed(error);
    return AudioEngineRecoveryResult::Failed;
}

AudioEngineRecoveryResult AudioEngine::serviceRecovery()
{
    if (!hasActiveConfiguration)
        return AudioEngineRecoveryResult::NoChange;

    if (callbackBridge.consumeDeviceError())
    {
        if (state.getStatus() == AudioEngineState::Status::Running)
        {
            (void) state.beginRecovery();
            deviceSetup.close();
            recoveryPolicy.reset();
            return AudioEngineRecoveryResult::RecoveryStarted;
        }

        if (state.getStatus() == AudioEngineState::Status::Recovering)
        {
            deviceSetup.close();
            if (!recoveryPolicy.hasAttemptsRemaining())
                return failRecovery(AudioEngineState::Error::DeviceLost);

            return AudioEngineRecoveryResult::RetryPending;
        }
    }

    if (state.getStatus() != AudioEngineState::Status::Recovering)
        return AudioEngineRecoveryResult::NoChange;

    if (!recoveryPolicy.beginAttempt())
        return failRecovery(AudioEngineState::Error::DeviceLost);

    const auto setupResult = followsSystemDefaults
        ? deviceSetup.applySystemDefaults(activeSelection, activeConfig)
        : deviceSetup.apply(activeSelection, activeConfig);

    if (!setupResult.succeeded())
    {
        deviceSetup.close();

        if (!recoveryPolicy.hasAttemptsRemaining())
        {
            const auto error = setupResult.error == AudioDeviceSetupResult::Error::DeviceOpenFailed
                ? AudioEngineState::Error::DeviceOpenFailed
                : AudioEngineState::Error::DeviceLost;
            return failRecovery(error);
        }

        return AudioEngineRecoveryResult::RetryPending;
    }

    if (callbackBridge.consumeDeviceError())
    {
        deviceSetup.close();

        if (!recoveryPolicy.hasAttemptsRemaining())
            return failRecovery(AudioEngineState::Error::DeviceLost);

        return AudioEngineRecoveryResult::RetryPending;
    }

    if (callbackBridge.getStartupStatus()
        == AudioCallbackBridge::StartupStatus::ProcessorPreparationFailed)
    {
        return failRecovery(AudioEngineState::Error::ProcessorPreparationFailed);
    }

    if (callbackBridge.getStartupStatus() != AudioCallbackBridge::StartupStatus::Ready
        || !deviceSetup.isOpen())
    {
        deviceSetup.close();

        if (!recoveryPolicy.hasAttemptsRemaining())
            return failRecovery(AudioEngineState::Error::DeviceOpenFailed);

        return AudioEngineRecoveryResult::RetryPending;
    }

    if (!state.markRunning())
        return failRecovery(AudioEngineState::Error::InternalError);

    recoveryPolicy.reset();
    return AudioEngineRecoveryResult::Recovered;
}

void AudioEngine::stop() noexcept
{
    if (state.getStatus() == AudioEngineState::Status::Stopped)
        return;

    deviceSetup.close();
    callbackBridge.detach();
    recoveryPolicy.reset();
    hasActiveConfiguration = false;
    followsSystemDefaults = false;
    state.stop();
}
} // namespace smax::audio
