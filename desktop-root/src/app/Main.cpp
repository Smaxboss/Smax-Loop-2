#include "AudioEngineRecoveryScheduler.h"
#include "transport/TransportClock.h"

#include <juce_gui_extra/juce_gui_extra.h>

class SmaxLoopApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "Smax Loop"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override
    {
        mainWindow = std::make_unique<MainWindow>(getApplicationName());
    }

    void shutdown() override
    {
        mainWindow.reset();
    }

private:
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
                // default. The engine adopts their native sample rate and buffer.
                const auto startResult = audioEngine.startWithSystemDefaults();
                if (!startResult.succeeded())
                    startupError = startResult.message;
            }

            recoveryScheduler.start();
            setUsingNativeTitleBar(true);
            setContentOwned(new RootView(), true);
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

    class RootView final : public juce::Component
    {
    public:
        void paint(juce::Graphics& graphics) override
        {
            graphics.fillAll(juce::Colour(0xff17151f));
            graphics.setColour(juce::Colour(0xffeee9ff));
            graphics.setFont(juce::Font(28.0f, juce::Font::bold));
            graphics.drawText("Smax Loop", getLocalBounds().reduced(32).removeFromTop(48),
                              juce::Justification::centredLeft);
            graphics.setColour(juce::Colour(0xffaaa3bb));
            graphics.setFont(15.0f);
            graphics.drawText("Root application skeleton",
                              getLocalBounds().reduced(32).withTrimmedTop(58),
                              juce::Justification::topLeft);
        }
    };

    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION(SmaxLoopApplication)
