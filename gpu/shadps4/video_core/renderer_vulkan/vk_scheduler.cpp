// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <thread>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#ifndef _WIN32
#include <dlfcn.h>
#endif
#include <functional>
#include <latch>

#include "gow3_copy.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "gow3_toggles.h"
#include "video_core/renderer_vulkan/vk_wait_diagnostics.h"
#include "common/arch.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/thread.h"
#include "imgui/renderer/texture_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/host_copy_wait.h"
#include "gow3_threads.h"
#include "video_core/renderer_vulkan/ub2_qcom_gpu_policy.h"

namespace Vulkan {

std::mutex Scheduler::submit_mutex;

Scheduler::Scheduler(const Instance& instance, bool threaded_recording)
    : instance{instance}, work_semaphore{instance}, command_pool{instance, &work_semaphore} {
#ifdef __ANDROID__
    const char* memo = std::getenv("GOW3_UB2_BIND_MEMO");
    const char* low = std::getenv("GOW3_ANDROID_8GB_MEMORY");
    const char* pipe = std::getenv("GOW3_DRAW_PIPE");
    const char* turnip_opt = std::getenv("GOW3_UB2_TURNIP");
    const bool turnip = instance.GetDriverID() == vk::DriverId::eMesaTurnip &&
        !(turnip_opt && turnip_opt[0] == '0');
    const char* dense_opt = std::getenv("GOW3_UB2_A6XX_CPU");
    const bool dense_cpu = !(dense_opt && dense_opt[0] == '0') &&
        Ub2QcomGpu::DenseCpuQualified(std::getenv("BB_AOT") != nullptr, turnip,
            instance.SupportsSparseBuffers(), pipe && pipe[0] == '1', instance.GetModelName());
    ub2_binding_memo = threaded_recording &&
        (dense_cpu || Ub2QcomGpu::PortableQualified(std::getenv("BB_AOT") != nullptr,
            instance.GetDriverID() == vk::DriverId::eQualcommProprietary, turnip,
            instance.SupportsSparseBuffers(), low && low[0] == '1',
            std::getenv("GOW3_ARENA_PAGE_MB") || (pipe && pipe[0] == '1'),
            instance.GetModelName())) && !(memo && memo[0] == '0');
    std::printf("UB2_CPU_BIND_MEMO enabled=%d turnip=%d dense_cpu=%d\n",
                int(ub2_binding_memo), int(turnip), int(dense_cpu));
#endif
    // gow3: GOW3_VK_RECORD_THREAD=0 records on the calling thread.
    const char* env = std::getenv("GOW3_VK_RECORD_THREAD");
    if (threaded_recording && !(env && env[0] == '0')) {
        record_chunk = AcquireChunk();
        recorder_thread = std::jthread(std::bind_front(&Scheduler::RecorderThread, this));
        recording_threaded = true;
    }
#if TRACY_GPU_ENABLED
    profiler_scope = reinterpret_cast<tracy::VkCtxScope*>(std::malloc(sizeof(tracy::VkCtxScope)));
#endif
    AllocateWorkerCommandBuffers();
    priority_pending_ops_thread =
        std::jthread(std::bind_front(&Scheduler::PriorityPendingOpsThread, this));
}

Scheduler::~Scheduler() {
    if (recorder_thread.joinable()) {
        SyncRecording();
        recorder_thread.request_stop();
        recorder_cv.notify_all();
        recorder_thread.join();
    }
#if TRACY_GPU_ENABLED
    std::free(profiler_scope);
#endif
}

void Scheduler::BeginRendering(const RenderState& new_state) {
    if (is_rendering && render_state == new_state) {
        return;
    }
    EndRendering();
    is_rendering = true;
    render_state = new_state;

    std::array<vk::RenderingAttachmentInfo, 8> color_attachments;
    for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
        const auto& cb = render_state.color_attachments[i];
        color_attachments[i] = vk::RenderingAttachmentInfo{
            .imageView = cb.image_view,
            .imageLayout = cb.image_layout,
            .loadOp = cb.is_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = vk::ClearColorValue{.uint32 = cb.clear_value}},
        };
    }

    const auto& db = render_state.depth_stencil_attachment;
    const vk::RenderingAttachmentInfo depth_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.depth_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue =
            vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = std::bit_cast<float>(
                                                                          db.clear_value[0])}},
    };
    const vk::RenderingAttachmentInfo stencil_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.stencil_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{.depthStencil =
                                         vk::ClearDepthStencilValue{.stencil = db.clear_value[1]}},
    };

    const vk::RenderingInfo rendering_info = {
        .renderArea =
            {
                .offset = {0, 0},
                .extent = {render_state.width, render_state.height},
            },
        .layerCount = render_state.num_layers,
        .colorAttachmentCount = render_state.num_color_attachments,
        .pColorAttachments = color_attachments.data(),
        .pDepthAttachment = db.has_depth ? &depth_attachment : nullptr,
        .pStencilAttachment = db.has_stencil ? &stencil_attachment : nullptr,
    };

    if (!recording_threaded) {
        current_cmdbuf.beginRendering(rendering_info);
        return;
    }
    // The attachment infos live on this stack frame: the recorded closure keeps copies.
    RecordPreservingGraphicsBindings([info = rendering_info, color_attachments, depth_attachment,
            stencil_attachment](vk::CommandBuffer cmdbuf) mutable {
        info.pColorAttachments = color_attachments.data();
        if (info.pDepthAttachment) {
            info.pDepthAttachment = &depth_attachment;
        }
        if (info.pStencilAttachment) {
            info.pStencilAttachment = &stencil_attachment;
        }
        cmdbuf.beginRendering(info);
    });
}

