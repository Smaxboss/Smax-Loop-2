#include "LoopEngine.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace {
const juce::Colour bg(0xfff7f5fb), panel(0xffffffff), ink(0xff292533);
const juce::Colour lavender(0xff9b83d5), muted(0xff817b8d);
}

class MainComponent final : public juce::Component, private juce::Timer {
public:
    MainComponent() {
        setSize(980, 680);
        deviceManager.initialise(1, 2, nullptr, true);
        deviceManager.addAudioCallback(&engine);

        title.setText("Smax Loop", juce::dontSendNotification);
        title.setFont(juce::Font(juce::FontOptions(30.0f, juce::Font::bold)));
        title.setColour(juce::Label::textColourId, ink);
        addAndMakeVisible(title);

        subtitle.setText("A simple space for live looping.", juce::dontSendNotification);
        subtitle.setColour(juce::Label::textColourId, muted);
        addAndMakeVisible(subtitle);

        addButton(playButton, "PLAY / STOP", [this] { engine.togglePlayback(); });
        addButton(settingsButton, "AUDIO SETTINGS", [this] { showAudioSettings(); });

        for (int i = 0; i < 3; ++i) {
            tracks[i].name.setText("TRACK " + juce::String(i + 1), juce::dontSendNotification);
            tracks[i].name.setColour(juce::Label::textColourId, ink);
            tracks[i].name.setFont(juce::Font(juce::FontOptions(16.0f, juce::Font::bold)));
            addAndMakeVisible(tracks[i].name);
            addButton(tracks[i].record, i == 0 ? "REC" : "OVERDUB", [this, i] {
                if (engine.recordingTrackIndex() == i) engine.stopRecording();
                else engine.startRecording(i);
            });
            addButton(tracks[i].clear, "CLEAR", [this, i] { engine.clearTrack(i); });
        }
        status.setColour(juce::Label::textColourId, muted);
        addAndMakeVisible(status);
        startTimerHz(20);
    }

    ~MainComponent() override { deviceManager.removeAudioCallback(&engine); }

    void paint(juce::Graphics& g) override {
        g.fillAll(bg);
        g.setColour(panel);
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(22).withTrimmedTop(82.0f), 18.0f);
        g.setColour(juce::Colour(0xffe9e4f0));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(22).withTrimmedTop(82.0f), 18.0f, 1.0f);

        for (int i = 0; i < 3; ++i) {
            auto area = trackAreas[i].toFloat();
            g.setColour(juce::Colour(0xfff3f0f8));
            g.fillRoundedRectangle(area, 12.0f);
            g.setColour(lavender.withAlpha(0.7f));
            const float center = area.getCentreY();
            g.drawLine(area.getX() + 18, center, area.getRight() - 18, center, 1.0f);
            const int layers = engine.layerCount(i);
            for (int l = 0; l < layers; ++l) {
                const float inset = 22.0f + static_cast<float>(l % 4) * 3.0f;
                g.setColour(lavender.withAlpha(0.18f + 0.08f * static_cast<float>(l % 3)));
                g.fillRoundedRectangle(area.withTrimmedLeft(inset).withTrimmedRight(inset), 4.0f);
            }
        }
    }

    void resized() override {
        auto bounds = getLocalBounds().reduced(36);
        title.setBounds(bounds.removeFromTop(42));
        subtitle.setBounds(bounds.removeFromTop(28));
        bounds.removeFromTop(16);
        auto top = bounds.removeFromTop(48);
        playButton.setBounds(top.removeFromLeft(150));
        settingsButton.setBounds(top.removeFromRight(170));
        bounds.removeFromTop(18);
        for (int i = 0; i < 3; ++i) {
            auto row = bounds.removeFromTop(128);
            tracks[i].name.setBounds(row.removeFromLeft(105).withHeight(30).translated(0, 8));
            tracks[i].clear.setBounds(row.removeFromRight(88).withHeight(34).translated(0, 6));
            tracks[i].record.setBounds(row.removeFromRight(112).withHeight(34).translated(0, 6));
            trackAreas[i] = row.reduced(8, 8);
        }
        status.setBounds(bounds.removeFromTop(30));
    }

private:
    struct TrackControls { juce::Label name; juce::TextButton record, clear; };
    LoopEngine engine;
    juce::AudioDeviceManager deviceManager;
    juce::Label title, subtitle, status;
    juce::TextButton playButton, settingsButton;
    std::array<TrackControls, 3> tracks;
    std::array<juce::Rectangle<int>, 3> trackAreas;

    void addButton(juce::TextButton& button, const juce::String& text,
                   std::function<void()> action) {
        button.setButtonText(text);
        button.setColour(juce::TextButton::buttonColourId, lavender);
        button.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void showAudioSettings() {
        juce::DialogWindow::LaunchOptions options;
        options.dialogTitle = "Audio settings";
        options.dialogBackgroundColour = bg;
        options.content.setOwned(new juce::AudioDeviceSelectorComponent(
            deviceManager, 0, 2, 1, 2, false, false, true, false));
        options.content->setSize(560, 420);
        options.launchAsync();
    }

    void timerCallback() override {
        const auto rate = engine.sampleRate();
        status.setText("WASAPI / system audio  ·  " + juce::String(rate, 0)
            + " Hz  ·  " + (engine.isRecording() ? "Recording" : engine.isPlaying() ? "Playing" : "Ready")
            + "  ·  Playback monitoring only", juce::dontSendNotification);
        repaint();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

class SmaxLoopApplication final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Smax Loop"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String&) override {
        window = std::make_unique<juce::DocumentWindow>("Smax Loop", bg,
            juce::DocumentWindow::allButtons);
        window->setUsingNativeTitleBar(true);
        window->setContentOwned(new MainComponent(), true);
        window->centreWithSize(window->getWidth(), window->getHeight());
        window->setResizable(true, true);
        window->setVisible(true);
    }
    void shutdown() override { window.reset(); }
private:
    std::unique_ptr<juce::DocumentWindow> window;
};

START_JUCE_APPLICATION(SmaxLoopApplication)
