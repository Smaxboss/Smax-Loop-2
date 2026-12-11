#pragma once

// UI-independent project model. Keep this layer free of JUCE and platform APIs.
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
    PatternId patternId{0};
    std::string assetKey; // Project-relative key; never an absolute machine path.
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
        if (numerator <= 0 || denominator <= 0 || (ticksPerQuarter * numerator * 4) % denominator != 0)
            return 0;
        return ticksPerQuarter * numerator * 4 / denominator;
    }

    static std::int64_t barToTick(std::int64_t bar, int numerator = 4,
                                  int denominator = 4) noexcept {
        return std::max<std::int64_t>(0, bar) * ticksPerBar(numerator, denominator);
    }

    static std::int64_t patternLocalTick(std::int64_t projectTick,
                                         int patternLengthBars,
                                         int numerator = 4,
                                         int denominator = 4) noexcept {
        const auto barTicks = ticksPerBar(numerator, denominator);
        const auto patternTicks = barTicks * std::max(1, patternLengthBars);
        if (patternTicks <= 0) return 0;
        return std::max<std::int64_t>(0, projectTick) % patternTicks;
    }

    static std::int64_t restartAtLoopEnd(std::int64_t projectTick,
                                          const ArrangementLoop& loop,
                                          int numerator = 4,
                                          int denominator = 4) noexcept {
        if (!loop.enabled || !loop.isValid())
            return std::max<std::int64_t>(0, projectTick);
        const auto start = barToTick(loop.startBar, numerator, denominator);
        const auto end = barToTick(loop.endBarExclusive, numerator, denominator);
        if (projectTick < end) return std::max(start, projectTick);
        const auto length = end - start;
        return length > 0 ? start + ((projectTick - start) % length) : start;
    }

    static double framesPerTick(double sampleRate, int bpm) noexcept {
        if (sampleRate <= 0.0 || bpm <= 0) return 0.0;
        return sampleRate * 60.0 / (static_cast<double>(bpm) * ticksPerQuarter);
    }
};

class ProjectModel {
public:
    static constexpr std::size_t maxChannels = 16;
    static constexpr std::size_t maxClipsPerChannel = 16;

    // Seed the existing three audio lanes so the current desktop UI remains compatible
    // while the new dynamic Arrangement UI is introduced.
    ProjectModel() {
        addChannel("TRACK 1", ChannelType::AudioTrack);
        addChannel("TRACK 2", ChannelType::AudioTrack);
        addChannel("TRACK 3", ChannelType::AudioTrack);
    }

