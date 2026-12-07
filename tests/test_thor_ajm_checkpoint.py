"""Check that fresh Android decoder contexts reproduce the next PCM frames."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
NDK = os.environ.get("THOR_AOT_CHECKPOINT_NDK")
FFMPEG = os.environ.get("THOR_AJM_FFMPEG")
ATRAC9 = os.environ.get("THOR_AJM_LIBATRAC9")


@unittest.skipUnless(NDK and FFMPEG and ATRAC9, "requires Android NDK, FFmpeg and the pinned LibAtrac9")
class ThorAjmCheckpointTests(unittest.TestCase):
    def test_compare_pcm_after_restoring_in_fresh_process(self):
        tools = Path(NDK) / "toolchains/llvm/prebuilt/linux-x86_64/bin"
        cc = tools / "aarch64-linux-android30-clang"
        runner = shlex.split(os.environ.get("THOR_AOT_CHECKPOINT_RUNNER", ""))
        ffmpeg = Path(FFMPEG).resolve()
        atrac9 = Path(ATRAC9).resolve()

        def checked(*args):
            result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            include = temp / "third_party"
            include.mkdir()
            (include / "LibAtrac9").symlink_to(atrac9)
            objects = []
            sources = sorted((atrac9 / "C/src").glob("*.c"))
            self.assertTrue(sources)
            for source in sources:
                obj = temp / (source.stem + ".o")
                checked(cc, "-std=c99", "-O2", "-w", "-c", source, "-o", obj)
                objects.append(obj)
            program = temp / "thor-ajm-checkpoint"
            baseline = temp / "mp3-baseline"
            flags = ("-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-static",
                     "-I" + str(temp), "-I" + str(ffmpeg / "include"))
            libraries = (ffmpeg / "lib/libavcodec.a", ffmpeg / "lib/libswresample.a",
                         ffmpeg / "lib/libavutil.a", "-lm", "-pthread")
            checked(cc, *flags, "tests/test_mp3.c", "src/runtime_mp3.c", *objects, *libraries, "-o", baseline)
            checked(*runner, baseline)
            checked(cc, *flags, "-DTHOR_EXPERIMENTAL_AJM_CHECKPOINT",
                    "tests/test_thor_ajm_checkpoint.c", "src/runtime_mp3.c", *objects, *libraries, "-o", program)

            state, expected = temp / "ajm.thor", temp / "expected.pcm"
            checked(*runner, program, "capture", state, expected)
            checked(*runner, program, "restore", state, expected)
            saved = state.read_bytes()
            self.assertEqual(saved[:16], b"THORAJM1" + struct.pack("<2I", 1, 1))
            first_record = 16 + 12
            mp3_history = struct.unpack_from("<I", saved, first_record + 44)[0]
            second_record = first_record + 104 + mp3_history
            wrong_packet_size = bytearray(saved)
            struct.pack_into("<I", wrong_packet_size, first_record + 104, 0)
            wrong_at9_phase = bytearray(saved)
            struct.pack_into("<I", wrong_at9_phase, second_record + 28, 0)
            wrong_batch = bytearray(saved)
            struct.pack_into("<I", wrong_batch, len(saved) - 12, 256)
            for case, data in {
                "trailing data": saved + b"x",
                "truncated data": saved[:-1],
                "zero MP3 packet size": wrong_packet_size,
                "wrong ATRAC9 phase": wrong_at9_phase,
                "invalid pending batch": wrong_batch,
            }.items():
                with self.subTest(case=case):
                    invalid = temp / "invalid.thor"
                    invalid.write_bytes(data)
                    checked(*runner, program, "reject", invalid, expected, state)


if __name__ == "__main__":
    unittest.main()
