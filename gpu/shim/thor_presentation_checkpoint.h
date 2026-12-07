// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include "common/polyfill_thread.h"

namespace Libraries::VideoOut {

// Parks the vblank producer on a frame boundary until the checkpoint ends.
class PresentationCheckpoint {
public:
    using Clock = std::chrono::steady_clock;

    bool IsRequested() const { return requested.load(std::memory_order_acquire); }

    bool ParkAtFrameBoundary(std::stop_token token) {
        if (!IsRequested()) return false;
        std::unique_lock lock{mutex};
        if (!IsRequested() || token.stop_requested()) return false;
        parked = true;
        changed.notify_all();
        Common::CondvarWait(changed, lock, token, [this] { return !IsRequested(); });
        parked = false;
        return true;
    }

    template <typename Operation>
    int RunPausedUntil(Clock::time_point deadline, Operation&& operation) {
        {
            std::unique_lock lock{mutex};
            if (IsRequested() || deadline <= Clock::now()) return -1;
            requested.store(true, std::memory_order_release);
            if (!changed.wait_until(lock, deadline, [this] { return parked; }) ||
                deadline <= Clock::now()) {
                requested.store(false, std::memory_order_release);
                changed.notify_all();
                return -1;
            }
        }
        struct Resume {
            PresentationCheckpoint& checkpoint;
            ~Resume() {
                std::scoped_lock lock{checkpoint.mutex};
                checkpoint.requested.store(false, std::memory_order_release);
                checkpoint.changed.notify_all();
            }
        } resume{*this};
        return operation();
    }

private:
    std::atomic<bool> requested{false};
    std::mutex mutex;
    std::condition_variable_any changed;
    bool parked = false;
};

} // namespace Libraries::VideoOut
