#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <limits>
#include <optional>
#include <vector>

namespace smax::audio
{
// Immutable PCM storage shared by copied Audio Patterns. Timeline edits only
// change clip metadata; they never modify the original recording.
struct AudioPatternSource
{
    std::vector<float> left;
    std::vector<float> right;
    bool stereo = false;

    [[nodiscard]] bool isValid() const noexcept
    {
        return !left.empty() && left.size() == right.size();
    }

    [[nodiscard]] std::uint64_t lengthSamples() const noexcept
    {
        return static_cast<std::uint64_t>(left.size());
    }
};

struct AudioPatternClip
{
    std::uint64_t id = 0;
    std::uint64_t timelineStart = 0;
    std::uint64_t sourceStart = 0;
    std::uint64_t sourceEnd = 0; // Exclusive audible source-frame boundary after trim.
    std::uint64_t sourceOriginStart = 0; // Earliest source frame the left edge may reveal.
    std::uint64_t sourceLimitEnd = 0; // Original source end; right-edge trim can be reversed.
    std::uint64_t visibleLength = 0; // May exceed audible source length (silence extension).
    std::uint64_t zOrder = 0;
    std::shared_ptr<const AudioPatternSource> source;

    [[nodiscard]] std::uint64_t timelineEnd() const noexcept
    {
        return timelineStart + visibleLength;
    }

    [[nodiscard]] std::uint64_t audibleLength() const noexcept
    {
        return sourceEnd > sourceStart ? sourceEnd - sourceStart : 0;
    }

    [[nodiscard]] bool isValid() const noexcept
    {
        return id != 0 && source != nullptr && source->isValid()
            && sourceOriginStart <= sourceStart && sourceStart < sourceEnd
            && sourceEnd <= sourceLimitEnd && sourceLimitEnd <= source->lengthSamples()
            && visibleLength > 0 && audibleLength() <= visibleLength;
    }

    // Returns no source index when outside the audible source portion.
    // Extended tails are intentionally silence, never repeated audio.
    [[nodiscard]] std::optional<std::uint64_t> sourceIndexAt(std::uint64_t timelinePosition) const noexcept
    {
        if (!isValid() || timelinePosition < timelineStart || timelinePosition >= timelineEnd())
            return std::nullopt;
        const auto relative = timelinePosition - timelineStart;
        if (relative >= audibleLength())
            return std::nullopt;
        return sourceStart + relative;
    }
};

class AudioPatternModel final
{
public:
    [[nodiscard]] std::uint64_t addRecording(std::shared_ptr<const AudioPatternSource> source,
                                             std::uint64_t timelineStart)
    {
        if (source == nullptr || !source->isValid()
            || (timelineLengthSamples > 0 && timelineStart >= timelineLengthSamples))
            return 0;
        AudioPatternClip clip;
        clip.id = nextId++;
        clip.timelineStart = timelineStart;
        clip.sourceEnd = source->lengthSamples();
        clip.sourceOriginStart = 0;
        clip.sourceLimitEnd = source->lengthSamples();
        clip.visibleLength = timelineLengthSamples > timelineStart
            ? std::min(source->lengthSamples(), timelineLengthSamples - timelineStart)
            : source->lengthSamples();
        clip.sourceEnd = std::min(clip.sourceEnd, clip.sourceStart + clip.visibleLength);
        clip.zOrder = nextZOrder++;
        clip.source = std::move(source);
        clips.push_back(std::move(clip));
        return clips.back().id;
    }

    // The visible/current grid extent may grow as clips are moved or extended.
    // The hard project limit is separate and never exceeded.
    void setTimelineLength(std::uint64_t samples) noexcept { timelineLengthSamples = samples; }
    void setMaximumTimelineLength(std::uint64_t samples) noexcept
    {
        maximumTimelineLengthSamples = samples > 0 ? samples : std::numeric_limits<std::uint64_t>::max();
    }
    [[nodiscard]] std::uint64_t getTimelineLength() const noexcept { return timelineLengthSamples; }
    [[nodiscard]] std::size_t clipCount() const noexcept { return clips.size(); }
    [[nodiscard]] const std::vector<AudioPatternClip>& allClips() const noexcept { return clips; }
    [[nodiscard]] const std::vector<std::uint64_t>& selection() const noexcept { return selectedIds; }

    [[nodiscard]] const AudioPatternClip* find(std::uint64_t id) const noexcept
    {
        const auto it = std::find_if(clips.begin(), clips.end(),
            [id](const auto& clip) { return clip.id == id; });
        return it == clips.end() ? nullptr : &*it;
    }

    [[nodiscard]] bool select(std::uint64_t id, bool toggle = false)
    {
        if (find(id) == nullptr)
            return false;
        if (!toggle)
        {
            selectedIds.assign(1, id);
            return true;
        }
        const auto it = std::find(selectedIds.begin(), selectedIds.end(), id);
        if (it == selectedIds.end())
            selectedIds.push_back(id);
        else
            selectedIds.erase(it);
        return true;
    }

