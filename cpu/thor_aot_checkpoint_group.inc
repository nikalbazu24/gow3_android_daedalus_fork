// SPDX-License-Identifier: GPL-2.0-or-later
#include "thor_checkpoint_barrier.h"

#include <array>
#include <condition_variable>
#include <memory>
#include <new>

namespace {
constexpr size_t MaxCheckpointThreads = 64;
constexpr char GroupCheckpointMagic[8] = {'T', 'H', 'O', 'R', 'C', 'P', 'U', 'G'};

struct GroupMember {
    std::atomic<bool> claimed{false};
    ThorCheckpointParticipant participant{};
    const CpuView* parked = nullptr;
};
thread_local GroupMember* enrolled_member;

int LeaveAotCheckpointGroup() {
    auto* member = enrolled_member;
    if (!member) return 0;
    enrolled_member = nullptr;
    const int result = thor_checkpoint_leave(&member->participant);
    member->claimed.store(false);
    return result;
}

bool ValidCheckpointCohort(const ThorAotCheckpointPoint* points, size_t count) {
    if (!points || !count || count > MaxCheckpointThreads) return false;
    for (size_t i = 0; i < count; ++i) {
        const auto& point = points[i];
        if (!CheckpointPointValid(point)) return false;
        for (size_t j = 0; j < i; ++j) {
            const auto& other = points[j];
            if (point.stack_base < other.stack_base + other.stack_size &&
                other.stack_base < point.stack_base + point.stack_size) return false;
            if (point.tls_base && point.tls_base == other.tls_base) return false;
        }
    }
    return true;
}
} // namespace

struct ThorAotCheckpointGroup {
    ThorCheckpointBarrier barrier{};
    size_t count = 0;
    std::array<ThorAotCheckpointPoint, MaxCheckpointThreads> points;
    std::array<GroupMember, MaxCheckpointThreads> members;
};

namespace {
int ParkGroupMember(const CpuView& saved, void* opaque) {
    auto& member = *static_cast<GroupMember*>(opaque);
    // The pointer is visible to the coordinator only after safe_point parks
    // under the barrier mutex. It remains live until safe_point returns.
    member.parked = &saved;
    const int result = thor_checkpoint_safe_point(&member.participant);
    member.parked = nullptr;
    return result;
}

struct GroupCapture {
    ThorAotCheckpointGroup& group;
    FILE* cpu;
    int (*save_memory)(void*);
    void* context;
};

int WriteParkedGroup(void* opaque) {
    auto& capture = *static_cast<GroupCapture*>(opaque);
    auto& group = capture.group;
    const auto count = static_cast<uint32_t>(group.count);
    if (std::fwrite(GroupCheckpointMagic, 1, sizeof(GroupCheckpointMagic), capture.cpu) !=
            sizeof(GroupCheckpointMagic) ||
        std::fwrite(&count, sizeof(count), 1, capture.cpu) != 1) return -1;
    for (size_t i = 0; i < group.count; ++i) {
        const auto* parked = group.members[i].parked;
        if (!parked || !WriteCpuRecord(capture.cpu, group.points[i], *parked)) return -1;
    }
    if (std::fflush(capture.cpu) != 0) return -1;
    return capture.save_memory(capture.context);
}

struct RestoreGate {
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false;
    bool run = false;
    size_t bound = 0;
    size_t count = 0;
    ThorAotRestoreReady before_resume = nullptr;
    void* ready_context = nullptr;
};

struct RestoredMember {
    RestoreGate* gate;
    const ThorAotCheckpointPoint* point;
    uint64_t* result;
    ThorAotThreadWrapper wrap;
    void* context;
    size_t index;
    int status;
    bool called_resume = false;
    SavedCpu saved;
    pthread_t thread;
};

int ResumeBoundMember(void* opaque, uint64_t* result) {
    auto& member = *static_cast<RestoredMember*>(opaque);
    auto& gate = *member.gate;
    {
        std::unique_lock<std::mutex> guard(gate.mutex);
        if (member.called_resume || !result) return THOR_CHECKPOINT_INVALID;
        member.called_resume = true;
        if (++gate.bound == gate.count) {
            if (gate.run && gate.before_resume && gate.before_resume(gate.ready_context) != 0)
                gate.run = false;
            gate.changed.notify_all();
        }
        gate.changed.wait(guard, [&gate] { return !gate.run || gate.bound == gate.count; });
        if (!gate.run) return THOR_CHECKPOINT_INVALID;
    }
    *result = ResumeCpuRecord(*member.point, member.saved);
    return 0;
}

void* ResumeGroupMember(void* opaque) {
    auto& member = *static_cast<RestoredMember*>(opaque);
    auto& gate = *member.gate;
    {
        std::unique_lock<std::mutex> lock(gate.mutex);
        gate.changed.wait(lock, [&gate] { return gate.ready; });
        if (!gate.run) return nullptr;
    }
    member.status = member.wrap
        ? member.wrap(member.index, ResumeBoundMember, &member, member.context, member.result)
        : ResumeBoundMember(&member, member.result);
    if (!member.wrap) guest_cpu_thread_end();
    if (!member.called_resume) {
        std::lock_guard<std::mutex> guard(gate.mutex);
        gate.run = false;
        member.status = THOR_CHECKPOINT_INVALID;
        gate.changed.notify_all();
    }
    return nullptr;
}
} // namespace

