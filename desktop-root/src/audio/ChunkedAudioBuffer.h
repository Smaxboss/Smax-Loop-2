#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <vector>

namespace smax::audio
{
// Fixed-address chunk table with lazy block allocation. The control thread
// allocates blocks ahead of the audio callback; realtime writes never allocate.
class ChunkedAudioBuffer final
{
public:
    static constexpr std::size_t chunkSamples = 65536;

    struct Block
    {
        float left[chunkSamples] {};
        float right[chunkSamples] {};
    };

    ChunkedAudioBuffer() = default;
    ChunkedAudioBuffer(const ChunkedAudioBuffer&) = delete;
    ChunkedAudioBuffer& operator=(const ChunkedAudioBuffer&) = delete;

    [[nodiscard]] bool prepare(std::uint64_t maximumSamples)
    {
        const auto required = static_cast<std::size_t>(
            (maximumSamples + chunkSamples - 1) / chunkSamples);
        if (required == 0) return false;
        if (required == blockCount && blocks != nullptr) return true;

        try
        {
            auto nextTable = std::make_unique<std::atomic<Block*>[]>(required);
            for (std::size_t i = 0; i < required; ++i)
                nextTable[i].store(nullptr, std::memory_order_relaxed);
            std::vector<std::unique_ptr<Block>> nextOwners(required);
            blocks = std::move(nextTable);
            owners = std::move(nextOwners);
            blockCount = required;
        }
        catch (...)
        {
            blocks.reset();
            owners.clear();
            blockCount = 0;
            return false;
        }
        return true;
    }

    [[nodiscard]] bool ensureCapacity(std::uint64_t targetSamples)
    {
        if (blocks == nullptr || blockCount == 0) return false;
        const auto needed = static_cast<std::size_t>(
            (targetSamples + chunkSamples - 1) / chunkSamples);
        if (needed > blockCount) return false;

        try
        {
            for (std::size_t i = 0; i < needed; ++i)
            {
                if (blocks[i].load(std::memory_order_acquire) != nullptr) continue;
                auto next = std::make_unique<Block>();
                auto* raw = next.get();
                owners[i] = std::move(next);
                blocks[i].store(raw, std::memory_order_release);
            }
        }
        catch (...) { return false; }
        return true;
    }

    [[nodiscard]] bool write(std::uint64_t index, float left, float right) noexcept
    {
        const auto blockIndex = static_cast<std::size_t>(index / chunkSamples);
        const auto offset = static_cast<std::size_t>(index % chunkSamples);
        auto* block = blockIndex < blockCount
            ? blocks[blockIndex].load(std::memory_order_acquire) : nullptr;
        if (block == nullptr) return false;
        block->left[offset] = left;
        block->right[offset] = right;
        return true;
    }

    [[nodiscard]] bool read(std::uint64_t index, float& left, float& right) const noexcept
    {
        const auto blockIndex = static_cast<std::size_t>(index / chunkSamples);
        const auto offset = static_cast<std::size_t>(index % chunkSamples);
        auto* block = blockIndex < blockCount
            ? blocks[blockIndex].load(std::memory_order_acquire) : nullptr;
        if (block == nullptr) return false;
        left = block->left[offset];
        right = block->right[offset];
        return true;
    }

    [[nodiscard]] bool copyAndRelease(std::uint64_t length,
                                      std::vector<float>& left,
                                      std::vector<float>& right)
    {
        try
        {
            const auto required = static_cast<std::size_t>(
                (length + chunkSamples - 1) / chunkSamples);
            if (required > blockCount) return false;
            for (std::size_t i = 0; i < required; ++i)
                if (blocks[i].load(std::memory_order_acquire) == nullptr) return false;

            left.resize(static_cast<std::size_t>(length));
            right.resize(static_cast<std::size_t>(length));
            std::uint64_t copied = 0;
            for (std::size_t i = 0; i < required; ++i)
            {
                auto* block = blocks[i].load(std::memory_order_acquire);
                const auto count = static_cast<std::size_t>(
                    std::min<std::uint64_t>(chunkSamples, length - copied));
                std::copy_n(block->left, count, left.data() + static_cast<std::size_t>(copied));
                std::copy_n(block->right, count, right.data() + static_cast<std::size_t>(copied));
                copied += count;
            }

            // The AudioPattern now owns the completed take. Release all
            // recorder blocks, including the unused look-ahead allocations.
            for (std::size_t i = 0; i < blockCount; ++i)
            {
                blocks[i].store(nullptr, std::memory_order_release);
                owners[i].reset();
            }
        }
        catch (...)
        {
            left.clear();
            right.clear();
            return false;
        }
        return true;
    }

private:
    std::unique_ptr<std::atomic<Block*>[]> blocks;
    std::vector<std::unique_ptr<Block>> owners;
    std::size_t blockCount = 0;
};
} // namespace smax::audio
