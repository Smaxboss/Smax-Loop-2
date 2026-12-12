#pragma once

#include "AudioProcessor.h"

#include <array>
#include <cstddef>

namespace smax::audio
{
// Fixed-capacity processor sequence. Configure it only while stopped;
// process() performs no allocation, locking, or ownership changes.
class AudioProcessorChain final
{
public:
    static constexpr std::size_t maximumProcessors = 16;

    AudioProcessorChain() = default;
    ~AudioProcessorChain() { release(); }

    AudioProcessorChain(const AudioProcessorChain&) = delete;
    AudioProcessorChain& operator=(const AudioProcessorChain&) = delete;

    // Processors are non-owning. They must outlive this chain and must not be
    // added, removed, or destroyed while the audio callback can use the chain.
    [[nodiscard]] bool addProcessor(AudioProcessor& processor) noexcept
    {
        if (prepared || processorCount >= processors.size())
            return false;

        for (std::size_t i = 0; i < processorCount; ++i)
            if (processors[i] == &processor)
                return false;

        processors[processorCount++] = &processor;
        return true;
    }

    [[nodiscard]] bool prepare(const AudioProcessSpec& spec) noexcept
    {
        if (prepared || !spec.isValid())
            return false;

        std::size_t preparedCount = 0;
        for (; preparedCount < processorCount; ++preparedCount)
        {
            if (!processors[preparedCount]->prepare(spec))
                break;
        }

        if (preparedCount != processorCount)
        {
            while (preparedCount > 0)
                processors[--preparedCount]->release();
            return false;
        }

        prepared = true;
        return true;
    }

    void process(const AudioBlockView& block) noexcept
    {
        if (!prepared || !block.hasValidShape())
            return;

        for (std::size_t i = 0; i < processorCount; ++i)
            processors[i]->process(block);
    }

    void release() noexcept
    {
        if (!prepared)
            return;

        for (std::size_t i = processorCount; i > 0; --i)
            processors[i - 1]->release();

        prepared = false;
    }

    [[nodiscard]] bool isPrepared() const noexcept { return prepared; }
    [[nodiscard]] std::size_t getProcessorCount() const noexcept
    {
        return processorCount;
    }

private:
    std::array<AudioProcessor*, maximumProcessors> processors {};
    std::size_t processorCount = 0;
    bool prepared = false;
};
} // namespace smax::audio
