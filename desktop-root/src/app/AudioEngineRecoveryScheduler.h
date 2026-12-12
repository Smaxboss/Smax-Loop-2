#pragma once

#include "audio/AudioEngine.h"

#include <juce_events/juce_events.h>

namespace smax::app
{
// Runs AudioEngine recovery servicing on JUCE's message thread.
// It never performs audio work itself; device operations remain in
// AudioEngine's non-realtime lifecycle methods.
class AudioEngineRecoveryScheduler final : private juce::Timer
{
public:
    explicit AudioEngineRecoveryScheduler(audio::AudioEngine& engine) noexcept
        : audioEngine(engine)
    {
    }

    ~AudioEngineRecoveryScheduler() override
    {
        stop();
    }

    AudioEngineRecoveryScheduler(const AudioEngineRecoveryScheduler&) = delete;
    AudioEngineRecoveryScheduler& operator=(const AudioEngineRecoveryScheduler&) = delete;

    // Call start/stop on the message thread.
    void start()
    {
        startTimer(500);
    }

    void stop() noexcept
    {
        stopTimer();
    }

private:
    void timerCallback() override
    {
        (void) audioEngine.serviceRecovery();
    }

    audio::AudioEngine& audioEngine;
};
} // namespace smax::app