void Scheduler::EndRendering() {
    if (!is_rendering) {
        return;
    }
    is_rendering = false;
    RecordPreservingGraphicsBindings([](vk::CommandBuffer cmdbuf) { cmdbuf.endRendering(); });
}

void Scheduler::TraceDirectRecording(void* caller) {
    static const bool enabled = [] {
        const char* env = std::getenv("GOW3_RECORDER_TRACE");
        return env && env[0] == '1';
    }();
    if (!enabled) {
        return;
    }
    static std::mutex mutex;
    static std::unordered_map<void*, u64> callers;
    static u64 calls;
    std::scoped_lock lk{mutex};
    ++callers[caller];
    if (++calls % 2000) {
        return;
    }
    std::vector<std::pair<u64, void*>> top;
    for (const auto& [address, count] : callers) {
        top.emplace_back(count, address);
    }
    std::ranges::sort(top, std::greater{});
    for (size_t i = 0; i < std::min<size_t>(top.size(), 8); ++i) {
#ifdef _WIN32
        struct { const char* dli_fname; void* dli_fbase; } info{nullptr, nullptr};
#else
        Dl_info info{};
        dladdr(top[i].second, &info);
#endif
        std::printf("Recorder sync caller: %llu x %s+0x%lx\n",
                    static_cast<unsigned long long>(top[i].first),
                    info.dli_fname ? info.dli_fname : "?",
                    static_cast<unsigned long>(reinterpret_cast<uintptr_t>(top[i].second) -
                                               reinterpret_cast<uintptr_t>(info.dli_fbase)));
    }
    callers.clear();
}

std::unique_ptr<RecordChunk> Scheduler::AcquireChunk() {
    std::scoped_lock lk{recorder_mutex};
    if (free_chunks.empty()) {
        return std::make_unique<RecordChunk>();
    }
    auto chunk = std::move(free_chunks.back());
    free_chunks.pop_back();
    return chunk;
}

void Scheduler::SignalAfterHostCopies(std::function<void()> signal) {
    if (!IsRecordingDeferred()) {
        WaitHostCopies();
        signal();
        return;
    }
    Gow3Copy::FlushBatch();
    deferred_signals_issued.fetch_add(1, std::memory_order_relaxed);
    RecordPreservingGraphicsBindings([signal = std::move(signal), done = deferred_signals_done](vk::CommandBuffer) mutable {
        Gow3Copy::AfterCopies([signal = std::move(signal), done = std::move(done)] {
            signal();
            done->fetch_add(1, std::memory_order_release);
            done->notify_all();
        });
    });
    KickRecording(true);
}

void Scheduler::WaitDeferredSignals() {
    const u64 issued = deferred_signals_issued.load(std::memory_order_relaxed);
    if (deferred_signals_done->load(std::memory_order_acquire) >= issued ||
        Gow3Toggle::Disabled(Gow3Toggle::OrderedGuestWrites)) {
        return;
    }
    Gow3Stats::WaitTimer timer{Gow3Stats::host_copies_wait_ns};
    KickRecording(true);
    if (Gow3Copy::Enabled()) {
        Detail::WaitForHostCopySequence(*deferred_signals_done, issued);
    } else {
        while (deferred_signals_done->load(std::memory_order_acquire) < issued) {
            Gow3Copy::WaitAsync();
            std::this_thread::yield();
        }
    }
}