BBR_EXPORT ThorAotCheckpointGroup* thor_aot_checkpoint_group_create(const ThorAotCheckpointPoint* points,
                                                                    size_t count) {
    if (!ValidCheckpointCohort(points, count)) return nullptr;
    auto group = std::unique_ptr<ThorAotCheckpointGroup>(new (std::nothrow) ThorAotCheckpointGroup);
    if (!group || thor_checkpoint_barrier_init(&group->barrier) != 0) return nullptr;
    group->count = count;
    std::copy_n(points, count, group->points.begin());
    return group.release();
}

BBR_EXPORT void thor_aot_checkpoint_group_destroy(ThorAotCheckpointGroup* group) {
    if (group && thor_checkpoint_barrier_destroy(&group->barrier) == 0) delete group;
}

BBR_EXPORT int thor_aot_checkpoint_group_run(ThorAotCheckpointGroup* group, size_t index,
                                             uintptr_t entry, uintptr_t checkpoint_import,
                                             uint64_t* guest_result) {
    if (self) return THOR_CHECKPOINT_INVALID;
    const int result = thor_aot_checkpoint_group_call(group, index, entry, checkpoint_import,
                                                      0, nullptr, guest_result);
    guest_cpu_thread_end();
    return result;
}

BBR_EXPORT int thor_aot_checkpoint_group_call(ThorAotCheckpointGroup* group, size_t index,
                                              uintptr_t entry, uintptr_t checkpoint_import,
                                              unsigned argc, const uint64_t* args,
                                              uint64_t* guest_result) {
    if (!group || index >= group->count || enrolled_member || !guest_result)
        return THOR_CHECKPOINT_INVALID;
    auto& member = group->members[index];
    if (member.claimed.exchange(true)) return THOR_CHECKPOINT_BUSY;
    int result = thor_checkpoint_join(&group->barrier, &member.participant);
    if (result == 0) {
        enrolled_member = &member;
        CpuCapture capture{group->points[index], StubFunction(checkpoint_import), ParkGroupMember, &member, false};
        const bool ran = RunCheckpointGuest(capture, entry, argc, args, guest_result);
        result = LeaveAotCheckpointGroup();
        if (!ran) result = THOR_CHECKPOINT_INVALID;
    } else member.claimed.store(false);
    return result;
}

BBR_EXPORT int thor_aot_checkpoint_group_capture(ThorAotCheckpointGroup* group, uint32_t timeout_ms,
                                                 FILE* cpu, int (*save_memory)(void*), void* context) {
    if (!group || !cpu || !save_memory || cpu_capture) return THOR_CHECKPOINT_INVALID;
    GroupCapture capture{*group, cpu, save_memory, context};
    return thor_checkpoint_capture_cohort(&group->barrier, static_cast<unsigned>(group->count),
                                          timeout_ms, WriteParkedGroup, &capture);
}

BBR_EXPORT int thor_aot_checkpoint_group_resume(const ThorAotCheckpointPoint* points, size_t count,
                                                FILE* cpu, uint64_t* guest_results) {
    return thor_aot_checkpoint_group_resume_bound(points, count, cpu, guest_results,
                                                  nullptr, nullptr, nullptr, nullptr);
}

BBR_EXPORT int thor_aot_checkpoint_group_resume_bound(const ThorAotCheckpointPoint* points, size_t count,
                                                      FILE* cpu, uint64_t* guest_results,
                                                      ThorAotThreadWrapper wrap, void* context,
                                                      ThorAotRestoreReady ready, void* ready_context) {
    if (!cpu || !guest_results || self || !ValidCheckpointCohort(points, count))
        return THOR_CHECKPOINT_INVALID;
    char magic[sizeof(GroupCheckpointMagic)];
    uint32_t saved_count;
    if (std::fread(magic, 1, sizeof(magic), cpu) != sizeof(magic) ||
        std::memcmp(magic, GroupCheckpointMagic, sizeof(magic)) ||
        std::fread(&saved_count, sizeof(saved_count), 1, cpu) != 1 || saved_count != count)
        return THOR_CHECKPOINT_INVALID;
    auto members = std::unique_ptr<RestoredMember[]>(new (std::nothrow) RestoredMember[count]);
    if (!members) return THOR_CHECKPOINT_INVALID;
    RestoreGate gate;
    gate.count = count;
    gate.before_resume = ready;
    gate.ready_context = ready_context;
    for (size_t i = 0; i < count; ++i) {
        auto& member = members[i];
        member.point = &points[i];
        member.gate = &gate;
        member.result = &guest_results[i];
        member.wrap = wrap;
        member.context = context;
        member.index = i;
        member.status = THOR_CHECKPOINT_INVALID;
        if (!ReadCpuRecord(cpu, points[i], member.saved)) return THOR_CHECKPOINT_INVALID;
    }
    if (!EndOfCpuStream(cpu)) return THOR_CHECKPOINT_INVALID;
    size_t started = 0;
    for (; started < count; ++started) {
        auto& member = members[started];
        if (pthread_create(&member.thread, nullptr, ResumeGroupMember, &member)) break;
    }
    const bool complete = started == count;
    {
        std::lock_guard<std::mutex> guard(gate.mutex);
        gate.run = complete;
        gate.ready = true;
    }
    gate.changed.notify_all();
    for (size_t i = 0; i < started; ++i) pthread_join(members[i].thread, nullptr);
    if (!complete) return THOR_CHECKPOINT_INVALID;
    for (size_t i = 0; i < count; ++i) {
        if (members[i].status != 0) return members[i].status;
    }
    return 0;
}
