"""Overlay the experimental checkpoint code onto the pinned generated AOT candidate."""

import argparse
import hashlib
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[3]
SOURCE_HASHES = {
    "guest_cpu.h": "47c9f240601adbf013967e065e9a00812577d71e01cc9c81c8407a6cf570557d",
    "guest_cpu_aot.cpp": "3ba73088b084d074550d7d7cac01f39db936387d89d5e5da403cc007141f520f",
    "guest_cpu_aot_hooks.inc": "0c614f339d27a42c69a7f99ac44b5d4bb62e4b73fa92a9c92e1e0158198b7922",
    "guest_cpu_atomics.h": "bd6335fc0d917d1e4874d9af2cf9609e155c1044b06cfc3721e37db2f56ccc65",
    "guest_cpu_cpuid.h": "2c0746e45bfd566fcc11dcc020117a043df50e1b37babf37114d5d48bc85e41b",
    "guest_cpu_native.cpp": "93d3d98a327149c18b3bcf065a8c297691b9bdb7f71492c50c7eaf0ebb4a5df5",
    "guest_cpu_native.h": "7db1ca3c90628f84442f01a9969e2e7b8488df0aa2e98c441dd12fab39902f45",
    "guest_state.h": "89a3d150f98059d5c9daf4c25abccb080ac558df1820b5fcf32f00b91942842f",
    "host_call_arm64.S": "38e5368c6ff5501cc4b6b20d27a3944c05cf71b4442e3bc54a51b09b457e5c75",
}


def stage(source: Path, output: Path) -> None:
    files = {name: (source / name).read_bytes() for name in SOURCE_HASHES}
    for name, digest in SOURCE_HASHES.items():
        if hashlib.sha256(files[name]).hexdigest() != digest:
            raise ValueError(f"AOT source does not match the pinned candidate: {name}")

    engine = files["guest_cpu_aot.cpp"].decode()
    loop_start = engine.index("    while (s.rip != sentinel)")
    loop_end = engine.index("    --t->depth;", loop_start)
    loop = engine[loop_start:loop_end]
    engine = engine[:loop_start] + "    ContinueAotGuest(s, t, sentinel);\n" + engine[loop_end:]
    anchor = "uintptr_t guest_cpu_host_function(void* fn) {"
    engine = engine.replace(anchor, """static void EnsureAotImagePrepared() {
    static std::once_flag once;
    std::call_once(once, PrepareImage);
}

static void ContinueAotGuest(GuestState& s, Thread* t, uint64_t sentinel) {
""" + loop + "}\n\n" + anchor, 1)
    engine = engine.replace("""    if (!E.ready) {
        static std::once_flag once;
        std::call_once(once, PrepareImage);
    }
""", "    EnsureAotImagePrepared();\n", 1)
    anchor = "inline void HostCall(GuestState* s, void* fn, Thread* t) {"
    engine = engine.replace(anchor,
                            "void CaptureAfterHostReturn(GuestState&, void*, const Thread&);\n"
                            "void ClearAotCapture();\n"
                            "int LeaveAotCheckpointGroup();\n\n" + anchor, 1)
    anchor = "        s->rip = ret;\n"
    engine = engine.replace(anchor, anchor + "        CaptureAfterHostReturn(*s, fn, *t);\n", 1)
    for function in ("guest_cpu_abandon", "guest_cpu_thread_end"):
        anchor = f"void {function}(void) {{\n"
        engine = engine.replace(anchor, anchor + "    ClearAotCapture();\n"
                                "    LeaveAotCheckpointGroup();\n", 1)
    engine += '\n#include "thor_aot_checkpoint.inc"\n#include "thor_aot_checkpoint_group.inc"\n'
    files["guest_cpu_aot.cpp"] = engine.encode()

    output.mkdir(parents=True, exist_ok=False)
    for name, data in files.items():
        (output / name).write_bytes(data)
    for name in ("thor_aot_checkpoint.h", "thor_aot_checkpoint.inc", "thor_aot_checkpoint_group.inc"):
        shutil.copyfile(ROOT / "cpu" / name, output / name)
    for name in ("thor_checkpoint_barrier.h", "thor_checkpoint_barrier.c"):
        shutil.copyfile(ROOT / "src" / name, output / name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generated_source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    stage(args.generated_source, args.output)
