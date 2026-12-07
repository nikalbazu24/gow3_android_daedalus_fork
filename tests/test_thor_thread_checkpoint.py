"""Restore actual Android runtime thread storage in a new process."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
NDK = os.environ.get("THOR_AOT_CHECKPOINT_NDK")


@unittest.skipUnless(NDK, "requires an Android NDK")
class ThorThreadCheckpointTests(unittest.TestCase):
    def test_restart_runtime_threads_with_safe_rollback(self):
        compiler = Path(NDK) / "toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang"
        runner = shlex.split(os.environ.get("THOR_AOT_CHECKPOINT_RUNNER", ""))

        def checked(*args):
            result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            binary = temp / "thor-thread-checkpoint"
            checkpoint = temp / "threads.thor"
            managed = temp / "managed.thor"
            checked(compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-static",
                    "-DTHOR_EXPERIMENTAL_THREAD_CHECKPOINT", "-DTHOR_EXPERIMENTAL_MEMORY_CHECKPOINT", "-Isrc",
                    "src/runtime_thread.c", "src/runtime_memory.c",
                    "tests/test_thor_thread_checkpoint.c", "-o", binary)
            checked(*runner, binary, "capture", checkpoint, managed)
            saved = checkpoint.read_bytes()
            header_size, record_size, stack_size = 40, 112, 4 * 16384
            self.assertEqual(saved[:8], b"THORTHR1")
            self.assertEqual(len(saved), header_size + 2 * (record_size + stack_size + 32 + 256 - 8))
            second_tls_base = struct.unpack_from("<Q", saved, header_size + record_size + 24)[0]
            checked(*runner, binary, "restore", checkpoint, managed)
            checked(*runner, binary, "collision", checkpoint, managed, hex(second_tls_base))

            invalid_tcb = bytearray(saved)
            first_tcb_thread_link = header_size + 2 * record_size + stack_size + 32 + 8
            struct.pack_into("<Q", invalid_tcb, first_tcb_thread_link, 0)
            invalid_stack = bytearray(saved)
            struct.pack_into("<Q", invalid_stack, header_size + 8, 0x1000)
            for name, content in {
                "truncation after maps are staged": saved[:-1],
                "trailing bytes": saved + b"x",
                "wrong thread link in the TCB": invalid_tcb,
                "invalid stack address": invalid_stack,
            }.items():
                with self.subTest(name=name):
                    broken = temp / "broken.thor"
                    broken.write_bytes(content)
                    checked(*runner, binary, "reject", broken, managed, checkpoint)


if __name__ == "__main__":
    unittest.main()
