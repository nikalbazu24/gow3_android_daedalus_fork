// SPDX-License-Identifier: GPL-2.0-or-later
#include "guest_state.h"
#include "guest_cpu.h"
#include "thor_aot_checkpoint.h"
#include "thor_checkpoint_barrier.h"
#include "thor_thread_checkpoint.h"
#include "thor_audio_checkpoint.h"
#include "thor_file_checkpoint.h"
#include "thor_state_bundle.h"
extern "C" {
#include "runtime.h"
#include "thor_memory_checkpoint.h"
}

#include <array>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace bbaot;
constexpr size_t Page = 16384;
constexpr uintptr_t Image = 0x2000000000;
constexpr uintptr_t Stubs = Image + 0x100000;
constexpr uintptr_t Stack = 0x1000100000;
constexpr uintptr_t Tls = Stack + Page;
constexpr uintptr_t Entry = Image;
constexpr uintptr_t Resume = Image + 16;
constexpr uintptr_t NestedEntry = Image + 32;
constexpr uintptr_t GroupEntry = Image + 48;
constexpr uintptr_t GroupResume = Image + 64;
constexpr uintptr_t SessionEntry = Image + 80;
constexpr uintptr_t SessionLoop = Image + 96;
constexpr uintptr_t SessionResume = Image + 112;
constexpr uintptr_t SessionReturn = Image + 128;
constexpr uintptr_t SessionWorkerResume = Image + 144;
constexpr uintptr_t SessionData = Stack + 0x1000000;
constexpr size_t SessionFrameSize = 64;
constexpr uint64_t Budget = 16 * Page;
constexpr uint64_t ThreadBudget = 4 * 1024 * 1024;
constexpr uint64_t FileBudget = 64 * 1024;
constexpr uint64_t StackValue = 0x1223344556677889;
constexpr uint64_t RegisterValue = 0xeeddccbbaa998877;
constexpr uint64_t VectorValue = 0x9897969594939291;
constexpr uint64_t TlsValue = 0x2468ace;
constexpr uint64_t ImportResult = 31;
constexpr uint64_t Result = 42;
constexpr auto FixtureName = "thor-aot-checkpoint-fixture";
uintptr_t yield_stub, nested_stub;
unsigned entry_calls, yield_calls, resume_calls, memory_calls;
bool fail_memory;
constexpr unsigned GroupSize = 2;
uintptr_t group_yield_stub;
std::atomic<unsigned> group_entered{0}, group_imports{0}, group_completed{0};
std::atomic<bool> unblock_worker{false}, stop_workers{false};
unsigned group_capture_calls;
unsigned fail_create_at, thread_creates;
std::array<ThorAotCheckpointPoint, GroupSize> session_points;
std::array<void*, GroupSize> session_handles;
std::atomic<ThorAotCheckpointGroup*> session_group{nullptr};
uintptr_t session_yield_stub, session_join_stub, session_exit_stub;
bool session_restoring, session_has_main, session_has_files, session_select_pc;

uint64_t& Word(uintptr_t address) {
    return *reinterpret_cast<uint64_t*>(address);
}

extern "C" void bbr_dispatch(GuestState*, uint64_t);
extern "C" uint64_t bbr_get_rounding();
extern "C" uint64_t bbr_push_rounding(uint64_t);
extern "C" void bbr_pop_rounding(uint64_t);

void Return(GuestState& state, uint64_t value) {
    state.gregs[RAX] = value;
    state.rip = Word(state.gregs[RSP]);
    state.gregs[RSP] += sizeof(uint64_t);
}

void CallImport(GuestState& state, uintptr_t stub, uintptr_t continuation) {
    state.gregs[RSP] -= sizeof(uint64_t);
    Word(state.gregs[RSP]) = continuation;
    bbr_dispatch(&state, stub);
    assert(state.rip == continuation);
}

uint64_t Yield() {
    ++yield_calls;
    assert(guest_cpu_stack_pointer());
    Word(Tls) = TlsValue;
    return ImportResult;
}

void ContinueUnit(GuestState* state) {
    ++resume_calls;
    assert(state->rip == Resume && state->gregs[RAX] == ImportResult);
    assert(state->gregs[R12] == RegisterValue);
    assert(state->xmm.sse.data[9][0] == VectorValue && state->avx_high[9][1] == ~VectorValue);
    assert(state->flags[27] == 0x60 && state->mxcsr == 0x3f80 && bbr_get_rounding() == 1);
    assert(state->FCW == 0x027f && state->AbridgedFTW == 4 && state->mm[2][0] == VectorValue);
    assert(state->fs_cached == Tls && state->gs_cached == Tls && Word(Tls) == TlsValue);
    assert(state->segment_arrays[0] == state->private_gdt &&
           state->segment_arrays[1] == state->private_gdt &&
           state->private_gdt[6].L && state->private_gdt[7].Base0 == 0xaffe);
    assert(Word(state->gregs[RSP] - 32) == StackValue);
    ++Word(Tls + 8);
    Return(*state, Result);
}

