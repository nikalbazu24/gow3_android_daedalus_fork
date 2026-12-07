"""Exercise quick-state stream boundaries on Linux and Android."""

import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform.startswith("linux"), "requires POSIX positional I/O")
class ThorStateBundleTests(unittest.TestCase):
    def test_publish_only_complete_bounded_sections(self):
        compiler = shlex.split(os.environ.get("THOR_CHECKPOINT_TEST_CC", "cc"))
        runner = shlex.split(os.environ.get("THOR_CHECKPOINT_TEST_RUNNER", ""))
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / "thor-state-bundle"
            commands = [
                [*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-Isrc",
                 "-DTHOR_EXPERIMENTAL_STATE_BUNDLE", "src/runtime_thor_state.c",
                 "tests/test_thor_state_bundle.c", "-o", executable],
                [*runner, executable],
            ]
            for command in commands:
                result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
