"""Exercise the real Bionic mixer and a new playback FIFO after restart."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform.startswith("linux"), "requires Linux FIFO semantics")
class ThorAudioCheckpointTests(unittest.TestCase):
    def test_replay_bionic_ports_and_queued_samples(self):
        compiler = shlex.split(os.environ.get("THOR_AUDIO_CHECKPOINT_CC", "cc -D__ANDROID__"))
        runner = shlex.split(os.environ.get("THOR_AUDIO_CHECKPOINT_RUNNER", ""))

        def checked(*args):
            result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            test = temp / "audio-checkpoint"
            state = temp / "audio.thor"
            fifo = temp / "audio.fifo"
            os.mkfifo(fifo)
            checked(*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                    "-DTHOR_EXPERIMENTAL_AUDIO_CHECKPOINT", "-Isrc",
                    "src/runtime_audio_bionic.c", "tests/test_thor_audio_checkpoint.c", "-o", test)
            checked(*runner, test, "capture", state, fifo)
            checked(*runner, test, "restore", state, fifo)
            checked(*runner, test, "stale", state, fifo)
            saved = state.read_bytes()
            self.assertEqual(saved[:16], b"THORAUD1" + struct.pack("<2I", 1, 2))
            per_port = 64
            stereo_bytes = 4 * 256 * 2 * 2
            mono_bytes = 4 * 256 * 2
            self.assertEqual(len(saved), 16 + 2 * per_port + stereo_bytes + mono_bytes)
            wrong_frames = bytearray(saved)
            struct.pack_into("<I", wrong_frames, 16 + 8, 257)
            wrong_bytes = bytearray(saved)
            struct.pack_into("<I", wrong_bytes, 16 + 20, stereo_bytes - 1)
            wrong_volume = bytearray(saved)
            struct.pack_into("<I", wrong_volume, 16 + 24, 32769)
            wrong_second_port = bytearray(saved)
            struct.pack_into("<I", wrong_second_port, 16 + per_port + stereo_bytes, 0)
            for case, data in {
                "truncated": saved[:-1],
                "trailing bytes": saved + b"x",
                "invalid frame count": wrong_frames,
                "unaligned queue": wrong_bytes,
                "invalid gain": wrong_volume,
                "wrong port for music": wrong_second_port,
            }.items():
                with self.subTest(case=case):
                    invalid = temp / "invalid.thor"
                    invalid.write_bytes(data)
                    checked(*runner, test, "reject", invalid, fifo, state)


if __name__ == "__main__":
    unittest.main()
