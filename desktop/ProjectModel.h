#pragma once

// Smax Loop project model — UI-independent foundation for the Arrangement rewrite.
// Keep this layer free of JUCE and platform APIs so it can be tested independently.
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace smax {

using ChannelId = std::uint64_t;
using PatternId = std::uint64_t;
using ClipId = std::uint64_t;

enum class ChannelType { MidiInstrument, Sampler, AudioTrack };
enum class ClipType { MidiPattern, Audio, EmptyLoopSlot };
enum class LoopRestartPolicy { RestartAllPatterns };

struct MidiEvent {
    std::int64_t startTick{0};
    std::int64_t lengthTicks{240};
    int note{60};
    float velocity{0.8f};
    int padIndex{-1}; // -1 = pitched MIDI note; 0..7 = Sampler pad trigger.
};

struct Pattern {
    PatternId id{0};
    std::string name{"Pattern"};
    int lengthBars{4};
    std::vector<MidiEvent> events;
};

struct ArrangementClip {
    ClipId id{0};
    ClipType type{ClipType::MidiPattern};
    std::int64_t startBar{0};
    int lengthBars{4};
    PatternId patternId{0}; // Zero for audio clips and empty slots.
    std::string assetKey;    // Project-relative asset key; never an absolute machine path.
};

struct MixerRoute {
    int insertId{0}; // 0 is Master; positive IDs identify channel inserts.
};

struct Channel {
    ChannelId id{0};
    std::string name;
    ChannelType type{ChannelType::AudioTrack};
    int patternLengthBars{4};
    MixerRoute mixer;
    bool muted{false};
    std::vector<Pattern> patterns;
    std::vector<ArrangementClip> clips;
};

struct ArrangementLoop {
    bool enabled{false};
    std::int64_t startBar{0};
    std::int64_t endBarExclusive{4};
    LoopRestartPolicy restartPolicy{LoopRestartPolicy::RestartAllPatterns};

    bool isValid() const noexcept {
        return startBar >= 0 && endBarExclusive > startBar;
    }
    std::int64_t lengthBars() const noexcept {
        return isValid() ? endBarExclusive - startBar : 0;
    }
};

struct ProjectSettings {
    int tempoBpm{120};
    int timeSignatureNumerator{4};
    int timeSignatureDenominator{4};
    int recordingLengthBars{2};
};

class MusicalTimebase {
public:
    static constexpr std::int64_t ticksPerQuarter = 960;

    static std::int64_t ticksPerBar(int numerator, int denominator) noexcept {
        if (numerator <= 0 || denominator <= 0) return 0;
        return ticksPerQuarter * numerator * 4 / denominator;
    }

    static std::int64_t barToTick(std::int64_t bar, int numerator = 4,
                                  int denominator = 4) noexcept {
        return std::max<std::int64_t>(0, bar) * ticksPerBar(numerator, denominator);
    }

    // Converts a project tick into the local tick position of a repeating pattern.
    // The transport supplies a tick that has already been restarted at the global loop
    // boundary, so every channel naturally restarts together on each Arrangement loop.
    static std::int64_t patternLocalTick(std::int64_t projectTick,
                                         int patternLengthBars,
                                         int numerator = 4,
                                         int denominator = 4) noexcept {
        const auto patternTicks = ticksPerBar(numerator, denominator) *
                                  std::max(1, patternLengthBars);
        if (patternTicks <= 0) return 0;
        const auto tick = std::max<std::int64_t>(0, projectTick);
        return tick % patternTicks;
    }

    static std::int64_t restartAtLoopEnd(std::int64_t projectTick,
                                          const ArrangementLoop& loop,
                                          int numerator = 4,
                                          int denominator = 4) noexcept {
        if (!loop.enabled || !loop.isValid()) return std::max<std::int64_t>(0, projectTick);
        const auto start = barToTick(loop.startBar, numerator, denominator);
        const auto end = barToTick(loop.endBarExclusive, numerator, denominator);
        if (projectTick < end) return std::max(start, projectTick);
        const auto length = end - start;
        return length > 0 ? start + ((projectTick - start) % length) : start;
    }

    static double framesPerTick(double sampleRate, int bpm,
                                 int numerator = 4, int denominator = 4) noexcept {
        (void)numerator;
        (void)denominator;
        if (sampleRate <= 0.0 || bpm <= 0) return 0.0;
        return sampleRate * 60.0 / (static_cast<double>(bpm) * ticksPerQuarter);
    }
};

class ProjectModel {
public:
    ProjectModel() {
        addChannel("TRACK 1", ChannelType::AudioTrack);
        addChannel("TRACK 2", ChannelType::AudioTrack);
        addChannel("TRACK 3", ChannelType::AudioTrack);
    }

    ChannelId addChannel(std::string name, ChannelType type) {
        const ChannelId id = nextChannelId_++;
        Channel channel;
        channel.id = id;
        channel.name = std::move(name);
        channel.type = type;
        channel.mixer.insertId = static_cast<int>(id);
        channels_.push_back(std::move(channel));
        return id;
    }

    bool removeChannel(ChannelId id) {
        const auto oldSize = channels_.size();
        channels_.erase(std::remove_if(channels_.begin(), channels_.end(),
            [id](const Channel& channel) { return channel.id == id; }), channels_.end());
        return channels_.size() != oldSize;
    }

    Channel* channel(ChannelId id) noexcept {
        const auto it = std::find_if(channels_.begin(), channels_.end(),
            [id](const Channel& item) { return item.id == id; });
        return it == channels_.end() ? nullptr : &*it;
    }

    const Channel* channel(ChannelId id) const noexcept {
        const auto it = std::find_if(channels_.begin(), channels_.end(),
            [id](const Channel& item) { return item.id == id; });
        return it == channels_.end() ? nullptr : &*it;
    }

    Channel* channelAt(std::size_t index) noexcept {
        return index < channels_.size() ? &channels_[index] : nullptr;
    }

    const Channel* channelAt(std::size_t index) const noexcept {
        return index < channels_.size() ? &channels_[index] : nullptr;
    }

    const std::vector<Channel>& channels() const noexcept { return channels_; }
    std::vector<Channel>& channels() noexcept { return channels_; }

    bool setPatternLength(ChannelId id, int bars) noexcept {
        auto* target = channel(id);
        if (!target || bars < 1 || bars > 256) return false;
        target->patternLengthBars = bars;
        return true;
    }

    bool setArrangementLoop(std::int64_t startBar, std::int64_t endBarExclusive,
                            bool enabled = true) noexcept {
        ArrangementLoop next{enabled, startBar, endBarExclusive,
                             LoopRestartPolicy::RestartAllPatterns};
        if (enabled && !next.isValid()) return false;
        arrangementLoop_ = next;
        return true;
    }

    const ArrangementLoop& arrangementLoop() const noexcept { return arrangementLoop_; }

    bool setTempo(int bpm) noexcept {
        if (bpm < 40 || bpm > 240) return false;
        settings_.tempoBpm = bpm;
        return true;
    }

    bool setRecordingLengthBars(int bars) noexcept {
        if (bars < 1 || bars > 8) return false;
        settings_.recordingLengthBars = bars;
        return true;
    }

    ProjectSettings& settings() noexcept { return settings_; }
    const ProjectSettings& settings() const noexcept { return settings_; }

private:
    std::vector<Channel> channels_;
    ProjectSettings settings_;
    ArrangementLoop arrangementLoop_;
    ChannelId nextChannelId_{1};
};

} // namespace smax
