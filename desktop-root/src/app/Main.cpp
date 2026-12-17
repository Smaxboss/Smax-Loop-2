#include "AudioEngineRecoveryScheduler.h"
#include "audio/TrackOneProcessor.h"
#include "audio/AudioPatternPlaybackProcessor.h"
#include "transport/TransportClock.h"
#include "transport/ProjectTimelineSizing.h"

#include <Velopack.hpp>

#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_formats/juce_audio_formats.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include <cstring>

#if JUCE_WINDOWS
static bool writeMp3WithMediaFoundation(const juce::File& file, const juce::AudioBuffer<float>& audio, juce::String& errorMessage)
{
    using Microsoft::WRL::ComPtr;
    const auto comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
    { errorMessage = "Windows audio encoder could not initialize COM."; return false; }
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr))
    { if (uninitializeCom) CoUninitialize(); errorMessage = "Windows Media Foundation could not start."; return false; }
    bool success = false;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFMediaType> outputType, inputType;
    DWORD streamIndex = 0;
    const auto path = file.getFullPathName();
    hr = MFCreateSinkWriterFromURL(path.toWideCharPointer(), nullptr, nullptr, writer.GetAddressOf());
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(outputType.GetAddressOf());
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (SUCCEEDED(hr)) hr = writer->AddStream(outputType.Get(), &streamIndex);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(inputType.GetAddressOf());
    if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 384000);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 8);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_VALID_BITS_PER_SAMPLE, 32);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(streamIndex, inputType.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();
    constexpr int packetFrames = 4096;
    for (int offset = 0; SUCCEEDED(hr) && offset < audio.getNumSamples(); offset += packetFrames)
    {
        const int frames = std::min(packetFrames, audio.getNumSamples() - offset);
        ComPtr<IMFSample> sample; ComPtr<IMFMediaBuffer> buffer;
        hr = MFCreateSample(sample.GetAddressOf());
        if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(static_cast<DWORD>(frames * 2 * sizeof(float)), buffer.GetAddressOf());
        BYTE* bytes = nullptr; DWORD maximum = 0, currentLength = 0;
        if (SUCCEEDED(hr)) hr = buffer->Lock(&bytes, &maximum, &currentLength);
        if (SUCCEEDED(hr))
        {
            auto* dst = reinterpret_cast<float*>(bytes);
            const auto* left = audio.getReadPointer(0, offset); const auto* right = audio.getReadPointer(1, offset);
            for (int i = 0; i < frames; ++i) { dst[i * 2] = left[i]; dst[i * 2 + 1] = right[i]; }
            hr = buffer->Unlock();
        }
        if (SUCCEEDED(hr)) hr = buffer->SetCurrentLength(static_cast<DWORD>(frames * 2 * sizeof(float)));
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr)) hr = sample->SetSampleTime(static_cast<LONGLONG>(offset) * 10000000LL / 48000LL);
        if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(static_cast<LONGLONG>(frames) * 10000000LL / 48000LL);
        if (SUCCEEDED(hr)) hr = writer->WriteSample(streamIndex, sample.Get());
    }
    if (SUCCEEDED(hr)) { hr = writer->Finalize(); success = SUCCEEDED(hr); }
    writer.Reset(); MFShutdown(); if (uninitializeCom) CoUninitialize();
    if (!success) errorMessage = "MP3 export failed in Windows Media Foundation (0x" + juce::String::toHexString(static_cast<int>(hr)) + ").";
    return success;
}
#endif

class BpmDigitControl final : public juce::Component
{
public:
    void setValue(int next, juce::NotificationType notification = juce::sendNotification)
    {
        next = juce::jlimit(40, 240, next);
        if (value == next) return;
        value = next; repaint();
        if (notification != juce::dontSendNotification && onValueChange) onValueChange(value);
    }
    std::function<void(int)> onValueChange;
    std::function<void()> onHover;
    std::function<void()> onExit;
    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff292536)); g.fillRoundedRectangle(b, 7.0f);
        g.setColour(juce::Colour(0xff514765)); g.drawRoundedRectangle(b, 7.0f, 1.0f);
        const juce::Font font(30.0f, juce::Font::bold);
        const float dw = font.getStringWidthFloat("0") + 2.0f;
        float x = (getWidth() - dw * 3.0f - 48.0f) * 0.5f;
        const float y = (getHeight() - 38.0f) * 0.5f;
        const auto digits = juce::String(value).paddedLeft('0', 3);
        g.setFont(font);
        for (int i=0;i<3;++i) {
            g.setColour(i==hovered ? juce::Colour(0xffd8caff) : juce::Colour(0xffeee9ff));
            g.drawText(digits.substring(i,i+1), juce::Rectangle<float>(x,y,dw,38.0f), juce::Justification::centred); x+=dw;
        }
        g.setFont(juce::Font(12.0f,juce::Font::bold)); g.setColour(juce::Colour(0xffaaa3bb));
        g.drawText("BPM",juce::Rectangle<float>(x+8.0f,y+7.0f,38.0f,24.0f),juce::Justification::centredLeft);
    }
    void mouseEnter(const juce::MouseEvent&) override
    {
        if (onHover) onHover();
    }
    void mouseMove(const juce::MouseEvent& e) override
    {
        updateDigit(e.x);
        if (onHover) onHover();
    }
    void mouseExit(const juce::MouseEvent&) override
    {
        hovered=-1;
        repaint();
        if (onExit) onExit();
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        updateDigit(e.x);
        lastY=e.y;
        remainder=0;
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (hovered>=0)
        {
            remainder += lastY-e.y;
            lastY=e.y;
            const int steps=remainder/4;
            remainder-=steps*4;
            const int weights[]={100,10,1};
            if (steps) setValue(value+steps*weights[hovered]);
        }
        if (onHover) onHover();
    }
private:
    void updateDigit(int x)
    {
        const juce::Font font(30.0f,juce::Font::bold);
        const float dw=font.getStringWidthFloat("0")+2.0f;
        const float start=(getWidth()-dw*3.0f-48.0f)*0.5f;
        const int d=static_cast<int>((x-start)/dw);
        const int next=(x>=start && x<start+dw*3.0f && d>=0 && d<3)?d:-1;
        if(next!=hovered){hovered=next;setMouseCursor(next>=0?juce::MouseCursor::UpDownResizeCursor:juce::MouseCursor::NormalCursor);repaint();}
    }
    int value=120, hovered=-1, lastY=0, remainder=0;
};


class ParameterSlider final : public juce::Slider
{
public:
    std::function<void()> onHover, onExit, onContextMenu;
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onContextMenu) onContextMenu();
            return;
        }
        juce::Slider::mouseDown(e);
    }
    void mouseEnter(const juce::MouseEvent& e) override { juce::Slider::mouseEnter(e); if (onHover) onHover(); }
    void mouseMove(const juce::MouseEvent& e) override { juce::Slider::mouseMove(e); if (onHover) onHover(); }
    void mouseDrag(const juce::MouseEvent& e) override { juce::Slider::mouseDrag(e); if (onHover) onHover(); }
    void mouseExit(const juce::MouseEvent& e) override { juce::Slider::mouseExit(e); if (onExit) onExit(); }
};

static juce::String volumeDisplayText(double value)
{
    return value <= -50.5 ? juce::String("-inf dB")
                           : juce::String(value, 1) + " dB";
}

class PanKnobLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float position, float startAngle, float endAngle,
                          juce::Slider&) override
    {
        const float diameter = std::min(width, height) - 12.0f;
        const float radius = diameter * 0.5f;
        const float cx = static_cast<float>(x) + width * 0.5f;
        const float cy = static_cast<float>(y) + height * 0.5f;
        const float angle = startAngle + position * (endAngle - startAngle);
        const auto bounds = juce::Rectangle<float>(cx - radius, cy - radius, diameter, diameter);

        // FL-style pan control: a dark physical-looking knob with one face marker.
        // Keep the existing JUCE rotary value mapping and drag behavior unchanged.
        juce::ColourGradient bodyGradient(
            juce::Colour(0xff514b5f), cx, cy - radius,
            juce::Colour(0xff24212d), cx, cy + radius, false);
        g.setGradientFill(bodyGradient);
        g.fillEllipse(bounds);

        g.setColour(juce::Colour(0xff655d73));
        g.drawEllipse(bounds, 1.2f);

        const float innerRadius = radius * 0.22f;
        const float outerRadius = radius * 0.70f;
        const juce::Point<float> markerStart(
            cx + std::sin(angle) * innerRadius,
            cy - std::cos(angle) * innerRadius);
        const juce::Point<float> markerEnd(
            cx + std::sin(angle) * outerRadius,
            cy - std::cos(angle) * outerRadius);

        g.setColour(juce::Colour(0xffe8e2f2));
        g.drawLine(markerStart.x, markerStart.y, markerEnd.x, markerEnd.y, 2.6f);
    }
};

class MuteIconButton final : public juce::TextButton
{
public:
    void paintButton(juce::Graphics& g, bool mouseOver, bool buttonDown) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto bg = getToggleState() ? juce::Colour(0xff8064c8)
            : (buttonDown ? juce::Colour(0xff514765)
               : (mouseOver ? juce::Colour(0xff454052) : juce::Colour(0xff393447)));
        g.setColour(bg);
        g.fillRoundedRectangle(bounds, 6.0f);
        const float cx = bounds.getCentreX();
        const float cy = bounds.getCentreY();
        juce::Path speaker;
        speaker.startNewSubPath(cx - 11.0f, cy - 4.0f);
        speaker.lineTo(cx - 5.0f, cy - 4.0f);
        speaker.lineTo(cx + 1.0f, cy - 9.0f);
        speaker.lineTo(cx + 1.0f, cy + 9.0f);
        speaker.lineTo(cx - 5.0f, cy + 4.0f);
        speaker.lineTo(cx - 11.0f, cy + 4.0f);
        speaker.closeSubPath();
        g.setColour(juce::Colour(0xffeee9ff));
        g.fillPath(speaker);
        if (getToggleState())
        {
            g.drawLine(cx + 5.0f, cy - 7.0f, cx + 12.0f, cy + 7.0f, 2.2f);
            g.drawLine(cx + 12.0f, cy - 7.0f, cx + 5.0f, cy + 7.0f, 2.2f);
        }
        else
        {
            g.drawLine(cx + 5.0f, cy - 5.0f, cx + 8.0f, cy - 2.0f, 1.8f);
            g.drawLine(cx + 8.0f, cy - 2.0f, cx + 8.0f, cy + 2.0f, 1.8f);
            g.drawLine(cx + 8.0f, cy + 2.0f, cx + 5.0f, cy + 5.0f, 1.8f);
        }
    }
};

class GearIconButton final : public juce::TextButton
{
public:
    void paintButton(juce::Graphics& g, bool mouseOver, bool buttonDown) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto background = buttonDown ? juce::Colour(0xff514765)
            : (mouseOver ? juce::Colour(0xff454052) : juce::Colour(0xff393447));
        g.setColour(background);
        g.fillRoundedRectangle(bounds, 6.0f);

        const float cx = bounds.getCentreX();
        const float cy = bounds.getCentreY();
        juce::Path gear;
        for (int i = 0; i < 32; ++i)
        {
            const float angle = -juce::MathConstants<float>::halfPi
                + static_cast<float>(i) * juce::MathConstants<float>::twoPi / 32.0f;
            const float radius = (i % 4 < 2) ? 11.5f : 8.8f;
            const juce::Point<float> point(cx + std::cos(angle) * radius,
                                           cy + std::sin(angle) * radius);
            if (i == 0) gear.startNewSubPath(point);
            else gear.lineTo(point);
        }
        gear.closeSubPath();
        g.setColour(juce::Colour(0xffeee9ff));
        g.fillPath(gear);
        g.setColour(background);
        g.fillEllipse(cx - 3.5f, cy - 3.5f, 7.0f, 7.0f);
    }
};

class TrackSelectLabel final : public juce::Label
{
public:
    std::function<void()> onSelect;
    void mouseDown(const juce::MouseEvent&) override
    {
        if (onSelect) onSelect();
    }
};