void Scheduler::WaitHostCopies(std::source_location caller) {
    const u64 issued = host_copies_issued;
    if (host_copies_done.Value() < issued) {
        Gow3Stats::WaitTimer timer{Gow3Stats::host_copies_wait_ns};
        Gow3Stats::host_copy_waits.fetch_add(1, std::memory_order_relaxed);
        const bool profile = WaitDiagnostics::Enabled();
        using Clock = std::chrono::steady_clock;
        const auto start = profile ? Clock::now() : Clock::time_point{};
        KickRecording(true);
        const auto queued = profile ? Clock::now() : Clock::time_point{};
        host_copies_done.Wait(issued);
        if (profile) {
            using Ns = std::chrono::nanoseconds;
            WaitDiagnostics::HostCopies().Add(caller.file_name(), caller.line(),
                std::chrono::duration_cast<Ns>(queued - start).count(),
                std::chrono::duration_cast<Ns>(Clock::now() - queued).count());
        }
    }
    Gow3Stats::WaitTimer timer{Gow3Stats::copy_threads_wait_ns};
    Gow3Copy::WaitAsync();
}

void Scheduler::KickRecording(bool force) {
    if (!recording_threaded) {
        return;
    }
    std::scoped_lock kick_lock{kick_mutex};
    // Callers kick where nobody holds the raw command buffer: deferral resumes.
    direct_mode = false;
    // Batches of tens of KiB keep the queue handoff cheap relative to the work it carries.
    if (!force && full_chunks.empty() && CurrentChunk().Size() < 32 * 1024) {
#ifdef __ANDROID__
        // UB2 direct gameplay: the EOP fence spends most of its wait on
        // recorder-copy completion. Publish at an existing safe draw/dispatch
        // boundary a little earlier, but only when the recorder has no queued
        // chunks and these copies are still outstanding. No command or fence
        // ordering is changed; under backlog retain the established 32 KiB batch.
        static const bool early_copy_kick = std::getenv("BB_AOT") &&
            (!std::getenv("GOW3_UB2_EARLY_COPY_KICK") ||
             std::getenv("GOW3_UB2_EARLY_COPY_KICK")[0] != '0');
        static const bool compact_kick = [] {
            const char* opt = std::getenv("GOW3_UB2_COMPACT_KICK");
            return std::getenv("BB_AOT") && !(opt && opt[0] == '0');
        }();
        const auto bytes = CurrentChunk().Size();
        if (bytes < 16 * 1024) return;
        const auto queued = queued_chunks.load(std::memory_order_acquire);
        if (queued != 0) return;
        const bool copy_ready = early_copy_kick &&
            host_copies_done.Value() < host_copies_issued;
        const bool compact_ready = Ub2DescriptorPayload::ShouldKickCompact(
            bytes, CurrentChunk().HasCompactPayload(), queued, compact_kick);
        if (!copy_ready && !compact_ready) return;
        // Count only extra handoffs introduced by this policy, not existing
        // 16 KiB copy-completion kicks or mandatory flushes.
        if (compact_ready && !copy_ready && Gow3Stats::enabled) {
            Gow3Stats::ub2_compact_kicks.fetch_add(1, std::memory_order_relaxed);
            Gow3Stats::ub2_compact_kick_bytes.fetch_add(bytes, std::memory_order_relaxed);
        }
#else
        return;
#endif
    }
    if (full_chunks.empty() && CurrentChunk().Empty()) {
        return;
    }
    bool wake;
    {
        std::unique_lock lk{recorder_mutex};
        std::unique_ptr<RecordChunk> next_record;
        if (!CurrentChunk().Empty()) {
            if (!free_chunks.empty()) {
                next_record = std::move(free_chunks.back());
                free_chunks.pop_back();
            } else {
                // Keep the current chunk valid during allocation and handover.
                lk.unlock();
                next_record = std::make_unique<RecordChunk>();
                lk.lock();
            }
        }
        for (auto& chunk : full_chunks) {
            recorder_queue.push_back(std::move(chunk));
        }
        if (next_record) {
            record_chunk.swap(next_record);
            recorder_queue.push_back(std::move(next_record));
        }
        wake = recorder_sleeping;
        queued_chunks.store(recorder_queue.size(), std::memory_order_release);
    }
    full_chunks.clear();
    // A busy recorder picks the new chunks up by itself: waking it is a syscall per draw.
    if (wake) {
        recorder_cv.notify_one();
    }
}

