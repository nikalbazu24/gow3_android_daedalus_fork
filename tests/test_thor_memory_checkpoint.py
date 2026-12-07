"""Exercise the native memory checkpoint in separate processes, without game data."""
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform.startswith('linux'), 'requires Linux memory mappings')
class ThorMemoryCheckpointTests(unittest.TestCase):
    def test_capture_restore_and_rejection_in_fresh_processes(self):
        compiler = shlex.split(os.environ.get('THOR_CHECKPOINT_TEST_CC', 'cc'))
        runner = shlex.split(os.environ.get('THOR_CHECKPOINT_TEST_RUNNER', ''))
        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            binary = temp / 'thor-memory-checkpoint'
            checkpoint = temp / 'memory.thor'
            subprocess.run([
                *compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-O2', '-pthread', '-Isrc',
                '-DTHOR_EXPERIMENTAL_MEMORY_CHECKPOINT', 'src/runtime_memory.c',
                'src/thor_checkpoint_barrier.c',
                'tests/test_thor_memory_checkpoint.c', '-o', binary,
            ], check=True, cwd=ROOT, timeout=90)

            def run(mode, *paths):
                result = subprocess.run([*runner, binary, mode, *paths], capture_output=True,
                                        text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr or result.stdout)

            run('capture', checkpoint)
            run('restore', checkpoint)
            run('collision', checkpoint)
            overlay = temp / 'gpu-overlay.thor'
            run('capture-overlay', overlay)
            run('restore-overlay', overlay)
            intact = checkpoint.read_bytes()
            self.assertEqual(intact[:8], b'THORMEM1')
            self.assertEqual(len(intact), 48 + 24 + 6 * 48 + 5 * 16384)

            # The first virtual region follows the 48-byte header and the direct block.
            first_region = 48 + 24
            unsafe_address = bytearray(intact)
            struct.pack_into('<Q', unsafe_address, first_region, 0x1000)
            unallocated_alias = bytearray(intact)
            struct.pack_into('<Q', unallocated_alias, first_region + 5 * 8, 4 * 16384)
            broken = temp / 'broken.thor'
            for name, data in {
                'truncated': intact[:-1],
                'trailing bytes': intact + b'x',
                'out-of-range address': unsafe_address,
                'unallocated direct alias': unallocated_alias,
            }.items():
                with self.subTest(name=name):
                    broken.write_bytes(data)
                    run('reject', broken, checkpoint)


if __name__ == '__main__':
    unittest.main()