    ChannelId addChannel(std::string name, ChannelType type) {
        if (channels_.size() >= maxChannels) return 0;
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

    bool moveChannel(ChannelId id, std::size_t newIndex) {
        const auto oldIndex = channelIndex(id);
        if (oldIndex >= channels_.size() || newIndex >= channels_.size()) return false;
        if (oldIndex == newIndex) return true;
        auto item = std::move(channels_[oldIndex]);
        channels_.erase(channels_.begin() + static_cast<std::ptrdiff_t>(oldIndex));
        channels_.insert(channels_.begin() + static_cast<std::ptrdiff_t>(newIndex), std::move(item));
        return true;
    }

    ChannelId cloneChannel(ChannelId sourceId) {
        const auto* source = channel(sourceId);
        if (!source || channels_.size() >= maxChannels) return 0;
        Channel copy = *source;
        copy.id = nextChannelId_++;
        copy.name += " Copy";
        copy.mixer.insertId = static_cast<int>(copy.id);
        std::vector<std::pair<PatternId, PatternId>> patternIds;
        for (auto& pattern : copy.patterns) {
            const auto oldId = pattern.id;
            pattern.id = nextPatternId_++;
            patternIds.emplace_back(oldId, pattern.id);
        }
        for (auto& clip : copy.clips) {
            clip.id = nextClipId_++;
            if (clip.patternId != 0) {
                const auto it = std::find_if(patternIds.begin(), patternIds.end(),
                    [&clip](const auto& pair) { return pair.first == clip.patternId; });
                if (it != patternIds.end()) clip.patternId = it->second;
            }
        }
        const auto id = copy.id;
        const auto insertAt = channelIndex(sourceId) + 1;
        channels_.insert(channels_.begin() + static_cast<std::ptrdiff_t>(insertAt), std::move(copy));
        return id;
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
    std::size_t channelIndex(ChannelId id) const noexcept {
        for (std::size_t i = 0; i < channels_.size(); ++i) if (channels_[i].id == id) return i;
        return channels_.size();
    }
    const std::vector<Channel>& channels() const noexcept { return channels_; }
    std::vector<Channel>& channels() noexcept { return channels_; }

    PatternId addPattern(ChannelId channelId, std::string name, int lengthBars) {
        auto* target = channel(channelId);
        if (!target || lengthBars < 1 || lengthBars > 256) return 0;
        Pattern pattern;
        pattern.id = nextPatternId_++;
        pattern.name = std::move(name);
        pattern.lengthBars = lengthBars;
        const auto id = pattern.id;
        target->patterns.push_back(std::move(pattern));
        target->patternLengthBars = lengthBars;
        return id;
    }

    Pattern* pattern(ChannelId channelId, PatternId patternId) noexcept {
        auto* target = channel(channelId);
        if (!target) return nullptr;
        const auto it = std::find_if(target->patterns.begin(), target->patterns.end(),
            [patternId](const Pattern& item) { return item.id == patternId; });
        return it == target->patterns.end() ? nullptr : &*it;
    }

    const Pattern* pattern(ChannelId channelId, PatternId patternId) const noexcept {
        const auto* target = channel(channelId);
        if (!target) return nullptr;
        const auto it = std::find_if(target->patterns.begin(), target->patterns.end(),
            [patternId](const Pattern& item) { return item.id == patternId; });
        return it == target->patterns.end() ? nullptr : &*it;
    }

    ClipId addClip(ChannelId channelId, ClipType type, std::int64_t startBar,
                   int lengthBars, PatternId patternId = 0, std::string assetKey = {}) {
        auto* target = channel(channelId);
        if (!target || target->clips.size() >= maxClipsPerChannel || startBar < 0 || lengthBars < 1 || lengthBars > 256) return 0;
        if (type == ClipType::MidiPattern && patternId != 0 && !pattern(channelId, patternId))
            return 0;
        if (type == ClipType::Audio && assetKey.empty()) return 0;
        ArrangementClip clip;
        clip.id = nextClipId_++;
        clip.type = type;
        clip.startBar = startBar;
        clip.lengthBars = lengthBars;
        clip.patternId = patternId;
        clip.assetKey = std::move(assetKey);
        const auto id = clip.id;
        target->clips.push_back(std::move(clip));
        return id;
    }

    ClipId createEmptyLoopSlot(ChannelId channelId, std::int64_t startBar, int lengthBars) {
        return addClip(channelId, ClipType::EmptyLoopSlot, startBar, lengthBars);
    }

    bool removeClip(ChannelId channelId, ClipId clipId) {
        auto* target = channel(channelId);
        if (!target) return false;
        const auto oldSize = target->clips.size();
        target->clips.erase(std::remove_if(target->clips.begin(), target->clips.end(),
            [clipId](const ArrangementClip& clip) { return clip.id == clipId; }), target->clips.end());
        return target->clips.size() != oldSize;
    }

    bool moveClip(ChannelId channelId, ClipId clipId, std::int64_t newStartBar) {
        auto* target = channel(channelId);
        if (!target || newStartBar < 0) return false;
        const auto it = std::find_if(target->clips.begin(), target->clips.end(),
            [clipId](const ArrangementClip& clip) { return clip.id == clipId; });
        if (it == target->clips.end()) return false;
        it->startBar = newStartBar;
        return true;
    }

    bool resizeClip(ChannelId channelId, ClipId clipId, int newLengthBars) {
        auto* target = channel(channelId);
        if (!target || newLengthBars < 1 || newLengthBars > 256) return false;
        const auto it = std::find_if(target->clips.begin(), target->clips.end(),
            [clipId](const ArrangementClip& clip) { return clip.id == clipId; });
        if (it == target->clips.end()) return false;
        it->lengthBars = newLengthBars;
        return true;
    }

    ClipId cloneClip(ChannelId channelId, ClipId clipId, std::int64_t newStartBar) {
        auto* target = channel(channelId);
        if (!target || target->clips.size() >= maxClipsPerChannel || newStartBar < 0) return 0;
        const auto it = std::find_if(target->clips.begin(), target->clips.end(),
            [clipId](const ArrangementClip& clip) { return clip.id == clipId; });
        if (it == target->clips.end()) return 0;
        auto copy = *it;
        copy.id = nextClipId_++;
        copy.startBar = newStartBar;
        const auto id = copy.id;
        target->clips.push_back(std::move(copy));
        return id;
    }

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
    bool setTimeSignature(int numerator, int denominator) noexcept {
        if (MusicalTimebase::ticksPerBar(numerator, denominator) <= 0) return false;
        settings_.timeSignatureNumerator = numerator;
        settings_.timeSignatureDenominator = denominator;
        return true;
    }
    bool setRecordingLengthBars(int bars) noexcept {
        if (bars < 1 || bars > 256) return false;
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
    PatternId nextPatternId_{1};
    ClipId nextClipId_{1};
};

} // namespace smax