void Scheduler::SyncRecording() {
    if (!recording_threaded) {
        return;
    }
    KickRecording(true);
    Gow3Stats::WaitTimer timer{Gow3Stats::sync_recording_ns};
    std::unique_lock lk{recorder_mutex};
    recorder_idle_cv.wait(lk, [this] { return recorder_queue.empty() && !recorder_busy; });
}

void Scheduler::RecorderThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("gow3:VkRecorder");
#ifdef __ANDROID__
    u32 ub2_sample_chunks = 0;
    unsigned ub2_spin_us = Gow3Threads::Available() >= 12 ? 200u : 20u;
#endif
    while (true) {
        // Spin briefly before sleeping: the next chunk usually follows within microseconds,
        // and a sleeping recorder costs the GPU thread a wake-up syscall per kick. With few
        // hardware threads (Steam Deck: 8) the spin would take time from guest threads.
#ifdef __ANDROID__
        const auto spin_time = std::chrono::microseconds(ub2_spin_us);
#else
        static const auto spin_time = std::chrono::microseconds(
            Gow3Threads::Available() >= 12 ? 200 : 20);
#endif
        const auto spin_until = std::chrono::steady_clock::now() + spin_time;
        for (u32 spins = 1; queued_chunks.load(std::memory_order_acquire) == 0; ++spins) {
            COMMON_CPU_RELAX();
            // The clock is read every 256 pauses, not per iteration.
            if (!(spins & 255) &&
                (stoken.stop_requested() || std::chrono::steady_clock::now() >= spin_until)) {
                break;
            }
        }
        std::unique_ptr<RecordChunk> chunk;
        {
            std::unique_lock lk{recorder_mutex};
            recorder_sleeping = true;
            recorder_cv.wait(lk, stoken, [this] { return !recorder_queue.empty(); });
            recorder_sleeping = false;
            if (recorder_queue.empty()) {
                return; // stop requested
            }
            chunk = std::move(recorder_queue.front());
            recorder_queue.pop_front();
            queued_chunks.store(recorder_queue.size(), std::memory_order_release);
            recorder_busy = true;
        }
        // current_cmdbuf only changes after SyncRecording(), which waits for this thread.
        chunk->Execute(current_cmdbuf);
#ifdef __ANDROID__
        if ((++ub2_sample_chunks & 127u) == 0)
            Gow3Ub2Cpu::SampleThread("VkRecorder", &ub2_spin_us);
#endif
        {
            std::scoped_lock lk{recorder_mutex};
            free_chunks.push_back(std::move(chunk));
            recorder_busy = false;
            if (recorder_queue.empty()) {
                recorder_idle_cv.notify_all();
            }
        }
    }
}

void Scheduler::Flush(SubmitInfo& info) {
    // When flushing, we only send data to the driver; no waiting is necessary.
    SubmitExecution(info);
}

void Scheduler::Flush() {
    SubmitInfo info{};
    Flush(info);
}

void Scheduler::Finish(std::source_location caller) {
    // When finishing, we need to wait for the submission to have executed on the device.
    const u64 presubmit_tick = CurrentTick();
    const bool diagnose = WaitDiagnostics::Enabled();
    const auto start = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    SubmitInfo info{};
    SubmitExecution(info);
    const u64 submit_ns = diagnose ? std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start).count() : 0;
    Wait(presubmit_tick, caller, submit_ns);
}

bool Scheduler::FinishGuestWritesForCheckpoint() {
    const auto retired = std::make_shared<std::latch>(1);
    const u64 tick = CurrentTick();
    // Device completion precedes the host callbacks that publish some writes.
    // Put a marker behind those callbacks at the tick Finish will submit.
    DeferPriorityOperation([retired] { retired->count_down(); });
    Finish();
    if (!IsFree(tick)) return false;
    retired->wait();
    WaitDeferredSignals();
    return deferred_signals_done->load(std::memory_order_acquire) >=
           deferred_signals_issued.load(std::memory_order_relaxed);
}

