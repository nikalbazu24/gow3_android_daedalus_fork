"""Verify AOT register and managed RAM restoration in separate Android processes."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = os.environ.get("THOR_AOT_CHECKPOINT_SOURCE")
NDK = os.environ.get("THOR_AOT_CHECKPOINT_NDK")


def build_fixture(output, work, checked):
    tools = Path(NDK) / "toolchains/llvm/prebuilt/linux-x86_64/bin"
    cc = tools / "aarch64-linux-android30-clang"
    cxx = tools / "aarch64-linux-android30-clang++"
    source = work / "aot"
    runtime = work / "runtime-memory.o"
    threads = work / "runtime-thread.o"
    audio = work / "runtime-audio.o"
    files = work / "runtime-file.o"
    bundle = work / "runtime-thor-state.o"
    engine = work / "aot.o"
    barrier = work / "barrier.o"
    checked(sys.executable, "tools/android/bionic/stage_thor_aot_checkpoint.py", SOURCE, source)
    checked(cc, "-std=c11", "-O2", "-DTHOR_EXPERIMENTAL_MEMORY_CHECKPOINT",
            "-DTHOR_EXPERIMENTAL_THREAD_CHECKPOINT",
            "-c", "src/runtime_memory.c", "-o", runtime)
    checked(cc, "-std=c11", "-O2", "-DTHOR_EXPERIMENTAL_THREAD_CHECKPOINT",
            "-c", "src/runtime_thread.c", "-o", threads)
    checked(cc, "-std=c11", "-O2", "-DTHOR_EXPERIMENTAL_AUDIO_CHECKPOINT",
            "-c", "src/runtime_audio_bionic.c", "-o", audio)
    checked(cc, "-std=c11", "-O2", "-DTHOR_EXPERIMENTAL_FILE_CHECKPOINT",
            "-c", "src/runtime_file.c", "-o", files)
    checked(cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
            "-DTHOR_EXPERIMENTAL_STATE_BUNDLE", "-c", "src/runtime_thor_state.c", "-o", bundle)
    checked(cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-c",
            source / "thor_checkpoint_barrier.c", "-o", barrier)
    checked(cxx, "-std=c++20", "-O2", "-fPIC", "-c", source / "guest_cpu_aot.cpp", "-o", engine)
    # In the static fixture Bionic must own the symbol the candidate otherwise interposes.
    checked(tools / "llvm-objcopy", "--redefine-sym",
            "pthread_attr_setstacksize=thor_fixture_pthread_attr_setstacksize", engine)
    checked(cxx, "-std=c++20", "-O2", "-static", "-I", source, "-Isrc",
            "-Wl,--wrap=dlopen,--wrap=dlsym,--wrap=dlerror,--wrap=dladdr,--wrap=pthread_create",
            "tests/thor_aot_checkpoint_fixture.cpp", engine, runtime, threads, audio, files, bundle, barrier,
            source / "guest_cpu_native.cpp", source / "host_call_arm64.S", "-o", output)


@unittest.skipUnless(SOURCE and NDK, "requires the pinned AOT source and Android NDK")
class ThorAotCheckpointTests(unittest.TestCase):
    def test_root_and_group_continuations_in_fresh_processes(self):
        runner = shlex.split(os.environ.get("THOR_AOT_CHECKPOINT_RUNNER", ""))

        def checked(*args, env=None):
            result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            executable = temp / "thor-aot-checkpoint-fixture"
            cpu = temp / "cpu.thor"
            ram = temp / "ram.thor"
            build_fixture(executable, temp, checked)

            checked(*runner, executable, "nested", cpu, ram)
            checked(*runner, executable, "write-error", cpu, ram)
            checked(*runner, executable, "capture", cpu, ram)
            checked(*runner, executable, "restore", cpu, ram)
            checked(*runner, executable, "sentinel", cpu, ram)

            saved = cpu.read_bytes()
            self.assertEqual(saved[:8], b"THORCPU1")
            wrong_identity = bytearray(saved)
            wrong_identity[8] ^= 1
            wrong_stubs = bytearray(saved)
            struct.pack_into("<Q", wrong_stubs, 56, 0)
            wrong_pc = bytearray(saved)
            struct.pack_into("<Q", wrong_pc, 104, 0)
            for name, data in {
                "trailing data": saved + b"x",
                "truncated file": saved[:-1],
                "session identity": wrong_identity,
                "relocated import stubs": wrong_stubs,
                "wrong resume PC": wrong_pc,
                "unsupported rounding mode": saved[:-1] + b"\x08",
            }.items():
                with self.subTest(name=name):
                    corrupt = temp / "corrupt.thor"
                    corrupt.write_bytes(data)
                    checked(*runner, executable, "reject", corrupt, ram)

            group_cpu = temp / "group-cpu.thor"
            group_ram = temp / "group-ram.thor"
            checked(*runner, executable, "group-capture", group_cpu, group_ram)
            checked(*runner, executable, "group-restore", group_cpu, group_ram)
            checked(*runner, executable, "group-thread-error", group_cpu, group_ram)
            group_saved = group_cpu.read_bytes()
            self.assertEqual(group_saved[:12], b"THORCPUG\x02\x00\x00\x00")
            self.assertEqual(len(group_saved), 12 + 2 * len(saved))
            broken_second_record = bytearray(group_saved)
            broken_second_record[12 + len(saved) + 8] ^= 1
            group_cpu.write_bytes(broken_second_record)
            checked(*runner, executable, "group-reject", group_cpu, group_ram)

            session_cpu = temp / "session-cpu.thor"
            session_ram = temp / "session-ram.thor"
            session_threads = temp / "session-threads.thor"
            session_audio = temp / "session-audio.thor"
            session_fifo = temp / "session.fifo"
            os.mkfifo(session_fifo)
            paths = (session_cpu, session_ram, session_threads, session_audio, session_fifo)
            checked(*runner, executable, "session-capture", *paths)
            checked(*runner, executable, "session-restore", *paths)
            checked(*runner, executable, "session-bind-error", *paths)
            checked(*runner, executable, "session-audio-error", *paths)
            broken_session_cpu = bytearray(session_cpu.read_bytes())
            broken_session_cpu[12 + len(saved) + 8] ^= 1
            session_cpu.write_bytes(broken_session_cpu)
            checked(*runner, executable, "session-reject", *paths)

            checked(*runner, executable, "session-main-capture", *paths)
            main_threads = session_threads.read_bytes()
            self.assertEqual(main_threads[:8], b"THORTHR2")
            self.assertEqual(struct.unpack_from("<Q", main_threads, 40)[0], 1)
            self.assertEqual(struct.unpack_from("<Q", main_threads, 48 + 16)[0], 8 * 16384 - 64)
            checked(*runner, executable, "session-main-restore", *paths)
            checked(*runner, executable, "session-main-bind-error", *paths)
            checked(*runner, executable, "session-main-audio-error", *paths)
            for slot in (0, 2, 3):
                with self.subTest(main_slot=slot):
                    bad_main = bytearray(main_threads)
                    struct.pack_into("<Q", bad_main, 40, slot)
                    session_threads.write_bytes(bad_main)
                    checked(*runner, executable, "session-main-reject-threads", *paths)
            session_threads.write_bytes(main_threads)
            checked(*runner, executable, "session-main-restore", *paths)

            game = temp / "test-game"
            game.mkdir()
            (game / "stream.bin").write_bytes(b"bootnext")
            asset_env = dict(os.environ, THOR_TEST_ASSET_ROOT=str(game),
                             THOR_TEST_ASSET_USER=str(temp / "test-user"))
            with_files = (*paths, temp / "assets.thor")
            checked(*runner, executable, "session-main-capture", *with_files, env=asset_env)
            checked(*runner, executable, "session-main-restore", *with_files, env=asset_env)
            bundle_file = temp / "state.bin"
            bundle_paths = (bundle_file, session_fifo)
            checked(*runner, executable, "bundle-capture", *bundle_paths, env=asset_env)
            checked(*runner, executable, "bundle-restore", *bundle_paths, env=asset_env)
            checked(*runner, executable, "bundle-bind-error", *bundle_paths, env=asset_env)
            checked(*runner, executable, "bundle-audio-error", *bundle_paths, env=asset_env)
            complete = bundle_file.read_bytes()
            self.assertEqual(complete[:8], b"THORSTA1")
            sizes = struct.unpack_from("<7Q", complete, 40)
            self.assertEqual(sum(sizes) + 96, len(complete))
            self.assertTrue(all(sizes[:5]))
            self.assertEqual(sizes[5:], (0, 0))
            wrong_bundle_identity = bytearray(complete)
            wrong_bundle_identity[8] ^= 1
            missing_assets = bytearray(complete)
            struct.pack_into("<Q", missing_assets, 40 + 3 * 8, 0)
            broken_bundle_cpu = bytearray(complete)
            broken_bundle_cpu[96 + 12 + len(saved) + 8] ^= 1
            # First CPU record in the bundle: layout contains the stack base
            # and size, and the x86 RSP is register four in the register file.
            record = 96 + 12
            worker = record + len(saved)
            main_resume = struct.unpack_from("<Q", complete, record + 88)[0]
            worker_resume = struct.unpack_from("<Q", complete, worker + 88)[0]
            self.assertEqual(worker_resume - main_resume, 32)
            mismatched_pc = bytearray(complete)
            struct.pack_into("<Q", mismatched_pc, worker + 104, main_resume)
            mid_unit = bytearray(complete)
            struct.pack_into("<Q", mid_unit, worker + 88, worker_resume + 1)
            struct.pack_into("<Q", mid_unit, worker + 104, worker_resume + 1)
            stack_base, stack_size = struct.unpack_from("<QQ", complete, record + 64)
            root_slot = stack_base + stack_size - 256 - 8
            rsp_offset = record + 112 + 4 * 8
            self.assertEqual(struct.unpack_from("<Q", complete, rsp_offset)[0], root_slot - 72)
            bad_stack = {}
            for name, rsp in {"below stack": stack_base - 8,
                              "past root": root_slot + 8,
                              "unaligned stack": root_slot - 9}.items():
                corrupt = bytearray(complete)
                struct.pack_into("<Q", corrupt, rsp_offset, rsp)
                bad_stack[name] = corrupt
            for name, data in {
                "truncated bundle": complete[:-1],
                "bundle with trailing data": complete + b"x",
                "wrong bundle identity": wrong_bundle_identity,
                "missing assets section": missing_assets,
                "invalid worker CPU record": broken_bundle_cpu,
                "inconsistent continuation PC": mismatched_pc,
                "continuation inside a unit": mid_unit,
                **bad_stack,
            }.items():
                with self.subTest(name=name):
                    bundle_file.write_bytes(data)
                    checked(*runner, executable, "bundle-reject", *bundle_paths, env=asset_env)
            bundle_file.write_bytes(complete)
            checked(*runner, executable, "bundle-restore", *bundle_paths, env=asset_env)
            changed = temp / "inserted.bin"
            changed.write_bytes(b"bootnext")
            changed.replace(game / "stream.bin")
            checked(*runner, executable, "session-main-reject-files", *with_files, env=asset_env)
            checked(*runner, executable, "bundle-reject-files", *bundle_paths, env=asset_env)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--build-fixture":
        if not SOURCE or not NDK:
            sys.exit("Set THOR_AOT_CHECKPOINT_SOURCE and THOR_AOT_CHECKPOINT_NDK")
        with tempfile.TemporaryDirectory() as directory:
            build_fixture(Path(sys.argv[2]).resolve(), Path(directory),
                          lambda *args: subprocess.run(args, cwd=ROOT, check=True, timeout=120))
    else:
        unittest.main()
