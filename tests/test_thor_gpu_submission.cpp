// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include <chrono>
#include <latch>
#include <mutex>
#include <queue>
#include <thread>

#include "gow3_submission_queue.h"
#include "thor_gpu_checkpoint_request.h"
#include "thor_presentation_checkpoint.h"

static void submission_accounting() {
    std::mutex queue_mutex;
    std::mutex submit_mutex;
    std::queue<int> pending;
    unsigned submissions = 0;
    std::latch accounting_started{1};
    std::latch attempted_read{1};

    std::thread consumer([&] {
        accounting_started.wait();
        {
            std::unique_lock lock{queue_mutex, std::try_to_lock};
            assert(!lock.owns_lock());
        }
        attempted_read.count_down();

        std::scoped_lock queue_lock{queue_mutex};
        std::scoped_lock submit_lock{submit_mutex};
        assert(submissions == 1 && !pending.empty() && pending.front() == 42);
        pending.pop();
        --submissions;
    });

    AmdGpu::PublishSubmission(queue_mutex, submit_mutex, [&] {
        pending.push(42);
    }, [&] {
        accounting_started.count_down();
        attempted_read.wait();
        ++submissions;
    });

    consumer.join();
    assert(pending.empty() && submissions == 0);
}

static void late_command_never_uses_capture_context() {
    const auto expired = AmdGpu::CheckpointRequest::Clock::now();
    const auto capture = [] { assert(false); return 0; };
    AmdGpu::CheckpointRequest by_caller{expired};
    assert(by_caller.Wait() == -1);
    by_caller.Execute(capture);
    AmdGpu::CheckpointRequest by_worker{expired};
    by_worker.Execute(capture);
    assert(by_worker.Wait() == -1);
}

static void presentation_waits_for_frame_boundary_and_resumes_after_failure() {
    using namespace std::chrono_literals;
    using Libraries::VideoOut::PresentationCheckpoint;
    PresentationCheckpoint checkpoint;
    std::atomic_int frames{0};
    const auto deadline = PresentationCheckpoint::Clock::now() + 2s;
    std::jthread video([&](std::stop_token token) {
        while (!checkpoint.IsRequested() && !token.stop_requested() &&
               PresentationCheckpoint::Clock::now() < deadline) std::this_thread::yield();
        // This represents completing the already-issued flip before parking.
        frames.fetch_add(1);
        if (checkpoint.ParkAtFrameBoundary(token)) frames.fetch_add(1);
    });
    assert(checkpoint.RunPausedUntil(deadline, [&] {
        assert(frames.load() == 1);
        assert(checkpoint.RunPausedUntil(deadline, [] { assert(false); return 0; }) == -1);
        assert(frames.load() == 1);
        return -7;
    }) == -7);
    video.join();
    assert(frames.load() == 2 && !checkpoint.IsRequested());

    // A worker stuck in a frame can outlive the request. No capture starts,
    // and the eventual boundary doesn't park the producer for a stale lease.
    assert(checkpoint.RunPausedUntil(PresentationCheckpoint::Clock::now() + 3ms,
                                     [] { assert(false); return 0; }) == -1);
    assert(!checkpoint.IsRequested() && !checkpoint.ParkAtFrameBoundary({}));
}

int main() {
    submission_accounting();
    late_command_never_uses_capture_context();
    presentation_waits_for_frame_boundary_and_resumes_after_failure();
}
