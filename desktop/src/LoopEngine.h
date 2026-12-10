#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

class LoopEngine final : public juce::AudioIODeviceCallback {
public:
    static constexpr int kTrackCount = 3;
    static constexpr int kMaxLayersPerTrack = 8;
    static constexpr int kMaxLoopSeconds = 60;

    LoopEngine();
    ~LoopEngine() override = default;

    bool startRecording(int track);
    void stopRecording();
    void togglePlayback();
    void stopPlayback();
    void clearTrack(int track);

    bool isRecording() const noexcept { return recordingTrack.load() >= 0; }
    bool isPlaying() const noexcept { return playing.load(); }
    int recordingTrackIndex() const noexcept { return recordingTrack.load(); }
    int loopLengthFrames() const noexcept { return loopFrames.load(); }
    double sampleRate() const noexcept { return currentSampleRate.load(); }
    float outputPeak() const noexcept { return peak.load(); }
    int layerCount(int track) const noexcept;

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
        int numInputChannels, float* const* outputChannelData, int numOutputChannels,
        int numSamples, const juce::AudioIODeviceCallbackContext& context) override;

private:
    struct Layer {
        explicit Layer(int capacity) : samples(static_cast<size_t>(capacity), 0.0f) {}
        std::vector<float> samples;
        std::atomic<bool> active { false };
    };

    std::array<std::array<std::unique_ptr<Layer>, kMaxLayersPerTrack>, kTrackCount> pool;
    std::array<std::array<std::atomic<Layer*>, kMaxLayersPerTrack>, kTrackCount> layers;
    std::array<std::atomic<int>, kTrackCount> nextLayer {};
    std::atomic<int> recordingTrack { -1 };
    std::atomic<int> recordingSlot { -1 };
    std::atomic<int> recordFrames { 0 };
    std::atomic<int> recordStartPosition { 0 };
    std::atomic<int> loopFrames { 0 };
    std::atomic<int> transportPosition { 0 };
    std::atomic<bool> playing { false };
    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<float> peak { 0.0f };
    std::atomic<int> outputChannels { 2 };
    juce::CriticalSection controlLock;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LoopEngine)
};
