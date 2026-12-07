// SPDX-License-Identifier: GPL-2.0-or-later
// Included by the experimental build of the pinned AOT engine.
#include "thor_aot_checkpoint.h"

namespace {
constexpr char CpuCheckpointMagic[8] = {'T', 'H', 'O', 'R', 'C', 'P', 'U', '1'};
constexpr uintptr_t GuestAddressLimit = uintptr_t{1} << 40;

struct SavedCpu {
    GuestState state;
    uint8_t rounding;
};

struct CpuView {
    const GuestState& state;
    uint8_t rounding;
};

struct CpuCapture {
    const ThorAotCheckpointPoint& point;
    void* import;
    int (*capture)(const CpuView&, void*);
    void* context;
    bool once;
    bool attempted = false;
    int result = -1;
};
thread_local CpuCapture* cpu_capture;

void ClearAotCapture() {
    cpu_capture = nullptr;
}

uintptr_t CheckpointRootSlot(const ThorAotCheckpointPoint& point) {
    return point.stack_base + point.stack_size - StackHeadroom - sizeof(uint64_t);
}

bool CheckpointPointValid(const ThorAotCheckpointPoint& point) {
    return E.base && point.stack_base && point.stack_base < GuestAddressLimit &&
           point.stack_size >= 4096 && point.stack_size <= GuestAddressLimit - point.stack_base &&
           (point.stack_base % 16 == 0) && (point.stack_size % 16 == 0) &&
           point.tls_base < GuestAddressLimit &&
           (!point.resume_pc || point.resume_pc - E.base < E.size);
}

bool CheckpointUnitAvailable(uintptr_t pc) {
    const uint64_t offset = pc - E.base;
    if (offset >= E.size) return false;
    std::lock_guard<std::mutex> guard(E.lock);
    const UnitEntry* end = E.units + E.count;
    const UnitEntry* unit = std::lower_bound(E.units, end, offset,
        [](const UnitEntry& entry, uint64_t address) { return entry.vaddr < address; });
    return unit != end && unit->vaddr == offset && !E.dirty[unit - E.units] && Lookup(offset);
}

// This is an explicit list of guest-owned fields for the pinned AOT ABI.
// Dispatch bookkeeping and the two segment table pointers are omitted.
#define THOR_AOT_CPU_FIELDS(FIELD) \
    FIELD(pf_raw) FIELD(af_raw) FIELD(rip) FIELD(gregs) FIELD(avx_high) FIELD(xmm) \
    FIELD(es_idx) FIELD(cs_idx) FIELD(ss_idx) FIELD(ds_idx) FIELD(gs_idx) FIELD(fs_idx) \
    FIELD(mxcsr) FIELD(es_cached) FIELD(cs_cached) FIELD(ss_cached) FIELD(ds_cached) \
    FIELD(gs_cached) FIELD(fs_cached) FIELD(flags) FIELD(mm) FIELD(FCW) FIELD(AbridgedFTW) \
    FIELD(private_gdt)

template <typename Transfer, typename State>
bool CheckpointFields(Transfer transfer, const ThorAotCheckpointPoint& point, State& state,
                      uintptr_t& resume_pc) {
    static_assert(sizeof(uintptr_t) == 8 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
    static_assert(sizeof(GuestState::gdt_segment) == 8);
    char magic[sizeof(CpuCheckpointMagic)];
    std::memcpy(magic, CpuCheckpointMagic, sizeof(magic));
    uint8_t identity[sizeof(point.session_identity)];
    std::memcpy(identity, point.session_identity, sizeof(identity));
    const uint64_t layout[] = {E.base, E.size, Sentinel(), point.stack_base, point.stack_size,
                               point.tls_base};
    uint64_t saved_layout[sizeof(layout) / sizeof(layout[0])];
    std::memcpy(saved_layout, layout, sizeof(layout));
    if (!transfer(magic, sizeof(magic)) || std::memcmp(magic, CpuCheckpointMagic, sizeof(magic)) ||
        !transfer(identity, sizeof(identity)) ||
        std::memcmp(identity, point.session_identity, sizeof(identity)) ||
        !transfer(saved_layout, sizeof(saved_layout)) ||
        std::memcmp(saved_layout, layout, sizeof(layout)) ||
        !transfer(&resume_pc, sizeof(resume_pc)) ||
        (point.resume_pc && resume_pc != point.resume_pc)) return false;
#define THOR_AOT_TRANSFER(name) if (!transfer(&state.name, sizeof(state.name))) return false;
    THOR_AOT_CPU_FIELDS(THOR_AOT_TRANSFER)
#undef THOR_AOT_TRANSFER
    return true;
}
#undef THOR_AOT_CPU_FIELDS

bool CheckpointRegistersMatch(const ThorAotCheckpointPoint& point, const GuestState& state,
                              uintptr_t resume_pc) {
    const auto root = CheckpointRootSlot(point);
    const auto rsp = state.gregs[RSP];
    // Guest calls may allocate frames below the root slot. The host still
    // requires a single root invocation and a clean AOT unit at the saved PC.
    if (state.rip != resume_pc || rsp < point.stack_base || rsp > root ||
        rsp % sizeof(uint64_t) != 0 ||
        state.gs_cached != point.tls_base || state.fs_cached != point.tls_base ||
        (state.mxcsr & ~0xffffu)) return false;
    uint64_t return_address;
    std::memcpy(&return_address, reinterpret_cast<const void*>(root), sizeof(return_address));
    return return_address == Sentinel();
}

void CaptureAfterHostReturn(GuestState& state, void* fn, const Thread& thread) {
    CpuCapture* capture = cpu_capture;
    if (!capture || (capture->once && capture->attempted) || fn != capture->import) return;
    capture->attempted = true;
    if (thread.depth != 1 || thread.host_depth || thread.unwound_depth || GuestRspAtHostCall() ||
        state.InlineJITBlockHeader || state.DeferredSignalRefCount || state.L1Pointer ||
        state.L1Mask || state.callret_sp || state._pad1 ||
        state.segment_arrays[0] != state.private_gdt || state.segment_arrays[1] != state.private_gdt ||
        !CheckpointRegistersMatch(capture->point, state,
                                  capture->point.resume_pc ? capture->point.resume_pc : state.rip) ||
        !CheckpointUnitAvailable(state.rip)) return;
    const CpuView saved{state, static_cast<uint8_t>(bbr_get_rounding())};
    capture->result = capture->capture(saved, capture->context);
}

bool RunCheckpointGuest(CpuCapture& capture, uintptr_t entry, unsigned argc,
                        const uint64_t* args, uint64_t* result) {
    const auto& point = capture.point;
    if (!result || argc > 6 || (argc && !args) || cpu_capture ||
        (self && (self->depth || self->host_depth)) || !CheckpointPointValid(point)) return false;
    EnsureAotImagePrepared();
    if (!capture.import || !CheckpointUnitAvailable(entry) ||
        (point.resume_pc && !CheckpointUnitAvailable(point.resume_pc)))
        return false;
    guest_cpu_thread_stack(reinterpret_cast<void*>(point.stack_base + point.stack_size), point.stack_size);
    guest_cpu_set_gs(reinterpret_cast<void*>(point.tls_base));
    cpu_capture = &capture;
    *result = guest_cpu_call(entry, argc, args);
    ClearAotCapture();
    return true;
}

bool WriteCpuRecord(FILE* cpu, const ThorAotCheckpointPoint& point, const CpuView& saved) {
    auto write = [cpu](const void* data, size_t size) {
        return std::fwrite(data, 1, size, cpu) == size;
    };
    auto resume_pc = static_cast<uintptr_t>(saved.state.rip);
    return CheckpointFields(write, point, saved.state, resume_pc) &&
           write(&saved.rounding, sizeof(saved.rounding));
}

bool ReadCpuRecord(FILE* cpu, const ThorAotCheckpointPoint& point, SavedCpu& saved) {
    if (!CheckpointPointValid(point)) return false;
    EnsureAotImagePrepared();
    auto read = [cpu](void* data, size_t size) {
        return std::fread(data, 1, size, cpu) == size;
    };
    uintptr_t resume_pc = 0;
    return CheckpointFields(read, point, saved.state, resume_pc) &&
           read(&saved.rounding, sizeof(saved.rounding)) && saved.rounding <= 3 &&
           CheckpointUnitAvailable(resume_pc) && CheckpointRegistersMatch(point, saved.state, resume_pc);
}

bool EndOfCpuStream(FILE* cpu) {
    return std::fgetc(cpu) == EOF && !std::ferror(cpu);
}

uint64_t ResumeCpuRecord(const ThorAotCheckpointPoint& point, const SavedCpu& saved) {
    Thread* thread = Current();
    thread->stack_top = point.stack_base + point.stack_size;
    *thread->s = saved.state;
    thread->s->segment_arrays[0] = thread->s->private_gdt;
    thread->s->segment_arrays[1] = thread->s->private_gdt;
    TlouEnsureSignalStack();
    ++thread->depth;
    const uint64_t previous_rounding = bbr_push_rounding(saved.rounding);
    ContinueAotGuest(*thread->s, thread, Sentinel());
    bbr_pop_rounding(previous_rounding);
    --thread->depth;
    return thread->s->gregs[RAX];
}

struct SingleCpuCapture {
    const ThorAotCheckpointPoint& point;
    FILE* cpu;
    int (*save_memory)(void*);
    void* context;
};

int CaptureSingleCpu(const CpuView& saved, void* opaque) {
    auto& capture = *static_cast<SingleCpuCapture*>(opaque);
    if (!WriteCpuRecord(capture.cpu, capture.point, saved) || std::fflush(capture.cpu) != 0) return -1;
    return capture.save_memory(capture.context);
}
} // namespace

BBR_EXPORT int thor_aot_checkpoint_run(const ThorAotCheckpointPoint* point, uintptr_t entry,
                                      uintptr_t checkpoint_import, FILE* cpu,
                                      int (*save_memory)(void*), void* context,
                                      uint64_t* guest_result) {
    if (!point || !cpu || !save_memory || !guest_result) return -1;
    SingleCpuCapture output{*point, cpu, save_memory, context};
    CpuCapture capture{*point, StubFunction(checkpoint_import), CaptureSingleCpu, &output, true};
    return RunCheckpointGuest(capture, entry, 0, nullptr, guest_result) ? capture.result : -1;
}

BBR_EXPORT int thor_aot_checkpoint_resume(const ThorAotCheckpointPoint* point, FILE* cpu,
                                         uint64_t* guest_result) {
    if (!point || !cpu || !guest_result || self) return -1;
    SavedCpu saved;
    if (!ReadCpuRecord(cpu, *point, saved) || !EndOfCpuStream(cpu)) return -1;
    *guest_result = ResumeCpuRecord(*point, saved);
    guest_cpu_thread_end();
    return 0;
}
