#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <functional>
#include <memory>
#include <utility>

#include "../core/ProjectState.hpp"
#include "../core/Transport.hpp"

namespace {
const auto bg = juce::Colour(0xfff6f3fa);
const auto panel = juce::Colour(0xffffffff);
const auto ink = juce::Colour(0xff292533);
const auto mutedInk = juce::Colour(0xff817b8d);
const auto lavender = juce::Colour(0xff8065bd);
const auto line = juce::Colour(0xffe8e2ef);
const auto lane = juce::Colour(0xfffbfaff);

class TrackStrip final : public juce::Component {
public:
    TrackStrip(int index, smax::v2::Channel& channel,
               std::function<void(int)> onFocus)
        : index_(index), channel_(channel), onFocus_(std::move(onFocus)) {
        name_.setText(channel_.name, juce::dontSendNotification);
        name_.setColour(juce::Label::textColourId, ink);
        name_.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
        addAndMakeVisible(name_);

        mute_.setButtonText(channel_.muted ? "M" : "M");
        mute_.setClickingTogglesState(true);
        mute_.setToggleState(channel_.muted, juce::dontSendNotification);
        mute_.onClick = [this] {
            channel_.muted = mute_.getToggleState();
            mute_.setColour(juce::TextButton::buttonColourId,
                            channel_.muted ? juce::Colour(0xffffe5e8) : juce::Colour(0xffeee9f7));
            mute_.setColour(juce::TextButton::textColourOffId,
                            channel_.muted ? juce::Colour(0xffb64256) : lavender);
        };
        mute_.setColour(juce::TextButton::buttonColourId,
                        channel_.muted ? juce::Colour(0xffffe5e8) : juce::Colour(0xffeee9f7));
        mute_.setColour(juce::TextButton::textColourOffId,
                        channel_.muted ? juce::Colour(0xffb64256) : lavender);
        addAndMakeVisible(mute_);

        gain_.setSliderStyle(juce::Slider::LinearHorizontal);
        gain_.setRange(-20.0, 20.0, 0.1);
        gain_.setValue(channel_.gainDb, juce::dontSendNotification);
        gain_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 22);
        gain_.setTextValueSuffix(" dB");
        gain_.setColour(juce::Slider::trackColourId, lavender);
        gain_.setColour(juce::Slider::thumbColourId, lavender);
        gain_.setColour(juce::Slider::textBoxTextColourId, ink);
        gain_.setColour(juce::Slider::textBoxBackgroundColourId, bg);
        gain_.onValueChange = [this] { channel_.gainDb = static_cast<float>(gain_.getValue()); };
        addAndMakeVisible(gain_);

        clear_.setButtonText("Clear");
        clear_.setEnabled(false);
        clear_.setColour(juce::TextButton::buttonColourId, bg);
        clear_.setColour(juce::TextButton::textColourOffId, mutedInk);
        clear_.onClick = [] {};
        addAndMakeVisible(clear_);
    }

    void paint(juce::Graphics& g) override {
        g.setColour(panel);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 12.0f);
        g.setColour(line);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 12.0f, 1.0f);
        g.setColour(lavender.withAlpha(0.12f));
        g.fillRoundedRectangle(juce::Rectangle<float>(12.0f, 14.0f, 5.0f, 28.0f), 2.0f);
        g.setColour(mutedInk);
        g.setFont(juce::Font(juce::FontOptions(10.0f)));
        g.drawText("TRACK " + juce::String(index_ + 1), 26, 12, 90, 16,
                   juce::Justification::centredLeft);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(14, 10);
        r.removeFromTop(18);
        name_.setBounds(r.removeFromTop(24));
        r.removeFromTop(5);
        auto controls = r.removeFromTop(30);
        mute_.setBounds(controls.removeFromLeft(34).withSizeKeepingCentre(30, 26));
        clear_.setBounds(controls.removeFromRight(54).withSizeKeepingCentre(50, 24));
        gain_.setBounds(controls);
    }

    void mouseDown(const juce::MouseEvent&) override {
        if (onFocus_) onFocus_(index_);
    }

private:
    int index_{};
    smax::v2::Channel& channel_;
    std::function<void(int)> onFocus_;
    juce::Label name_;
    juce::TextButton mute_, clear_;
    juce::Slider gain_;
};

class ArrangementCanvas final : public juce::Component {
public:
    explicit ArrangementCanvas(std::function<void(int)> onFocus)
        : onFocus_(std::move(onFocus)) {
        setInterceptsMouseClicks(true, true);
    }

    void setFocusedTrack(int index) { focusedTrack_ = index; repaint(); }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds().toFloat();
        g.setColour(panel);
        g.fillRoundedRectangle(bounds, 14.0f);
        g.setColour(line);
        g.drawRoundedRectangle(bounds.reduced(0.5f), 14.0f, 1.0f);

