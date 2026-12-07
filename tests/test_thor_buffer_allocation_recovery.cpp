// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>

#include "video_core/buffer_cache/buffer_allocation_recovery.h"

int main() {
    using VideoCore::AllocateBufferWithRecovery;
    using VideoCore::CanReclaimStagingBuffer;

    assert(CanReclaimStagingBuffer(false, 4, 5, true));
    assert(!CanReclaimStagingBuffer(true, 4, 5, true));
    assert(!CanReclaimStagingBuffer(false, 4, 5, false));
    assert(!CanReclaimStagingBuffer(false, 5, 5, true));

    enum Result { Success, OutOfDeviceMemory, DeviceLost };
    struct Cache {
        int trims{};
        bool has_retired_buffers{};
    } cache{0, true};
    VideoCore::BufferAllocationRecovery recovery{&cache, [](void* state) {
        auto& cache = *static_cast<Cache*>(state);
        ++cache.trims;
        return cache.has_retired_buffers;
    }};

    int attempts = 0;
    const auto allocate = [&] { return ++attempts == 1 ? OutOfDeviceMemory : Success; };
    assert(AllocateBufferWithRecovery(allocate, OutOfDeviceMemory, recovery) == Success);
    assert(attempts == 2 && cache.trims == 1);
    assert(AllocateBufferWithRecovery([] { return DeviceLost; }, OutOfDeviceMemory, recovery) ==
           DeviceLost);
    assert(cache.trims == 1);
    assert(AllocateBufferWithRecovery(allocate, OutOfDeviceMemory, recovery) == Success);
    assert(attempts == 3 && cache.trims == 1);

    cache.has_retired_buffers = false;
    attempts = 0;
    assert(AllocateBufferWithRecovery(allocate, OutOfDeviceMemory, recovery) == OutOfDeviceMemory);
    assert(attempts == 1 && cache.trims == 2);

    cache.has_retired_buffers = true;
    attempts = 0;
    assert(AllocateBufferWithRecovery([&] { ++attempts; return OutOfDeviceMemory; },
                                      OutOfDeviceMemory, recovery) == OutOfDeviceMemory);
    assert(attempts == 2 && cache.trims == 3);
}