struct TimelineViewport
{
    double startBar = 0.0;
    double visibleBars = 4.0;
};

class TrackGrid final : public juce::Component
{
public:
    TrackGrid(smax::transport::TransportClock& clock, smax::audio::TrackOneProcessor& track,
              smax::audio::AudioPatternModel& patterns,
               smax::audio::AudioPatternPlaybackProcessor& playback,
               TimelineViewport& sharedViewport, bool showTimelineRuler = true)
        : transportClock(clock), trackOne(track), patternModel(patterns), patternPlayback(playback),
          viewport(sharedViewport), showRuler(showTimelineRuler)
    {
        setWantsKeyboardFocus(true);
        patternModel.setTimelineLength(transportClock.getMaximumProjectLengthSamples());
        patternModel.setMaximumTimelineLength(transportClock.getMaximumProjectLengthSamples());
        exitLoopButton.setButtonText("Exit Loop");
        exitLoopButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff514477));
        exitLoopButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
        exitLoopButton.onClick = [this]
        {
            (void) transportClock.clearLoopRegion();
            exitLoopButton.setVisible(false);
            repaint();
        };
        addAndMakeVisible(exitLoopButton);
        exitLoopButton.setVisible(false);
    }
    void resized() override { positionExitLoopButton(); }
    void setOnSelectTrack(std::function<void()> callback) { onSelectTrack = std::move(callback); }
    void mouseDown(const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        if (showRuler && e.y <= 10)
        {
            // Preserve the scrollbar thumb as the horizontal-scroll control.
            // The empty dark ruler strip is also a timeline surface: click to
            // seek and drag to create a Loop Region, just like the ruler below.
            if (scrollbarThumbBounds().contains(static_cast<float>(e.x), static_cast<float>(e.y)))
            {
                beginScrollbarDrag(e.x);
            }
            else
            {
                rulerSeeking = true;
                rulerAnchorX = e.x;
                rulerAnchorSample = sampleFromX(e.x);
                loopGestureTimelineLength = transportClock.getMaximumProjectLengthSamples();
                seekFromX(e.x);
            }
            return;
        }
        const bool rulerInteraction = showRuler && e.y > 10 && e.y <= 36;
        if (!rulerInteraction && onSelectTrack)
            onSelectTrack();

        if (e.mods.isPopupMenu())
        {
            if (rulerInteraction)
            {
                const auto start = transportClock.getLoopStartSamples();
                const auto end = transportClock.getLoopEndSamples();
                const bool insideLoop = end > start
                    && e.x >= xFromSample(start) && e.x <= xFromSample(end);
                if (insideLoop)
                {
                    positionExitLoopButton();
                    exitLoopButton.setVisible(true);
                    exitLoopButton.toFront(false);
                }
                else
                {
                    exitLoopButton.setVisible(false);
                }
                return;
            }

            // Context clicks in the track lanes belong only to Audio Patterns.
            exitLoopButton.setVisible(false);
            overlapCyclePosition = sampleFromX(e.x, false);
            hasOverlapCyclePosition = true;
            const auto hits = patternModel.clipsAt(overlapCyclePosition);
            if (!hits.empty())
            {
                juce::PopupMenu menu;
                for (std::size_t i = 0; i < hits.size(); ++i)
                    menu.addItem(static_cast<int>(i + 1), juce::String("Audio Pattern ") + juce::String(hits[i]));
                juce::Component::SafePointer<TrackGrid> safeThis(this);
                const auto screenPosition = e.getScreenPosition();
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(
                    juce::Rectangle<int>(screenPosition.x, screenPosition.y, 1, 1)),
                    [safeThis, hits](int result)
                    {
                        if (safeThis == nullptr || result <= 0
                            || static_cast<std::size_t>(result) > hits.size()) return;
                        safeThis->patternModel.select(hits[static_cast<std::size_t>(result - 1)]);
                        safeThis->patternPlayback.setPatterns(safeThis->patternModel);
                        safeThis->repaint();
                    });
            }
            return;
        }

        if (showRuler && e.y >= 10 && e.y <= 36 && e.getNumberOfClicks() >= 2)
        {
            loopGestureTimelineLength = transportClock.getMaximumProjectLengthSamples();
            const auto sample = sampleFromX(e.x);
            const auto start = transportClock.getLoopStartSamples();
            const auto end = transportClock.getLoopEndSamples();
            const auto startX = xFromSample(start);
            const auto endX = xFromSample(end);
            if (end > start && std::abs(e.x - startX) <= 12)
            {
                loopGesture = LoopGesture::ResizeStart;
                loopAnchor = end;
            }
            else if (end > start && std::abs(e.x - endX) <= 12)
            {
                loopGesture = LoopGesture::ResizeEnd;
                loopAnchor = start;
            }
            else
            {
                loopGesture = LoopGesture::Create;
                loopAnchor = sample;
                (void) transportClock.setLoopRegionSamples(loopAnchor, loopAnchor + beatLength());
                (void) transportClock.setPositionSamples(loopAnchor);
            }
            repaint();
            return;
        }
        if (showRuler && e.y > 10 && e.y <= 36)
        {
            rulerSeeking = true;
            rulerAnchorX = e.x;
            rulerAnchorSample = sampleFromX(e.x);
            loopGestureTimelineLength = transportClock.getMaximumProjectLengthSamples();
            seekFromX(e.x);
            return;
        }

        loopGesture = LoopGesture::None;
        clipGesture = ClipGesture::None;
        dragSnapRemainder = 0;
        dragAltState = e.mods.isAltDown();
        clipGestureTimelineLength = transportClock.getProjectLengthSamples();
        const auto sample = sampleFromX(e.x, false);
        overlapCyclePosition = sample;
        hasOverlapCyclePosition = true;
        auto selected = patternModel.selectAt(sample, e.mods.isCtrlDown());
        if (!selected.has_value())
        {
            const auto timelineLength = transportClock.getProjectLengthSamples();
            const smax::audio::AudioPatternClip* rightEdgeCandidate = nullptr;
            for (const auto& clip : patternModel.allClips())
            {
                if (timelineLength == 0 || clip.timelineStart >= timelineLength) continue;
                const auto visibleRight = clip.timelineEnd();
                if (std::abs(e.x - xFromSample(visibleRight)) <= 8
                    && (rightEdgeCandidate == nullptr || clip.zOrder > rightEdgeCandidate->zOrder))
                    rightEdgeCandidate = &clip;
            }
            if (rightEdgeCandidate != nullptr)
            {
                patternModel.select(rightEdgeCandidate->id, e.mods.isCtrlDown());
                selected = rightEdgeCandidate->id;
            }
        }
        if (selected.has_value())
        {
            const auto isStillSelected = std::find(patternModel.selection().begin(),
                patternModel.selection().end(), *selected) != patternModel.selection().end();
            if (!isStillSelected)
            {
                patternPlayback.setPatterns(patternModel);
                repaint();
                return;
            }
            const auto* clip = patternModel.find(*selected);
            if (clip != nullptr)
            {
                const auto visibleRight = clip->timelineEnd();
                const auto left = xFromSample(clip->timelineStart);
                const auto right = xFromSample(visibleRight);
                if (std::abs(e.x - left) <= 8)
                    clipGesture = ClipGesture::TrimLeft;
                else if (std::abs(e.x - right) <= 8)
                    clipGesture = ClipGesture::TrimRight;
                else
                    clipGesture = ClipGesture::Move;
                lastDragSample = sample;
                patternPlayback.setPatterns(patternModel);
                repaint();
                return;
            }
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (scrollbarDragging)
        {
            updateScrollbarDrag(e.x);
            repaint();
            return;
        }
        if (rulerSeeking)
        {
            if (std::abs(e.x - rulerAnchorX) < 4)
            {
                seekFromX(e.x);
                return;
            }

            // A click on the ruler seeks; dragging on the same ruler creates
            // a loop region. The track lanes never receive this gesture.
            rulerSeeking = false;
            loopGesture = LoopGesture::Create;
            loopAnchor = rulerAnchorSample;
            const auto minimum = beatLength();
            (void) transportClock.setLoopRegionSamples(
                loopAnchor, loopAnchor + minimum);
            (void) transportClock.setPositionSamples(loopAnchor);
        }
        if (loopGesture == LoopGesture::None && clipGesture != ClipGesture::None)
        {
            const auto sample = sampleFromX(e.x, false, clipGestureTimelineLength);
            const auto delta = static_cast<std::int64_t>(sample) - static_cast<std::int64_t>(lastDragSample);
            if (delta != 0)
            {
                const bool altDown = e.mods.isAltDown();
                if (altDown != dragAltState)
                {
                    dragSnapRemainder = 0;
                    dragAltState = altDown;
                }

                auto appliedDelta = delta;
                if (!altDown)
                {
                    // Accumulate sub-grid pointer movement. Rounding each tiny
                    // mouse event independently loses motion and makes normal
                    // snapped dragging appear unresponsive.
                    dragSnapRemainder += delta;
                    const auto grid = static_cast<std::int64_t>(beatLength());
                    const auto magnitude = static_cast<std::uint64_t>(
                        dragSnapRemainder >= 0 ? dragSnapRemainder : -dragSnapRemainder);
                    const auto snappedMagnitude = ((magnitude + static_cast<std::uint64_t>(grid / 2))
                        / static_cast<std::uint64_t>(grid)) * static_cast<std::uint64_t>(grid);
                    appliedDelta = dragSnapRemainder < 0
                        ? -static_cast<std::int64_t>(snappedMagnitude)
                        : static_cast<std::int64_t>(snappedMagnitude);
                    if (appliedDelta != 0)
                        dragSnapRemainder -= appliedDelta;
                }

                if (appliedDelta != 0)
                {
                    bool changed = false;
                    if (clipGesture == ClipGesture::Move)
                        changed = patternModel.moveSelected(appliedDelta, beatLength(), false);
                    else if (clipGesture == ClipGesture::TrimLeft)
                        changed = patternModel.trimLeftSelected(appliedDelta, beatLength(), false);
                    else if (clipGesture == ClipGesture::TrimRight)
                        changed = patternModel.trimRightSelected(appliedDelta, beatLength(), false);

                    if (!changed && !altDown)
                        dragSnapRemainder = 0;
                    if (changed)
                    {
                        patternPlayback.setPatterns(patternModel);
                        repaint();
                    }
                }
                lastDragSample = sample;
            }
            return;
        }
        if (loopGesture == LoopGesture::None)
            return;
        const auto maximumTimelineLength = transportClock.getMaximumProjectLengthSamples();
        if (maximumTimelineLength == 0) return;
        const auto sample = std::min(
            sampleFromX(e.x, true, loopGestureTimelineLength), maximumTimelineLength - 1);
        const auto minimum = beatLength();
        if (loopGesture == LoopGesture::Create)
        {
            const auto start = std::min(loopAnchor, sample);
            const auto end = std::max(loopAnchor, sample);
            (void) transportClock.setLoopRegionSamples(start, std::max(start + minimum, end));
            (void) transportClock.setPositionSamples(start);
        }
        else if (loopGesture == LoopGesture::ResizeStart)
        {
            const auto start = std::min(sample, loopAnchor > minimum ? loopAnchor - minimum : 0);
            (void) transportClock.setLoopRegionSamples(start, loopAnchor);
        }
        else if (loopGesture == LoopGesture::ResizeEnd)
        {
            (void) transportClock.setLoopRegionSamples(loopAnchor, std::max(loopAnchor + minimum, sample));
        }
        positionExitLoopButton();
        repaint();
    }
    void mouseMove(const juce::MouseEvent& e) override
    {
        if (showRuler && e.y <= 10)
        {
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
            return;
        }
        if (showRuler && e.y <= 36)
        {
            const auto start = transportClock.getLoopStartSamples();
            const auto end = transportClock.getLoopEndSamples();
            const bool nearLoopEdge = end > start
                && (std::abs(e.x - xFromSample(start)) <= 12
                    || std::abs(e.x - xFromSample(end)) <= 12);
            setMouseCursor(nearLoopEdge ? juce::MouseCursor::LeftRightResizeCursor
                                        : juce::MouseCursor::PointingHandCursor);
            return;
        }

        bool nearEdge = false;
        const auto timelineLength = transportClock.getProjectLengthSamples();
        if (timelineLength > 0)
        {
            for (const auto& clip : patternModel.allClips())
            {
                if (clip.timelineStart >= timelineLength) continue;
                const auto visibleRight = clip.timelineEnd();
                if (std::abs(e.x - xFromSample(clip.timelineStart)) <= 12
                    || std::abs(e.x - xFromSample(visibleRight)) <= 12)
                {
                    nearEdge = true;
                    break;
                }
            }
        }
        setMouseCursor(nearEdge ? juce::MouseCursor::LeftRightResizeCursor
                                : juce::MouseCursor::NormalCursor);
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        scrollbarDragging = false;
        rulerSeeking = false;
        rulerAnchorX = 0;
        rulerAnchorSample = 0;
        loopGesture = LoopGesture::None;
        loopGestureTimelineLength = 0;
        clipGestureTimelineLength = 0;
        clipGesture = ClipGesture::None;
        dragSnapRemainder = 0;
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (!showRuler || e.y > 36 || e.mods.isCtrlDown() || getWidth() <= 0
            || std::abs(wheel.deltaY) < 0.001f)
            return;

        clampViewport();
        const double anchorFraction = juce::jlimit(0.0, 1.0,
            static_cast<double>(e.x) / static_cast<double>(getWidth()));
        const double anchorBar = viewport.startBar + anchorFraction * viewport.visibleBars;
        const double zoomFactor = wheel.deltaY > 0.0f ? 0.8 : 1.25;
        viewport.visibleBars = juce::jlimit(1.0, 64.0, viewport.visibleBars * zoomFactor);
        viewport.startBar = anchorBar - anchorFraction * viewport.visibleBars;
        clampViewport();
        repaint();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto snapshot = transportClock.getSnapshot();
        const auto playhead = snapshot ? snapshot->samplePosition : 0;
        if (key.getKeyCode() == juce::KeyPress::tabKey)
        {
            const auto cyclePosition = hasOverlapCyclePosition ? overlapCyclePosition : playhead;
            if (patternModel.cycleOverlapSelection(cyclePosition).has_value())
            {
                patternPlayback.setPatterns(patternModel);
                repaint();
            }
            return true;
        }
        const auto modifiers = key.getModifiers();
        const auto keyCode = key.getKeyCode();
        const auto textCharacter = key.getTextCharacter();
        const bool commandDown = modifiers.isCtrlDown() || modifiers.isCommandDown();
        const bool copyKey = keyCode == 'C' || keyCode == 'c'
            || textCharacter == 'c' || textCharacter == 'C';
        const bool pasteKey = keyCode == 'V' || keyCode == 'v'
            || textCharacter == 'v' || textCharacter == 'V';
        if (commandDown && copyKey)
        {
            patternModel.copySelectionToClipboard();
            return true;
        }
        if (commandDown && pasteKey)
        {
            if (!patternModel.pasteClipboard(playhead).empty())
            {
                patternPlayback.setPatterns(patternModel);
                repaint();
            }
            return true;
        }
        if (key.getKeyCode() == juce::KeyPress::deleteKey
            || key.getKeyCode() == juce::KeyPress::backspaceKey)
        {
            patternModel.deleteSelected();
            patternPlayback.setPatterns(patternModel);
            repaint();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics& g) override
    {
        clampViewport();
        auto area = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff191722));
        g.fillRoundedRectangle(area, 8.0f);

        constexpr float rulerHeight = 36.0f;
        if (showRuler)
        {
            auto ruler = area.removeFromTop(rulerHeight);
            g.setColour(juce::Colour(0xff292536));
            g.fillRoundedRectangle(ruler, 8.0f);
            const auto track = scrollbarTrackBounds();
            const auto thumb = scrollbarThumbBounds();
            g.setColour(juce::Colour(0xff17151f));
            g.fillRoundedRectangle(track, 2.5f);
            g.setColour(juce::Colour(0xff9d80d0));
            g.fillRoundedRectangle(thumb, 2.5f);
        }

        auto grid = getLocalBounds().toFloat().withTrimmedTop(showRuler ? rulerHeight : 0.0f);
        const double viewStartBar = viewport.startBar;
        const double viewEndBar = viewStartBar + viewport.visibleBars;
        const auto firstBar = static_cast<std::int64_t>(std::floor(viewStartBar));
        const auto lastBar = static_cast<std::int64_t>(std::ceil(viewEndBar));

        for (auto bar = firstBar; bar <= lastBar; ++bar)
        {
            const float x = grid.getX() + static_cast<float>(
                (static_cast<double>(bar) - viewStartBar) / viewport.visibleBars) * grid.getWidth();
            if (showRuler && x >= grid.getX() - 1.0f && x < grid.getRight())
            {
                g.setColour(juce::Colour(0xffeee9ff));
                g.setFont(juce::Font(13.0f, juce::Font::bold));
                g.drawText(juce::String(bar + 1),
                    juce::Rectangle<float>(x + 5.0f, 12.0f, 52.0f, 20.0f),
                    juce::Justification::centredLeft);
            }
            g.setColour(juce::Colour(0xff514765));
            g.drawVerticalLine(static_cast<int>(std::round(x)), grid.getY(), grid.getBottom());

            for (int beat = 1; beat < 4; ++beat)
            {
                const float beatX = grid.getX() + static_cast<float>(
                    (static_cast<double>(bar) + static_cast<double>(beat) / 4.0 - viewStartBar)
                    / viewport.visibleBars) * grid.getWidth();
                if (beatX >= grid.getX() && beatX < grid.getRight())
                {
                    g.setColour(juce::Colour(0xff343040));
                    g.drawVerticalLine(static_cast<int>(std::round(beatX)), grid.getY(), grid.getBottom());
                }
            }
        }

        const auto viewStart = viewStartSamples();
        const auto viewEnd = viewEndSamples();
        const auto loopStart = transportClock.getLoopStartSamples();
        const auto loopEnd = transportClock.getLoopEndSamples();
        if (loopEnd > loopStart && loopEnd > viewStart && loopStart < viewEnd)
        {
            const float left = static_cast<float>(xFromSample(std::max(loopStart, viewStart)));
            const float right = static_cast<float>(xFromSample(std::min(loopEnd, viewEnd)));
            if (right > left)
            {
                g.setColour(juce::Colour(0xff9d80d0).withAlpha(0.16f));
                g.fillRect(juce::Rectangle<float>(left, grid.getY(), right - left, grid.getHeight()));
                g.setColour(juce::Colour(0xffc5aaff));
                g.drawVerticalLine(static_cast<int>(left), 0.0f, static_cast<float>(getHeight()));
                g.drawVerticalLine(static_cast<int>(right), 0.0f, static_cast<float>(getHeight()));
            }
        }

        const float clipHeight = std::max(24.0f, grid.getHeight() - 18.0f);
        const float clipY = grid.getCentreY() - clipHeight * 0.5f;
        const auto selectedIds = patternModel.selection();
        for (const auto& clip : patternModel.allClips())
        {
            const auto clipEnd = clip.timelineEnd();
            if (clipEnd <= viewStart || clip.timelineStart >= viewEnd) continue;
            const auto visibleStart = std::max(clip.timelineStart, viewStart);
            const auto visibleEnd = std::min(clipEnd, viewEnd);
            if (visibleEnd <= visibleStart) continue;

            const bool selected = std::find(selectedIds.begin(), selectedIds.end(), clip.id) != selectedIds.end();
            const float left = static_cast<float>(xFromSample(visibleStart));
            const float right = static_cast<float>(xFromSample(visibleEnd));
            const auto clipBounds = juce::Rectangle<float>(left + 1.0f, clipY,
                std::max(2.0f, right - left - 2.0f), clipHeight);
            g.setColour(selected ? juce::Colour(0xff8064c8) : juce::Colour(0xff554477));
            g.fillRoundedRectangle(clipBounds, 5.0f);
            g.setColour(selected ? juce::Colour(0xffe2d4ff) : juce::Colour(0xffb89be8));
            g.drawRoundedRectangle(clipBounds, 5.0f, 1.0f);

            if (clip.source == nullptr || clip.audibleLength() == 0) continue;
            const auto sourceOffset = visibleStart - clip.timelineStart;
            const auto visibleLength = visibleEnd - visibleStart;
            const auto pixels = std::max(1, static_cast<int>(clipBounds.getWidth()));
            const float centre = clipBounds.getCentreY();
            const float halfHeight = clipBounds.getHeight() * 0.38f;
            for (int pixel = 0; pixel < pixels; ++pixel)
            {
                const auto relative = sourceOffset + static_cast<std::uint64_t>(
                    static_cast<double>(pixel) / static_cast<double>(pixels)
                    * static_cast<double>(visibleLength));
                if (relative >= clip.audibleLength()) continue;
                const auto sourceIndex = static_cast<std::size_t>(clip.sourceStart + relative);
                if (sourceIndex >= clip.source->left.size()) continue;
                const float level = juce::jlimit(0.0f, 1.0f,
                    std::max(std::abs(clip.source->left[sourceIndex]),
                             std::abs(clip.source->right[sourceIndex])));
                const float height = std::max(1.0f, level * halfHeight);
                const float x = clipBounds.getX() + static_cast<float>(pixel);
                g.drawLine(x, centre - height, x, centre + height, 1.0f);
            }
        }

        const auto snapshot = transportClock.getSnapshot();
        if (snapshot && snapshot->samplePosition >= viewStart && snapshot->samplePosition <= viewEnd)
        {
            const float x = static_cast<float>(xFromSample(snapshot->samplePosition));
            g.setColour(juce::Colour(0xffc5aaff));
            g.drawLine(x, 0.0f, x, static_cast<float>(getHeight()), 2.0f);
            juce::Path playheadMarker;
            playheadMarker.startNewSubPath(x - 6.0f, 0.0f);
            playheadMarker.lineTo(x + 6.0f, 0.0f);
            playheadMarker.lineTo(x, 9.0f);
            playheadMarker.closeSubPath();
            g.fillPath(playheadMarker);
        }
    }