void StartUnit(GuestState* state) {
    ++entry_calls;
    Word(state->gregs[RSP] - 32) = StackValue;
    state->gregs[R12] = RegisterValue;
    state->xmm.sse.data[9][0] = VectorValue;
    state->avx_high[9][1] = ~VectorValue;
    state->mxcsr = 0x3f80;
    state->flags[27] = 0x60;
    state->FCW = 0x027f;
    state->AbridgedFTW = 4;
    state->mm[2][0] = VectorValue;
    state->private_gdt[7].Base0 = 0xaffe;
    const uint64_t previous = bbr_push_rounding(1);
    CallImport(*state, yield_stub, Resume);
    ContinueUnit(state);
    bbr_pop_rounding(previous);
}

uint64_t Nested() {
    return guest_cpu_call(Entry, 0, nullptr);
}

void NestedUnit(GuestState* state) {
    CallImport(*state, nested_stub, NestedEntry + 8);
    Return(*state, state->gregs[RAX]);
}

uintptr_t GroupStack(unsigned index) {
    return Stack + index * 2 * Page;
}

unsigned GroupIndex(uintptr_t tls) {
    assert(tls == Tls || tls == Tls + 2 * Page);
    return tls != Tls;
}

void WaitOneMs() {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

uint64_t GroupYield(uintptr_t tls) {
    const unsigned index = GroupIndex(tls);
    group_entered.fetch_or(1u << index);
    while (index == 1 && !unblock_worker.load()) WaitOneMs();
    ++group_imports;
    return ++Word(tls);
}

void GroupContinueUnit(GuestState* state) {
    const uintptr_t tls = state->gs_cached;
    const unsigned index = GroupIndex(tls);
    assert(state->rip == GroupResume && state->fs_cached == tls &&
           state->gregs[R12] == RegisterValue + index && bbr_get_rounding() == index + 1);
    assert(state->gregs[RAX] == Word(tls));
    if (stop_workers.load()) {
        ++group_completed;
        ++Word(tls + 8);
        Return(*state, Word(tls) + StackValue + index);
    } else {
        state->rip = GroupEntry;
    }
}

void GroupStartUnit(GuestState* state) {
    const uintptr_t tls = state->gs_cached;
    const unsigned index = GroupIndex(tls);
    state->gregs[R12] = RegisterValue + index;
    state->gregs[RDI] = tls;
    const uint64_t previous = bbr_push_rounding(index + 1);
    CallImport(*state, group_yield_stub, GroupResume);
    GroupContinueUnit(state);
    bbr_pop_rounding(previous);
}

using ThreadSelf = void* (*)();
using JoinThread = int32_t (*)(void*, void**);

uint64_t SessionYield(uintptr_t tls, unsigned index) {
    assert(index < GroupSize && Word(tls) == tls);
    auto self = reinterpret_cast<ThreadSelf>(runtime_thread_resolve("aI+OeCz8xrQ#libkernel"));
    assert(self() == session_handles[index]);
    ++group_imports;
    return ++Word(SessionData + index * 8);
}

uint64_t SessionJoin() {
    auto join = reinterpret_cast<JoinThread>(runtime_thread_resolve("onNY9Byn-W8#libkernel"));
    if (session_has_main) assert(static_cast<uint32_t>(join(session_handles[0], nullptr)) == 0x80020003);
    if (session_has_files) {
        const auto descriptor = static_cast<int>(Word(SessionData + 16));
        char bytes[4];
        assert(runtime_file_read(descriptor, bytes, sizeof(bytes)) == 4 && !std::memcmp(bytes, "next", 4));
    }
    void* result = nullptr;
    assert(join(session_handles[1], &result) == 0);
    return reinterpret_cast<uintptr_t>(result);
}

[[noreturn]] void SessionExit() {
    using ExitThread = void (*)(void*);
    auto exit_thread = reinterpret_cast<ExitThread>(runtime_thread_resolve("3kg7rT0NQIs#libkernel"));
    exit_thread(reinterpret_cast<void*>(Result + 1));
    std::abort();
}

uintptr_t SessionContinuation(unsigned index) {
    return session_select_pc && index == 1 ? SessionWorkerResume : SessionResume;
}

void SessionContinueUnit(GuestState* state) {
    const auto index = state->gregs[RBX];
    assert(index < GroupSize && state->gregs[R12] == RegisterValue + index &&
           state->rip == SessionContinuation(index) && state->gs_cached == session_points[index].tls_base);
    assert(Word(state->gs_cached + 16) == reinterpret_cast<uintptr_t>(session_handles[index]));
    assert(Word(state->gregs[RSP]) == StackValue + index);
    assert(state->gregs[RAX] == Word(SessionData + index * 8) && bbr_get_rounding() == index + 1);
    if (!stop_workers.load()) {
        state->rip = SessionLoop;
        return;
    }
    ++group_completed;
    if (session_restoring) {
        if (index) {
            CallImport(*state, session_exit_stub, SessionResume);
            std::abort();
        }
        CallImport(*state, session_join_stub, SessionResume);
        assert(state->gregs[RAX] == Result + 1);
    }
    state->gregs[RSP] += SessionFrameSize;
    Return(*state, Result + index);
}

void SessionLoopUnit(GuestState* state) {
    const auto index = state->gregs[RBX];
    state->gregs[RDI] = state->gs_cached;
    state->gregs[RSI] = index;
    const uint64_t previous = bbr_push_rounding(index + 1);
    CallImport(*state, session_yield_stub, SessionContinuation(index));
    SessionContinueUnit(state);
    bbr_pop_rounding(previous);
}

void SessionEntryUnit(GuestState* state) {
    const auto index = state->gregs[RDI];
    assert(index < GroupSize);
    state->gregs[RBX] = index;
    state->gregs[R12] = RegisterValue + index;
    state->gregs[RSP] -= sizeof(uint64_t);
    Word(state->gregs[RSP]) = SessionReturn;
    state->gregs[RSP] -= SessionFrameSize;
    Word(state->gregs[RSP]) = StackValue + index;
    state->rip = SessionLoop;
}

void SessionReturnUnit(GuestState* state) {
    assert(state->gregs[RAX] == Result + state->gregs[RBX]);
    Return(*state, state->gregs[RAX]);
}

struct Unit { uint64_t address; void (*function)(GuestState*); };
Unit units[] = {{0, StartUnit}, {16, ContinueUnit}, {32, NestedUnit},
                {48, GroupStartUnit}, {64, GroupContinueUnit}, {80, SessionEntryUnit},
                {96, SessionLoopUnit}, {112, SessionContinueUnit}, {128, SessionReturnUnit},
                {144, SessionContinueUnit}};
uint32_t abi_version = 2;
constexpr uint64_t UnitCount = sizeof(units) / sizeof(units[0]);
uint64_t image_base, hashes[UnitCount], unit_count = UnitCount, text_end = UnitCount * 16, image_hash;
uint8_t extra[UnitCount];

void* MapFixed(uintptr_t address, size_t bytes, int prot) {
    void* expected = reinterpret_cast<void*>(address);
    void* mapped = mmap(expected, bytes, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(mapped == expected);
    return mapped;
}

void* MapStubs(size_t bytes, int prot) {
    assert(bytes == 1u << 20);
    return MapFixed(Stubs, bytes, prot);
}

int SaveMemory(void* stream) {
    ++memory_calls;
    assert(yield_calls == 1 && resume_calls == 0 && Word(Tls) == TlsValue && Word(Tls + 8) == 0);
    return fail_memory ? -1 : thor_memory_checkpoint_write(static_cast<FILE*>(stream), Budget);
}

void MapGuestStacks(size_t size) {
    using MapFlexible = int32_t (*)(void**, uint64_t, int, int);
    auto map_flexible = reinterpret_cast<MapFlexible>(runtime_memory_resolve("sceKernelMapFlexibleMemory"));
    void* stack = reinterpret_cast<void*>(Stack);
    assert(map_flexible(&stack, size, 3, 0x10) == 0 && stack == reinterpret_cast<void*>(Stack));
}

int SaveGroupMemory(void* stream) {
    ++group_capture_calls;
    const unsigned imports = group_imports.load();
    WaitOneMs();
    assert(group_imports.load() == imports && group_completed.load() == 0);
    for (unsigned i = 0; i < GroupSize; ++i) {
        const uintptr_t tls = GroupStack(i) + Page;
        assert(Word(tls) && Word(tls + 8) == 0);
    }
    if (fail_memory) return -1;
    const int result = thor_memory_checkpoint_write(static_cast<FILE*>(stream), Budget);
    if (result == 0) stop_workers.store(true);
    return result;
}

int CaptureGroup(ThorAotCheckpointGroup* group, uint32_t timeout, FILE* cpu, FILE* ram) {
    // A previous capture may still have participants leaving the barrier.
    for (unsigned attempts = 0; attempts < 1000; ++attempts) {
        const int result = thor_aot_checkpoint_group_capture(group, timeout, cpu, SaveGroupMemory, ram);
        if (result != THOR_CHECKPOINT_BUSY) return result;
        WaitOneMs();
    }
    return THOR_CHECKPOINT_BUSY;
}

void RunGroup(const char* mode, FILE* cpu, FILE* ram) {
    std::array<ThorAotCheckpointPoint, GroupSize> points;
    for (unsigned i = 0; i < GroupSize; ++i) {
        const uintptr_t stack = GroupStack(i);
        points[i] = {stack, Page, stack + Page, GroupResume, {0x46, 0x52}};
    }
    std::array<uint64_t, GroupSize> results{};
    if (!std::strcmp(mode, "group-capture")) {
        MapGuestStacks(2 * GroupSize * Page);
        auto invalid = points;
        invalid[1].stack_base = invalid[0].stack_base;
        assert(!thor_aot_checkpoint_group_create(invalid.data(), invalid.size()));
        auto* group = thor_aot_checkpoint_group_create(points.data(), points.size());
        assert(group);
        assert(thor_aot_checkpoint_group_capture(group, 30, cpu, SaveGroupMemory, ram) == THOR_CHECKPOINT_BUSY);
        std::array<std::thread, GroupSize> workers;
        for (unsigned i = 0; i < GroupSize; ++i) {
            workers[i] = std::thread([&, i] {
                assert(thor_aot_checkpoint_group_run(group, i, GroupEntry, group_yield_stub, &results[i]) == 0);
            });
        }
        while (group_entered.load() != 3) WaitOneMs();
        uint64_t duplicate_result = 0;
        assert(thor_aot_checkpoint_group_run(group, 0, GroupEntry, group_yield_stub, &duplicate_result) ==
               THOR_CHECKPOINT_BUSY);
        assert(CaptureGroup(group, 20, cpu, ram) == THOR_CHECKPOINT_TIMEOUT);
        assert(group_capture_calls == 0 && std::ftell(cpu) == 0 && std::ftell(ram) == 0);

        FILE* failed_cpu = std::tmpfile();
        assert(failed_cpu);
        fail_memory = true;
        unblock_worker.store(true);
        assert(CaptureGroup(group, 2000, failed_cpu, ram) == -1);
        assert(std::ftell(failed_cpu) > 0 && std::ftell(ram) == 0 && group_completed.load() == 0);
        assert(std::fclose(failed_cpu) == 0);
        fail_memory = false;
        assert(CaptureGroup(group, 2000, cpu, ram) == 0 && group_capture_calls == 2);
        for (auto& worker : workers) worker.join();
        thor_aot_checkpoint_group_destroy(group);
    } else {
        assert(thor_memory_checkpoint_restore(ram, Budget) == 0);
        stop_workers.store(true);
        const bool expect_success = !std::strcmp(mode, "group-restore");
        if (!std::strcmp(mode, "group-thread-error")) fail_create_at = 2;
        const int status = thor_aot_checkpoint_group_resume(points.data(), points.size(), cpu, results.data());
        assert(group_imports.load() == 0);
        if (!expect_success) {
            assert(status != 0 && group_completed.load() == 0);
            assert(thread_creates == fail_create_at);
            for (unsigned i = 0; i < GroupSize; ++i) {
                assert(results[i] == 0 && Word(points[i].tls_base + 8) == 0);
            }
            return;
        }
        assert(status == 0);
    }
    assert(group_completed.load() == GroupSize);
    for (unsigned i = 0; i < GroupSize; ++i) {
        assert(Word(points[i].tls_base + 8) == 1);
        assert(results[i] == Word(points[i].tls_base) + StackValue + i);
    }
}

ThorAotCheckpointPoint SessionPoint(const ThorThreadMemory& memory) {
    return {memory.stack_base, memory.stack_size, memory.guest_tcb,
            session_select_pc ? 0 : SessionResume, {0x90, 0xc1}};
}

uint64_t RunSessionEntry(void* handle, const ThorThreadMemory* memory, uintptr_t entry,
                         uint64_t argument, void*) {
    assert(argument < GroupSize && handle == session_handles[argument]);
    session_points[argument] = SessionPoint(*memory);
    group_entered.fetch_or(1u << argument);
    ThorAotCheckpointGroup* group;
    while (!(group = session_group.load())) WaitOneMs();
    uint64_t result = 0;
    assert(thor_aot_checkpoint_group_call(group, argument, entry, session_yield_stub,
                                          1, &argument, &result) == 0);
    return result;
}

struct SessionFiles {
    FILE* ram;
    FILE* threads;
    FILE* audio;
    int audio_fifo;
    FILE* assets;
    int bundle = -1;
};

constexpr uint32_t SessionParts = THOR_STATE_PART_BIT(THOR_STATE_CPU) |
    THOR_STATE_PART_BIT(THOR_STATE_RAM) | THOR_STATE_PART_BIT(THOR_STATE_THREADS) |
    THOR_STATE_PART_BIT(THOR_STATE_FILES) | THOR_STATE_PART_BIT(THOR_STATE_PCM);
constexpr uint64_t SessionBudget = ThreadBudget + 3 * Budget;
constexpr uint8_t SessionIdentity[THOR_STATE_IDENTITY_BYTES] = {0x46, 0x52, 0x19, 0x2a};

void PrepareSessionAudio(int fd) {
    int16_t filler[256] = {};
    while (write(fd, filler, sizeof(filler)) == sizeof(filler)) {}
    assert(errno == EAGAIN);
    auto init = reinterpret_cast<int32_t (*)()>(runtime_audio_resolve("sceAudioOutInit"));
    auto open_port = reinterpret_cast<int32_t (*)(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t)>(
        runtime_audio_resolve("sceAudioOutOpen"));
    auto output = reinterpret_cast<int32_t (*)(int32_t, const void*)>(
        runtime_audio_resolve("sceAudioOutOutput"));
    assert(init() == 0);
    const int32_t port = open_port(0, 0, 0, 256, 48000, 1);
    assert(port == 0x20000000);
    int16_t tone[512];
    for (size_t i = 0; i < 512; i += 2) {
        tone[i] = 1000;
        tone[i + 1] = -3000;
    }
    assert(output(port, tone) == 512);
}

void CheckSessionAudio(int fd, bool started) {
    if (!started) {
        char byte;
        assert(read(fd, &byte, 1) < 0 && errno == EAGAIN);
        return;
    }
    int16_t mixed[1024];
    size_t offset = 0;
    while (offset < sizeof mixed) {
        pollfd ready{fd, POLLIN, 0};
        assert(poll(&ready, 1, 1000) == 1 && (ready.revents & POLLIN));
        const ssize_t count = read(fd, reinterpret_cast<char*>(mixed) + offset, sizeof mixed - offset);
        assert(count > 0);
        offset += static_cast<size_t>(count);
    }
    for (unsigned i = 0; i < 512; ++i) {
        assert(mixed[i] == 0);
        assert(mixed[512 + i] == (i % 2 ? -3000 : 1000));
    }
}

int ActivateSessionAudio(void* context) {
    return *static_cast<bool*>(context) ? -1 : thor_audio_checkpoint_activate();
}

int SaveSessionMemory(void* opaque) {
    auto& files = *static_cast<SessionFiles*>(opaque);
    const unsigned before = group_imports.load();
    WaitOneMs();
    assert(before == group_imports.load() && before >= GroupSize);
    if (thor_thread_checkpoint_write(files.threads, session_handles.data(), GroupSize, ThreadBudget) ||
        thor_memory_checkpoint_write(files.ram, Budget) ||
        (files.assets && thor_file_checkpoint_write(files.assets, FileBudget)) ||
        (files.audio && thor_audio_checkpoint_write(files.audio, Budget))) return -1;
    stop_workers.store(true);
    return 0;
}

struct BoundSessionWorker { size_t index; ThorAotResume resume; void* cpu; };

int ResumeSessionWorker(const ThorThreadMemory* memory, void* opaque, uint64_t* result) {
    auto& worker = *static_cast<BoundSessionWorker*>(opaque);
    const auto& expected = session_points[worker.index];
    if (memory->stack_base != expected.stack_base || memory->stack_size != expected.stack_size ||
        memory->guest_tcb != expected.tls_base) return -1;
    return worker.resume(worker.cpu, result);
}

int BindSessionWorker(size_t index, ThorAotResume resume, void* cpu, void* opaque, uint64_t* result) {
    if (*static_cast<bool*>(opaque) && index == 1) return -1;
    BoundSessionWorker work{index, resume, cpu};
    return thor_thread_checkpoint_run(session_handles[index], ResumeSessionWorker, &work, result);
}

int CaptureBundleCpu(void* context, FILE* cpu, int (*save_parked)(void*), void* parked_context) {
    auto* group = static_cast<ThorAotCheckpointGroup*>(context);
    struct Parked { int (*save)(void*); void* context; } parked{save_parked, parked_context};
    return thor_aot_checkpoint_group_capture(group, 2000, cpu, [](void* opaque) {
        const auto& state = *static_cast<Parked*>(opaque);
        const unsigned before = group_imports.load();
        WaitOneMs();
        assert(before >= GroupSize && before == group_imports.load());
        const int status = state.save(state.context);
        if (!status) stop_workers.store(true);
        return status;
    }, &parked);
}

int CaptureBundlePart(void*, ThorStatePart part, FILE* stream) {
    switch (part) {
        case THOR_STATE_RAM: return thor_memory_checkpoint_write(stream, Budget);
        case THOR_STATE_THREADS:
            return thor_thread_checkpoint_write(stream, session_handles.data(), GroupSize, ThreadBudget);
        case THOR_STATE_FILES: return thor_file_checkpoint_write(stream, FileBudget);
        case THOR_STATE_PCM: return thor_audio_checkpoint_write(stream, Budget);
        default: return -1;
    }
}

struct SessionResumeContext {
    int audio_fifo;
    bool bad_bind;
    bool bad_activation;
    std::array<uint64_t, GroupSize> result{};
};

int RestoreBundlePart(void* context, ThorStatePart part, FILE* stream) {
    switch (part) {
        case THOR_STATE_RAM: return thor_memory_checkpoint_restore(stream, Budget);
        case THOR_STATE_THREADS:
            return thor_thread_checkpoint_restore(stream, session_handles.data(), GroupSize, ThreadBudget);
        case THOR_STATE_FILES: return thor_file_checkpoint_restore(stream, FileBudget);
        case THOR_STATE_PCM: {
            const int status = thor_audio_checkpoint_restore(stream, Budget);
            CheckSessionAudio(static_cast<SessionResumeContext*>(context)->audio_fifo, false);
            return status;
        }
        default: return -1;
    }
}

int ResumeSessionCpu(void* opaque, FILE* cpu) {
    auto& context = *static_cast<SessionResumeContext*>(opaque);
    for (unsigned i = 0; i < GroupSize; ++i) {
        ThorThreadMemory memory;
        assert(thor_thread_checkpoint_memory(session_handles[i], &memory) == 0);
        session_points[i] = SessionPoint(memory);
    }
    stop_workers.store(true);
    session_restoring = true;
    return thor_aot_checkpoint_group_resume_bound(session_points.data(), GroupSize,
        cpu, context.result.data(), BindSessionWorker, &context.bad_bind,
        context.audio_fifo >= 0 ? ActivateSessionAudio : nullptr, &context.bad_activation);
}

void RunSession(const char* mode, FILE* cpu, SessionFiles& files) {
    static const uint8_t template_bytes[] = {0x2a, 0x19};
    runtime_set_main_tls(template_bytes, sizeof(template_bytes), 32, 16);
    session_has_main = !std::strncmp(mode, "session-main-", 13);
    session_has_files = files.assets || files.bundle >= 0;
    session_select_pc = files.bundle >= 0;
    const char* operation = mode + (session_has_main ? 13 : 8);
    if (!std::strcmp(operation, "capture")) {
        if (files.audio_fifo >= 0) PrepareSessionAudio(files.audio_fifo);
        using CreateThread = int32_t (*)(void**, void**, void* (*)(void*), void*, const char*);
        using MapFlexible = int32_t (*)(void**, uint64_t, int, int);
        auto create = reinterpret_cast<CreateThread>(runtime_thread_resolve("6UgtwV+0zb4#libkernel"));
        auto join = reinterpret_cast<JoinThread>(runtime_thread_resolve("onNY9Byn-W8#libkernel"));
        auto map_flexible = reinterpret_cast<MapFlexible>(runtime_memory_resolve("sceKernelMapFlexibleMemory"));
        void* data = reinterpret_cast<void*>(SessionData);
        assert(map_flexible(&data, Page, 3, 0x10) == 0);
        if (session_has_files) {
            const int64_t descriptor = runtime_file_open("/app0/stream.bin", 0, 0);
            char bytes[4];
            assert(descriptor == 3 && runtime_file_read(static_cast<int>(descriptor), bytes, sizeof(bytes)) == 4 &&
                   !std::memcmp(bytes, "boot", 4));
            Word(SessionData + 16) = static_cast<uint64_t>(descriptor);
        }
        assert(thor_thread_checkpoint_set_entry_adapter(RunSessionEntry, nullptr) == 0);
        ThorThreadMemory main_memory{};
        if (session_has_main) {
            constexpr size_t stack_size = 8 * Page - 64;
            void* stack = runtime_low_map(stack_size, PROT_READ | PROT_WRITE);
            assert(stack && thor_thread_checkpoint_set_main_stack(stack, stack_size, nullptr, nullptr) != 0);
            runtime_thread_attach_main();
            assert(thor_thread_checkpoint_set_main_stack(stack, stack_size, &session_handles[0], &main_memory) == 0);
            assert(thor_thread_checkpoint_set_main_stack(stack, stack_size, nullptr, nullptr) != 0);
            assert(static_cast<uint32_t>(join(session_handles[0], nullptr)) == 0x80020003);
        }
        const unsigned first_worker = session_has_main ? 1u : 0u;
        for (unsigned i = first_worker; i < GroupSize; ++i) {
            auto entry = reinterpret_cast<void* (*)(void*)>(SessionEntry);
            assert(create(&session_handles[i], nullptr, entry, reinterpret_cast<void*>(uintptr_t{i}),
                          "thor-integration") == 0);
        }
        ThorAotCheckpointGroup* group = nullptr;
        auto capture = [&] {
            while (group_entered.load() != 3) WaitOneMs();
            group = thor_aot_checkpoint_group_create(session_points.data(), GroupSize);
            assert(group);
            session_group.store(group);
            int status = THOR_CHECKPOINT_BUSY;
            for (unsigned poll = 0; poll < 1000 && status == THOR_CHECKPOINT_BUSY; ++poll) {
                status = files.bundle >= 0
                    ? thor_state_capture_session(files.bundle, SessionBudget, SessionParts, SessionIdentity,
                                                 CaptureBundleCpu, CaptureBundlePart, group)
                    : thor_aot_checkpoint_group_capture(group, 2000, cpu, SaveSessionMemory, &files);
                if (status == THOR_CHECKPOINT_BUSY) WaitOneMs();
            }
            assert(status == 0);
        };
        if (session_has_main) {
            std::thread coordinator(capture);
            assert(RunSessionEntry(session_handles[0], &main_memory, SessionEntry, 0, nullptr) == Result);
            coordinator.join();
            guest_cpu_thread_end();
        } else {
            capture();
        }
        for (unsigned i = first_worker; i < GroupSize; ++i) {
            void* result = nullptr;
            assert(join(session_handles[i], &result) == 0 && reinterpret_cast<uintptr_t>(result) == Result + i);
        }
        thor_aot_checkpoint_group_destroy(group);
    } else {
        if (files.bundle < 0) {
            if (files.assets) {
                const int status = thor_file_checkpoint_restore(files.assets, FileBudget);
                if (!std::strcmp(operation, "reject-files")) {
                    assert(status != 0 && group_imports.load() == 0 && group_completed.load() == 0);
                    CheckSessionAudio(files.audio_fifo, false);
                    return;
                }
                assert(status == 0);
            }
            assert(thor_memory_checkpoint_restore(files.ram, Budget) == 0);
            if (!std::strcmp(operation, "reject-threads")) {
                assert(thor_thread_checkpoint_restore(files.threads, session_handles.data(), GroupSize, ThreadBudget) != 0);
                for (const auto handle : session_handles) assert(!handle);
                if (files.audio) CheckSessionAudio(files.audio_fifo, false);
                return;
            }
            assert(thor_thread_checkpoint_restore(files.threads, session_handles.data(), GroupSize, ThreadBudget) == 0);
            if (files.audio) {
                assert(thor_audio_checkpoint_restore(files.audio, Budget) == 0);
                CheckSessionAudio(files.audio_fifo, false);
            }
        }
        SessionResumeContext context{files.audio_fifo, !std::strcmp(operation, "bind-error"),
                                     !std::strcmp(operation, "audio-error")};
        const bool success = !std::strcmp(operation, "restore");
        const int status = files.bundle >= 0
            ? thor_state_restore_session(files.bundle, SessionBudget, SessionParts, SessionIdentity,
                                         RestoreBundlePart, ResumeSessionCpu, &context)
            : ResumeSessionCpu(&context, cpu);
        if (files.audio_fifo >= 0) CheckSessionAudio(files.audio_fifo, success);
        assert(group_imports.load() == 0);
        if (success) {
            assert(status == 0 && group_completed.load() == GroupSize);
            for (unsigned i = 0; i < GroupSize; ++i) assert(context.result[i] == Result + i);
        } else {
            assert(status != 0 && group_completed.load() == 0);
            for (auto value : context.result) assert(!value);
        }
    }
}
} // namespace

// Supply a synthetic unit table to the actual AOT loader on a static Bionic
// executable. Guest dispatch, the host import trampoline and RAM are real.
extern "C" void* __wrap_dlopen(const char* name, int) {
    assert(!std::strcmp(name, FixtureName));
    return &units;
}
extern "C" void* __wrap_dlsym(void* handle, const char* name) {
    assert(handle == &units);
    if (!std::strcmp(name, "bbr_abi_version")) return &abi_version;
    if (!std::strcmp(name, "bbr_units")) return units;
    if (!std::strcmp(name, "bbr_unit_count")) return &unit_count;
    if (!std::strcmp(name, "bbr_unit_hash")) return hashes;
    if (!std::strcmp(name, "bbr_unit_extra")) return extra;
    if (!std::strcmp(name, "bbr_text_end")) return &text_end;
    if (!std::strcmp(name, "bbr_image_base")) return &image_base;
    if (!std::strcmp(name, "bbr_image_hash")) return &image_hash;
    return nullptr;
}
extern "C" char* __wrap_dlerror() { return nullptr; }
extern "C" int __wrap_dladdr(const void*, Dl_info*) { return 0; }
extern "C" int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
extern "C" int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr,
                                       void* (*start)(void*), void* context) {
    if (++thread_creates == fail_create_at) return EAGAIN;
    return __real_pthread_create(thread, attr, start, context);
}

