#include "audio/AudioDeviceConfig.h"
#include "audio/AudioDeviceSelection.h"
#include "audio/AudioEngineRecoveryPolicy.h"
#include "audio/AudioEngineState.h"
#include "audio/AudioProcessor.h"
#include "audio/AudioProcessorChain.h"
#include "audio/AudioPatternModel.h"
#include "audio/AudioPatternPlaybackProcessor.h"
#include "audio/TrackOneProcessor.h"
#include "audio/TrackAudioProcessor.h"
#include "transport/MusicalTimebase.h"
#include "transport/TransportClock.h"
#include "transport/ProjectTimelineSizing.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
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

    // Project sizing reserves four complete bars after content, but never after
    // a farther Loop Region endpoint.
    constexpr std::uint64_t samplesPerBar = 96000;
    constexpr std::uint64_t fourBars = samplesPerBar * 4;
    expect(smax::transport::calculateProjectLengthSamples(fourBars, samplesPerBar, 0, 0) == fourBars,
           "an empty project should retain the minimum four-bar timeline");
    expect(smax::transport::calculateProjectLengthSamples(
               fourBars, samplesPerBar, samplesPerBar * 10, 0) == samplesPerBar * 14,
           "content ending exactly at bar 10 should reserve four full bars after it");
    expect(smax::transport::calculateProjectLengthSamples(
               fourBars, samplesPerBar, samplesPerBar * 10 + 1, 0) == samplesPerBar * 15,
           "fractional-bar content tails should reserve four bars after the containing bar");
    expect(smax::transport::calculateProjectLengthSamples(
               fourBars, samplesPerBar, samplesPerBar * 10, samplesPerBar * 20) == samplesPerBar * 20,
           "a farther Loop Region should set the grid endpoint without another four-bar reserve");
    expect(smax::transport::calculateProjectLengthSamples(
               fourBars, samplesPerBar, samplesPerBar * 1200, 0) == samplesPerBar * 1000,
           "the complete project timeline must be capped at 1000 bars");
    smax::audio::ChunkedAudioBuffer chunkedAudio;
    expect(chunkedAudio.prepare(131072), "chunked recording storage should prepare a bounded block table");
    expect(chunkedAudio.ensureCapacity(70000), "chunked storage should lazily allocate only the required blocks");
    expect(chunkedAudio.write(65536, 0.25f, -0.25f), "chunked storage should write to a lazily allocated block");
    float chunkLeft = 0.0f, chunkRight = 0.0f;
    expect(chunkedAudio.read(65536, chunkLeft, chunkRight)
               && std::abs(chunkLeft - 0.25f) < 0.0001f
               && std::abs(chunkRight + 0.25f) < 0.0001f,
           "chunked storage should read recorded stereo samples back correctly");
    std::vector<float> copiedLeft, copiedRight;
    expect(chunkedAudio.copyAndRelease(65537, copiedLeft, copiedRight)
               && copiedLeft.size() == 65537 && copiedRight.size() == 65537
               && std::abs(copiedLeft[65536] - 0.25f) < 0.0001f,
           "completed chunked recordings should transfer to pattern memory and release recorder blocks");
    expect(!chunkedAudio.read(65536, chunkLeft, chunkRight),
           "recorder blocks should be released immediately after transfer to the Audio Pattern");

    // Audio Pattern clip model: independent takes, overlap, grouped editing,
    // snap, copy/paste, trim and silence extension.
    smax::audio::AudioPatternModel patternModel;
    auto sourceA = std::make_shared<smax::audio::AudioPatternSource>();
    sourceA->left.assign(48000, 0.25f);
    sourceA->right.assign(48000, 0.25f);
    sourceA->stereo = true;
    auto sourceB = std::make_shared<smax::audio::AudioPatternSource>();
    sourceB->left.assign(24000, 0.5f);
    sourceB->right.assign(24000, 0.5f);
    const auto patternA = patternModel.addRecording(sourceA, 0);
    const auto patternB = patternModel.addRecording(sourceB, 24000);
    expect(patternA != 0 && patternB != 0 && patternModel.clipCount() == 2,
           "each REC take should create a separate Audio Pattern clip");
    expect(patternModel.clipsAt(30000).size() == 2,
           "overlapping Audio Patterns should coexist on the same timeline");
    expect(patternModel.selectAt(30000) == patternB,
           "clicking an overlap should select the topmost clip");
    expect(patternModel.cycleOverlapSelection(30000) == patternA,
           "Tab-style overlap cycling should select the next underlying clip");
    expect(patternModel.select(patternA) && patternModel.select(patternB, true)
               && patternModel.selection().size() == 2,
           "Ctrl-click should toggle clips into a multi-selection");
    expect(patternModel.moveSelected(13000, 12000, true),
           "group move should succeed with grid snapping");
    expect(patternModel.find(patternA)->timelineStart == 12000
               && patternModel.find(patternB)->timelineStart == 36000,
           "snapped group move should preserve relative clip spacing");
    const auto pasted = patternModel.copySelected(96000);
    expect(pasted.size() == 2 && patternModel.clipCount() == 4,
           "copy/paste should duplicate every selected clip as independent instances");
    expect(patternModel.find(pasted[0])->timelineStart == 96000
               && patternModel.find(pasted[1])->timelineStart == 120000,
           "group paste should preserve relative spacing at the playhead");
    expect(patternModel.trimLeftSelected(12000, 12000, true),
           "group left trim should succeed");
    const auto* trimmed = patternModel.find(pasted[0]);
    expect(trimmed != nullptr && trimmed->sourceStart == 12000
               && trimmed->timelineStart == 108000,
           "left trim should move the clip edge and source read head together");
    expect(patternModel.trimRightSelected(24000, 12000, true),
           "right-edge extension should succeed");
    trimmed = patternModel.find(pasted[0]);
    expect(trimmed != nullptr && trimmed->visibleLength == 60000
               && trimmed->sourceIndexAt(trimmed->timelineStart + trimmed->audibleLength()) == std::nullopt,
           "right-edge extension should add silence instead of repeating source audio");
    expect(patternModel.trimRightSelected(-12000, 12000, true),
           "right-edge trim should shorten the visible clip");
    expect(patternModel.trimLeftSelected(-12000, 12000, true),
           "dragging the left edge back should restore previously trimmed source audio");
    trimmed = patternModel.find(pasted[0]);
    expect(trimmed != nullptr && trimmed->sourceStart == 0
               && trimmed->timelineStart == 96000 && trimmed->visibleLength == 60000,
           "restoring the left edge should reveal original audio without changing speed");
    patternModel.deleteSelected();
    expect(patternModel.clipCount() == 2 && patternModel.selection().empty(),
           "Delete should remove the selected pasted group without affecting originals");

    // Timeline edits preserve absolute clip positions beyond the current grid;
    // project sizing expands the visible arrangement instead of wrapping clips.
    smax::audio::AudioPatternModel boundedModel;
    boundedModel.setTimelineLength(1000);
    auto boundedSource = std::make_shared<smax::audio::AudioPatternSource>();
    boundedSource->left.assign(150, 0.2f);
    boundedSource->right.assign(150, 0.2f);
    const auto boundedId = boundedModel.addRecording(boundedSource, 800);
    expect(boundedModel.select(boundedId), "boundary test clip should be selectable");
    expect(boundedModel.moveSelected(100, 10, false),
           "moving a clip toward and beyond the project end should remain possible");
    expect(boundedModel.find(boundedId)->timelineStart == 900
               && boundedModel.find(boundedId)->timelineEnd() == 1050,
           "moving a clip past the current project end must preserve its absolute tail without wrapping");

    smax::audio::AudioPatternModel hardLimitedModel;
    hardLimitedModel.setTimelineLength(1000);
    hardLimitedModel.setMaximumTimelineLength(1000);
    auto hardLimitedSource = std::make_shared<smax::audio::AudioPatternSource>();
    hardLimitedSource->left.assign(100, 0.2f);
    hardLimitedSource->right.assign(100, 0.2f);
    const auto hardLimitedId = hardLimitedModel.addRecording(hardLimitedSource, 900);
    expect(hardLimitedModel.select(hardLimitedId), "hard-limit clip should be selectable");
    expect(!hardLimitedModel.moveSelected(1, 1, false)
               && hardLimitedModel.find(hardLimitedId)->timelineEnd() == 1000,
           "clip movement must stop at the hard 1000-bar project boundary");

    smax::audio::AudioPatternModel extendBoundedModel;
    extendBoundedModel.setTimelineLength(1000);
    auto extendSource = std::make_shared<smax::audio::AudioPatternSource>();
    extendSource->left.assign(100, 0.3f);
    extendSource->right.assign(100, 0.3f);
    const auto extendId = extendBoundedModel.addRecording(extendSource, 800);
    expect(extendBoundedModel.select(extendId), "extend boundary clip should be selectable");
    expect(extendBoundedModel.trimRightSelected(200, 10, false),
           "right edge should extend beyond the current project boundary");
    expect(extendBoundedModel.find(extendId)->timelineEnd() == 1100
               && extendBoundedModel.find(extendId)->visibleLength == 300,
           "right-edge silence extension must preserve the requested length beyond the old project end");

    smax::audio::AudioPatternModel wrappedModel;
    wrappedModel.setTimelineLength(1000);
    auto wrappedSource = std::make_shared<smax::audio::AudioPatternSource>();
    wrappedSource->left.assign(300, 0.2f);
    wrappedSource->right.assign(300, 0.2f);
    const auto wrappedId = wrappedModel.addRecording(wrappedSource, 900);
    expect(wrappedId != 0 && wrappedModel.clipsAt(50).empty()
               && wrappedModel.clipsAt(950).size() == 1
               && wrappedModel.selectAt(950) == wrappedId,
           "clips crossing the old project boundary must remain at their absolute timeline position");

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

    float outputLeft[512] {};
    float outputRight[512] {};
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


    // Musical timebase: sample/tick conversion and bar-beat-tick mapping.
    using smax::transport::BarBeatTick;
    using smax::transport::MusicalTimebase;
    using smax::transport::TimeSignature;

    MusicalTimebase timebase;
    expect(timebase.isValid(), "default musical timebase should be valid");
    expect(timebase.samplesToTicks(24000).value_or(0) == 960,
           "half a second at 120 BPM and 48 kHz should equal one quarter note");
    expect(timebase.ticksToSamples(960).value_or(0) == 24000,
           "one quarter note should map to half a second at 120 BPM and 48 kHz");

    const auto firstBeat = timebase.toBarBeatTick(0);
    expect(firstBeat.has_value() && firstBeat->bar == 1
               && firstBeat->beat == 1 && firstBeat->tick == 0,
           "tick zero should map to bar 1 beat 1 tick 0");

    const auto nextBar = timebase.toBarBeatTick(3840);
    expect(nextBar.has_value() && nextBar->bar == 2
               && nextBar->beat == 1 && nextBar->tick == 0,
           "four quarter notes should map to the start of bar 2 in 4/4");

    const auto secondBeat = timebase.fromBarBeatTick({1, 2, 0});
    expect(secondBeat.has_value() && *secondBeat == 960,
           "bar 1 beat 2 should map to 960 ticks in 4/4");
    const auto roundTrip = timebase.toBarBeatTick(*secondBeat);
    expect(roundTrip.has_value() && roundTrip->bar == 1
               && roundTrip->beat == 2 && roundTrip->tick == 0,
           "bar-beat-tick conversion should round trip");

    timebase.timeSignature = {3, 4};
    expect(timebase.timeSignature.ticksPerBar() == 2880,
           "3/4 meter should contain three quarter-note beats per bar");
    timebase.timeSignature = {6, 8};
    expect(timebase.timeSignature.ticksPerBeat() == 480
               && timebase.timeSignature.ticksPerBar() == 2880,
           "6/8 meter should use eighth-note beats");

    expect(!timebase.fromBarBeatTick({1, 7, 0}).has_value(),
           "beat outside the time signature should be rejected");
    expect(!timebase.fromBarBeatTick({1, 1, 480}).has_value(),
           "tick outside the beat should be rejected");

    timebase.timeSignature = {4, 3};
    expect(!timebase.isValid() && !timebase.samplesToTicks(0).has_value(),
           "unsupported time signature should invalidate conversions");
    timebase.timeSignature = {};
    timebase.tempoBpm = 0.0;
    expect(!timebase.isValid(), "zero tempo should be rejected");
    timebase.tempoBpm = 120.0;
    timebase.sampleRateHz = std::numeric_limits<double>::infinity();
    expect(!timebase.isValid(), "non-finite sample rate should be rejected");

    // Transport clock: commands take effect on audio-block boundaries.
    smax::transport::TransportClock transportClock;
    expect(!transportClock.getSnapshot().has_value(),
           "transport clock should not expose a position before preparation");
    expect(transportClock.prepare(processDefaults),
           "transport clock should prepare from the active audio specification");
    expect(transportClock.getMaximumProjectLengthSamples() == 96000ULL * 1000ULL,
           "transport should expose a 1000-bar project capacity at the active tempo");
    expect(transportClock.setLoopRegionSamples(0, 96000ULL * 1200ULL)
               && transportClock.getLoopEndSamples() == 96000ULL * 1000ULL,
           "Loop Region endpoints must be clamped to the 1000-bar project ceiling");
    expect(transportClock.clearLoopRegion(), "transport should clear the clamped Loop Region test setup");
    expect(transportClock.setProjectLengthSamples(transportClock.getMinimumProjectLengthSamples()),
           "transport should restore the minimum project length after the Loop Region clamp test");
    expect(transportClock.setTempoBpm(120.0),
           "transport tempo should be configurable while stopped");
    expect(!transportClock.setTempoBpm(0.0),
           "transport should reject an invalid tempo");
    expect(transportClock.startFromBeginning(),
           "transport should accept a start command after preparation");
    expect(!transportClock.isPlaying(),
           "queued start should not change state before the next audio block");
    AudioBlock transportBlock;
    transportBlock.numSamples = 24000;
    transportClock.process(transportBlock);
    auto transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 24000
               && transportSnapshot->tickPosition == 960
               && transportSnapshot->musicalPosition.bar == 1
               && transportSnapshot->musicalPosition.beat == 2,
           "transport clock should advance from audio samples using musical timebase");
    expect(!transportClock.setTempoBpm(90.0),
           "tempo changes should be rejected while transport is playing");
    expect(transportClock.pause(), "transport should accept pause");
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && !transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 0,
           "Play-toggle stop should return to the checkpoint captured at playback start");
    expect(transportClock.resume(), "transport should accept resume");
    transportBlock.numSamples = 12000;
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && transportSnapshot->isPlaying
               && transportSnapshot->blockStartPosition == 0
               && transportSnapshot->samplePosition == 12000
               && transportSnapshot->tickPosition == 480,
           "the next Play should restart from the stored initial checkpoint");
    expect(transportClock.stopAndReset(), "transport should accept stop and reset");
    transportBlock.numSamples = 64;
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && !transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 0
               && transportSnapshot->tickPosition == 0,
           "stop should reset transport to the beginning");

    // A user-selected seek position becomes the pause checkpoint. Playback
    // may advance, but pausing returns to that selected audition point.
    // This seek is one bar into the four-bar empty arrangement. Keep the
    // playback boundary at the arrangement end so the test exercises seek
    // handling rather than the separate one-bar playback-stop behavior.
    transportClock.setPlaybackEndSamples(transportClock.getProjectLengthSamples());
    expect(transportClock.setPositionSamples(96000),
           "transport should accept a seek while stopped");
    expect(transportClock.resume(),
           "transport should resume immediately from a newly selected checkpoint");
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && transportSnapshot->isPlaying
               && transportSnapshot->blockStartPosition == 96000
               && transportSnapshot->samplePosition == 96000 + static_cast<std::uint64_t>(transportBlock.numSamples),
           "Play should honor a ruler seek even when it arrives before the next audio block");
    expect(transportClock.pause(),
           "transport should accept pause after checkpoint playback");
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && !transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 96000,
           "pause should restore the user-selected seek checkpoint");
    expect(transportClock.stopAndReset(), "transport should reset after checkpoint test");
    transportClock.process(transportBlock);
    transportClock.setPlaybackEndSamples(transportClock.getSamplesPerBar());
    transportBlock.numSamples = static_cast<int>(transportClock.getSamplesPerBar());
    expect(transportClock.startFromBeginning(), "transport should restart for one-bar empty-project test");
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && !transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 0,
           "playback reaching its end should stop and return the playhead to Bar 1");
    transportClock.setPlaybackEndSamples(transportClock.getProjectLengthSamples());
    // Four-bar loop: at 120 BPM / 48 kHz, 4/4 x four bars is 384000 samples.
    expect(transportClock.getLoopLengthSamples() == 384000,
           "transport should calculate the exact four-bar loop length");
    expect(transportClock.startFromBeginning(), "transport should restart before loop test");
    transportBlock.numSamples = 384000;
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && !transportSnapshot->isPlaying
               && transportSnapshot->samplePosition == 0
               && transportSnapshot->musicalPosition.bar == 1
               && transportSnapshot->musicalPosition.beat == 1,
           "playback reaching the four-bar project end should stop and return to bar 1");
    expect(transportClock.stopAndReset(), "transport should stop after loop test");
    transportBlock.numSamples = 64;
    transportClock.process(transportBlock);

    // A custom ruler loop must seek to its start and wrap only at its end.
    expect(transportClock.setLoopRegionSamples(96000, 192000),
           "transport should accept a valid custom loop region");
    expect(transportClock.setPositionSamples(96000),
           "transport should seek to the custom loop start");
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && transportSnapshot->samplePosition == 96000,
           "custom loop selection should place the playhead at its start");
    expect(transportClock.resume(), "transport should resume inside the custom loop");
    transportBlock.numSamples = 120000;
    transportClock.process(transportBlock);
    transportSnapshot = transportClock.getSnapshot();
    expect(transportSnapshot.has_value() && transportSnapshot->samplePosition == 120000
               && transportSnapshot->blockStartPosition == 96000,
           "custom loop playback should wrap at the selected end and expose the exact block start");
    expect(transportClock.stopAndReset(), "transport should stop after custom loop test");
    transportBlock.numSamples = 64;
    transportClock.process(transportBlock);
    expect(transportClock.clearLoopRegion(), "transport should clear the custom loop");

    // The arrangement timeline grows independently of the optional Loop Region.
    expect(transportClock.setProjectLengthSamples(768000)
               && transportClock.getProjectLengthSamples() == 768000,
           "project length should expand independently beyond the default four bars");
    transportClock.setPlaybackEndSamples(768000);
    expect(transportClock.setLoopRegionSamples(900000, 960000)
               && transportClock.getProjectLengthSamples() == 960000,
           "a Loop Region beyond the current project should extend the timeline to its endpoint");
    expect(transportClock.clearLoopRegion(), "transport should clear the extended Loop Region");
    expect(transportClock.setProjectLengthSamples(768000)
               && transportClock.getProjectLengthSamples() == 768000,
           "project length should shrink again after the Loop Region is cleared");
    expect(transportClock.startFromBeginning(), "transport should start in an expanded project");
    transportBlock.numSamples = 384000;
    transportClock.process(transportBlock);
    expect(transportClock.getSnapshot()->samplePosition == 384000,
           "transport must continue past the original four-bar minimum when the project is longer");
    expect(transportClock.stopAndReset(), "transport should stop after expanded timeline test");
    transportBlock.numSamples = 64;
    transportClock.process(transportBlock);

    // Audio Pattern playback sums overlaps without an automatic limiter.
    smax::audio::AudioPatternModel playbackModel;
    auto loudSourceA = std::make_shared<smax::audio::AudioPatternSource>();
    loudSourceA->left.assign(128, 0.75f);
    loudSourceA->right.assign(128, 0.75f);
    loudSourceA->stereo = true;
    auto loudSourceB = std::make_shared<smax::audio::AudioPatternSource>(*loudSourceA);
    expect(playbackModel.addRecording(loudSourceA, 0) != 0
               && playbackModel.addRecording(loudSourceB, 0) != 0,
           "overlap playback test should create two clips at the same timeline position");
    smax::audio::AudioPatternPlaybackProcessor patternPlayback(transportClock);
    expect(patternPlayback.prepare(processDefaults),
           "Audio Pattern playback processor should prepare");
    patternPlayback.setPatterns(playbackModel);
    patternPlayback.setVolumeDb(0.0f);
    patternPlayback.setPan(0.0f);
    std::fill(outputLeft, outputLeft + 128, 0.0f);
    std::fill(outputRight, outputRight + 128, 0.0f);
    float* patternOutputs[] { outputLeft, outputRight };
    AudioBlock patternBlock;
    patternBlock.outputChannels = patternOutputs;
    patternBlock.numOutputChannels = 2;
    patternBlock.numSamples = 128;
    expect(transportClock.setPositionSamples(0) && transportClock.resume(),
           "transport should start at the Audio Pattern overlap position");
    transportClock.process(patternBlock);
    patternPlayback.process(patternBlock);
    expect(std::abs(outputLeft[0] - 1.5f) < 0.0001f
               && std::abs(outputRight[0] - 1.5f) < 0.0001f,
           "overlapping Audio Patterns should sum without an automatic limiter");
    expect(transportClock.stopAndReset(), "transport should stop after Audio Pattern playback test");
    transportClock.process(patternBlock);

    patternPlayback.setMuted(true);
    std::fill(outputLeft, outputLeft + 128, 0.0f);
    std::fill(outputRight, outputRight + 128, 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for pattern mute test");
    transportClock.process(patternBlock);
    patternPlayback.process(patternBlock);
    expect(std::abs(outputLeft[0]) < 0.0001f && std::abs(outputRight[0]) < 0.0001f,
           "Track 1 mute should silence all Audio Pattern clips");
    expect(transportClock.stopAndReset(), "transport should stop after pattern mute test");
    transportClock.process(patternBlock);

    patternPlayback.setMuted(false);
    patternPlayback.setPan(1.0f);
    std::fill(outputLeft, outputLeft + 128, 0.0f);
    std::fill(outputRight, outputRight + 128, 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for pattern pan test");
    transportClock.process(patternBlock);
    patternPlayback.process(patternBlock);
    expect(std::abs(outputLeft[0]) < 0.0001f
               && std::abs(outputRight[0] - 1.5f) < 0.0001f,
           "Track 1 pan should affect the mixed Audio Pattern output");
    expect(transportClock.stopAndReset(), "transport should stop after pattern pan test");
    transportClock.process(patternBlock);

    patternPlayback.setPan(0.0f);
    patternPlayback.setVolumeDb(6.0206f);
    std::fill(outputLeft, outputLeft + 128, 0.0f);
    std::fill(outputRight, outputRight + 128, 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for pattern volume test");
    transportClock.process(patternBlock);
    patternPlayback.process(patternBlock);
    expect(std::abs(outputLeft[0] - 3.0f) < 0.001f
               && std::abs(outputRight[0] - 3.0f) < 0.001f,
           "Track 1 dB volume should affect the mixed Audio Pattern output");
    expect(transportClock.stopAndReset(), "transport should stop after pattern volume test");
    transportClock.process(patternBlock);

    auto wrapPlaybackSource = std::make_shared<smax::audio::AudioPatternSource>();
    wrapPlaybackSource->left.assign(300, 0.2f);
    wrapPlaybackSource->right.assign(300, 0.2f);
    wrapPlaybackSource->stereo = true;
    smax::audio::AudioPatternModel wrapPlaybackModel;
    wrapPlaybackModel.addRecording(wrapPlaybackSource, transportClock.getLoopLengthSamples() - 64);
    patternPlayback.setVolumeDb(0.0f);
    patternPlayback.setPatterns(wrapPlaybackModel);
    std::fill(outputLeft, outputLeft + 128, 0.0f);
    std::fill(outputRight, outputRight + 128, 0.0f);
    const auto wrapClipStart = transportClock.getProjectLengthSamples() - 64;
    // The app extends playbackEnd to the furthest audible clip. Mirror that
    // runtime setup here so the transport does not stop at the old boundary
    // before the final samples of this deliberately overhanging clip play.
    transportClock.setPlaybackEndSamples(wrapClipStart + 300);
    expect(transportClock.setPositionSamples(wrapClipStart) && transportClock.resume(),
           "transport should seek to a clip that crosses the former project boundary");
    transportClock.process(patternBlock);
    patternPlayback.process(patternBlock);
    expect(std::abs(outputLeft[0] - 0.2f) < 0.0001f
               && std::abs(outputRight[0] - 0.2f) < 0.0001f
               && std::abs(outputLeft[100] - 0.2f) < 0.0001f,
           "a clip crossing the former project boundary should play continuously at its absolute position");
    expect(transportClock.stopAndReset(), "transport should stop after wrapped Audio Pattern test");
    transportClock.process(patternBlock);
    patternPlayback.release();

    // Track 1 stereo take: capture exactly one four-bar pass from a selected playhead.
    // both independent channels without collapsing the stereo image.
    smax::audio::TrackOneProcessor trackOne(transportClock);
    expect(trackOne.prepare(processDefaults), "Track 1 should prepare its four-bar buffers");
    std::vector<float> inputLeft(512, 0.25f);
    std::vector<float> inputRight(512, 0.50f);
    const float* stereoInputs[] { inputLeft.data(), inputRight.data() };
    AudioBlock trackBlock;
    trackBlock.inputChannels = stereoInputs;
    trackBlock.numInputChannels = 2;
    trackBlock.outputChannels = outputs;
    trackBlock.numOutputChannels = 2;
    trackBlock.numSamples = 512;

    // Previously recorded Audio Patterns must keep playing while a new take
    // is being captured by the Track 1 recorder.
    expect(patternPlayback.prepare(processDefaults),
           "Audio Pattern playback should re-prepare before recording-overlap test");
    patternPlayback.setPatterns(playbackModel);
    trackOne.armRecording();
    expect(transportClock.startFromBeginning(),
           "transport should start while a new Audio Pattern is being recorded");
    std::fill(outputLeft, outputLeft + 512, 0.0f);
    std::fill(outputRight, outputRight + 512, 0.0f);
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    patternPlayback.process(trackBlock);
    expect(trackOne.isRecording()
               && std::abs(outputLeft[0] - 1.5f) < 0.0001f
               && std::abs(outputRight[0] - 1.5f) < 0.0001f,
           "existing Audio Patterns should continue playing during a new recording");
    trackOne.cancelRecording();
    expect(transportClock.stopAndReset(),
           "transport should stop after recording-overlap test");
    transportClock.process(trackBlock);
    patternPlayback.release();

    // The hi-hat metronome must be audible during playback and independently switchable.
    trackOne.setMetronomeEnabled(true);
    expect(transportClock.startFromBeginning(), "transport should start for metronome test");
    std::fill(outputLeft, outputLeft + 512, 0.0f);
    std::fill(outputRight, outputRight + 512, 0.0f);
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(outputLeft[0]) > 0.0001f,
           "enabled metronome should add a hi-hat tick to the output");
    expect(transportClock.stopAndReset(), "transport should stop after metronome-on test");
    transportClock.process(trackBlock);
    trackOne.setMetronomeEnabled(false);
    expect(transportClock.startFromBeginning(), "transport should start for metronome-off test");
    std::fill(outputLeft, outputLeft + 512, 0.0f);
    std::fill(outputRight, outputRight + 512, 0.0f);
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(outputLeft[0]) < 0.0001f,
           "disabled metronome should remain silent during normal playback");
    expect(transportClock.stopAndReset(), "transport should stop after metronome-off test");
    transportClock.process(trackBlock);
    trackOne.setMetronomeEnabled(true);

    trackOne.setMetronomeEnabled(false);
    trackOne.armRecording(true);
    expect(trackOne.isCountInActive(), "REC should arm a one-bar count-in when enabled");
    std::fill(outputLeft, outputLeft + 512, 0.0f);
    std::fill(outputRight, outputRight + 512, 0.0f);
    for (int block = 0; block < 188; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
    }
    expect(std::abs(outputLeft[0]) > 0.0001f,
           "count-in should keep ticking even when the normal metronome is disabled");
    expect(!trackOne.isCountInActive() && trackOne.isRecording(),
           "one-bar count-in should finish and arm recording");
    expect(!transportClock.isPlaying(), "transport should remain stopped until the next audio block");
    transportClock.process(trackBlock);
    expect(transportClock.isPlaying(), "transport should start after count-in completes");
    trackOne.cancelRecording();
    expect(!trackOne.isRecording() && !trackOne.isCountInActive(),
           "Stop cancellation should clear an active take and count-in");
    trackOne.setMetronomeEnabled(false);

    expect(transportClock.stopAndReset(), "transport should reset before selected-position capture");
    transportClock.process(trackBlock);
    expect(transportClock.setPositionSamples(96000), "Track 1 should accept a selected recording start");
    transportClock.process(trackBlock);
    trackOne.armRecording();
    expect(transportClock.resume(), "transport should start Track 1 capture from the selected position");
    for (int block = 0; block < 749; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
        trackOne.ensureRecordingCapacityAhead();
    }
    trackOne.requestStopRecording();
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(trackOne.hasClip() && !trackOne.isRecording() && trackOne.isStereoClip(),
           "stereo recording should finish after exactly four bars");
    expect(transportClock.getSnapshot()->samplePosition == 480000,
           "a four-bar take should finish while the longer project timeline continues forward");

    expect(transportClock.setPositionSamples(96000), "Track 1 playback should seek to the recorded start");
    transportClock.process(trackBlock);
    expect(transportClock.resume(), "transport should restart for Track 1 playback");
    transportClock.process(trackBlock);
    std::vector<float> playbackLeft(512, 0.0f);
    std::vector<float> playbackRight(512, 0.0f);
    float* playbackOutputs[] { playbackLeft.data(), playbackRight.data() };
    trackBlock.outputChannels = playbackOutputs;
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0] - 0.25f) < 0.0001f
               && std::abs(playbackRight[0] - 0.50f) < 0.0001f,
           "stereo playback should preserve independent left and right channel audio");
    expect(trackOne.getWaveformLevel(0) > 0.0f,
           "recorded audio should populate the visible waveform data");

    // Volume must apply gain in dB to the actual audio output.
    trackOne.setVolumeDb(6.0206f);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for volume test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0] - 0.50f) < 0.001f
               && std::abs(playbackRight[0] - 1.00f) < 0.001f,
           "Track 1 volume should apply the requested dB gain");
    trackOne.setVolumeDb(-50.0f);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for -50 dB volume test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    const float minus50Gain = std::pow(10.0f, -50.0f / 20.0f);
    expect(std::abs(playbackLeft[0] - 0.25f * minus50Gain) < 0.00001f,
           "-50 dB should remain a finite, very quiet signal rather than mute");

    trackOne.setVolumeDb(-51.0f);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for -inf volume test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0]) < 0.000001f
               && std::abs(playbackRight[0]) < 0.000001f,
           "the dedicated -inf detent should produce digital silence");
    trackOne.setVolumeDb(0.0f);

    // Stereo balance pan: positive/up moves right; negative/down moves left.
    trackOne.setPan(1.0f);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for right-pan test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0]) < 0.0001f
               && std::abs(playbackRight[0] - 0.50f) < 0.0001f,
           "full-right pan should retain right audio and attenuate left audio");
    trackOne.setPan(-1.0f);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for left-pan test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0] - 0.25f) < 0.0001f
               && std::abs(playbackRight[0]) < 0.0001f,
           "full-left pan should retain left audio and attenuate right audio");
    trackOne.setPan(0.0f);

    // Mute must silence output, not merely update a UI state.
    trackOne.setMuted(true);
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for mute test");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0]) < 0.0001f
               && std::abs(playbackRight[0]) < 0.0001f,
           "muted Track 1 should produce silence");
    trackOne.setMuted(false);

    // Pressing REC again must replace the prior take with the new input.
    std::fill(inputLeft.begin(), inputLeft.end(), 0.10f);
    std::fill(inputRight.begin(), inputRight.end(), 0.20f);
    trackOne.armRecording();
    expect(!trackOne.hasClip(), "arming REC should clear the previous take");
    expect(transportClock.startFromBeginning(), "transport should restart for replacement take");
    for (int block = 0; block < 749; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
        trackOne.ensureRecordingCapacityAhead();
    }
    trackOne.requestStopRecording();
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(trackOne.hasClip() && !trackOne.isRecording(),
           "replacement take should finish when REC is explicitly stopped");
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart to verify replacement take");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(std::abs(playbackLeft[0] - 0.10f) < 0.0001f
               && std::abs(playbackRight[0] - 0.20f) < 0.0001f,
           "second REC should replace the old take rather than layer over it");

    // Mono input remains supported and is duplicated to both output channels.
    trackOne.release();
    expect(trackOne.prepare(processDefaults), "Track 1 should re-prepare for mono compatibility test");
    trackBlock.numInputChannels = 1;
    trackBlock.inputChannels = stereoInputs;
    std::fill(inputLeft.begin(), inputLeft.end(), 0.30f);
    trackOne.armRecording();
    expect(transportClock.startFromBeginning(), "transport should restart for mono capture");
    for (int block = 0; block < 749; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
        trackOne.ensureRecordingCapacityAhead();
    }
    trackOne.requestStopRecording();
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(trackOne.hasClip() && !trackOne.isStereoClip(),
           "single-channel microphone recording should remain a mono clip");
    std::fill(playbackLeft.begin(), playbackLeft.end(), 0.0f);
    std::fill(playbackRight.begin(), playbackRight.end(), 0.0f);
    expect(transportClock.startFromBeginning(), "transport should restart for mono playback");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    const float monoExpected = 0.30f * std::sqrt(0.5f);
    expect(std::abs(playbackLeft[0] - monoExpected) < 0.001f
               && std::abs(playbackRight[0] - monoExpected) < 0.001f,
           "mono playback should feed both channels with centered constant-power pan");

    // A custom Loop Region records exactly one pass, then leaves playback running.
    expect(transportClock.stopAndReset(), "transport should stop before custom-loop capture");
    transportClock.process(transportBlock);
    expect(transportClock.setLoopRegionSamples(48000, 96000),
           "transport should accept a one-bar custom recording loop");
    expect(transportClock.setPositionSamples(48000),
           "custom-loop recording should seek to the loop start");
    transportClock.process(transportBlock);
    trackOne.armRecording();
    expect(transportClock.resume(), "custom-loop recording should start playback");
    for (int block = 0; block < 94; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
    }
    expect(trackOne.hasClip() && !trackOne.isRecording()
               && trackOne.getClipLengthSamples() == 48000
               && trackOne.getClipStartPositionSamples() == 48000,
           "REC in Loop Mode should capture exactly the selected loop region once");
    expect(transportClock.isPlaying(),
           "playback should continue looping after the one-pass recording completes");
    expect(transportClock.stopAndReset(), "transport should stop after custom-loop capture");
    transportClock.process(transportBlock);
    expect(transportClock.clearLoopRegion(), "transport should clear custom loop after capture test");

    // NEXT LOOP must remain armed through the current pass, then capture from
    // the next custom-loop boundary without recording the lead-in section.
    expect(transportClock.setLoopRegionSamples(48000, 48512),
           "transport should accept a short loop for next-loop REC test");
    expect(transportClock.setPositionSamples(48064),
           "next-loop REC test should seek inside the loop before arming");
    expect(transportClock.resume(),
           "next-loop REC test should start transport before arming");
    transportClock.process(trackBlock);
    trackBlock.numSamples = 64;
    expect(transportClock.isPlaying(), "transport should still be playing before NEXT LOOP arm");
    trackOne.armRecordingNextLoop();
    expect(trackOne.isWaitingForLoopBoundary() && trackOne.isRecording(),
           "NEXT LOOP should expose an armed state while waiting for the next boundary");
    for (int block = 0; block < 7; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
    }
    expect(trackOne.isWaitingForLoopBoundary(),
           "NEXT LOOP should not start recording before the next loop boundary");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(!trackOne.isWaitingForLoopBoundary() && trackOne.isRecording(),
           "NEXT LOOP should begin recording exactly at the next loop boundary");
    for (int block = 0; block < 8; ++block)
    {
        transportClock.process(trackBlock);
        trackOne.process(trackBlock);
    }
    expect(trackOne.hasClip() && !trackOne.isRecording()
               && trackOne.getClipLengthSamples() == 512
               && trackOne.getClipStartPositionSamples() == 48000,
           "NEXT LOOP should capture exactly one complete loop pass");

    // A second reusable track processor must own an independent recording buffer
    // and leave the original Track 1 take untouched.
    expect(transportClock.stopAndReset(), "transport should stop before independent Track 2 test");
    transportClock.process(transportBlock);
    expect(transportClock.clearLoopRegion(), "transport should clear the short loop before Track 2 test");
    trackBlock.numSamples = 512;
    std::fill(inputLeft.begin(), inputLeft.end(), 0.42f);
    smax::audio::TrackAudioProcessor trackTwo(transportClock);
    expect(trackTwo.prepare(processDefaults), "Track 2 processor should prepare independently");
    const auto trackOneGenerationBeforeTrackTwo = trackOne.getCompletedTakeGeneration();
    trackTwo.armRecording();
    expect(transportClock.startFromBeginning(), "transport should start for independent Track 2 capture");
    for (int block = 0; block < 749; ++block)
    {
        transportClock.process(trackBlock);
        trackTwo.process(trackBlock);
        trackTwo.ensureRecordingCapacityAhead();
    }
    trackTwo.requestStopRecording();
    transportClock.process(trackBlock);
    trackTwo.process(trackBlock);
    std::vector<float> trackTwoLeft, trackTwoRight;
    expect(trackTwo.hasClip() && trackTwo.copyClipSamples(trackTwoLeft, trackTwoRight),
           "Track 2 should retain its own completed audio take");
    expect(!trackTwoLeft.empty() && std::abs(trackTwoLeft.front() - 0.42f) < 0.001f,
           "Track 2 recording should contain its own input audio");
    expect(trackOne.hasClip()
               && trackOne.getCompletedTakeGeneration() == trackOneGenerationBeforeTrackTwo,
           "recording Track 2 must not overwrite or mutate Track 1's take");
    trackTwo.setVolumeDb(-12.0f);
    expect(trackTwo.getVolumeDb() == -12.0f && trackOne.getVolumeDb() == 0.0f,
           "Track 2 volume state must be independent from Track 1");
    trackTwo.release();

    // Reaching the absolute 1000-bar boundary must finish the final audio
    // block, preserve it as a completed take, and leave transport at bar 1.
    expect(transportClock.clearLoopRegion(),
           "timeline-limit recording test should not inherit a custom loop");
    expect(transportClock.stopAndReset(),
           "transport should reset before the 1000-bar boundary test");
    transportClock.process(trackBlock);
    const auto maximumTimelineSamples = transportClock.getMaximumProjectLengthSamples();
    expect(maximumTimelineSamples > 512
               && transportClock.setProjectLengthSamples(maximumTimelineSamples),
           "project timeline should expose its complete 1000-bar limit");
    transportClock.setPlaybackEndSamples(maximumTimelineSamples);
    expect(transportClock.setPositionSamples(maximumTimelineSamples - 512),
           "transport should seek to the final audio block before bar 1000");
    transportClock.process(trackBlock);
    trackOne.armRecording();
    expect(transportClock.resume(),
           "recording should start from the final block of the 1000-bar timeline");
    transportClock.process(trackBlock);
    trackOne.process(trackBlock);
    expect(!transportClock.isPlaying()
               && transportClock.getSnapshot()->samplePosition == 0,
           "transport should stop and return the playhead to bar 1 at the timeline limit");
    expect(trackOne.isRecordingCapacityExceeded()
               && !trackOne.isRecording() && trackOne.hasClip()
               && trackOne.getClipStartPositionSamples() == maximumTimelineSamples - 512
               && trackOne.getClipLengthSamples() == 512,
           "the final recorded block must be finalized and retained at the 1000-bar boundary");
    std::vector<float> finalTakeLeft, finalTakeRight;
    expect(trackOne.copyClipSamples(finalTakeLeft, finalTakeRight)
               && finalTakeLeft.size() == 512 && finalTakeRight.size() == 512
               && std::abs(finalTakeLeft.front() - 0.42f) < 0.001f,
           "the final 1000-bar take must remain readable after transport stops");

    trackOne.release();
    (void) transportClock.stopAndReset();
    transportClock.process(transportBlock);
    transportClock.release();

    std::cout << "Audio foundation and engine lifecycle tests passed.\\n";
    return EXIT_SUCCESS;
}
