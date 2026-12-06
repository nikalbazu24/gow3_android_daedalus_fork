// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace Thor {

// Single producer, serialized by the GNM submission lock. Previously returned
// spans stay at the same address when another chunk is allocated. Consumers may
// read old spans concurrently with copies into unused space. ResetForNextBatch
// does not modify/free payloads; the caller MUST retire all old consumers before
// the first Copy of the next batch. This is the existing SubmitDone/WaitGpuIdle
// contract, not a new way to skip GPU synchronization.
class CommandArena {
public:
    static constexpr std::size_t DefaultChunkWords = (2 * 1024 * 1024) / sizeof(std::uint32_t);
    static constexpr std::size_t DefaultLimitWords = (32 * 1024 * 1024) / sizeof(std::uint32_t);

    CommandArena() : CommandArena(DefaultChunkWords, DefaultLimitWords) {}
    explicit CommandArena(std::size_t chunk_words, std::size_t limit_words)
        : chunk_words_(chunk_words), limit_words_(limit_words) {
        if (chunk_words == 0 || chunk_words > limit_words ||
            limit_words > SIZE_MAX / sizeof(std::uint32_t)) {
            throw std::invalid_argument("Invalid command arena budget");
        }
    }

    std::span<const std::uint32_t> Copy(std::span<const std::uint32_t> source) {
        if (source.empty()) return {};
        // Subtraction prevents integer wrap and rejects the request before reads.
        if (source.size() > limit_words_ - used_words_) {
            throw std::length_error("Command copy batch exceeds budget");
        }
        std::size_t index = cursor_;
        while (index < chunks_.size() &&
               source.size() > chunks_[index].capacity - chunks_[index].used) ++index;
        if (index == chunks_.size()) {
            const std::size_t capacity = std::max(chunk_words_, source.size());
            if (capacity > limit_words_ - allocated_words_) {
                throw std::length_error("Command copy storage exceeds budget");
            }
            // Construct off-list: allocation failure preserves all previous copies.
            Chunk chunk{std::make_unique<std::uint32_t[]>(capacity), capacity, 0};
            chunks_.push_back(std::move(chunk));
            allocated_words_ += capacity;
        }
        auto& chunk = chunks_[index];
        auto* destination = chunk.words.get() + chunk.used;
        std::memcpy(destination, source.data(), source.size_bytes());
        chunk.used += source.size();
        used_words_ += source.size();
        cursor_ = index;
        return {destination, source.size()};
    }

    void ResetForNextBatch() noexcept {
        for (auto& chunk : chunks_) chunk.used = 0;
        cursor_ = used_words_ = 0;
        // Reuse bounded storage. Do not free buffers while old tasks retire.
    }

    std::size_t AllocatedWords() const noexcept { return allocated_words_; }
    std::size_t UsedWords() const noexcept { return used_words_; }
    std::size_t LimitWords() const noexcept { return limit_words_; }

private:
    struct Chunk {
        std::unique_ptr<std::uint32_t[]> words;
        std::size_t capacity;
        std::size_t used;
    };
    std::vector<Chunk> chunks_;
    std::size_t chunk_words_, limit_words_, allocated_words_{}, used_words_{}, cursor_{};
};
} // namespace Thor