void Scheduler::WaitSubmitted(std::source_location caller) {
    const u64 tick = CurrentTick();
    if (tick > 1) {
        Wait(tick - 1, caller);
    }
}

void Scheduler::Wait(u64 tick, std::source_location caller, u64 submit_ns) {
    const bool diagnose = WaitDiagnostics::Enabled();
    auto start = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (tick >= work_semaphore.CurrentTick()) {
        // Make sure we are not waiting for the current tick without signalling
        SubmitInfo info{};
        Flush(info);
    }
    Gow3Stats::WaitTimer timer{Gow3Stats::tick_wait_ns};
    const auto submitted = diagnose ? std::chrono::steady_clock::now() : start;
    work_semaphore.Wait(tick);
    if (diagnose) {
        const auto completed = std::chrono::steady_clock::now();
        WaitDiagnostics::Get().Add(caller.file_name(), caller.line(),
            submit_ns + std::chrono::duration_cast<std::chrono::nanoseconds>(submitted - start).count(),
            std::chrono::duration_cast<std::chrono::nanoseconds>(completed - submitted).count());
    }
}

void Scheduler::PopPendingOperations() {
    if (num_pending_ops.load(std::memory_order_acquire) == 0) {
        return; // every draw comes here
    }
    std::unique_lock lk(pending_ops_mutex);
    // gow3: this runs on every draw and dispatch. Querying the timeline semaphore is an
    // ioctl, so it is skipped when nothing waits and done once per 32 calls (~0.3 ms; reading
    // the clock per draw instead was itself a hot spot).
    if (pending_ops.empty()) {
        return;
    }
    if (!work_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        if ((++pending_polls & 31) != 0 && !Gow3Toggle::Disabled(Gow3Toggle::PendingPollLimit)) {
            return;
        }
        work_semaphore.Refresh();
    }
    while (!pending_ops.empty() && work_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        pending_ops.front().callback();
        pending_ops.pop();
        num_pending_ops.fetch_sub(1, std::memory_order_release);
    }
}

void Scheduler::AllocateWorkerCommandBuffers() {
    const vk::CommandBufferBeginInfo begin_info = {
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    };

    InvalidateGraphicsBindings();
    current_cmdbuf = command_pool.Commit();
    Check(current_cmdbuf.begin(begin_info));

    // Invalidate dynamic state so it gets applied to the new command buffer.
    dynamic_state.Invalidate();

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        static const auto scope_loc =
            GPU_SCOPE_LOCATION("Guest Frame", MarkersPalette::GpuMarkerColor);
        new (profiler_scope) tracy::VkCtxScope{profiler_ctx, &scope_loc, current_cmdbuf, true};
    }
#endif
}

void Scheduler::SubmitExecution(SubmitInfo& info) {
    auto* cost = GpuProfiler::Get();
    const bool trace_submit = cost && cost->Records(this) && cost->Capturing();
    using Clock = std::chrono::steady_clock;
    auto phase_begin = trace_submit ? Clock::now() : Clock::time_point{};
    GpuProfiler::SubmitPhases phase_ns{};
    const auto phase = [&](size_t i) {
        if (!trace_submit) return;
        const auto now = Clock::now();
        phase_ns[i] = std::chrono::duration_cast<std::chrono::nanoseconds>(now-phase_begin).count();
        phase_begin = now;
    };
    std::scoped_lock lk{submit_mutex};
    phase(0);
    const u64 signal_value = work_semaphore.NextTick();

    // BACHATA ARM64's bounded timeline policy: do not issue
    // vkGetSemaphoreCounterValue on every submit (a costly Turnip ioctl).
    // Instead, at most eight submissions remain in flight. We block on an
    // exact, already submitted GPU tick only if the producer outruns the GPU.
    // Readback demand paths retain their own mandatory waits; no guest memory
    // becomes visible until its matching timeline tick is complete.
    constexpr u64 MaxAndroidInFlightSubmissions = 8;
    // Cache the policy once: this is the hot path for thousands of submissions.
    // GOW3_VK_POLL_EACH_SUBMIT=1 re-enables the old path for device A/B testing.
    static const bool bounded_submit = [] {
        const char* opt_out = std::getenv("GOW3_VK_POLL_EACH_SUBMIT");
        return std::getenv("GOW3_ANDROID_PORT") != nullptr &&
               !(opt_out && opt_out[0] == '1');
    }();
    if (bounded_submit && signal_value > MaxAndroidInFlightSubmissions) {
        work_semaphore.Wait(signal_value - MaxAndroidInFlightSubmissions);
    }
    phase(1);

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        profiler_scope->~VkCtxScope();
        TracyVkCollect(profiler_ctx, current_cmdbuf);
    }
