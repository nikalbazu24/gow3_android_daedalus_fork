// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>

namespace VideoCore {

struct BufferAllocationRecovery {
    void* context{};
    bool (*reclaim)(void*){};
};

constexpr bool CanReclaimStagingBuffer(bool held, std::uint64_t last_used_frame,
                                       std::uint64_t current_frame, bool retired) {
    return !held && last_used_frame < current_frame && retired;
}

/// Allocation has to release all transient handles when it fails.
/// Only a device-memory failure can request a cache trim and one retry.
template <typename Allocate, typename Result>
Result AllocateBufferWithRecovery(Allocate&& allocate, Result out_of_device_memory,
                                  BufferAllocationRecovery recovery) {
    const Result result = allocate();
    if (result == out_of_device_memory && recovery.reclaim && recovery.reclaim(recovery.context)) {
        return allocate();
    }
    return result;
}

} // namespace VideoCore
