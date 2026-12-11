#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "../ProjectModel.h"
#include "../LoopEngine.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

class ArrangementView final : public juce::Component, private juce::Timer {
public:
    ArrangementView(smax::ProjectModel& model, smax::LoopEngine& audio, SamplerEngine& samplerAudio, std::function<void()> back, std::function<void(int)> openSampler)
        : project(model), engine(audio), sampler(samplerAudio), onBack(std::move(back)), onOpenSampler(std::move(openSampler)) {
        setOpaque(true);
        backButton.setVisible(false);
        makeButton(addAudio, "+ AUDIO", [this] { addChannel(smax::ChannelType::AudioTrack, "AUDIO"); });
        makeButton(addSampler, "+ SAMPLER", [this] { addChannel(smax::ChannelType::Sampler, "SAMPLER"); });
        makeButton(addInstrument, "+ INSTRUMENT", [this] { addChannel(smax::ChannelType::MidiInstrument, "INSTRUMENT"); });
        makeButton(recordButton, "REC", [this] { toggleRecording(); });
        makeButton(openSamplerButton, "OPEN SAMPLER", [this] {
            const auto* channel = project.channelAt(static_cast<size_t>(focusedChannel));
            if (channel != nullptr && channel->type == smax::ChannelType::Sampler && onOpenSampler) onOpenSampler(focusedChannel);
            else hint.setText("Select a Sampler channel to open its editor.", juce::dontSendNotification);
        });
        makeButton(clearLoop, "CLEAR LOOP", [this] {
            project.setArrangementLoop(0, 4, false);
            engine.setArrangementLoop(project.arrangementLoop());
            selectingLoop = false;
            repaint();
        });
        hint.setText("Drag ruler: loop  ·  Drag clip edge: resize  ·  Drag clip: move  ·  Ctrl+C / Ctrl+V: copy/paste  ·  Right-click track: track actions", juce::dontSendNotification);
        hint.setColour(juce::Label::textColourId, juce::Colour(0xff817b8d));
        hint.setFont(juce::Font(juce::FontOptions(11.0f)));
        addAndMakeVisible(hint);
        zoomSlider.setRange(8.0, 64.0, 1.0);
        zoomSlider.setValue(16.0, juce::dontSendNotification);
        zoomSlider.setTooltip("Timeline zoom");
        zoomSlider.onValueChange = [this] { visibleBars = juce::roundToInt(zoomSlider.getValue()); repaint(); };
        addAndMakeVisible(zoomSlider);
        horizontalScroll.setRange(0.0, 256.0, 1.0);
        horizontalScroll.setSliderStyle(juce::Slider::LinearHorizontal);
        horizontalScroll.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        horizontalScroll.onValueChange = [this] { scrollBar = juce::roundToInt(horizontalScroll.getValue()); repaint(); };
        horizontalScroll.setTooltip("Scroll timeline horizontally");
        addAndMakeVisible(horizontalScroll);
        startTimerHz(8);
    }

    ~ArrangementView() override { stopTimer(); }