        auto area = getLocalBounds().reduced(18, 14);
        auto ruler = area.removeFromTop(34);
        g.setColour(mutedInk);
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("BAR", ruler.removeFromLeft(42), juce::Justification::centredLeft);
        const int gridX = getLocalBounds().getX() + 64;
        const int gridW = getLocalBounds().getRight() - gridX - 18;
        for (int bar = 1; bar <= 8; ++bar) {
            const int x = gridX + (bar - 1) * gridW / 8;
            g.setColour(mutedInk);
            g.drawText(juce::String(bar), x + 4, 15, 28, 18,
                       juce::Justification::centredLeft);
            g.setColour(line);
            g.drawLine(static_cast<float>(x), 40.0f,
                       static_cast<float>(x), static_cast<float>(getHeight() - 14), 1.0f);
        }

        const int rowTop = 48;
        const int rowHeight = (getHeight() - 62) / 3;
        for (int i = 0; i < 3; ++i) {
            auto row = juce::Rectangle<float>(static_cast<float>(gridX),
                static_cast<float>(rowTop + i * rowHeight),
                static_cast<float>(gridW), static_cast<float>(rowHeight - 8));
            g.setColour(i == focusedTrack_ ? juce::Colour(0xfff5f0ff) : lane);
            g.fillRoundedRectangle(row, 8.0f);
            g.setColour(i == focusedTrack_ ? lavender.withAlpha(0.65f) : line);
            g.drawRoundedRectangle(row, 8.0f, 1.0f);
            g.setColour(mutedInk);
            g.setFont(juce::Font(juce::FontOptions(11.0f)));
            g.drawText("Empty loop slot", row.withTrimmedLeft(10.0f).toNearestInt(),
                       juce::Justification::centredLeft);
        }
        g.setColour(mutedInk);
        g.setFont(juce::Font(juce::FontOptions(11.0f)));
        g.drawText("Click a lane to focus its editor", 18, getHeight() - 24,
                   getWidth() - 36, 16, juce::Justification::centredLeft);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        const int rowTop = 48;
        const int rowHeight = (getHeight() - 62) / 3;
        const int index = juce::jlimit(0, 2, (e.y - rowTop) / juce::jmax(1, rowHeight));
        focusedTrack_ = index;
        if (onFocus_) onFocus_(index);
        repaint();
    }

private:
    std::function<void(int)> onFocus_;
    int focusedTrack_{0};
};

class SmaxLoopApp final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Smax Loop"; }
    const juce::String getApplicationVersion() override { return "0.3.0-dev"; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String&) override {
        window_ = std::make_unique<MainWindow>();
        window_->setVisible(true);
    }
    void shutdown() override { window_.reset(); }

