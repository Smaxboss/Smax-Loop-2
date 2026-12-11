#ifdef NDEBUG
#undef NDEBUG
#endif

#include "../ProjectModel.h"
#include "../src/TransportEngine.h"
#include <cassert>

int main() {
    using namespace smax;

    ProjectModel project;
    assert(project.channels().size() == 3); // Compatibility with the current desktop UI.
    for (std::size_t i = project.channels().size(); i < ProjectModel::maxChannels; ++i)
        assert(project.addChannel("Extra " + std::to_string(i), ChannelType::AudioTrack) != 0);
    assert(project.addChannel("Overflow", ChannelType::AudioTrack) == 0);
    // The UI model has a stable upper bound matching the preallocated real-time engine.
    while (project.channels().size() > 3) {
        const auto lastIndex = project.channels().size() - 1;
        project.removeChannel(project.channelAt(lastIndex)->id);
    }

    const auto bass = project.addChannel("Bass", ChannelType::MidiInstrument);
    assert(project.channel(bass) != nullptr);
    const auto bassPattern = project.addPattern(bass, "Bass Pattern", 4);
    assert(bassPattern != 0);
    assert(project.pattern(bass, bassPattern) != nullptr);
    assert(project.setPatternLength(bass, 8));
    assert(!project.setPatternLength(bass, 0));

    const auto midiClip = project.addClip(bass, ClipType::MidiPattern, 0, 8, bassPattern);
    assert(midiClip != 0);
    const auto emptySlot = project.createEmptyLoopSlot(bass, 8, 4);
    assert(emptySlot != 0);
    assert(project.addClip(bass, ClipType::Audio, 0, 4) == 0);
    assert(project.addClip(bass, ClipType::MidiPattern, 0, 4, 999999) == 0);
    assert(project.removeClip(bass, emptySlot));
    assert(!project.removeClip(bass, emptySlot));

    // Arrangement editing primitives used by the BandLab/FL-style timeline.
    assert(project.moveClip(bass, midiClip, 3));
    assert(project.channel(bass)->clips.front().startBar == 3);
    assert(project.resizeClip(bass, midiClip, 6));
    assert(project.channel(bass)->clips.front().lengthBars == 6);
    const auto copiedClip = project.cloneClip(bass, midiClip, 12);
    assert(copiedClip != 0 && copiedClip != midiClip);
    assert(project.channel(bass)->clips.back().startBar == 12);
    assert(project.removeClip(bass, copiedClip));

    const auto clonedBass = project.cloneChannel(bass);
    assert(clonedBass != 0 && clonedBass != bass);
    assert(project.channels()[project.channelIndex(clonedBass)].name == "Bass Copy");
    const auto* clonedChannel = project.channel(clonedBass);
    assert(clonedChannel != nullptr && clonedChannel->patterns.size() == 1);
    assert(clonedChannel->patterns.front().id != bassPattern);
    assert(clonedChannel->clips.front().patternId == clonedChannel->patterns.front().id);
    assert(project.moveChannel(clonedBass, 0));
    assert(project.channelAt(0)->id == clonedBass);
    assert(project.moveChannel(clonedBass, 1));
    assert(project.channelAt(1)->id == clonedBass);
    assert(project.removeChannel(clonedBass));
    std::vector<ClipId> extraClips;
    for (std::size_t i = 1; i < ProjectModel::maxClipsPerChannel; ++i)
        extraClips.push_back(project.createEmptyLoopSlot(bass, static_cast<std::int64_t>(i * 4), 2));
    assert(extraClips.size() == ProjectModel::maxClipsPerChannel - 1);
    assert(project.createEmptyLoopSlot(bass, 100, 2) == 0);
    for (const auto id : extraClips) assert(project.removeClip(bass, id));

    ArrangementLoop loop{true, 2, 6, LoopRestartPolicy::RestartAllPatterns};
    TransportEngine transport;
    assert(transport.setLoop(loop));
    transport.play();
    assert(transport.positionTicks() == MusicalTimebase::barToTick(2));

    auto result = transport.advance(MusicalTimebase::barToTick(4));
    assert(result.looped);
    assert(result.tick == MusicalTimebase::barToTick(2));
    assert(transport.patternLocalTick(2) == 0);

    transport.seek(MusicalTimebase::barToTick(3));
    assert(transport.positionBar() == 3);
    transport.stop();
    assert(!transport.isPlaying());
    assert(transport.positionBar() == 2);

    assert(project.setArrangementLoop(2, 6));
    assert(project.arrangementLoop().restartPolicy == LoopRestartPolicy::RestartAllPatterns);
    assert(!project.setArrangementLoop(6, 2));
    assert(project.setTimeSignature(3, 4));
    assert(!project.setTimeSignature(4, 0));

    // 120 BPM, 48 kHz: four bars of 4/4 take exactly 384,000 frames.
    TransportEngine sampleClock;
    sampleClock.setTempo(120);
    sampleClock.play();
    for (int i = 0; i < 100; ++i) sampleClock.advanceFrames(3840, 48000.0);
    assert(sampleClock.positionTicks() == MusicalTimebase::barToTick(4));
    sampleClock.seek(0);
    sampleClock.setLoop(ArrangementLoop{true, 1, 3, LoopRestartPolicy::RestartAllPatterns});
    sampleClock.play();
    auto frameLoop = sampleClock.advanceFrames(384000, 48000.0);
    assert(frameLoop.looped);
    assert(frameLoop.tick == MusicalTimebase::barToTick(1));

    // Fractional tick phase remains accurate across irregular callback sizes.
    TransportEngine irregularClock;
    irregularClock.setTempo(137);
    irregularClock.play();
    int remainingFrames = 44100;
    while (remainingFrames > 0) {
        const int block = std::min(127, remainingFrames);
        irregularClock.advanceFrames(block, 44100.0);
        remainingFrames -= block;
    }
    const auto exactTicks = irregularClock.positionTicksExact();
    assert(exactTicks > 2191.999999L && exactTicks < 2192.000001L);
    assert(irregularClock.positionTicks() == 2192);

    // Pause must freeze the musical clock; resuming continues from the same tick.
    const auto pausedAt = sampleClock.positionTicks();
    sampleClock.pause();
    sampleClock.advanceFrames(48000, 48000.0);
    assert(sampleClock.positionTicks() == pausedAt);
    sampleClock.play();
    sampleClock.advanceFrames(48000, 48000.0);
    assert(sampleClock.positionTicks() > pausedAt);

    // Seeking outside an enabled loop returns to its start, not an invalid position.
    sampleClock.seek(MusicalTimebase::barToTick(9));
    assert(sampleClock.positionBar() == 1);

    return 0;
}
