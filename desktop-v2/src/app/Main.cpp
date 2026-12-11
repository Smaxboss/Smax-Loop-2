#include <juce_audio_utils/juce_audio_utils.h>

#include "../core/ProjectState.hpp"
#include "../core/Transport.hpp"

namespace {

const auto background = juce::Colour(0xfff7f5fb);
const auto ink = juce::Colour(0xff292533);
const auto lavender = juce::Colour(0xff8065bd);

class SmaxLoopApp final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Smax Loop"; }
    const juce::String getApplicationVersion() override { return "0.2.0-dev"; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String&) override {
        window_ = std::make_unique<MainWindow>();
        window_->setVisible(true);
    }

    void shutdown() override { window_.reset(); }

private:
    class MainComponent final : public juce::AudioAppComponent,
                                private juce::Timer {
    public:
        MainComponent() {
            setSize(980, 640);
            title_.setText("Smax Loop", juce::dontSendNotification);
            title_.setFont(juce::Font(juce::FontOptions(30.0f, juce::Font::bold)));
            title_.setColour(juce::Label::textColourId, ink);
            addAndMakeVisible(title_);

            subtitle_.setText("A stable foundation. The music comes next.",
                              juce::dontSendNotification);
            subtitle_.setColour(juce::Label::textColourId, juce::Colour(0xff817b8d));
            addAndMakeVisible(subtitle_);

            audioStatus_.setColour(juce::Label::textColourId, ink);
            addAndMakeVisible(audioStatus_);

            playButton_.setButtonText("PLAY");
            playButton_.onClick = [this] { transport_.play(); };
            addAndMakeVisible(playButton_);

            stopButton_.setButtonText("STOP");
            stopButton_.onClick = [this] { transport_.stop(); };
            addAndMakeVisible(stopButton_);

            setAudioChannels(0, 2);
            startTimerHz(20);
        }

        ~MainComponent() override {
            stopTimer();
            shutdownAudio();
        }

        void prepareToPlay(int, double sampleRate) override {
            sampleRate_ = sampleRate;
        }

        void getNextAudioBlock(const juce::AudioSourceChannelInfo& info) override {
            // Silence by design in the first milestone: no accidental mic monitoring.
            if (info.buffer != nullptr)
                info.clearActiveBufferRegion();
        }

        void releaseResources() override {}

        void paint(juce::Graphics& g) override {
            g.fillAll(background);
            auto card = getLocalBounds().toFloat().reduced(24.0f).withTrimmedTop(108.0f);
            g.setColour(juce::Colours::white);
            g.fillRoundedRectangle(card, 18.0f);
            g.setColour(juce::Colour(0xffe9e4f0));
            g.drawRoundedRectangle(card, 18.0f, 1.0f);
            g.setColour(lavender);
            g.fillRoundedRectangle(juce::Rectangle<float>(34.0f, 34.0f, 54.0f, 54.0f), 15.0f);
            g.setColour(juce::Colours::white);
            g.setFont(juce::Font(juce::FontOptions(24.0f, juce::Font::bold)));
            g.drawText("S", 34, 34, 54, 54, juce::Justification::centred);
        }

        void resized() override {
            title_.setBounds(108, 32, 420, 42);
            subtitle_.setBounds(110, 72, 500, 24);
            auto area = getLocalBounds().reduced(48);
            area.removeFromTop(130);
            audioStatus_.setBounds(area.removeFromTop(36));
            area.removeFromTop(18);
            playButton_.setBounds(area.removeFromLeft(100).removeFromTop(40));
            stopButton_.setBounds(area.removeFromLeft(100).removeFromTop(40));
        }

    private:
        void timerCallback() override {
            const auto device = deviceManager.getCurrentAudioDevice();
            const juce::String state = device == nullptr
                ? juce::String("Audio device unavailable")
                : juce::String("Audio ready  |  ") + juce::String(sampleRate_, 0) + " Hz";
            audioStatus_.setText(state, juce::dontSendNotification);
        }

        juce::Label title_, subtitle_, audioStatus_;
        juce::TextButton playButton_, stopButton_;
        smax::v2::ProjectState project_;
        smax::v2::Transport transport_;
        double sampleRate_{0.0};
    };

    class MainWindow final : public juce::DocumentWindow {
    public:
        MainWindow()
            : DocumentWindow("Smax Loop", background, DocumentWindow::allButtons) {
            setUsingNativeTitleBar(true);
            setResizable(true, true);
            setContentOwned(new MainComponent(), true);
            centreWithSize(980, 640);
        }

        void closeButtonPressed() override {
            JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> window_;
};

} // namespace

START_JUCE_APPLICATION(SmaxLoopApp)
