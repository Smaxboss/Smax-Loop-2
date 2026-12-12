#pragma once

#include <cmath>

namespace smax::audio
{
// Immutable processing parameters prepared before the realtime callback starts.
struct AudioProcessSpec
{
    double sampleRateHz = 48000.0;
    int maximumBlockSizeSamples = 512;
    int inputChannels = 1;
    int outputChannels = 2;

    [[nodiscard]] bool isValid() const noexcept
    {
        return std::isfinite(sampleRateHz)
            && sampleRateHz >= 8000.0
            && sampleRateHz <= 384000.0
            && maximumBlockSizeSamples > 0
            && maximumBlockSizeSamples <= 65536
            && inputChannels >= 0
            && inputChannels <= 64
            && outputChannels > 0
            && outputChannels <= 64;
    }
};

// Non-owning view of one audio callback block. Channel pointers may be null
// for channels that the active device did not provide.
struct AudioBlockView
{
    const float* const* inputChannels = nullptr;
    int numInputChannels = 0;

    float* const* outputChannels = nullptr;
    int numOutputChannels = 0;

    int numSamples = 0;

    [[nodiscard]] bool hasValidShape() const noexcept
    {
        return numInputChannels >= 0
            && numOutputChannels >= 0
            && numSamples >= 0
            && (numInputChannels == 0 || inputChannels != nullptr)
            && (numOutputChannels == 0 || outputChannels != nullptr);
    }
};

// Contract for realtime audio processors.
//
// prepare() and release() run on a non-realtime thread and may allocate/free
// resources. process() runs on the audio thread: it must not allocate, block,
// lock, perform file/network I/O, or access UI objects. Implementations must
// write every non-null output channel for the full block (including silence).
class AudioProcessor
{
public:
    virtual ~AudioProcessor() = default;

    AudioProcessor() = default;
    AudioProcessor(const AudioProcessor&) = delete;
    AudioProcessor& operator=(const AudioProcessor&) = delete;

    [[nodiscard]] virtual bool prepare(const AudioProcessSpec& spec) = 0;
    virtual void process(const AudioBlockView& block) noexcept = 0;
    virtual void release() noexcept = 0;
};
} // namespace smax::audio