    // Click resolves an overlap to the topmost clip. Ctrl-click toggles it.
    [[nodiscard]] std::optional<std::uint64_t> selectAt(std::uint64_t position, bool toggle = false)
    {
        const auto matches = clipsAt(position);
        if (matches.empty())
        {
            if (!toggle) selectedIds.clear();
            return std::nullopt;
        }
        const auto topmost = matches.front();
        select(topmost, toggle);
        return topmost;
    }

    [[nodiscard]] std::vector<std::uint64_t> clipsAt(std::uint64_t position) const
    {
        std::vector<const AudioPatternClip*> matches;
        for (const auto& clip : clips)
        {
            const auto end = clip.timelineEnd();
            const bool directlyContains = position >= clip.timelineStart && position < end;
            if (directlyContains)
                matches.push_back(&clip);
        }
        std::sort(matches.begin(), matches.end(), [](const auto* a, const auto* b)
        {
            return a->zOrder > b->zOrder;
        });
        std::vector<std::uint64_t> ids;
        ids.reserve(matches.size());
        for (const auto* clip : matches) ids.push_back(clip->id);
        return ids;
    }

    [[nodiscard]] std::optional<std::uint64_t> cycleOverlapSelection(std::uint64_t position)
    {
        const auto matches = clipsAt(position);
        if (matches.empty()) return std::nullopt;
        auto current = selectedIds.empty() ? matches.end()
            : std::find(matches.begin(), matches.end(), selectedIds.front());
        const auto next = current == matches.end() || ++current == matches.end()
            ? matches.front() : *current;
        selectedIds.assign(1, next);
        return next;
    }

    // Move the selected group by one shared delta. When snapping is enabled,
    // the earliest selected clip is aligned to the nearest grid division.
    [[nodiscard]] bool moveSelected(std::int64_t delta, std::uint64_t gridSamples, bool snap)
    {
        if (selectedIds.empty()) return false;
        auto actualDelta = delta;
        if (snap && gridSamples > 0)
        {
            const auto anchor = earliestSelectedStart();
            const auto requested = static_cast<std::int64_t>(anchor) + delta;
            const auto snapped = std::max<std::int64_t>(0,
                ((requested + static_cast<std::int64_t>(gridSamples / 2)) /
                 static_cast<std::int64_t>(gridSamples)) * static_cast<std::int64_t>(gridSamples));
            actualDelta = snapped - static_cast<std::int64_t>(anchor);
        }
        auto minimumDelta = std::numeric_limits<std::int64_t>::min();
        auto maximumDelta = std::numeric_limits<std::int64_t>::max();
        for (const auto& clip : clips)
            if (isSelected(clip.id))
            {
                minimumDelta = std::max(minimumDelta,
                    -static_cast<std::int64_t>(clip.timelineStart));
                if (maximumTimelineLengthSamples != std::numeric_limits<std::uint64_t>::max())
                {
                    const auto end = clip.timelineEnd();
                    const auto available = end < maximumTimelineLengthSamples
                        ? maximumTimelineLengthSamples - end : 0;
                    maximumDelta = std::min(maximumDelta, static_cast<std::int64_t>(available));
                }
            }
        actualDelta = std::clamp(actualDelta, minimumDelta, maximumDelta);
        if (actualDelta == 0) return false;
        for (auto& clip : clips)
            if (isSelected(clip.id))
                clip.timelineStart = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(clip.timelineStart) + actualDelta);
        return true;
    }

    // Dragging the left edge trims source audio and timeline duration together.
    // The source start can never move before frame zero of the original take.
    // Positive delta trims the left edge; negative delta restores previously
    // trimmed source frames, but never before the original recording start.
    [[nodiscard]] bool trimLeftSelected(std::int64_t delta, std::uint64_t gridSamples, bool snap)
    {
        if (selectedIds.empty() || delta == 0) return false;
        auto actualDelta = delta;
        if (snap && gridSamples > 0)
        {
            const auto magnitude = static_cast<std::uint64_t>(delta > 0 ? delta : -delta);
            const auto snapped = ((magnitude + gridSamples / 2) / gridSamples) * gridSamples;
            if (snapped == 0) return false;
            actualDelta = delta > 0 ? static_cast<std::int64_t>(snapped)
                                    : -static_cast<std::int64_t>(snapped);
        }
        for (const auto& clip : clips)
            if (isSelected(clip.id))
            {
                if (actualDelta > 0
                    && (static_cast<std::uint64_t>(actualDelta) >= clip.visibleLength
                        || clip.sourceStart + static_cast<std::uint64_t>(actualDelta) >= clip.sourceEnd))
                    return false;
                if (actualDelta < 0)
                {
                    const auto amount = static_cast<std::uint64_t>(-actualDelta);
                    if (amount > clip.sourceStart - clip.sourceOriginStart
                        || amount > clip.timelineStart)
                        return false;
                }
            }
        for (auto& clip : clips)
            if (isSelected(clip.id))
            {
                if (actualDelta > 0)
                {
                    const auto amount = static_cast<std::uint64_t>(actualDelta);
                    clip.timelineStart += amount;
                    clip.sourceStart += amount;
                    clip.visibleLength -= amount;
                }
                else
                {
                    const auto amount = static_cast<std::uint64_t>(-actualDelta);
                    clip.timelineStart -= amount;
                    clip.sourceStart -= amount;
                    clip.visibleLength += amount;
                }
            }
        return true;
    }