private:
    enum class LoopGesture { None, Create, ResizeStart, ResizeEnd };
    enum class ClipGesture { None, Move, TrimLeft, TrimRight };
    std::uint64_t beatLength() const
    {
        return std::max<std::uint64_t>(1, transportClock.getSamplesPerBeat());
    }
    std::uint64_t viewStartSamples() const
    {
        return static_cast<std::uint64_t>(std::max(0.0,
            viewport.startBar * static_cast<double>(transportClock.getSamplesPerBar())));
    }
    std::uint64_t viewEndSamples() const
    {
        return viewStartSamples() + static_cast<std::uint64_t>(
            std::max(1.0, viewport.visibleBars * static_cast<double>(transportClock.getSamplesPerBar())));
    }
    void clampViewport()
    {
        viewport.visibleBars = juce::jlimit(1.0, 64.0, viewport.visibleBars);
        const auto samplesPerBar = std::max<std::uint64_t>(1, transportClock.getSamplesPerBar());
        const double projectBars = static_cast<double>(transportClock.getProjectLengthSamples())
            / static_cast<double>(samplesPerBar);
        const double maxStart = std::max(0.0, projectBars - viewport.visibleBars);
        viewport.startBar = juce::jlimit(0.0, maxStart, viewport.startBar);
    }
    juce::Rectangle<float> scrollbarTrackBounds() const
    {
        return juce::Rectangle<float>(6.0f, 3.0f, std::max(0.0f, static_cast<float>(getWidth()) - 12.0f), 5.0f);
    }
    juce::Rectangle<float> scrollbarThumbBounds() const
    {
        const auto track = scrollbarTrackBounds();
        if (track.getWidth() <= 0.0f) return {};
        const auto samplesPerBar = std::max<std::uint64_t>(1, transportClock.getSamplesPerBar());
        const double projectBars = static_cast<double>(transportClock.getProjectLengthSamples())
            / static_cast<double>(samplesPerBar);
        const double totalBars = std::max(projectBars, viewport.visibleBars);
        const float thumbWidth = std::min(track.getWidth(), std::max(18.0f,
            track.getWidth() * static_cast<float>(viewport.visibleBars / totalBars)));
        const float travel = std::max(0.0f, track.getWidth() - thumbWidth);
        const double maxStart = std::max(0.0, totalBars - viewport.visibleBars);
        const float thumbX = track.getX() + (maxStart > 0.0
            ? travel * static_cast<float>(viewport.startBar / maxStart) : 0.0f);
        return { thumbX, track.getY(), thumbWidth, track.getHeight() };
    }
    void beginScrollbarDrag(int x)
    {
        clampViewport();
        const auto thumb = scrollbarThumbBounds();
        if (thumb.contains(static_cast<float>(x), 5.0f))
        {
            scrollbarDragging = true;
            scrollbarDragOffset = static_cast<float>(x) - thumb.getX();
        }
        else
        {
            scrollbarDragging = true;
            scrollbarDragOffset = thumb.getWidth() * 0.5f;
            updateScrollbarDrag(x);
        }
    }
    void updateScrollbarDrag(int x)
    {
        const auto track = scrollbarTrackBounds();
        const auto thumb = scrollbarThumbBounds();
        const float travel = std::max(0.0f, track.getWidth() - thumb.getWidth());
        if (travel <= 0.0f) { viewport.startBar = 0.0; return; }
        const float thumbX = juce::jlimit(track.getX(),
            track.getRight() - thumb.getWidth(), static_cast<float>(x) - scrollbarDragOffset);
        const double samplesPerBar = static_cast<double>(
            std::max<std::uint64_t>(1, transportClock.getSamplesPerBar()));
        const double projectBars = static_cast<double>(transportClock.getProjectLengthSamples()) / samplesPerBar;
        const double maxStart = std::max(0.0, projectBars - viewport.visibleBars);
        viewport.startBar = static_cast<double>(thumbX - track.getX()) / static_cast<double>(travel) * maxStart;
        clampViewport();
    }
    std::uint64_t sampleFromX(int x, bool snap = true,
                               std::uint64_t timelineLengthOverride = 0) const
    {
        if (getWidth() <= 0) return 0;
        const auto clampedX = timelineLengthOverride > 0
            ? std::max(0, x) : juce::jlimit(0, getWidth(), x);
        const double samplesPerBar = static_cast<double>(
            std::max<std::uint64_t>(1, transportClock.getSamplesPerBar()));
        const double rawValue = (viewport.startBar
            + static_cast<double>(clampedX) / static_cast<double>(getWidth()) * viewport.visibleBars)
            * samplesPerBar;
        auto raw = static_cast<std::uint64_t>(std::max(0.0, rawValue));
        if (timelineLengthOverride == 0)
        {
            const auto projectLength = transportClock.getProjectLengthSamples();
            if (projectLength > 0) raw = std::min(raw, projectLength - 1);
        }
        if (!snap) return raw;
        const auto beat = beatLength();
        return ((raw + beat / 2) / beat) * beat;
    }
    int xFromSample(std::uint64_t sample) const
    {
        const double samplesPerBar = static_cast<double>(
            std::max<std::uint64_t>(1, transportClock.getSamplesPerBar()));
        const double bar = static_cast<double>(sample) / samplesPerBar;
        return getWidth() > 0 ? static_cast<int>(std::round(
            (bar - viewport.startBar) / viewport.visibleBars * static_cast<double>(getWidth()))) : 0;
    }
    void seekFromX(int x)
    {
        const auto length = transportClock.getProjectLengthSamples();
        if (length == 0) return;
        const auto snapped = std::min(length - 1, sampleFromX(x));
        (void) transportClock.setPositionSamples(snapped);
        repaint();
    }
    void positionExitLoopButton()
    {
        const auto start = transportClock.getLoopStartSamples();
        const auto end = transportClock.getLoopEndSamples();
        if (!showRuler || end <= start || getWidth() <= 0
            || end <= viewStartSamples() || start >= viewEndSamples())
        {
            exitLoopButton.setVisible(false);
            return;
        }
        constexpr int buttonWidth = 92, buttonHeight = 24;
        const int centre = (xFromSample(start) + xFromSample(end)) / 2;
        const int x = juce::jlimit(0, std::max(0, getWidth() - buttonWidth), centre - buttonWidth / 2);
        exitLoopButton.setBounds(x, 10, buttonWidth, buttonHeight);
    }
    LoopGesture loopGesture = LoopGesture::None;
    std::uint64_t loopGestureTimelineLength = 0;
    std::uint64_t clipGestureTimelineLength = 0;
    ClipGesture clipGesture = ClipGesture::None;
    std::uint64_t loopAnchor = 0;
    std::uint64_t lastDragSample = 0;
    std::int64_t dragSnapRemainder = 0;
    bool dragAltState = false;
    std::uint64_t overlapCyclePosition = 0;
    bool hasOverlapCyclePosition = false;
    smax::transport::TransportClock& transportClock;
    smax::audio::TrackOneProcessor& trackOne;
    smax::audio::AudioPatternModel& patternModel;
    smax::audio::AudioPatternPlaybackProcessor& patternPlayback;
    TimelineViewport& viewport;
    bool showRuler = true;
    bool scrollbarDragging = false;
    bool rulerSeeking = false;
    int rulerAnchorX = 0;
    std::uint64_t rulerAnchorSample = 0;
    float scrollbarDragOffset = 0.0f;
    std::function<void()> onSelectTrack;
    juce::TextButton exitLoopButton;
};

class SmaxLoopApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "Smax Loop"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override
    {
        // Handle Velopack install/update activation before creating the app UI.
        Velopack::VelopackApp::Build().Run();
        mainWindow = std::make_unique<MainWindow>(getApplicationName());
    }

    void shutdown() override
    {
        mainWindow.reset();
    }

private:
    class RootView final : public juce::Component, private juce::Timer
    {
    public:
        RootView(smax::transport::TransportClock& clock,
                 smax::audio::AudioEngine& engine,
                 smax::audio::TrackOneProcessor& track,
                 smax::audio::AudioPatternPlaybackProcessor& patterns,
                 smax::audio::TrackAudioProcessor& track2,
                 smax::audio::AudioPatternPlaybackProcessor& patterns2,
                 const std::string& startupError,
                 std::function<void()> prepareToApplyUpdate)
            : transportClock(clock), audioEngine(engine), trackOne(track), trackTwo(track2),
              patternPlayback(patterns), patternPlaybackTwo(patterns2),
              trackGrid(clock, track, patternModel, patternPlayback, timelineViewport),
              trackGridTwo(clock, track2, patternModelTwo, patternPlaybackTwo, timelineViewport, false),
              onPrepareToApplyUpdate(std::move(prepareToApplyUpdate))
        {
            parameterInfoLabel.setText("PARAMETER INFO", juce::dontSendNotification);
            parameterInfoLabel.setFont(juce::Font(13.0f, juce::Font::bold));
            parameterInfoLabel.setColour(juce::Label::textColourId, juce::Colour(0xffd8caff));
            parameterInfoLabel.setColour(juce::Label::backgroundColourId, juce::Colour(0xff292536));
            parameterInfoLabel.setJustificationType(juce::Justification::centredLeft);
            parameterInfoLabel.setBorderSize(juce::BorderSize<int>(0, 9, 0, 9));
            parameterInfoLabel.setOpaque(true);
            addAndMakeVisible(parameterInfoLabel);

            titleLabel.setText("Smax Loop", juce::dontSendNotification);
            titleLabel.setFont(juce::Font(30.0f, juce::Font::bold));
            titleLabel.setColour(juce::Label::textColourId, juce::Colour(0xffeee9ff));
            addAndMakeVisible(titleLabel);

            engineStatusLabel.setFont(juce::Font(12.0f));
            engineStatusLabel.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            engineStatusLabel.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(engineStatusLabel);
            settingsButton.setButtonText("");
            settingsButton.setTooltip("Audio Settings");
            settingsButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            settingsButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            settingsButton.onClick = [this] { showAudioSettings(); };
            addAndMakeVisible(settingsButton);
            exportButton.setButtonText("EXP");
            exportButton.setTooltip("Export project audio");
            exportButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff514477));
            exportButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            exportButton.onClick = [this] { showExportMenu(); };
            addAndMakeVisible(exportButton);
            setWantsKeyboardFocus(true);

            errorLabel.setFont(juce::Font(13.0f));
            errorLabel.setColour(juce::Label::textColourId, juce::Colour(0xffffa6a6));
            errorLabel.setText(juce::String(startupError), juce::dontSendNotification);
            addAndMakeVisible(errorLabel);

            bpmCaption.setText("TEMPO", juce::dontSendNotification);
            bpmCaption.setFont(juce::Font(12.0f, juce::Font::bold));
            bpmCaption.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            addAndMakeVisible(bpmCaption);

            bpmControl.onValueChange = [this](int bpm) {
                currentBpm = bpm;
                (void) transportClock.setTempoBpm(static_cast<double>(bpm));
                showParameterInfo("BPM", juce::String(bpm) + " BPM");
            };
            bpmControl.onHover = [this] {
                showParameterInfo("BPM", juce::String(bpmControlValue()) + " BPM");
            };
            bpmControl.onExit = [this] {
                parameterInfoHideCountdown = 18;
            };
            addAndMakeVisible(bpmControl);

            playButton.setButtonText("PLAY");
            playButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff8064c8));
            playButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            playButton.onClick = [this]
            {
                togglePlayPause();
                grabKeyboardFocus();
                refreshTransport();
            };
            addAndMakeVisible(playButton);

            stopButton.setButtonText("STOP");
            stopButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            stopButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            stopButton.onClick = [this]
            {
                trackOne.cancelRecording();
                trackTwo.cancelRecording();
                (void) transportClock.stopAndReset();
                grabKeyboardFocus();
                refreshTransport();
            };
            addAndMakeVisible(stopButton);

            recButton.setButtonText("REC");
            recButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xffa94f75));
            recButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            recButton.onClick = [this]
            {
                auto& recorder = selectedRecorder();
                if (!recorder.isRecording())
                    syncCompletedTakeToPatternModel();
                if (recorder.isRecording())
                    recorder.requestStopRecording();
                else
                {
                    const auto loopStart = transportClock.getLoopStartSamples();
                    const auto loopEnd = transportClock.getLoopEndSamples();
                    const bool hasCustomLoop = loopEnd > loopStart;
                    if (recModeBox.getSelectedId() == 2)
                    {
                        if (countInButton.getToggleState() && transportClock.isPlaying())
                            (void) transportClock.pause();
                        recorder.armRecordingNextLoop(countInButton.getToggleState());
                        if (!recorder.isRecordingMemoryAllocationFailed())
                        {
                            updateProjectLengthFromContent();
                            if (!countInButton.getToggleState() && !transportClock.isPlaying())
                                (void) transportClock.resume();
                        }
                    }
                    else
                    {
                        if (hasCustomLoop)
                        {
                            (void) transportClock.setPositionSamples(loopStart);
                            if (countInButton.getToggleState() && transportClock.isPlaying())
                                (void) transportClock.pause();
                        }
                        recorder.armRecording(countInButton.getToggleState());
                        if (!recorder.isRecordingMemoryAllocationFailed())
                        {
                            updateProjectLengthFromContent();
                            if (!countInButton.getToggleState() && !transportClock.isPlaying())
                                (void) transportClock.resume();
                        }
                    }
                }
                grabKeyboardFocus();
                refreshTransport();
            };
            addAndMakeVisible(recButton);

            recModeBox.addItem("IMMEDIATE", 1);
            recModeBox.addItem("NEXT LOOP", 2);
            recModeBox.setSelectedId(1, juce::dontSendNotification);
            recModeBox.setTooltip("Choose when REC starts recording");
            recModeBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff292536));
            recModeBox.setColour(juce::ComboBox::textColourId, juce::Colour(0xffeee9ff));
            recModeBox.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff514765));
            addAndMakeVisible(recModeBox);

            countInButton.setButtonText("COUNT IN");
            countInButton.setClickingTogglesState(true);
            countInButton.setToggleState(false, juce::dontSendNotification);
            countInButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            countInButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8064c8));
            countInButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            countInButton.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
            addAndMakeVisible(countInButton);

            metronomeButton.setButtonText("METRO");
            metronomeButton.setClickingTogglesState(true);
            metronomeButton.setToggleState(false, juce::dontSendNotification);
            metronomeButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            metronomeButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8064c8));
            metronomeButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            metronomeButton.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
            metronomeButton.onClick = [this]
            {
                setSelectedTrack(selectedTrack);
                trackOne.setMetronomeEnabled(selectedTrack == 0 && metronomeButton.getToggleState());
                trackTwo.setMetronomeEnabled(selectedTrack == 1 && metronomeButton.getToggleState());
                grabKeyboardFocus();
            };
            trackOne.setMetronomeEnabled(false);
            trackTwo.setMetronomeEnabled(false);
            addAndMakeVisible(metronomeButton);

            trackTitle.setText("TRACK 1", juce::dontSendNotification);
            trackTitle.setFont(juce::Font(15.0f, juce::Font::bold));
            trackTitle.setColour(juce::Label::textColourId, juce::Colour(0xffeee9ff));
            trackTitle.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
            trackTitle.setOpaque(true);
            trackTitle.onSelect = [this] { setSelectedTrack(0); };
            addAndMakeVisible(trackTitle);

            muteButton.setButtonText("");
            muteButton.setClickingTogglesState(true);
            muteButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            muteButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8064c8));
            muteButton.onClick = [this] { setSelectedTrack(0); patternPlayback.setMuted(muteButton.getToggleState()); };
            addAndMakeVisible(muteButton);

            volumeCaption.setText("VOLUME", juce::dontSendNotification);
            volumeCaption.setFont(juce::Font(10.0f, juce::Font::bold));
            volumeCaption.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            volumeCaption.onSelect = [this] { setSelectedTrack(0); };
            addAndMakeVisible(volumeCaption);

            volumeSlider.setSliderStyle(juce::Slider::LinearHorizontal);
            volumeSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            volumeSlider.setRange(-51.0, 20.0, 0.1);
            volumeSlider.setSliderSnapsToMousePosition(true);
            volumeSlider.setDoubleClickReturnValue(true, 0.0);
            volumeSlider.setValue(0.0, juce::dontSendNotification);
            trackOne.setVolumeDb(-51.0f);
            patternPlayback.setVolumeDb(0.0f);
            volumeSlider.setColour(juce::Slider::trackColourId, juce::Colour(0xff8064c8));
            volumeSlider.setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8caff));
            volumeSlider.onValueChange = [this]
            {
                setSelectedTrack(0);
                patternPlayback.setVolumeDb(static_cast<float>(volumeSlider.getValue()));
                showParameterInfo("TRACK 1 - VOLUME", volumeDisplayText(volumeSlider.getValue()));
            };
            volumeSlider.onHover = [this] { setSelectedTrack(0); showParameterInfo("TRACK 1 - VOLUME", volumeDisplayText(volumeSlider.getValue())); };
            volumeSlider.onExit = [this] { parameterInfoHideCountdown = 18; };
            volumeSlider.onContextMenu = [this]
            {
                juce::PopupMenu menu;
                menu.addItem(1, "Reset");
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&volumeSlider),
                    [this](int result)
                    {
                        if (result == 1) volumeSlider.setValue(0.0, juce::sendNotification);
                    });
            };
            addAndMakeVisible(volumeSlider);

            panCaption.setText("PAN", juce::dontSendNotification);
            panCaption.setFont(juce::Font(10.0f, juce::Font::bold));
            panCaption.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            panCaption.onSelect = [this] { setSelectedTrack(0); };
            addAndMakeVisible(panCaption);

            panKnob.setLookAndFeel(&panLookAndFeel);
            panKnob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            panKnob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            panKnob.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
            panKnob.setRange(-1.0, 1.0, 0.01);
            panKnob.setValue(0.0, juce::dontSendNotification);
            panKnob.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xff8064c8));
            panKnob.setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8caff));
            panKnob.onValueChange = [this]
            {
                setSelectedTrack(0);
                patternPlayback.setPan(static_cast<float>(panKnob.getValue()));
                showPanInfo();
            };
            panKnob.onHover = [this] { setSelectedTrack(0); showPanInfo(); };
            panKnob.onExit = [this] { parameterInfoHideCountdown = 18; };
            panKnob.onContextMenu = [this]
            {
                juce::PopupMenu menu;
                menu.addItem(1, "Reset");
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&panKnob),
                    [this](int result)
                    {
                        if (result == 1) panKnob.setValue(0.0, juce::sendNotification);
                    });
            };
            addAndMakeVisible(panKnob);

            addAndMakeVisible(trackGrid);
            addAndMakeVisible(trackGridTwo);
            trackGrid.setOnSelectTrack([this] { setSelectedTrack(0); });
            trackGridTwo.setOnSelectTrack([this] { setSelectedTrack(1); });

            trackTitleTwo.setText("TRACK 2", juce::dontSendNotification);
            trackTitleTwo.setFont(juce::Font(15.0f, juce::Font::bold));
            trackTitleTwo.setColour(juce::Label::textColourId, juce::Colour(0xffeee9ff));
            trackTitleTwo.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
            trackTitleTwo.setOpaque(true);
            trackTitleTwo.onSelect = [this] { setSelectedTrack(1); };
            addAndMakeVisible(trackTitleTwo);
            setSelectedTrack(0);

            muteButtonTwo.setButtonText("");
            muteButtonTwo.setClickingTogglesState(true);
            muteButtonTwo.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            muteButtonTwo.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff8064c8));
            muteButtonTwo.onClick = [this] { setSelectedTrack(1); patternPlaybackTwo.setMuted(muteButtonTwo.getToggleState()); };
            addAndMakeVisible(muteButtonTwo);

            volumeCaptionTwo.setText("VOLUME", juce::dontSendNotification);
            volumeCaptionTwo.setFont(juce::Font(10.0f, juce::Font::bold));
            volumeCaptionTwo.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            volumeCaptionTwo.onSelect = [this] { setSelectedTrack(1); };
            addAndMakeVisible(volumeCaptionTwo);
            volumeSliderTwo.setSliderStyle(juce::Slider::LinearHorizontal);
            volumeSliderTwo.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            volumeSliderTwo.setRange(-51.0, 20.0, 0.1);
            volumeSliderTwo.setSliderSnapsToMousePosition(true);
            volumeSliderTwo.setDoubleClickReturnValue(true, 0.0);
            volumeSliderTwo.setValue(0.0, juce::dontSendNotification);
            trackTwo.setVolumeDb(-51.0f);
            patternPlaybackTwo.setVolumeDb(0.0f);
            volumeSliderTwo.setColour(juce::Slider::trackColourId, juce::Colour(0xff8064c8));
            volumeSliderTwo.setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8caff));
            volumeSliderTwo.onValueChange = [this]
            {
                setSelectedTrack(1);
                patternPlaybackTwo.setVolumeDb(static_cast<float>(volumeSliderTwo.getValue()));
                showParameterInfo("TRACK 2 - VOLUME", volumeDisplayText(volumeSliderTwo.getValue()));
            };
            volumeSliderTwo.onHover = [this] { setSelectedTrack(1); showParameterInfo("TRACK 2 - VOLUME", volumeDisplayText(volumeSliderTwo.getValue())); };
            volumeSliderTwo.onExit = [this] { parameterInfoHideCountdown = 18; };
            volumeSliderTwo.onContextMenu = [this]
            {
                juce::PopupMenu menu; menu.addItem(1, "Reset");
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&volumeSliderTwo),
                    [this](int result) { if (result == 1) volumeSliderTwo.setValue(0.0, juce::sendNotification); });
            };
            addAndMakeVisible(volumeSliderTwo);

            panCaptionTwo.setText("PAN", juce::dontSendNotification);
            panCaptionTwo.setFont(juce::Font(10.0f, juce::Font::bold));
            panCaptionTwo.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            panCaptionTwo.onSelect = [this] { setSelectedTrack(1); };
            addAndMakeVisible(panCaptionTwo);
            panKnobTwo.setLookAndFeel(&panLookAndFeel);
            panKnobTwo.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            panKnobTwo.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            panKnobTwo.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
            panKnobTwo.setRange(-1.0, 1.0, 0.01);
            panKnobTwo.setValue(0.0, juce::dontSendNotification);
            panKnobTwo.onValueChange = [this]
            {
                setSelectedTrack(1);
                patternPlaybackTwo.setPan(static_cast<float>(panKnobTwo.getValue()));
                showParameterInfo("TRACK 2 - PAN", panDisplayText(panKnobTwo.getValue()));
            };
            panKnobTwo.onHover = [this] { setSelectedTrack(1); showParameterInfo("TRACK 2 - PAN", panDisplayText(panKnobTwo.getValue())); };
            panKnobTwo.onExit = [this] { parameterInfoHideCountdown = 18; };
            panKnobTwo.onContextMenu = [this]
            {
                juce::PopupMenu menu; menu.addItem(1, "Reset");
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&panKnobTwo),
                    [this](int result) { if (result == 1) panKnobTwo.setValue(0.0, juce::sendNotification); });
            };
            addAndMakeVisible(panKnobTwo);

            updateButton.setButtonText("CHECK FOR UPDATES");
            updateButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff514477));
            updateButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            updateButton.onClick = [this] { handleUpdateButton(); grabKeyboardFocus(); };
            addAndMakeVisible(updateButton);

            updateStatusLabel.setFont(juce::Font(13.0f));
            updateStatusLabel.setColour(juce::Label::textColourId, juce::Colour(0xffc9c0df));
            updateStatusLabel.setText("Beta updates", juce::dontSendNotification);
            addAndMakeVisible(updateStatusLabel);

            positionLabel.setFont(juce::Font(22.0f, juce::Font::bold));
            positionLabel.setColour(juce::Label::textColourId, juce::Colour(0xffeee9ff));
            positionLabel.setJustificationType(juce::Justification::centredLeft);
            addAndMakeVisible(positionLabel);

            refreshTransport();
            startTimerHz(20);
        }

        ~RootView() override
        {
            stopTimer();
            if (updateWorker.joinable())
                updateWorker.join();
        }

        void paint(juce::Graphics& graphics) override
        {
            graphics.fillAll(juce::Colour(0xff17151f));

            auto panel = getLocalBounds().reduced(28);
            panel.removeFromTop(116);
            graphics.setColour(juce::Colour(0xff211e2c));
            graphics.fillRoundedRectangle(panel.toFloat(), 16.0f);

            graphics.setColour(juce::Colour(0xff514765));
            graphics.drawRoundedRectangle(panel.toFloat(), 16.0f, 1.0f);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(44);
            auto header = area.removeFromTop(46);
            parameterInfoLabel.setBounds(header.removeFromLeft(190).withHeight(30).withY(header.getY() + 8));
            header.removeFromLeft(14);
            titleLabel.setBounds(header.removeFromLeft(270));
            auto actions = header.removeFromRight(90);
            settingsButton.setBounds(actions.removeFromRight(36).withHeight(32).withY(actions.getY() + 7));
            actions.removeFromRight(6);
            exportButton.setBounds(actions.removeFromRight(42).withHeight(30).withY(actions.getY() + 8));
            header.removeFromRight(10);
            engineStatusLabel.setBounds(header.removeFromRight(190));
            errorLabel.setBounds(area.removeFromTop(24));
            area.removeFromTop(20);

            auto panel = area.reduced(24, 18);
            bpmCaption.setBounds(0, 0, 0, 0);
            auto buttons = panel.removeFromTop(44);
            playButton.setBounds(buttons.removeFromLeft(76));
            buttons.removeFromLeft(8);
            stopButton.setBounds(buttons.removeFromLeft(76));
            buttons.removeFromLeft(8);
            recButton.setBounds(buttons.removeFromLeft(76));
            buttons.removeFromLeft(6);
            recModeBox.setBounds(buttons.removeFromLeft(112).withHeight(28).withY(buttons.getY() + 8));
            buttons.removeFromLeft(10);
            bpmControl.setBounds(buttons.removeFromLeft(112));
            buttons.removeFromLeft(8);
            countInButton.setBounds(buttons.removeFromLeft(76).withHeight(28).withY(buttons.getY() + 8));
            buttons.removeFromLeft(6);
            metronomeButton.setBounds(buttons.removeFromLeft(68).withHeight(28).withY(buttons.getY() + 8));

            panel.removeFromTop(16);
            positionLabel.setBounds(panel.removeFromTop(1));
            panel.removeFromTop(14);

            auto trackArea = panel.removeFromTop(276);
            auto trackControls = trackArea.removeFromLeft(230);
            auto firstControls = trackControls.removeFromTop(132);
            trackTitle.setBounds(firstControls.removeFromTop(24));
            volumeCaption.setBounds(firstControls.removeFromTop(14));
            volumeSlider.setBounds(firstControls.removeFromTop(22));
            auto panMuteRow = firstControls.removeFromTop(64);
            panCaption.setBounds(panMuteRow.removeFromLeft(58).removeFromTop(14));
            panKnob.setBounds(panMuteRow.removeFromLeft(64).withSizeKeepingCentre(58, 58));
            muteButton.setBounds(panMuteRow.removeFromLeft(36).withSizeKeepingCentre(32, 30));

            auto secondControls = trackControls.removeFromTop(132);
            trackTitleTwo.setBounds(secondControls.removeFromTop(24));
            volumeCaptionTwo.setBounds(secondControls.removeFromTop(14));
            volumeSliderTwo.setBounds(secondControls.removeFromTop(22));
            auto panMuteRowTwo = secondControls.removeFromTop(64);
            panCaptionTwo.setBounds(panMuteRowTwo.removeFromLeft(58).removeFromTop(14));
            panKnobTwo.setBounds(panMuteRowTwo.removeFromLeft(64).withSizeKeepingCentre(58, 58));
            muteButtonTwo.setBounds(panMuteRowTwo.removeFromLeft(36).withSizeKeepingCentre(32, 30));

            auto timelineArea = trackArea.reduced(8, 0);
            timelineArea.removeFromTop(4);
            auto firstGrid = timelineArea.removeFromTop(132);
            trackGrid.setBounds(firstGrid);
            timelineArea.removeFromTop(4);
            trackGridTwo.setBounds(timelineArea.removeFromTop(104));

            panel.removeFromTop(12);
            updateButton.setBounds(panel.removeFromTop(42).removeFromLeft(210));
            panel.removeFromTop(8);
            updateStatusLabel.setBounds(panel.removeFromTop(42));
        }

    private:
        void showAudioSettings()
        {
            auto& manager = audioEngine.getDeviceManager();
            auto& types = manager.getAvailableDeviceTypes();
            const auto activeTypeName = manager.getCurrentAudioDeviceType();
            juce::AudioIODeviceType* activeType = nullptr;
            for (auto* type : types)
            {
                if (type == nullptr) continue;
                type->scanForDevices();
                if (type->getTypeName() == activeTypeName) activeType = type;
            }
            if (activeType == nullptr)
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Audio Settings", "No active audio backend is available.");
                return;
            }

            const auto current = manager.getAudioDeviceSetup();
            juce::StringArray inputs;
            inputs.add("None");
            inputs.addArray(activeType->getDeviceNames(true));
            const auto outputs = activeType->getDeviceNames(false);
            if (outputs.isEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Audio Settings", "No audio output devices were found.");
                return;
            }

            auto* dialog = new juce::AlertWindow("Audio Settings", "Configure the devices used by Smax Loop.", juce::MessageBoxIconType::NoIcon);
            dialog->setColour(juce::AlertWindow::backgroundColourId, juce::Colour(0xff211e2c));
            dialog->addComboBox("input", inputs, "Audio Input");
            dialog->addComboBox("output", outputs, "Audio Output");

            auto* bufferSlider = new juce::Slider("Audio Buffer Size (samples)");
            bufferSlider->setSliderStyle(juce::Slider::LinearHorizontal);
            bufferSlider->setRange(144.0, 2048.0, 16.0);
            bufferSlider->setValue(static_cast<double>(juce::jlimit(144, 2048, current.bufferSize)),
                                   juce::dontSendNotification);
            bufferSlider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 220, 24);
            bufferSlider->textFromValueFunction = [](double samples)
            {
                return juce::String(static_cast<int>(std::round(samples))) + " samples / "
                    + juce::String(samples * 1000.0 / 48000.0, 2) + " ms";
            };
            bufferSlider->valueFromTextFunction = [](const juce::String& text)
            {
                return text.upToFirstOccurrenceOf(" ", false, false).getDoubleValue();
            };
            bufferSlider->setSize(520, 38);
            bufferSlider->setColour(juce::Slider::trackColourId, juce::Colour(0xff8064c8));
            bufferSlider->setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8caff));
            dialog->addTextBlock("Audio Buffer Size (samples)");
            dialog->addCustomComponent(bufferSlider);
            dialog->addTextBlock("Sample Rate: 48,000 Hz (fixed)");
            dialog->addButton("Apply", 1, juce::KeyPress(juce::KeyPress::returnKey));
            dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

            if (auto* input = dialog->getComboBoxComponent("input"))
            {
                const int index = inputs.indexOf(current.inputDeviceName);
                input->setSelectedId(index >= 0 ? index + 1 : 1, juce::dontSendNotification);
            }
            if (auto* output = dialog->getComboBoxComponent("output"))
            {
                const int index = outputs.indexOf(current.outputDeviceName);
                output->setSelectedId(index >= 0 ? index + 1 : 1, juce::dontSendNotification);
            }

            juce::Component::SafePointer<RootView> safeThis(this);
            dialog->enterModalState(true, juce::ModalCallbackFunction::create(
                [safeThis, dialog, bufferSlider, current, activeTypeName](int result)
                {
                    if (safeThis == nullptr || result != 1) return;

                    auto next = current;
                    if (auto* input = dialog->getComboBoxComponent("input"))
                    {
                        next.inputDeviceName = input->getText() == "None" ? juce::String() : input->getText();
                        next.useDefaultInputChannels = false;
                        next.inputChannels.clear();
                        if (next.inputDeviceName.isNotEmpty()) next.inputChannels.setRange(0, 1, true);
                    }
                    if (auto* output = dialog->getComboBoxComponent("output"))
                    {
                        next.outputDeviceName = output->getText();
                        next.useDefaultOutputChannels = false;
                        next.outputChannels.clear();
                        next.outputChannels.setRange(0, 2, true);
                    }

                    next.bufferSize = juce::jlimit(144, 2048, static_cast<int>(std::round(bufferSlider->getValue() / 16.0) * 16));
                    next.sampleRate = 48000.0;

                    smax::audio::AudioDeviceSelection selection;
                    selection.deviceTypeName = activeTypeName.toStdString();
                    selection.inputDeviceName = next.inputDeviceName.toStdString();
                    selection.outputDeviceName = next.outputDeviceName.toStdString();

                    smax::audio::AudioDeviceConfig config;
                    config.sampleRateHz = 48000.0;
                    config.bufferSizeSamples = next.bufferSize;
                    config.inputChannels = next.inputDeviceName.isNotEmpty() ? 1 : 0;
                    config.outputChannels = 2;

                    const auto applyResult = safeThis->audioEngine.applyConfiguration(selection, config);
                    if (!applyResult.succeeded())
                    {
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Audio Settings",
                            "Could not apply this audio configuration:\n" + juce::String(applyResult.message)
                            + "\n\nThe previous working configuration has been kept.");
                        return;
                    }

                    const auto applied = safeThis->audioEngine.getDeviceManager().getAudioDeviceSetup();
                    if (std::abs(applied.sampleRate - 48000.0) > 0.5)
                    {
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Audio Settings",
                            "The device did not accept 48,000 Hz. Please choose another device.");
                        return;
                    }
                    safeThis->showParameterInfo("AUDIO SETTINGS", juce::String(applied.bufferSize) + " samples / 48 kHz");
                }), true);
        }

        void showExportMenu()
        {
            juce::PopupMenu menu; menu.addItem(1, "Export WAV"); menu.addItem(2, "Export MP3");
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&exportButton), [this](int result) { if (result == 1) beginExport(false); else if (result == 2) beginExport(true); });
        }

        void beginExport(bool asMp3)
        {
            syncCompletedTakeToPatternModel();
            if ((patternModel.clipCount() == 0 && patternModelTwo.clipCount() == 0)
                || trackOne.isRecording() || trackTwo.isRecording())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                    "Export", "Record at least one complete Audio Pattern before exporting.");
                return;
            }
            const auto name = asMp3 ? "Smax Loop.mp3" : "Smax Loop.wav";
            exportChooser = std::make_unique<juce::FileChooser>(
                asMp3 ? "Export MP3" : "Export WAV",
                juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile(name),
                asMp3 ? "*.mp3" : "*.wav");
            exportChooser->launchAsync(
                juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [this, asMp3](const juce::FileChooser& chooser)
                {
                    const auto selected = chooser.getResult();
                    if (selected == juce::File()) return;
                    auto destination = selected;
                    const juce::String extension = asMp3 ? ".mp3" : ".wav";
                    if (!destination.getFileExtension().equalsIgnoreCase(extension))
                        destination = destination.withFileExtension(extension.substring(1));
                    exportAudio(destination, asMp3);
                });
        }

        void exportAudio(const juce::File& destination, bool asMp3)
        {
            const auto projectLength = transportClock.getProjectLengthSamples();
            const auto loopStart = transportClock.getLoopStartSamples();
            const auto loopEnd = transportClock.getLoopEndSamples();
            const bool exportLoop = loopEnd > loopStart && projectLength > 0;
            std::uint64_t timelineLength = 0;
            for (const auto& clip : patternModel.allClips())
                timelineLength = std::max(timelineLength, clip.timelineStart
                    + std::min(clip.visibleLength, clip.audibleLength()));
            for (const auto& clip : patternModelTwo.allClips())
                timelineLength = std::max(timelineLength, clip.timelineStart
                    + std::min(clip.visibleLength, clip.audibleLength()));
            if (timelineLength == 0)
                timelineLength = projectLength;
            const auto contentSamples = static_cast<std::size_t>(
                exportLoop ? loopEnd - loopStart : timelineLength);
            if (contentSamples == 0)
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Export failed", "The project timeline is empty.");
                return;
            }

            constexpr int tailSamples = 12000; // 250 ms at 48 kHz
            constexpr std::size_t fadeSamples = 1440; // 30 ms anti-click fade
            juce::AudioBuffer<float> rendered(2, static_cast<int>(contentSamples) + tailSamples);
            rendered.clear();

            const auto renderTrack = [&](const smax::audio::AudioPatternModel& model,
                                          const smax::audio::AudioPatternPlaybackProcessor& playback)
            {
                const float volume = playback.getVolumeDb();
                const float gain = playback.isMuted() || volume <= -50.5f
                    ? 0.0f : std::pow(10.0f, volume / 20.0f);
                const float pan = juce::jlimit(-1.0f, 1.0f, playback.getPan());
                if (gain <= 0.0f) return;
                for (std::size_t i = 0; i < contentSamples; ++i)
                {
                    const auto timelinePosition = exportLoop
                        ? loopStart + static_cast<std::uint64_t>(i)
                        : static_cast<std::uint64_t>(i);
                    for (const auto& clip : model.allClips())
                    {
                        if (timelinePosition < clip.timelineStart || timelinePosition >= clip.timelineEnd())
                            continue;
                        const auto relative = timelinePosition - clip.timelineStart;
                        if (relative >= clip.visibleLength || relative >= clip.audibleLength()
                            || clip.source == nullptr)
                            continue;
                        const auto sourceIndex = static_cast<std::size_t>(clip.sourceStart + relative);
                        if (sourceIndex >= clip.source->left.size() || sourceIndex >= clip.source->right.size())
                            continue;
                        const bool stereo = clip.source->stereo;
                        const float leftGain = gain * (stereo
                            ? (pan > 0.0f ? 1.0f - pan : 1.0f)
                            : std::sqrt(0.5f * (1.0f - pan)));
                        const float rightGain = gain * (stereo
                            ? (pan < 0.0f ? 1.0f + pan : 1.0f)
                            : std::sqrt(0.5f * (1.0f + pan)));
                        rendered.addSample(0, static_cast<int>(i), clip.source->left[sourceIndex] * leftGain);
                        rendered.addSample(1, static_cast<int>(i), clip.source->right[sourceIndex] * rightGain);
                    }
                }
            };
            renderTrack(patternModel, patternPlayback);
            renderTrack(patternModelTwo, patternPlaybackTwo);

            const auto fadeLength = std::min(contentSamples, fadeSamples);
            for (std::size_t i = 0; i < contentSamples; ++i)
            {
                const float fade = i >= contentSamples - fadeLength
                    ? static_cast<float>(contentSamples - i)
                        / static_cast<float>(std::max<std::size_t>(1, fadeLength))
                    : 1.0f;
                rendered.setSample(0, static_cast<int>(i),
                    rendered.getSample(0, static_cast<int>(i)) * fade);
                rendered.setSample(1, static_cast<int>(i),
                    rendered.getSample(1, static_cast<int>(i)) * fade);
            }

            bool success = false;
            juce::String error;
            if (asMp3)
            {
#if JUCE_WINDOWS
                success = writeMp3WithMediaFoundation(destination, rendered, error);
#else
                error = "MP3 export is currently supported on Windows only.";
#endif
            }
            else
            {
                juce::WavAudioFormat wav;
                auto stream = destination.createOutputStream();
                if (stream != nullptr)
                {
                    std::unique_ptr<juce::AudioFormatWriter> writer(
                        wav.createWriterFor(stream.release(), 48000.0, 2u, 24,
                                            juce::StringPairArray{}, 0));
                    success = writer != nullptr
                        && writer->writeFromAudioSampleBuffer(rendered, 0, rendered.getNumSamples());
                }
                if (!success) error = "Could not write the WAV file.";
            }
            if (success)
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                    "Export complete", "Saved: " + destination.getFullPathName());
            else
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "Export failed", error.isNotEmpty() ? error : "The file could not be exported.");
        }

        void showParameterInfo(const juce::String& name, const juce::String& value)
        {
            parameterInfoLabel.setText(name + "   " + value, juce::dontSendNotification);
            parameterInfoHideCountdown = 0;
        }

        int bpmControlValue() const { return currentBpm; }

        void setSelectedTrack(int index)
        {
            selectedTrack = juce::jlimit(0, 1, index);
            trackTitle.setColour(juce::Label::backgroundColourId,
                selectedTrack == 0 ? juce::Colour(0xff514477) : juce::Colours::transparentBlack);
            trackTitleTwo.setColour(juce::Label::backgroundColourId,
                selectedTrack == 1 ? juce::Colour(0xff514477) : juce::Colours::transparentBlack);
            trackTitle.repaint();
            trackTitleTwo.repaint();
        }

        static juce::String panDisplayText(double value)
        {
            const auto side = value < -0.005 ? "L" : (value > 0.005 ? "R" : "C");
            return juce::String(side) + "  " + juce::String(std::abs(value) * 100.0, 0) + "%";
        }

        smax::audio::TrackAudioProcessor& selectedRecorder()
        {
            return selectedTrack == 0 ? static_cast<smax::audio::TrackAudioProcessor&>(trackOne) : trackTwo;
        }

        void showPanInfo()
        {
            const auto pan = panKnob.getValue();
            const auto side = pan < -0.005 ? "L" : (pan > 0.005 ? "R" : "C");
            showParameterInfo("TRACK 1 - PAN", juce::String(side) + "  " + juce::String(std::abs(pan) * 100.0, 0) + "%");
        }

        static juce::String statusText(smax::audio::AudioEngineState::Status status)
        {
            using Status = smax::audio::AudioEngineState::Status;
            switch (status)
            {
                case Status::Stopped: return "Audio engine: Stopped";
                case Status::Starting: return "Audio engine: Starting...";
                case Status::Running: return "Audio engine: Running";
                case Status::Recovering: return "Audio engine: Reconnecting...";
                case Status::Failed: return "Audio engine: Failed";
            }
            return "Audio engine: Unknown";
        }

        enum class UpdateState { Idle, Checking, Available, Downloading, Downloaded, Applying, UpToDate, Failed };

        void advanceUpdateFlow()
        {
            const auto state = updateState.load();
            if (state == UpdateState::Available)
                startUpdateDownload();
            else if (state == UpdateState::Downloaded)
                applyDownloadedUpdate();
        }

        void timerCallback() override
        {
            if (parameterInfoHideCountdown > 0 && --parameterInfoHideCountdown == 0)
                parameterInfoLabel.setText("PARAMETER INFO", juce::dontSendNotification);

            trackOne.ensureRecordingCapacityAhead();
            trackTwo.ensureRecordingCapacityAhead();
            syncCompletedTakeToPatternModel();
            updateProjectLengthFromContent();

            const bool trackOneReachedTimelineLimit = trackOne.isRecordingCapacityExceeded();
            const bool trackTwoReachedTimelineLimit = trackTwo.isRecordingCapacityExceeded();
            bool newlyReachedTimelineLimit = false;
            if (trackOneReachedTimelineLimit && !recordingCapacityWarningShown)
            {
                showParameterInfo("TIMELINE LIMIT", "1000 BARS REACHED");
                recordingCapacityWarningShown = true;
                newlyReachedTimelineLimit = true;
            }
            if (trackTwoReachedTimelineLimit && !recordingCapacityWarningShownTwo)
            {
                showParameterInfo("TIMELINE LIMIT", "1000 BARS REACHED");
                recordingCapacityWarningShownTwo = true;
                newlyReachedTimelineLimit = true;
            }

            if (newlyReachedTimelineLimit)
            {
                // The completed take was imported above. Reset transport once
                // on the transition into the limit state; repeatedly queuing
                // StopAndReset here would prevent the user from pressing Play
                // again while the capacity flag remains latched until next REC.
                // Do not alter either TrackGrid's shared viewport.
                (void) transportClock.stopAndReset();
            }
            if (trackOne.isRecordingMemoryAllocationFailed() && !trackOne.isRecording()
                && !recordingMemoryWarningShown)
            {
                showParameterInfo("RECORDING MEMORY",
                    trackOne.getRecordingSamplesCaptured() > 0
                        ? "PARTIAL TAKE SAVED" : "COULD NOT START TAKE");
                recordingMemoryWarningShown = true;
            }
            if (trackTwo.isRecordingMemoryAllocationFailed() && !trackTwo.isRecording()
                && !recordingMemoryWarningShownTwo)
            {
                showParameterInfo("RECORDING MEMORY",
                    trackTwo.getRecordingSamplesCaptured() > 0
                        ? "PARTIAL TAKE SAVED" : "COULD NOT START TAKE");
                recordingMemoryWarningShownTwo = true;
            }
            if (!trackOne.isRecordingMemoryAllocationFailed()) recordingMemoryWarningShown = false;
            if (!trackTwo.isRecordingMemoryAllocationFailed()) recordingMemoryWarningShownTwo = false;
            if (!trackOne.isRecordingCapacityExceeded()) recordingCapacityWarningShown = false;
            if (!trackTwo.isRecordingCapacityExceeded()) recordingCapacityWarningShownTwo = false;
            refreshTransport();
            trackGrid.repaint();
            trackGridTwo.repaint();

            advanceUpdateFlow();
            refreshUpdateStatus();
        }

        void handleUpdateButton()
        {
            const auto state = updateState.load();
            if (state == UpdateState::Checking || state == UpdateState::Downloading
                || state == UpdateState::Downloaded || state == UpdateState::Applying
                || state == UpdateState::Available)
                return;

            // One click starts the complete check -> download -> install -> restart flow.
            startUpdateCheck();
        }

        void joinFinishedWorker()
        {
            if (updateWorker.joinable())
                updateWorker.join();
        }

        void startUpdateCheck()
        {
            joinFinishedWorker();
            updateState.store(UpdateState::Checking);
            setUpdateMessage("Checking the Smax Loop Beta channel...");
            updateWorker = std::thread([this]
            {
                try
                {
                    auto manager = std::make_unique<Velopack::UpdateManager>(
                        std::make_unique<Velopack::GithubSource>(
                            "https://github.com/Smaxboss/Smax-Loop-2", "", true));
                    auto update = manager->CheckForUpdates();
                    {
                        const std::lock_guard<std::mutex> lock(updateMutex);
                        updateManager = std::move(manager);
                        pendingUpdate = std::move(update);
                    }
                    if (pendingUpdate.has_value())
                    {
                        setUpdateMessage("A Beta update is available. Download it when ready.");
                        updateState.store(UpdateState::Available);
                    }
                    else
                    {
                        setUpdateMessage("You're up to date.");
                        updateState.store(UpdateState::UpToDate);
                    }
                }
                catch (const std::exception& error)
                {
                    setUpdateMessage(juce::String("Update check failed: ") + error.what());
                    updateState.store(UpdateState::Failed);
                }
                catch (...)
                {
                    setUpdateMessage("Update check failed due to an unknown error.");
                    updateState.store(UpdateState::Failed);
                }
            });
        }

        void startUpdateDownload()
        {
            joinFinishedWorker();
            updateState.store(UpdateState::Downloading);
            setUpdateMessage("Downloading the update. Please keep Smax Loop open...");
            updateWorker = std::thread([this]
            {
                try
                {
                    const std::lock_guard<std::mutex> lock(updateMutex);
                    if (!updateManager || !pendingUpdate)
                        throw std::runtime_error("The update information is no longer available. Check again.");
                    updateManager->DownloadUpdates(*pendingUpdate);
                    setUpdateMessage("Download complete. Preparing installation and restart...");
                    updateState.store(UpdateState::Downloaded);
                }
                catch (const std::exception& error)
                {
                    setUpdateMessage(juce::String("Download failed: ") + error.what());
                    updateState.store(UpdateState::Failed);
                }
                catch (...)
                {
                    setUpdateMessage("Download failed due to an unknown error.");
                    updateState.store(UpdateState::Failed);
                }
            });
        }

        void applyDownloadedUpdate()
        {
            updateState.store(UpdateState::Applying);
            updateButton.setEnabled(false);
            setUpdateMessage("Preparing the update. Smax Loop will restart...");
            try
            {
                // Stop the audio engine and recovery loop before handing control to the installer.
                onPrepareToApplyUpdate();
                {
                    const std::lock_guard<std::mutex> lock(updateMutex);
                    if (!updateManager || !pendingUpdate)
                        throw std::runtime_error("The downloaded update could not be found. Please check again.");
                    updateManager->WaitExitThenApplyUpdates(*pendingUpdate, false, true);
                }
                juce::JUCEApplication::getInstance()->systemRequestedQuit();
            }
            catch (const std::exception& error)
            {
                updateState.store(UpdateState::Failed);
                updateButton.setEnabled(true);
                setUpdateMessage(juce::String("Could not start the installer: ") + error.what());
            }
        }

        void setUpdateMessage(const juce::String& message)
        {
            const std::lock_guard<std::mutex> lock(updateMessageMutex);
            updateMessage = message;
        }

        void refreshUpdateStatus()
        {
            const auto state = updateState.load();
            juce::String buttonText = "CHECK FOR UPDATES";
            bool enabled = true;
            switch (state)
            {
                case UpdateState::Checking: buttonText = "CHECKING..."; enabled = false; break;
                case UpdateState::Available: buttonText = "PREPARING UPDATE..."; enabled = false; break;
                case UpdateState::Downloading: buttonText = "DOWNLOADING..."; enabled = false; break;
                case UpdateState::Downloaded: buttonText = "RESTARTING..."; enabled = false; break;
                case UpdateState::Applying: buttonText = "INSTALLING..."; enabled = false; break;
                case UpdateState::UpToDate: buttonText = "CHECK FOR UPDATES"; break;
                case UpdateState::Failed: buttonText = "RETRY"; break;
                case UpdateState::Idle: break;
            }
            updateButton.setButtonText(buttonText);
            updateButton.setEnabled(enabled);
            const std::lock_guard<std::mutex> lock(updateMessageMutex);
            updateStatusLabel.setText(updateMessage, juce::dontSendNotification);
        }

        void updateProjectLengthFromContent()
        {
            std::uint64_t furthestContentEnd = 0;
            for (const auto& clip : patternModel.allClips())
                furthestContentEnd = std::max(furthestContentEnd, clip.timelineEnd());
            for (const auto& clip : patternModelTwo.allClips())
                furthestContentEnd = std::max(furthestContentEnd, clip.timelineEnd());

            const bool recording = trackOne.isRecording() || trackTwo.isRecording();
            if (trackOne.isRecording())
                furthestContentEnd = std::max(furthestContentEnd, trackOne.getRecordingEndPositionSamples());
            if (trackTwo.isRecording())
                furthestContentEnd = std::max(furthestContentEnd, trackTwo.getRecordingEndPositionSamples());

            const auto desiredLength = smax::transport::calculateProjectLengthSamples(
                transportClock.getMinimumProjectLengthSamples(),
                transportClock.getSamplesPerBar(),
                furthestContentEnd,
                transportClock.getLoopEndSamples(),
                smax::transport::maximumProjectBars);
            (void) transportClock.setProjectLengthSamples(desiredLength);
            patternModel.setTimelineLength(transportClock.getMaximumProjectLengthSamples());
            patternModel.setMaximumTimelineLength(transportClock.getMaximumProjectLengthSamples());
            patternModelTwo.setTimelineLength(transportClock.getMaximumProjectLengthSamples());
            patternModelTwo.setMaximumTimelineLength(transportClock.getMaximumProjectLengthSamples());

            if (recording)
                transportClock.setPlaybackEndSamples(transportClock.getMaximumProjectLengthSamples());
            else
                transportClock.setPlaybackEndSamples(furthestContentEnd > 0
                    ? furthestContentEnd : transportClock.getSamplesPerBar());
        }

        void syncCompletedTakeToPatternModel()
        {
            const auto generationOne = trackOne.getCompletedTakeGeneration();
            if (generationOne != lastImportedTakeGeneration)
            {
                std::vector<float> left, right;
                if (trackOne.copyClipSamples(left, right) && !left.empty() && right.size() == left.size())
                {
                    auto source = std::make_shared<smax::audio::AudioPatternSource>();
                    source->left = std::move(left);
                    source->right = std::move(right);
                    source->stereo = trackOne.isStereoClip();
                    const auto clipId = patternModel.addRecording(source, trackOne.getClipStartPositionSamples());
                    if (clipId != 0)
                    {
                        retainedPatternSources.push_back(std::move(source));
                        (void) patternModel.select(clipId);
                        patternPlayback.setPatterns(patternModel);
                        lastImportedTakeGeneration = generationOne;
                    }
                }
            }

            const auto generationTwo = trackTwo.getCompletedTakeGeneration();
            if (generationTwo != lastImportedTakeGenerationTwo)
            {
                std::vector<float> left, right;
                if (trackTwo.copyClipSamples(left, right) && !left.empty() && right.size() == left.size())
                {
                    auto source = std::make_shared<smax::audio::AudioPatternSource>();
                    source->left = std::move(left);
                    source->right = std::move(right);
                    source->stereo = trackTwo.isStereoClip();
                    const auto clipId = patternModelTwo.addRecording(source, trackTwo.getClipStartPositionSamples());
                    if (clipId != 0)
                    {
                        retainedPatternSources.push_back(std::move(source));
                        (void) patternModelTwo.select(clipId);
                        patternPlaybackTwo.setPatterns(patternModelTwo);
                        lastImportedTakeGenerationTwo = generationTwo;
                    }
                }
            }
        }

        void togglePlayPause()
        {
            if (selectedRecorder().isCountInActive()
                || trackOne.isRecording() || trackTwo.isRecording()) return;
            updateProjectLengthFromContent();
            if (transportClock.isPlaying()) { (void) transportClock.pause(); return; }
            const bool projectIsEmpty = patternModel.clipCount() == 0
                && patternModelTwo.clipCount() == 0;
            const bool hasLoopRegion = transportClock.getLoopEndSamples()
                > transportClock.getLoopStartSamples();
            if (projectIsEmpty && !hasLoopRegion)
            {
                (void) transportClock.startFromBeginning();
                return;
            }
            const auto snapshot = transportClock.getSnapshot();
            if (transportClock.getCheckpointSamples() > 0 || (snapshot && snapshot->samplePosition > 0))
                (void) transportClock.resume();
            else
                (void) transportClock.startFromBeginning();
        }

        bool keyPressed(const juce::KeyPress& key) override
        {
            if (key.getKeyCode() == juce::KeyPress::spaceKey
                && !key.getModifiers().isCommandDown() && !key.getModifiers().isAltDown()
                && !key.getModifiers().isCtrlDown())
            {
                if (audioEngine.getStatus() == smax::audio::AudioEngineState::Status::Running)
                { togglePlayPause(); refreshTransport(); }
                return true;
            }
            return false;
        }

        void refreshTransport()
        {
            const auto engineStatus = audioEngine.getStatus();
            const bool engineRunning = engineStatus == smax::audio::AudioEngineState::Status::Running;
            const bool playing = transportClock.isPlaying();

            engineStatusLabel.setText(statusText(engineStatus), juce::dontSendNotification);
            playButton.setButtonText(playing ? "PAUSE" : "PLAY");
            playButton.setEnabled(engineRunning && !trackOne.isRecording()
                && !trackTwo.isRecording());
            stopButton.setEnabled(engineRunning);
            // REC is a toggle: it must remain clickable while recording/count-in
            // so the user can finish a take at any time.
            recButton.setEnabled(engineRunning);
            auto& recorder = selectedRecorder();
            const bool armedForNextLoop = recorder.isWaitingForLoopBoundary();
            recButton.setButtonText(armedForNextLoop ? "ARMED" : "REC");
            recButton.setColour(juce::TextButton::buttonColourId,
                armedForNextLoop ? juce::Colour(0xff805b39) : juce::Colour(0xffa94f75));
            recModeBox.setEnabled(engineRunning && !recorder.isRecording());
            bpmControl.setEnabled(engineRunning && !playing && !recorder.isCountInActive() && !recorder.isRecording());

            if (const auto snapshot = transportClock.getSnapshot())
            {
                positionLabel.setText("", juce::dontSendNotification);
            }
            else
            {
                positionLabel.setText("", juce::dontSendNotification);
            }
        }

        smax::transport::TransportClock& transportClock;
        smax::audio::AudioEngine& audioEngine;
        smax::audio::TrackOneProcessor& trackOne;
        smax::audio::TrackAudioProcessor& trackTwo;
        smax::audio::AudioPatternPlaybackProcessor& patternPlayback;
        smax::audio::AudioPatternPlaybackProcessor& patternPlaybackTwo;
        smax::audio::AudioPatternModel patternModel;
        smax::audio::AudioPatternModel patternModelTwo;
        std::vector<std::shared_ptr<const smax::audio::AudioPatternSource>> retainedPatternSources;
        std::uint64_t lastImportedTakeGeneration = 0;
        std::uint64_t lastImportedTakeGenerationTwo = 0;
        bool recordingCapacityWarningShown = false;
        bool recordingCapacityWarningShownTwo = false;
        bool recordingMemoryWarningShown = false;
        bool recordingMemoryWarningShownTwo = false;
        juce::Label parameterInfoLabel;
        int currentBpm = 120;
        int parameterInfoHideCountdown = 0;
        juce::Label titleLabel;
        juce::Label engineStatusLabel;
        GearIconButton settingsButton;
        juce::TextButton exportButton;
        std::unique_ptr<juce::FileChooser> exportChooser;
        juce::Label errorLabel;
        juce::Label bpmCaption;
        BpmDigitControl bpmControl;
        juce::TextButton playButton;
        juce::TextButton stopButton;
        juce::TextButton recButton;
        juce::ComboBox recModeBox;
        juce::TextButton countInButton;
        juce::TextButton metronomeButton;
        TrackSelectLabel trackTitle;
        TrackSelectLabel trackTitleTwo;
        MuteIconButton muteButton;
        MuteIconButton muteButtonTwo;
        TrackSelectLabel volumeCaption;
        ParameterSlider volumeSlider;
        TrackSelectLabel volumeCaptionTwo;
        ParameterSlider volumeSliderTwo;
        TrackSelectLabel panCaption;
        PanKnobLookAndFeel panLookAndFeel;
        ParameterSlider panKnob;
        TrackSelectLabel panCaptionTwo;
        ParameterSlider panKnobTwo;
        TimelineViewport timelineViewport;
        TrackGrid trackGrid;
        TrackGrid trackGridTwo;
        int selectedTrack = 0;
        juce::Label positionLabel;
        juce::TextButton updateButton;
        juce::Label updateStatusLabel;
        std::function<void()> onPrepareToApplyUpdate;
        std::thread updateWorker;
        std::atomic<UpdateState> updateState { UpdateState::Idle };
        std::mutex updateMutex;
        std::unique_ptr<Velopack::UpdateManager> updateManager;
        std::optional<Velopack::UpdateInfo> pendingUpdate;
        std::mutex updateMessageMutex;
        juce::String updateMessage;
    };

    class MainWindow final : public juce::DocumentWindow
    {
    public:
        explicit MainWindow(const juce::String& name)
            : DocumentWindow(name,
                             juce::Colour(0xff17151f),
                             DocumentWindow::allButtons),
              recoveryScheduler(audioEngine)
        {
            // Register the transport before device startup so it is prepared
            // with the actual device sample rate and runs inside the audio chain.
            if (!audioEngine.addProcessor(transportClock))
            {
                startupError = "Transport clock could not be registered with the audio engine.";
            }
            else if (!audioEngine.addProcessor(trackOneProcessor))
            {
                startupError = "Track 1 processor could not be registered with the audio engine.";
            }
            else if (!audioEngine.addProcessor(trackTwoProcessor))
            {
                startupError = "Track 2 processor could not be registered with the audio engine.";
            }
            else if (!audioEngine.addProcessor(patternPlaybackProcessor))
            {
                startupError = "Audio Pattern playback processor could not be registered with the audio engine.";
            }
            else if (!audioEngine.addProcessor(patternPlaybackTwoProcessor))
            {
                startupError = "Track 2 Audio Pattern playback processor could not be registered with the audio engine.";
            }
            else
            {
                // Start immediately with the devices Windows currently marks as
                // default. The actual backend rate and buffer are adopted automatically.
                const auto startResult = audioEngine.startWithSystemDefaults();
                if (!startResult.succeeded())
                    startupError = startResult.message;
            }

            recoveryScheduler.start();
            setUsingNativeTitleBar(true);
            setContentOwned(new RootView(transportClock, audioEngine, trackOneProcessor,
                                         patternPlaybackProcessor, trackTwoProcessor,
                                         patternPlaybackTwoProcessor, startupError, [this]
            {
                recoveryScheduler.stop();
                audioEngine.stop();
            }), true);
            centreWithSize(1120, 720);
            setResizable(true, true);
            setVisible(true);
        }

        ~MainWindow() override
        {
            recoveryScheduler.stop();
            audioEngine.stop();
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        // Declaration order is intentional: the non-owning processor must
        // outlive AudioEngine and its processor chain.
        smax::transport::TransportClock transportClock;
        smax::audio::TrackOneProcessor trackOneProcessor { transportClock };
        smax::audio::TrackAudioProcessor trackTwoProcessor { transportClock };
        smax::audio::AudioPatternPlaybackProcessor patternPlaybackProcessor { transportClock };
        smax::audio::AudioPatternPlaybackProcessor patternPlaybackTwoProcessor { transportClock };
        smax::audio::AudioEngine audioEngine;
        smax::app::AudioEngineRecoveryScheduler recoveryScheduler;
        std::string startupError;
    };

    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION(SmaxLoopApplication)