#endif

    if (on_submit) {
        on_submit(info);
    }

    EndRendering();
    if (auto* profiler = GpuProfiler::Get(); profiler && profiler->Records(this)) {
        // Close the previous submission. A separate marker at the next
        // command buffer start separates this interval from prefix work.
        profiler->Mark(0x5B317ull, [] { return std::string{"(between submissions: queue gap)"}; });
    }
    phase(2);
    SyncRecording();
    phase(3);
    // Guest memory copies into staging read by this submission (copy threads).
    WaitHostCopies();
    phase(4);
    Check(current_cmdbuf.end());

    const vk::Semaphore timeline = work_semaphore.Handle();
    info.AddSignal(timeline, signal_value);

    static constexpr std::array<vk::PipelineStageFlags, 4> wait_stage_masks = {
        vk::PipelineStageFlagBits::eAllCommands,
        vk::PipelineStageFlagBits::eColorAttachmentOutput,
        vk::PipelineStageFlagBits::eAllCommands,
        vk::PipelineStageFlagBits::eAllCommands,
    };
    static_assert(wait_stage_masks.size() == std::tuple_size_v<decltype(info.wait_semas)>);

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .waitSemaphoreValueCount = info.num_wait_semas,
        .pWaitSemaphoreValues = info.wait_ticks.data(),
        .signalSemaphoreValueCount = info.num_signal_semas,
        .pSignalSemaphoreValues = info.signal_ticks.data(),
    };

    const vk::SubmitInfo submit_info = {
        .pNext = &timeline_si,
        .waitSemaphoreCount = info.num_wait_semas,
        .pWaitSemaphores = info.wait_semas.data(),
        .pWaitDstStageMask = wait_stage_masks.data(),
        .commandBufferCount = 1U,
        .pCommandBuffers = &current_cmdbuf,
        .signalSemaphoreCount = info.num_signal_semas,
        .pSignalSemaphores = info.signal_semas.data(),
    };

    ImGui::Core::TextureManager::Submit();
    phase(5);
    auto submit_result = instance.GetGraphicsQueue().submit(submit_info, info.fence);
    phase(6);
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    // On Android, completion is cached and advanced by the bounded wait
    // above, explicit guest readback waits, or the deferred-ops poller (which
    // already throttles Refresh calls). Never refresh unconditionally here.
    if (!bounded_submit) {
        work_semaphore.Refresh();
    }
    AllocateWorkerCommandBuffers();

    // Start-of-command-buffer timestamp: do not include unlabelled work
    // before the next render pass in the previous queue-gap label.
    if (trace_submit && cost->Capturing()) {
        cost->Mark(0x5542325052454649ull, [] {
            return std::string{"submission prefix / unclassified GPU work"};
        });
    }

    // Apply pending operations
    PopPendingOperations();
    phase(7);
    if (trace_submit) cost->ObserveSubmission(phase_ns);
}

void Scheduler::PriorityPendingOpsThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("shadPS4:GpuSchedPriorityPendingOpsRunner");

    while (!stoken.stop_requested()) {
        PendingOp op;
        {
            std::unique_lock lk(priority_pending_ops_mutex);
            priority_pending_ops_cv.wait(lk, stoken,
                                         [this] { return !priority_pending_ops.empty(); });
            if (stoken.stop_requested()) {
                break;
            }

            op = std::move(priority_pending_ops.front());
            priority_pending_ops.pop();
        }

        work_semaphore.Wait(op.gpu_tick);
        if (stoken.stop_requested()) {
            break;
        }

        op.callback();
    }
}

void DynamicState::Commit(const Instance& instance, const vk::CommandBuffer& cmdbuf) {
    // A null command buffer only updates the dirty flags, exactly as recording would.
    CommitWith(instance.IsDepthBoundsSupported(), instance.IsDynamicColorWriteMaskSupported(),
               instance.IsAttachmentFeedbackLoopLayoutSupported(), [&](auto&& command) {
                   if (cmdbuf) {
                       command(cmdbuf);
                   }
               });
}

} // namespace Vulkan
