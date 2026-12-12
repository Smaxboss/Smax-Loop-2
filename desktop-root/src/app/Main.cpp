#include "AudioEngineRecoveryScheduler.h"
#include "transport/TransportClock.h"

#include <Velopack.hpp>

#include <juce_gui_extra/juce_gui_extra.h>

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
                 const std::string& startupError)
            : transportClock(clock), audioEngine(engine)
        {
            titleLabel.setText("Smax Loop", juce::dontSendNotification);
            titleLabel.setFont(juce::Font(30.0f, juce::Font::bold));
            titleLabel.setColour(juce::Label::textColourId, juce::Colour(0xffeee9ff));
            addAndMakeVisible(titleLabel);

            subtitleLabel.setText("Your music. Your layers. Your loop.", juce::dontSendNotification);
            subtitleLabel.setFont(juce::Font(15.0f));
            subtitleLabel.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            addAndMakeVisible(subtitleLabel);

            engineStatusLabel.setFont(juce::Font(14.0f));
            engineStatusLabel.setColour(juce::Label::textColourId, juce::Colour(0xffc9c0df));
            addAndMakeVisible(engineStatusLabel);

            errorLabel.setFont(juce::Font(13.0f));
            errorLabel.setColour(juce::Label::textColourId, juce::Colour(0xffffa6a6));
            errorLabel.setText(juce::String(startupError), juce::dontSendNotification);
            addAndMakeVisible(errorLabel);

            bpmCaption.setText("TEMPO", juce::dontSendNotification);
            bpmCaption.setFont(juce::Font(12.0f, juce::Font::bold));
            bpmCaption.setColour(juce::Label::textColourId, juce::Colour(0xffaaa3bb));
            addAndMakeVisible(bpmCaption);

            bpmSlider.setSliderStyle(juce::Slider::LinearHorizontal);
            bpmSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 76, 30);
            bpmSlider.setRange(40.0, 240.0, 1.0);
            bpmSlider.setValue(120.0, juce::dontSendNotification);
            bpmSlider.setColour(juce::Slider::trackColourId, juce::Colour(0xff9277d5));
            bpmSlider.setColour(juce::Slider::thumbColourId, juce::Colour(0xffd8caff));
            bpmSlider.setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xffeee9ff));
            bpmSlider.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff292536));
            bpmSlider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xff514765));
            bpmSlider.onValueChange = [this]
            {
                (void) transportClock.setTempoBpm(bpmSlider.getValue());
            };
            addAndMakeVisible(bpmSlider);

            playButton.setButtonText("PLAY FROM START");
            playButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff8064c8));
            playButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            playButton.onClick = [this]
            {
                (void) transportClock.startFromBeginning();
                refreshTransport();
            };
            addAndMakeVisible(playButton);

            stopButton.setButtonText("STOP");
            stopButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff393447));
            stopButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffeee9ff));
            stopButton.onClick = [this]
            {
                (void) transportClock.stopAndReset();
                refreshTransport();
            };
            addAndMakeVisible(stopButton);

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
            titleLabel.setBounds(area.removeFromTop(42));
            subtitleLabel.setBounds(area.removeFromTop(30));
            area.removeFromTop(18);
            engineStatusLabel.setBounds(area.removeFromTop(26));
            errorLabel.setBounds(area.removeFromTop(24));
            area.removeFromTop(26);

            auto panel = area.reduced(24, 18);
            bpmCaption.setBounds(panel.removeFromTop(22));
            bpmSlider.setBounds(panel.removeFromTop(48));
            panel.removeFromTop(18);

            auto buttons = panel.removeFromTop(44);
            playButton.setBounds(buttons.removeFromLeft(190));
            buttons.removeFromLeft(12);
            stopButton.setBounds(buttons.removeFromLeft(110));

            panel.removeFromTop(26);
            positionLabel.setBounds(panel.removeFromTop(40));
        }

    private:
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

        void timerCallback() override
        {
            refreshTransport();
        }

        void refreshTransport()
        {
            const auto engineStatus = audioEngine.getStatus();
            const bool engineRunning = engineStatus == smax::audio::AudioEngineState::Status::Running;
            const bool playing = transportClock.isPlaying();

            engineStatusLabel.setText(statusText(engineStatus), juce::dontSendNotification);
            playButton.setEnabled(engineRunning);
            stopButton.setEnabled(engineRunning);
            bpmSlider.setEnabled(engineRunning && !playing);

            if (const auto snapshot = transportClock.getSnapshot())
            {
                positionLabel.setText(
                    "BAR " + juce::String(snapshot->musicalPosition.bar)
                    + "    BEAT " + juce::String(snapshot->musicalPosition.beat)
                    + "    TICK " + juce::String(snapshot->musicalPosition.tick)
                    + (snapshot->isPlaying ? "    PLAYING" : "    STOPPED"),
                    juce::dontSendNotification);
            }
            else
            {
                positionLabel.setText("Transport waiting for audio device", juce::dontSendNotification);
            }
        }

        smax::transport::TransportClock& transportClock;
        smax::audio::AudioEngine& audioEngine;
        juce::Label titleLabel;
        juce::Label subtitleLabel;
        juce::Label engineStatusLabel;
        juce::Label errorLabel;
        juce::Label bpmCaption;
        juce::Slider bpmSlider;
        juce::TextButton playButton;
        juce::TextButton stopButton;
        juce::Label positionLabel;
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
            setContentOwned(new RootView(transportClock, audioEngine, startupError), true);
            centreWithSize(960, 640);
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
        smax::audio::AudioEngine audioEngine;
        smax::app::AudioEngineRecoveryScheduler recoveryScheduler;
        std::string startupError;
    };

    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION(SmaxLoopApplication)