    void resized() override {
        auto area = getLocalBounds().reduced(14);
        auto toolbar = area.removeFromTop(34);
        backButton.setBounds(toolbar.removeFromLeft(112));
        toolbar.removeFromLeft(12);
        addAudio.setBounds(toolbar.removeFromLeft(92));
        addSampler.setBounds(toolbar.removeFromLeft(104));
        addInstrument.setBounds(toolbar.removeFromLeft(126));
        recordButton.setBounds(toolbar.removeFromLeft(72));
        openSamplerButton.setBounds(toolbar.removeFromLeft(126));
        clearLoop.setBounds(toolbar.removeFromRight(104));
        area.removeFromTop(8);
        hint.setBounds(area.removeFromBottom(22));
        area.removeFromBottom(5);
        rulerBounds = area.removeFromTop(34);
        area.removeFromTop(4);
        auto nav = area.removeFromBottom(18);
        zoomSlider.setBounds(nav.removeFromRight(130));
        nav.removeFromRight(8);
        horizontalScroll.setBounds(nav.removeFromRight(180));
        laneBounds = area;
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xfffbfaff));
        auto bounds = getLocalBounds().reduced(8);
        g.setColour(juce::Colour(0xffeeeaf5));
        g.drawRoundedRectangle(bounds.toFloat(), 12.0f, 1.0f);

        const auto ruler = rulerBounds.toFloat();
        g.setColour(juce::Colour(0xfff0ecf7));
        g.fillRoundedRectangle(ruler, 6.0f);
        const float left = ruler.getX() + labelWidth;
        const float width = juce::jmax(1.0f, ruler.getWidth() - labelWidth - 8.0f);
        const auto& loop = project.arrangementLoop();
        if (loop.enabled) {
            const float x1 = left + width * static_cast<float>(loop.startBar - scrollBar) / visibleBars;
            const float x2 = left + width * static_cast<float>(loop.endBarExclusive - scrollBar) / visibleBars;
            g.setColour(juce::Colour(0xffdcd0f3));
            g.fillRoundedRectangle(juce::Rectangle<float>(x1, ruler.getY() + 2, x2 - x1, ruler.getHeight() - 4), 4.0f);
        }
        if (selectingLoop) {
            const int previewLow = juce::jmin(previewStart, previewEnd - 1);
            const int previewHigh = juce::jmax(previewStart + 1, previewEnd);
            const float x1 = left + width * static_cast<float>(previewLow - scrollBar) / visibleBars;
            const float x2 = left + width * static_cast<float>(previewHigh - scrollBar) / visibleBars;
            g.setColour(juce::Colour(0xffbca9e4).withAlpha(0.65f));
            g.fillRect(juce::Rectangle<float>(x1, ruler.getY(), juce::jmax(2.0f, x2 - x1), ruler.getHeight()));
        }
        g.setColour(juce::Colour(0xff625a70));
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("CHANNEL", juce::Rectangle<float>(ruler.getX() + 6, ruler.getY(), labelWidth - 8, ruler.getHeight()).toNearestInt(), juce::Justification::centredLeft);
        for (int bar = 0; bar <= visibleBars; ++bar) {
            const float x = left + width * static_cast<float>(bar - scrollBar) / visibleBars;
            g.setColour(bar % 4 == 0 ? juce::Colour(0xffa995d2) : juce::Colour(0xffddd7e8));
            g.drawLine(x, ruler.getY() + 2, x, ruler.getBottom() - 2, bar % 4 == 0 ? 1.3f : 0.7f);
            if (bar < visibleBars) {
                g.setColour(juce::Colour(0xff625a70));
                g.setFont(juce::Font(juce::FontOptions(10.0f)));
                g.drawText(juce::String(bar + 1), juce::Rectangle<float>(x + 3, ruler.getY(), 24, ruler.getHeight()).toNearestInt(), juce::Justification::centredLeft);
            }
        }

        const auto& channels = project.channels();
        const float rowHeight = 58.0f;
        const int firstRow = verticalScroll;
        const int shown = juce::jmin(static_cast<int>(channels.size()) - firstRow,
            juce::jmax(0, static_cast<int>(std::ceil(static_cast<float>(laneBounds.getHeight()) / rowHeight))));
        for (int visible = 0; visible < shown; ++visible) {
            const int i = firstRow + visible;
            const auto& channel = channels[static_cast<size_t>(i)];
            const float y = static_cast<float>(laneBounds.getY()) + visible * rowHeight;
            juce::Rectangle<float> row( static_cast<float>(laneBounds.getX()), y, static_cast<float>(laneBounds.getWidth()), rowHeight - 3.0f);
            g.setColour(static_cast<int>(i) == focusedChannel ? juce::Colour(0xfff0ebfa) : juce::Colour(0xfff7f5fa));
            g.fillRoundedRectangle(row, 6.0f);
            g.setColour(juce::Colour(0xffe5deef));
            g.drawRoundedRectangle(row, 6.0f, 0.8f);
            g.setColour(juce::Colour(0xff40384d));
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.drawText(juce::String(channel.name), juce::Rectangle<float>(row.getX() + 8, row.getY(), labelWidth - 34, row.getHeight()).toNearestInt(), juce::Justification::centredLeft);
            g.setColour(static_cast<int>(i) == recordTarget ? juce::Colour(0xff8065bd) : juce::Colour(0xffc9c2d4));
            g.fillEllipse(row.getRight() - (row.getWidth() - labelWidth) - 20.0f, row.getCentreY() - 5.0f, 10.0f, 10.0f);
            const float clipLeft = row.getX() + labelWidth;
            const float clipWidth = juce::jmax(1.0f, row.getWidth() - labelWidth - 8.0f);
            for (const auto& clip : channel.clips) {
                const float x = clipLeft + clipWidth * static_cast<float>(clip.startBar - scrollBar) / visibleBars;
                const float w = clipWidth * static_cast<float>(clip.lengthBars) / visibleBars;
                juce::Rectangle<float> clipRect(x + 1, row.getY() + 5, juce::jmax(5.0f, w - 3), row.getHeight() - 10);
                const auto colour = clip.type == smax::ClipType::Audio ? juce::Colour(0xffa7c9c0)
                    : clip.type == smax::ClipType::EmptyLoopSlot ? juce::Colour(0xffe8d8ad)
                    : juce::Colour(0xffb9a7df);
                g.setColour(colour);
                g.fillRoundedRectangle(clipRect, 4.0f);
                g.setColour(juce::Colour(0xff544b60));
                g.setFont(juce::Font(juce::FontOptions(9.5f)));
                g.drawText(clip.type == smax::ClipType::Audio ? "AUDIO" : "PATTERN",
                           clipRect.toNearestInt().reduced(4, 0), juce::Justification::centredLeft, true);
            }
        }
        const auto tick = engine.transportTicks();
        const auto ticksPerBar = smax::MusicalTimebase::ticksPerBar(4, 4);
        const auto boundedTick = juce::jmax<std::int64_t>(0, tick - ticksPerBar * scrollBar);
        const float playhead = left + width * static_cast<float>(boundedTick) /
            static_cast<float>(ticksPerBar * visibleBars);
        if (engine.isPlaying()) {
            g.setColour(juce::Colour(0xff7250b5));
            g.drawLine(playhead, ruler.getY(), playhead, static_cast<float>(laneBounds.getBottom()), 2.0f);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        lastMouseX = e.x;
        if (e.mods.isRightButtonDown() && laneBounds.contains(e.getPosition())) { showContextMenu(e); return; }
        if (rulerBounds.contains(e.getPosition())) {
            selectingLoop = true;
            previewStart = barAt(e.x);
            previewEnd = previewStart + 1;
            repaint();
            return;
        }
        if (!laneBounds.contains(e.getPosition())) return;
        const int rowHeight = 58;
        const int index = verticalScroll + (e.y - laneBounds.getY()) / rowHeight;
        if (index < 0 || index >= static_cast<int>(project.channels().size())) return;
        focusedChannel = index;
        auto* channel = project.channelAt(static_cast<size_t>(index));
        if (channel != nullptr) {
            if (e.x >= laneBounds.getX() + labelWidth - 28 && e.x < laneBounds.getX() + labelWidth - 6) {
                recordTarget = index;
                hint.setText("REC target: " + juce::String(channel->name) + "  ·  clicking clips only changes editor focus.", juce::dontSendNotification);
            } else if (e.x >= laneBounds.getX() + labelWidth) {
                const int bar = barAt(e.x);
                auto hit = std::find_if(channel->clips.begin(), channel->clips.end(),
                    [bar](const auto& clip) { return bar >= clip.startBar && bar < clip.startBar + clip.lengthBars; });
                if (hit != channel->clips.end()) {
                    draggingClip = true;
                    resizingClip = e.x > laneBounds.getX() + labelWidth +
                        juce::roundToInt(static_cast<float>(hit->startBar + hit->lengthBars - scrollBar) /
                            visibleBars * static_cast<float>(laneBounds.getWidth() - labelWidth - 8)) - 10;
                    draggedClipId = hit->id;
                    draggedChannelId = channel->id;
                    dragOriginBar = hit->startBar;
                    dragOriginLength = hit->lengthBars;
                    dragStartBar = bar;
                } else {
                    if (channel->type == smax::ChannelType::AudioTrack)
                        project.createEmptyLoopSlot(channel->id, bar, engine.getBars());
                    else {
                        auto pattern = project.addPattern(channel->id, "Pattern", channel->patternLengthBars);
                        if (pattern != 0) project.addClip(channel->id, smax::ClipType::MidiPattern, bar, channel->patternLengthBars, pattern);
                    }
                    engine.setChannelArrangementClips(index, channel->clips);
                }
                engine.seekTransportBar(bar);
            }
        }
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        lastMouseX = e.x;
        if (draggingClip) {
            const int delta = barAt(e.x) - dragStartBar;
            if (resizingClip) project.resizeClip(draggedChannelId, draggedClipId, juce::jlimit(1, 256, dragOriginLength + delta));
            else project.moveClip(draggedChannelId, draggedClipId, juce::jmax(0, dragOriginBar + delta));
            syncEngineChannels();
            repaint();
            return;
        }
        if (!selectingLoop) return;
        const int current = barAt(e.x);
        previewEnd = juce::jmax(scrollBar + 1, current + 1);
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override {
        lastMouseX = e.x;
        if (draggingClip) {
            draggingClip = false;
            syncEngineChannels();
            repaint();
            return;
        }
        if (!selectingLoop) return;
        selectingLoop = false;
        const int start = juce::jmin(previewStart, previewEnd - 1);
        const int end = juce::jmax(previewStart + 1, previewEnd);
        if (project.setArrangementLoop(start, end, true))
            engine.setArrangementLoop(project.arrangementLoop());
        repaint();
    }

private:
    int visibleBars = 16;
    int scrollBar = 0;
    int verticalScroll = 0;
    static constexpr int labelWidth = 154;
    smax::ProjectModel& project;
    smax::LoopEngine& engine;
    SamplerEngine& sampler;
    std::function<void()> onBack;
    std::function<void(int)> onOpenSampler;
    juce::TextButton backButton, addAudio, addSampler, addInstrument, recordButton, openSamplerButton, clearLoop;
    juce::Slider zoomSlider, horizontalScroll;
    juce::Label hint;
    juce::Rectangle<int> rulerBounds, laneBounds;
    int focusedChannel = 0, recordTarget = 0;
    smax::ChannelId recordingChannelId = 0;
    smax::ClipId recordingClipId = 0;
    int recordingTrackIndex = -1, recordingLayerCountBefore = 0;
    smax::PatternId recordingPatternId = 0;
    int recordingEventCountBefore = 0;
    bool recordingClipWasExisting = false, recordingIsMidi = false;
    bool selectingLoop = false;
    int previewStart = 0, previewEnd = 1;
    smax::ArrangementClip clipboardClip;
    smax::ChannelId clipboardChannel = 0;
    bool hasClipboardClip = false;
    int lastMouseX = 0;
    bool draggingClip = false, resizingClip = false;
    smax::ChannelId draggedChannelId = 0;
    smax::ClipId draggedClipId = 0;
    int dragStartBar = 0, dragOriginBar = 0, dragOriginLength = 1;

    void toggleRecording() {
        if (recordingIsMidi) {
            sampler.stopRecordingTrack(recordingTrackIndex, engine.arrangementPlayPositionFrames());
            finishRecordingClip();
            hint.setText("Sampler MIDI take stopped.", juce::dontSendNotification);
            return;
        }
        const int active = engine.currentRecording();
        const int pending = engine.pendingTrack();
        if (engine.isCountingIn() || active >= 0 || pending >= 0) {
            engine.stopRecord();
            return;
        }
        auto* channel = project.channelAt(static_cast<size_t>(recordTarget));
        if (channel == nullptr) {
            hint.setText("Select a channel before recording.", juce::dontSendNotification);
            return;
        }
        const auto startBar = engine.transportBar();
        if (channel->type == smax::ChannelType::MidiInstrument) {
            hint.setText("MIDI Instrument output is not connected yet. Use a Sampler channel for pad-event recording.", juce::dontSendNotification);
            return;
        }
        if (channel->type == smax::ChannelType::Sampler) {
            recordingChannelId = channel->id;
            recordingTrackIndex = recordTarget;
            recordingClipWasExisting = false;
            recordingPatternId = 0;
            recordingEventCountBefore = sampler.eventCount(recordTarget);
            recordingClipId = 0;
            for (const auto& clip : channel->clips) {
                if (clip.type == smax::ClipType::MidiPattern &&
                    startBar >= clip.startBar && startBar < clip.startBar + clip.lengthBars) {
                    recordingClipId = clip.id;
                    recordingPatternId = clip.patternId;
                    recordingClipWasExisting = true;
                    break;
                }
            }
            if (recordingClipId == 0) {
                recordingPatternId = project.addPattern(channel->id,
                    "Pattern " + std::to_string(channel->patterns.size() + 1), channel->patternLengthBars);
                if (recordingPatternId != 0)
                    recordingClipId = project.addClip(channel->id, smax::ClipType::MidiPattern,
                        startBar, channel->patternLengthBars, recordingPatternId);
            }
            if (recordingClipId == 0 || recordingPatternId == 0) {
                recordingChannelId = 0; recordingTrackIndex = -1; recordingPatternId = 0;
                hint.setText("Could not create a MIDI clip. Check the channel clip limit.", juce::dontSendNotification);
                return;
            }
            recordingIsMidi = true;
            sampler.setRecordingTrack(recordTarget);
            engine.setChannelArrangementClips(recordTarget, channel->clips);
            hint.setText("Recording Sampler pad events. REC target stays locked until STOP.", juce::dontSendNotification);
            return;
        }
        if (recordingClipId != 0) finishRecordingClip();
        recordingChannelId = channel->id;
        recordingTrackIndex = recordTarget;
        recordingLayerCountBefore = engine.layerCount(recordTarget);
        recordingClipWasExisting = false;
        for (const auto& clip : channel->clips) {
            if (clip.type == smax::ClipType::Audio) { recordingClipId = clip.id; recordingClipWasExisting = true; break; }
            if (clip.type == smax::ClipType::EmptyLoopSlot && clip.startBar == startBar) { recordingClipId = clip.id; break; }
        }
        if (recordingClipId == 0) recordingClipId = project.createEmptyLoopSlot(channel->id, startBar, engine.getBars());
        if (recordingClipId == 0) {
            recordingChannelId = 0; recordingTrackIndex = -1;
            hint.setText("This channel already has 16 clips. Remove a clip before recording another take.", juce::dontSendNotification);
            return;
        }
        if (!engine.record(recordTarget)) {
            if (!recordingClipWasExisting) project.removeClip(channel->id, recordingClipId);
            recordingChannelId = 0; recordingClipId = 0; recordingTrackIndex = -1;
            hint.setText("REC is busy, or this channel has reached its layer limit.", juce::dontSendNotification);
            return;
        }
        engine.setChannelArrangementClips(recordTarget, channel->clips);
        hint.setText("Recording audio target: " + juce::String(channel->name) + "  ·  target stays locked while recording.", juce::dontSendNotification);
    }

    void finishRecordingClip() {
        auto* channel = project.channel(recordingChannelId);
        if (channel != nullptr && recordingIsMidi) {
            auto* pattern = project.pattern(recordingChannelId, recordingPatternId);
            const int eventCount = sampler.eventCount(recordingTrackIndex);
            if (pattern != nullptr) {
                const long double ticksPerFrame =
                    static_cast<long double>(engine.getBpm()) * smax::MusicalTimebase::ticksPerQuarter /
                    (60.0L * static_cast<long double>(engine.sampleRate()));
                for (int i = recordingEventCountBefore; i < eventCount; ++i) {
                    const auto event = sampler.eventAt(recordingTrackIndex, i);
                    if (!event.active) continue;
                    const auto startTick = static_cast<std::int64_t>(std::llround(static_cast<long double>(event.start) * ticksPerFrame));
                    const auto endFrame = event.end > event.start ? event.end : event.start + 1;
                    const auto endTick = static_cast<std::int64_t>(std::llround(static_cast<long double>(endFrame) * ticksPerFrame));
                    smax::MidiEvent midi;
                    midi.startTick = std::max<std::int64_t>(0, startTick);
                    midi.lengthTicks = std::max<std::int64_t>(1, endTick - startTick);
                    midi.padIndex = event.pad;
                    pattern->events.push_back(midi);
                }
            }
            engine.setChannelArrangementClips(recordingTrackIndex, channel->clips);
        } else if (channel != nullptr) {
            if (recordingTrackIndex >= 0 && engine.layerCount(recordingTrackIndex) > recordingLayerCountBefore) {
                for (auto& clip : channel->clips) if (clip.id == recordingClipId) {
                    clip.type = smax::ClipType::Audio;
                    clip.assetKey = "live-memory:" + std::to_string(recordingChannelId);
                }
                engine.setChannelArrangementClips(recordingTrackIndex, channel->clips);
            } else if (!recordingClipWasExisting) {
                project.removeClip(recordingChannelId, recordingClipId);
                engine.setChannelArrangementClips(recordingTrackIndex, channel->clips);
            }
        }
        recordingChannelId = 0; recordingClipId = 0; recordingTrackIndex = -1;
        recordingLayerCountBefore = 0; recordingPatternId = 0; recordingEventCountBefore = 0;
        recordingClipWasExisting = false; recordingIsMidi = false;
    }

    void timerCallback() override {
        const bool midiTakeActive = recordingIsMidi && sampler.getRecordingTrack() == recordingTrackIndex;
        const bool audioTakeActive = !recordingIsMidi && recordingClipId != 0 &&
            (engine.currentRecording() == recordingTrackIndex || engine.pendingTrack() == recordingTrackIndex || engine.isCountingIn());
        const bool takeActive = midiTakeActive || audioTakeActive;
        recordButton.setButtonText(takeActive ? "STOP REC" : "REC");
        if (recordingClipId != 0 && !takeActive) finishRecordingClip();
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override {
        const auto mods = juce::ModifierKeys::getCurrentModifiers();
        if (mods.isCtrlDown()) {
            zoomSlider.setValue(juce::jlimit(8, 64, visibleBars + (wheel.deltaY > 0 ? -2 : 2)));
        } else if (mods.isShiftDown()) {
            scrollBar = juce::jmax(0, scrollBar + (wheel.deltaY > 0 ? -2 : 2));
            horizontalScroll.setValue(scrollBar, juce::dontSendNotification);
            repaint();
        } else {
            verticalScroll = juce::jlimit(0, juce::jmax(0, static_cast<int>(project.channels().size()) - 1),
                verticalScroll + (wheel.deltaY < 0 ? 1 : -1));
            repaint();
        }
    }

    void showContextMenu(const juce::MouseEvent& e) {
        const int row = verticalScroll + (e.y - laneBounds.getY()) / 58;
        if (row < 0 || row >= static_cast<int>(project.channels().size())) return;
        auto* channel = project.channelAt(static_cast<size_t>(row));
        if (channel == nullptr) return;
        const float clipLeft = static_cast<float>(laneBounds.getX() + labelWidth);
        const float clipWidth = static_cast<float>(laneBounds.getWidth() - labelWidth - 8);
        const int bar = scrollBar + juce::jmax(0, juce::roundToInt((e.x - clipLeft) / juce::jmax(1.0f, clipWidth) * visibleBars));
        smax::ClipId hitClip = 0;
        for (const auto& clip : channel->clips)
            if (bar >= clip.startBar && bar < clip.startBar + clip.lengthBars) { hitClip = clip.id; break; }
        juce::PopupMenu menu;
        menu.addItem(10, "Clone track");
        menu.addItem(11, "Delete track", project.channels().size() > 1);
        menu.addItem(12, "Move up", row > 0);
        menu.addItem(13, "Move down", row + 1 < static_cast<int>(project.channels().size()));
        if (hitClip != 0) {
            menu.addSeparator();
            menu.addItem(1, "Copy clip");
            menu.addItem(2, "Delete clip");
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
            [this, channelId = channel->id, clipId = hitClip, row](int result) {
                if (result == 1 && clipId != 0) {
                    auto* source = project.channel(channelId);
                    if (source) {
                        auto it = std::find_if(source->clips.begin(), source->clips.end(),
                            [clipId](const auto& item) { return item.id == clipId; });
                        if (it != source->clips.end()) { clipboardClip = *it; clipboardChannel = channelId; hasClipboardClip = true; }
                    }
                } else if (result == 2 && clipId != 0) {
                    project.removeClip(channelId, clipId);
                    syncEngineChannels();
                } else if (result == 10) {
                    project.cloneChannel(channelId);
                } else if (result == 11) {
                    if (project.channels().size() > 1) project.removeChannel(channelId);
                } else if (result == 12 && row > 0) {
                    project.moveChannel(channelId, static_cast<size_t>(row - 1));
                } else if (result == 13 && row + 1 < static_cast<int>(project.channels().size())) {
                    project.moveChannel(channelId, static_cast<size_t>(row + 1));
                }
                focusedChannel = juce::jlimit(0, juce::jmax(0, static_cast<int>(project.channels().size()) - 1), focusedChannel);
                recordTarget = juce::jlimit(0, juce::jmax(0, static_cast<int>(project.channels().size()) - 1), recordTarget);
                repaint();
            });
    }

    void syncEngineChannels() {
        for (int i = 0; i < smax::LoopEngine::tracks; ++i)
            engine.setChannelArrangementClips(i, {});
        for (int i = 0; i < static_cast<int>(project.channels().size()); ++i)
            engine.setChannelArrangementClips(i, project.channelAt(static_cast<size_t>(i))->clips);
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (!key.getModifiers().isCommandDown()) return false;
        if (key.getKeyCode() == 'C') {
            auto* source = project.channelAt(static_cast<size_t>(focusedChannel));
            if (!source) return false;
            const int bar = barAt(lastMouseX);
            for (const auto& clip : source->clips) {
                if (bar >= clip.startBar && bar < clip.startBar + clip.lengthBars) {
                    clipboardClip = clip; clipboardChannel = source->id; hasClipboardClip = true; return true;
                }
            }
        }
        if (key.getKeyCode() == 'V' && hasClipboardClip) {
            auto* target = project.channelAt(static_cast<size_t>(focusedChannel));
            if (target) {
                const int offset = target->id == clipboardChannel ? clipboardClip.lengthBars : 0;
                const auto id = project.cloneClip(target->id, clipboardClip.id,
                    juce::jmax(0, clipboardClip.startBar + offset));
                if (id != 0) { syncEngineChannels(); repaint(); return true; }
            }
        }
        return false;
    }

    void makeButton(juce::TextButton& button, const juce::String& text, std::function<void()> action) {
        button.setButtonText(text);
        button.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff9880d1));
        button.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        button.setWantsKeyboardFocus(false);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void addChannel(smax::ChannelType type, const juce::String& prefix) {
        const int count = static_cast<int>(project.channels().size()) + 1;
        if (project.addChannel((prefix + " " + juce::String(count)).toStdString(), type) == 0) {
            hint.setText("Project channel limit reached (16).", juce::dontSendNotification);
        } else {
            hint.setText("Channel added. Click its lane to create a clip.", juce::dontSendNotification);
        }
        repaint();
    }

    int barAt(int x) const {
        const float left = static_cast<float>(rulerBounds.getX()) + labelWidth;
        const float width = juce::jmax(1.0f, static_cast<float>(rulerBounds.getWidth()) - labelWidth - 8.0f);
        return juce::jmax(0, scrollBar + static_cast<int>(std::floor((static_cast<float>(x) - left) / width * visibleBars)));
    }
};
