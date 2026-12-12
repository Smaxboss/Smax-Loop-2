#include "audio/AudioDeviceConfig.h"
#include "audio/AudioDeviceSelection.h"
#include "audio/AudioEngineRecoveryPolicy.h"
#include "audio/AudioEngineState.h"
#include "audio/AudioProcessor.h"
#include "audio/AudioProcessorChain.h"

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
        std::cerr << "FAILED: " << message << '\\n';
        std::exit(EXIT_FAILURE);
    }
}

class TestProcessor final : public smax::audio::AudioProcessor
{
public:
    explicit TestProcessor(bool shouldPrepare = true) : prepareResult(shouldPrepare) {}

    bool prepare(const smax::audio::AudioProcessSpec&) override
    {
        ++prepareCalls;
        return prepareResult;
    }

    void process(const smax::audio::AudioBlockView&) noexcept override
    {
        ++processCalls;
    }

    void release() noexcept override { ++releaseCalls; }

    bool prepareResult = true;
    int prepareCalls = 0;
    int processCalls = 0;
    int releaseCalls = 0;
};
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
    expect(!processSpec.isValid(), "zero output channel count should be rejected");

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

    using EngineState = smax::audio::AudioEngineState;
    EngineState engineState;
    expect(engineState.getStatus() == EngineState::Status::Stopped,
           "engine should begin stopped");
    expect(!engineState.markRunning(),
           "engine must not enter running before startup begins");
    expect(engineState.beginStart(),
           "stopped engine should begin startup");
    expect(engineState.getStatus() == EngineState::Status::Starting,
           "startup should expose the starting state");
    expect(!engineState.beginStart(),
           "engine must reject duplicate startup");
    expect(engineState.markRunning() && engineState.isRunning(),
           "successful startup should enter running state");
    expect(engineState.beginRecovery(),
           "running engine should enter recovery after device loss");
    expect(engineState.getStatus() == EngineState::Status::Recovering
               && engineState.getLastError() == EngineState::Error::DeviceLost,
           "recovery should retain the device-loss reason");
    expect(engineState.markRunning() && engineState.getLastError() == EngineState::Error::None,
           "successful recovery should clear the previous error");
    expect(engineState.markFailed(EngineState::Error::ProcessorPreparationFailed),
           "running engine should be able to report processor preparation failure");
    expect(engineState.getStatus() == EngineState::Status::Failed
               && engineState.getLastError() == EngineState::Error::ProcessorPreparationFailed,
           "failed state should retain its cause");
    expect(!engineState.markFailed(EngineState::Error::None),
           "failure without an error reason should be rejected");
    expect(engineState.beginStart(),
           "failed engine should permit a fresh startup attempt");
    expect(engineState.getLastError() == EngineState::Error::None,
           "fresh startup should clear the previous error");
    engineState.stop();
    expect(engineState.getStatus() == EngineState::Status::Stopped
               && engineState.getLastError() == EngineState::Error::None,
           "stop should reset engine state and error");
    expect(!engineState.markFailed(EngineState::Error::DeviceOpenFailed),
           "stopped engine should not transition directly to failed");

    // Retry policy is bounded, deterministic, and resettable.
    smax::audio::AudioEngineRecoveryPolicy recoveryPolicy;
    expect(recoveryPolicy.getAttempts() == 0 && recoveryPolicy.hasAttemptsRemaining(),
           "recovery policy should begin with an unused retry budget");
    for (std::uint8_t attempt = 1;
         attempt <= smax::audio::AudioEngineRecoveryPolicy::maximumAttempts;
         ++attempt)
    {
        expect(recoveryPolicy.beginAttempt(), "recovery policy should allow each bounded attempt");
        expect(recoveryPolicy.getAttempts() == attempt,
               "recovery policy should count attempts exactly");
    }
    expect(!recoveryPolicy.hasAttemptsRemaining() && !recoveryPolicy.beginAttempt(),
           "recovery policy must reject attempts beyond its configured limit");
    recoveryPolicy.reset();
    expect(recoveryPolicy.getAttempts() == 0 && recoveryPolicy.hasAttemptsRemaining(),
           "recovery policy reset should restore the full retry budget");

    TestProcessor firstProcessor;
    TestProcessor secondProcessor;
    smax::audio::AudioProcessorChain chain;
    expect(chain.addProcessor(firstProcessor), "first processor should be accepted");
    expect(chain.addProcessor(secondProcessor), "second processor should be accepted");
    expect(!chain.addProcessor(firstProcessor), "duplicate processor should be rejected");
    expect(chain.getProcessorCount() == 2, "processor count should match additions");
    expect(chain.prepare(processDefaults), "chain should prepare all processors");
    expect(chain.isPrepared(), "chain should report prepared state");
    expect(!chain.addProcessor(firstProcessor), "prepared chain must reject topology changes");

    chain.process(validBlock);
    expect(firstProcessor.processCalls == 1 && secondProcessor.processCalls == 1,
           "each processor should receive the audio block once");
    chain.release();
    expect(!chain.isPrepared(), "chain should clear prepared state after release");
    expect(firstProcessor.releaseCalls == 1 && secondProcessor.releaseCalls == 1,
           "all prepared processors should be released");

    TestProcessor preparedProcessor;
    TestProcessor failingProcessor(false);
    smax::audio::AudioProcessorChain failingChain;
    expect(failingChain.addProcessor(preparedProcessor), "rollback test first processor should be added");
    expect(failingChain.addProcessor(failingProcessor), "rollback test failing processor should be added");
    expect(!failingChain.prepare(processDefaults), "chain preparation should fail when a processor fails");
    expect(preparedProcessor.releaseCalls == 1,
           "previously prepared processors should be released after a failure");
    expect(!failingChain.isPrepared(), "failed chain must remain unprepared");

    std::cout << "Audio foundation and engine lifecycle tests passed.\\n";
    return EXIT_SUCCESS;
}