    [[nodiscard]] bool trimRightSelected(std::int64_t delta, std::uint64_t gridSamples, bool snap)
    {
        if (selectedIds.empty() || delta == 0) return false;
        auto actualDelta = delta;
        if (snap && gridSamples > 0)
        {
            const auto magnitude = static_cast<std::uint64_t>(delta > 0 ? delta : -delta);
            const auto snapped = ((magnitude + gridSamples / 2) / gridSamples) * gridSamples;
            if (snapped == 0) return false;
            actualDelta = delta > 0 ? static_cast<std::int64_t>(snapped)
                                    : -static_cast<std::int64_t>(snapped);
        }
        for (const auto& clip : clips)
            if (isSelected(clip.id))
            {
                if (static_cast<std::int64_t>(clip.visibleLength) + actualDelta <= 0)
                    return false;
                if (actualDelta > 0 && maximumTimelineLengthSamples != std::numeric_limits<std::uint64_t>::max())
                {
                    const auto remaining = clip.timelineStart < maximumTimelineLengthSamples
                        ? maximumTimelineLengthSamples - clip.timelineStart : 0;
                    const auto available = clip.visibleLength < remaining
                        ? remaining - clip.visibleLength : 0;
                    actualDelta = std::min(actualDelta, static_cast<std::int64_t>(available));
                }
            }
        if (actualDelta == 0) return false;
        for (auto& clip : clips)
            if (isSelected(clip.id))
            {
                clip.visibleLength = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(clip.visibleLength) + actualDelta);
                clip.sourceEnd = actualDelta > 0
                    ? std::min(clip.sourceLimitEnd, clip.sourceStart + clip.visibleLength)
                    : std::min(clip.sourceEnd, clip.sourceStart + clip.visibleLength);
            }
        return true;
    }

    void copySelectionToClipboard()
    {
        clipboard.clear();
        const auto anchor = earliestSelectedStart();
        if (selectedIds.empty()) return;
        for (const auto& clip : clips)
            if (isSelected(clip.id))
            {
                auto copy = clip;
                copy.timelineStart -= anchor;
                clipboard.push_back(std::move(copy));
            }
    }

    [[nodiscard]] std::vector<std::uint64_t> pasteClipboard(std::uint64_t pasteAt)
    {
        std::vector<std::uint64_t> created;
        if (clipboard.empty()) return created;
        std::vector<AudioPatternClip> copies;
        copies.reserve(clipboard.size());
        for (const auto& original : clipboard)
        {
            auto copy = original;
            copy.timelineStart = pasteAt + original.timelineStart;
            if (timelineLengthSamples > 0)
            {
                if (copy.timelineStart >= timelineLengthSamples) continue;
                copy.visibleLength = std::min(copy.visibleLength,
                    timelineLengthSamples - copy.timelineStart);
                copy.sourceEnd = std::min(copy.sourceLimitEnd,
                    copy.sourceStart + copy.visibleLength);
                if (copy.visibleLength == 0) continue;
            }
            copy.id = nextId++;
            copy.zOrder = nextZOrder++;
            created.push_back(copy.id);
            copies.push_back(std::move(copy));
        }
        clips.insert(clips.end(), copies.begin(), copies.end());
        selectedIds = created;
        return created;
    }

    [[nodiscard]] std::vector<std::uint64_t> copySelected(std::uint64_t pasteAt)
    {
        copySelectionToClipboard();
        return pasteClipboard(pasteAt);
    }

    void deleteSelected()
    {
        clips.erase(std::remove_if(clips.begin(), clips.end(),
            [this](const auto& clip) { return isSelected(clip.id); }), clips.end());
        selectedIds.clear();
    }

private:
    [[nodiscard]] bool isSelected(std::uint64_t id) const noexcept
    {
        return std::find(selectedIds.begin(), selectedIds.end(), id) != selectedIds.end();
    }

    [[nodiscard]] std::uint64_t earliestSelectedStart() const noexcept
    {
        auto earliest = UINT64_MAX;
        for (const auto& clip : clips)
            if (isSelected(clip.id)) earliest = std::min(earliest, clip.timelineStart);
        return earliest == UINT64_MAX ? 0 : earliest;
    }

    std::vector<AudioPatternClip> clips;
    std::vector<AudioPatternClip> clipboard;
    std::uint64_t timelineLengthSamples = 0;
    std::uint64_t maximumTimelineLengthSamples = std::numeric_limits<std::uint64_t>::max();
    std::vector<std::uint64_t> selectedIds;
    std::uint64_t nextId = 1;
    std::uint64_t nextZOrder = 1;
};
} // namespace smax::audio
