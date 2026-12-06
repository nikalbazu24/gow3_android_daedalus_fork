// SPDX-License-Identifier: GPL-2.0-or-later
#include "thor_command_arena.h"
#include <cassert>
#include <array>
#include <iostream>
#include <thread>
#include <vector>

int main() {
    using Thor::CommandArena;
    // Liverpool stores aggregate-initialized queues; Clang rejects an explicit
    // default constructor here even when standalone construction succeeds.
    struct Queue { CommandArena dcb; CommandArena ccb; };
    std::array<Queue, 57> queues{};
    assert(queues.back().dcb.AllocatedWords() == 0);
    // Real regression: over 2 MiB in one batch, keeping every previous span live.
    CommandArena arena;
    std::vector<std::uint32_t> input(400000, 0x12345678);
    std::vector<std::span<const std::uint32_t>> copies;
    for (unsigned i = 0; i < 8; ++i) {
        input[0] = i;
        copies.push_back(arena.Copy(input));
        for (unsigned j = 0; j <= i; ++j) {
            assert(copies[j][0] == j);
            assert(copies[j].back() == 0x12345678);
        }
    }
    input.assign(input.size(), 0); // Source mutation must not affect queued copies.
    for (const auto copy : copies) assert(copy.back() == 0x12345678);
    const auto allocated = arena.AllocatedWords();
    const auto first = copies[0].data();
    arena.ResetForNextBatch();
    // Reset alone must not free/overwrite payloads still retiring.
    assert(copies[7][0] == 7 && copies[0].data() == first);
    for (unsigned i = 0; i < 8; ++i) arena.Copy(input);
    assert(arena.AllocatedWords() == allocated);

    // A single submission larger than the old 2 MiB reserve remains contiguous.
    CommandArena large;
    std::vector<std::uint32_t> big(CommandArena::DefaultChunkWords + 19, 77);
    const auto whole = large.Copy(big);
    assert(whole.size() == big.size() && whole.front() == 77 && whole.back() == 77);

    // Exact budget, failure without mutation, and a new epoch reusing storage.
    CommandArena bounded(4, 8);
    std::vector<std::uint32_t> four{1, 2, 3, 4};
    const auto a = bounded.Copy(four);
    const auto b = bounded.Copy(four);
    bool rejected = false;
    try { bounded.Copy(std::span(four).first(1)); }
    catch (const std::length_error&) { rejected = true; }
    assert(rejected && bounded.AllocatedWords() == 8 && bounded.UsedWords() == 8);
    assert(a[3] == 4 && b[3] == 4);
    bounded.ResetForNextBatch();
    assert(bounded.Copy(four).data() == a.data());
    assert(bounded.Copy({}).empty() && bounded.UsedWords() == 4);

    // A consumer can read old bytes while the producer grows unrelated chunks.
    CommandArena concurrent(16, 16000);
    std::vector<std::uint32_t> sixteen(16, 42);
    const auto old = concurrent.Copy(sixteen);
    std::thread consumer([old] {
        for (unsigned i = 0; i < 100000; ++i) assert(old[i % old.size()] == 42);
    });
    for (unsigned i = 0; i < 200; ++i) concurrent.Copy(sixteen);
    consumer.join();
    std::cout << "Thor command arena: stable spans, oversized batch, reuse, budget and concurrent readers PASS\n";
}
