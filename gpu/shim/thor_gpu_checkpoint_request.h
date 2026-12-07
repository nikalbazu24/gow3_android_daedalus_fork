// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace AmdGpu {

// The GPU command queue can retain a timed-out request, but must never use
// its borrowed capture context after returning control to the caller.
class CheckpointRequest {
public:
    using Clock = std::chrono::steady_clock;

    explicit CheckpointRequest(Clock::time_point deadline_) : deadline{deadline_} {}

    template <typename Operation>
    void Execute(Operation&& operation) {
        {
            std::scoped_lock lock{mutex};
            if (state != State::Pending) return;
            if (Clock::now() >= deadline) {
                state = State::Canceled;
                changed.notify_one();
                return;
            }
            state = State::Running;
        }
        const int status = operation();
        {
            std::scoped_lock lock{mutex};
            result = status;
            state = State::Finished;
        }
        changed.notify_one();
    }

    int Wait() {
        std::unique_lock lock{mutex};
        if (!changed.wait_until(lock, deadline, [this] { return state != State::Pending; })) {
            state = State::Canceled;
            return -1;
        }
        if (state == State::Canceled) return -1;
        changed.wait(lock, [this] { return state == State::Finished; });
        return result;
    }

private:
    enum class State { Pending, Running, Finished, Canceled };
    const Clock::time_point deadline;
    std::mutex mutex;
    std::condition_variable changed;
    State state{State::Pending};
    int result{-1};
};

} // namespace AmdGpu
