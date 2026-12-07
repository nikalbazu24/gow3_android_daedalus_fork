"""Restore guest file descriptors and positions in a fresh runtime process."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform.startswith("linux"), "requires POSIX file identity")
class ThorFileCheckpointTests(unittest.TestCase):
    def test_reopen_readonly_assets_or_leave_the_table_empty(self):
        compiler = shlex.split(os.environ.get("THOR_CHECKPOINT_TEST_CC", "cc"))
        runner = shlex.split(os.environ.get("THOR_CHECKPOINT_TEST_RUNNER", ""))

        def checked(*args):
            result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            executable = temp / "thor-file-checkpoint"
            checked(*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-pthread", "-Isrc",
                    "-DTHOR_EXPERIMENTAL_FILE_CHECKPOINT", "src/runtime_file.c",
                    "tests/test_thor_file_checkpoint.c", "-o", executable)
            game = temp / "game"
            entries = game / "entries"
            entries.mkdir(parents=True)
            (game / "asset").write_bytes(b"initnext")
            for index in range(45):
                (entries / f"entry-{index:02}").touch()
            mod = temp / "mod-data"
            mod.write_bytes(b"moded")
            (game / "mod").symlink_to(mod)
            user = temp / "user"
            checkpoint = temp / "files.thor"
            expected = temp / "listing"

            def run(mode, file=checkpoint):
                checked(*runner, executable, mode, game, user, file, expected)

            run("capture")
            saved = checkpoint.read_bytes()
            self.assertEqual(saved[:8], b"THORFIL1")
            self.assertEqual(struct.unpack_from("<Q", saved, 8)[0], 3)
            run("restore")

            duplicate_fd = bytearray(saved)
            struct.pack_into("<Q", duplicate_fd, 16 + 616, 3)
            mutable_path = bytearray(saved)
            start = 16 + 616 + 104
            mutable_path[start:start+512] = b"/data/user-save\0".ljust(512, b"\0")
            broken = temp / "broken.thor"
            for payload in (saved[:-1], saved + b"x", duplicate_fd, mutable_path):
                broken.write_bytes(payload)
                run("reject", broken)
            run("restore")

            # Replacing a previously opened asset after the first descriptor
            # has staged must close all provisional host handles.
            replacement = temp / "replacement"
            replacement.write_bytes(mod.read_bytes())
            replacement.replace(mod)
            run("reject")
            self.assertEqual((user / "data" / "user-save").read_bytes(), b"save")


if __name__ == "__main__":
    unittest.main()