private:
    class MainComponent final : public juce::AudioAppComponent, private juce::Timer {
    public:
        MainComponent() : arrangement_([this](int index) {
            focusedEditorTrack_ = index;
            arrangement_.setFocusedTrack(index);
            editorStatus_.setText("Focused editor: " + project_.channels()[static_cast<size_t>(index)].name,
                                  juce::dontSendNotification);
        }) {
            setSize(1120, 760);
            title_.setText("Smax Loop", juce::dontSendNotification);
            title_.setFont(juce::Font(juce::FontOptions(26.0f, juce::Font::bold)));
            title_.setColour(juce::Label::textColourId, ink);
            addAndMakeVisible(title_);

            subtitle_.setText("Arrangement", juce::dontSendNotification);
            subtitle_.setColour(juce::Label::textColourId, mutedInk);
            addAndMakeVisible(subtitle_);

            play_.setButtonText("PLAY");
            play_.onClick = [this] { transport_.play(); };
            addAndMakeVisible(play_);
            stop_.setButtonText("STOP");
            stop_.onClick = [this] { transport_.stop(); };
            addAndMakeVisible(stop_);

            bpmLabel_.setText("BPM", juce::dontSendNotification);
            bpmLabel_.setColour(juce::Label::textColourId, mutedInk);
            addAndMakeVisible(bpmLabel_);
            bpm_.setRange(40.0, 240.0, 1.0);
            bpm_.setValue(120.0, juce::dontSendNotification);
            bpm_.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 58, 28);
            bpm_.setColour(juce::Slider::textBoxTextColourId, ink);
            bpm_.onValueChange = [this] { transport_.setTempo(bpm_.getValue()); };
            addAndMakeVisible(bpm_);

            targetLabel_.setText("REC TARGET", juce::dontSendNotification);
            targetLabel_.setColour(juce::Label::textColourId, mutedInk);
            addAndMakeVisible(targetLabel_);
            target_.addItem("Track 1", 1);
            target_.addItem("Track 2", 2);
            target_.addItem("Track 3", 3);
            target_.setSelectedId(1, juce::dontSendNotification);
            target_.onChange = [this] {
                selectedInstrument_ = target_.getSelectedId() - 1;
                targetStatus_.setText("Next recording target: Track " + juce::String(selectedInstrument_ + 1),
                                      juce::dontSendNotification);
            };
            addAndMakeVisible(target_);

            for (int i = 0; i < 3; ++i) {
                tracks_[static_cast<size_t>(i)] = std::make_unique<TrackStrip>(
                    i, project_.channels()[static_cast<size_t>(i)],
                    [this](int index) {
                        focusedEditorTrack_ = index;
                        arrangement_.setFocusedTrack(index);
                        editorStatus_.setText("Focused editor: " + project_.channels()[static_cast<size_t>(index)].name,
                                              juce::dontSendNotification);
                    });
                addAndMakeVisible(*tracks_[static_cast<size_t>(i)]);
            }

            addAndMakeVisible(arrangement_);
            editorStatus_.setText("Focused editor: Track 1", juce::dontSendNotification);
            targetStatus_.setText("Next recording target: Track 1", juce::dontSendNotification);
            editorStatus_.setColour(juce::Label::textColourId, mutedInk);
            targetStatus_.setColour(juce::Label::textColourId, lavender);
            addAndMakeVisible(editorStatus_);
            addAndMakeVisible(targetStatus_);
            audioStatus_.setColour(juce::Label::textColourId, mutedInk);
            addAndMakeVisible(audioStatus_);

            setAudioChannels(0, 2);
            startTimerHz(10);
        }

        ~MainComponent() override {
            stopTimer();
            shutdownAudio();
        }

        void prepareToPlay(int, double rate) override { sampleRate_ = rate; }
        void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
            if (info.buffer != nullptr) info.clearActiveBufferRegion();
        }
        void releaseResources() override {}

        void paint(juce::Graphics& g) override {
            g.fillAll(bg);
            g.setColour(lavender);
            g.fillRoundedRectangle(juce::Rectangle<float>(28.0f, 27.0f, 54.0f, 54.0f), 15.0f);
            g.setColour(juce::Colours::white);
            g.setFont(juce::Font(juce::FontOptions(24.0f, juce::Font::bold)));
            g.drawText("S", 28, 27, 54, 54, juce::Justification::centred);
        }

        void resized() override {
            auto area = getLocalBounds().reduced(28);
            title_.setBounds(96, 24, 300, 36);
            subtitle_.setBounds(98, 58, 240, 22);
            auto toolbar = juce::Rectangle<int>(28, 94, getWidth() - 56, 58);
            play_.setBounds(toolbar.removeFromLeft(78).withSizeKeepingCentre(70, 34));
            toolbar.removeFromLeft(8);
            stop_.setBounds(toolbar.removeFromLeft(78).withSizeKeepingCentre(70, 34));
            toolbar.removeFromLeft(20);
            bpmLabel_.setBounds(toolbar.removeFromLeft(38));
            bpm_.setBounds(toolbar.removeFromLeft(92).withSizeKeepingCentre(88, 34));
            toolbar.removeFromLeft(18);
            targetLabel_.setBounds(toolbar.removeFromLeft(82));
            target_.setBounds(toolbar.removeFromLeft(112).withSizeKeepingCentre(108, 34));

            auto content = juce::Rectangle<int>(28, 170, getWidth() - 56, getHeight() - 204);
            auto left = content.removeFromLeft(270);
            for (auto& track : tracks_) {
                if (track) {
                    track->setBounds(left.removeFromTop(124));
                    left.removeFromTop(10);
                }
            }
            auto right = content;
            arrangement_.setBounds(right);
            editorStatus_.setBounds(28, getHeight() - 28, 270, 18);
            targetStatus_.setBounds(310, getHeight() - 28, 300, 18);
            audioStatus_.setBounds(getWidth() - 320, getHeight() - 28, 292, 18);
        }

    private:
        void timerCallback() override {
            auto* device = deviceManager.getCurrentAudioDevice();
            const auto status = device == nullptr
                ? juce::String("Audio device: not connected")
                : juce::String("Audio: ") + device->getName() + "  |  " +
                  juce::String(sampleRate_, 0) + " Hz";
            audioStatus_.setText(status, juce::dontSendNotification);
        }

        juce::Label title_, subtitle_, bpmLabel_, targetLabel_;
        juce::Label editorStatus_, targetStatus_, audioStatus_;
        juce::TextButton play_, stop_;
        juce::Slider bpm_;
        juce::ComboBox target_;
        std::array<std::unique_ptr<TrackStrip>, 3> tracks_;
        ArrangementCanvas arrangement_;
        smax::v2::ProjectState project_;
        smax::v2::Transport transport_;
        int selectedInstrument_{0};
        int focusedEditorTrack_{0};
        double sampleRate_{0.0};
    };

    class MainWindow final : public juce::DocumentWindow {
    public:
        MainWindow() : DocumentWindow("Smax Loop", bg, DocumentWindow::allButtons) {
            setUsingNativeTitleBar(true);
            setResizable(true, true);
            setContentOwned(new MainComponent(), true);
            centreWithSize(1120, 760);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    std::unique_ptr<MainWindow> window_;
};
} // namespace

START_JUCE_APPLICATION(SmaxLoopApp)