extern "C" uintptr_t runtime_lookup(const RuntimeExport* table, size_t count, const char* name) {
    for (size_t i = 0; i < count; ++i) {
        if (!std::strcmp(table[i].name, name)) return reinterpret_cast<uintptr_t>(table[i].function);
    }
    return 0;
}

extern "C" void runtime_thread_keys_cleanup(void) {}
extern "C" int32_t runtime_guest_errno(int error) { return error; }

int main(int argc, char** argv) {
    assert(argc >= 4);
    const char* mode = argv[1];
    const bool nested = !std::strcmp(mode, "nested");
    const bool group_mode = !std::strncmp(mode, "group-", 6);
    const bool session_mode = !std::strncmp(mode, "session-", 8);
    fail_memory = !std::strcmp(mode, "write-error");
    const bool capture = !std::strcmp(mode, "capture") || !std::strcmp(mode, "group-capture") ||
                         !std::strcmp(mode, "session-capture") || !std::strcmp(mode, "session-main-capture") ||
                         nested || fail_memory;
    assert(setenv("BB_AOT", FixtureName, 1) == 0);
    guest_cpu_init(MapStubs);
    MapFixed(Image, Page, PROT_READ | PROT_WRITE);
    for (auto& hash : hashes) {
        hash = 1469598103934665603ull;
        for (unsigned i = 0; i < 16; ++i) hash *= 1099511628211ull;
    }
    guest_cpu_code(Image, Page);
    yield_stub = guest_cpu_host_function(reinterpret_cast<void*>(Yield));
    nested_stub = guest_cpu_host_function(reinterpret_cast<void*>(Nested));
    group_yield_stub = guest_cpu_host_function(reinterpret_cast<void*>(GroupYield));
    session_yield_stub = guest_cpu_host_function(reinterpret_cast<void*>(SessionYield));
    session_join_stub = guest_cpu_host_function(reinterpret_cast<void*>(SessionJoin));
    session_exit_stub = guest_cpu_host_function(reinterpret_cast<void*>(SessionExit));
    if (!std::strncmp(mode, "bundle-", 7)) {
        assert(argc == 4);
        const bool save = !std::strcmp(mode, "bundle-capture");
        const int bundle = open(argv[2], save ? O_RDWR | O_CREAT | O_EXCL : O_RDONLY, 0600);
        const int fifo = open(argv[3], O_RDWR | O_NONBLOCK);
        assert(bundle >= 0 && fifo >= 0 && setenv("GOW3_AUDIO_FIFO", argv[3], 1) == 0);
        unsetenv("GOW3_AUDIO");
        unsetenv("GOW3_AUDIO_DUMP");
        const char* app_dir = std::getenv("THOR_TEST_ASSET_ROOT");
        const char* user_dir = std::getenv("THOR_TEST_ASSET_USER");
        assert(app_dir && user_dir);
        runtime_file_configure(app_dir, user_dir);
        char session_mode_name[40];
        const int length = std::snprintf(session_mode_name, sizeof(session_mode_name), "session-main-%s", mode + 7);
        assert(length > 0 && static_cast<size_t>(length) < sizeof(session_mode_name));
        SessionFiles files{nullptr, nullptr, nullptr, fifo, nullptr, bundle};
        RunSession(session_mode_name, nullptr, files);
        assert(close(bundle) == 0 && close(fifo) == 0);
        return 0;
    }
    ThorAotCheckpointPoint point = {Stack, Page, Tls, Resume, {0x46, 0x52}};
    FILE* cpu = std::fopen(argv[2], capture ? "wb" : "rb");
    FILE* ram = std::fopen(argv[3], capture ? "wb" : "rb");
    assert(cpu && ram);
    uint64_t result = 0;
    if (session_mode) {
        assert(argc == 5 || argc == 7 || argc == 8);
        FILE* threads = std::fopen(argv[4], capture ? "wb" : "rb");
        assert(threads);
        FILE* audio = nullptr;
        int fifo = -1;
        if (argc >= 7) {
            audio = std::fopen(argv[5], capture ? "wb" : "rb");
            fifo = open(argv[6], O_RDWR | O_NONBLOCK);
            assert(audio && fifo >= 0 && setenv("GOW3_AUDIO_FIFO", argv[6], 1) == 0);
            unsetenv("GOW3_AUDIO");
            unsetenv("GOW3_AUDIO_DUMP");
        }
        FILE* assets = nullptr;
        if (argc == 8) {
            const char* app_dir = std::getenv("THOR_TEST_ASSET_ROOT");
            const char* user_dir = std::getenv("THOR_TEST_ASSET_USER");
            assert(app_dir && user_dir);
            runtime_file_configure(app_dir, user_dir);
            assets = std::fopen(argv[7], capture ? "wb" : "rb");
            assert(assets);
        }
        SessionFiles files{ram, threads, audio, fifo, assets};
        RunSession(mode, cpu, files);
        if (assets) assert(std::fclose(assets) == 0);
        if (audio) assert(std::fclose(audio) == 0 && close(fifo) == 0);
        assert(std::fclose(threads) == 0);
    } else if (group_mode) {
        RunGroup(mode, cpu, ram);
    } else if (capture) {
        MapGuestStacks(2 * Page);
        const int rc = thor_aot_checkpoint_run(&point, nested ? NestedEntry : Entry, yield_stub,
                                                cpu, SaveMemory, ram, &result);
        assert(result == Result && entry_calls == 1 && yield_calls == 1 && resume_calls == 1);
        assert(memory_calls == (nested ? 0u : 1u));
        if (nested) assert(rc != 0 && std::ftell(cpu) == 0 && std::ftell(ram) == 0);
        else if (fail_memory) assert(rc != 0 && std::ftell(ram) == 0);
        else assert(rc == 0);
        guest_cpu_thread_end();
    } else {
        assert(thor_memory_checkpoint_restore(ram, Budget) == 0);
        assert(runtime_memory_is_mapped(Stack, 2 * Page));
        assert(Word(Tls) == TlsValue && Word(Tls + 8) == 0);
        if (!std::strcmp(mode, "sentinel")) Word(Stack + Page - 256 - 8) = 0;
        const int rc = thor_aot_checkpoint_resume(&point, cpu, &result);
        assert(bbr_get_rounding() == 0);
        assert(entry_calls == 0 && yield_calls == 0 && memory_calls == 0);
        if (!std::strcmp(mode, "restore")) {
            assert(rc == 0 && result == Result && resume_calls == 1 && Word(Tls + 8) == 1);
        } else {
            assert(rc != 0 && result == 0 && resume_calls == 0 && Word(Tls + 8) == 0);
        }
    }
    assert(std::fclose(cpu) == 0 && std::fclose(ram) == 0);
}
