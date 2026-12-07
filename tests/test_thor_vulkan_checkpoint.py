"""Verify Vulkan image contents and GPU-backed guest RAM across fresh processes."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HEADERS = os.environ.get("THOR_VULKAN_HEADERS")
FIXTURE = os.environ.get("THOR_VULKAN_FIXTURE")


@unittest.skipUnless(sys.platform.startswith("linux") and (HEADERS or FIXTURE),
                     "requires a Vulkan ICD and either headers or the compiled diagnostic")
class ThorVulkanCheckpointTests(unittest.TestCase):
    def checked(self, *args):
        result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=40)
        log = result.stdout + result.stderr
        self.assertEqual(result.returncode, 0, log)
        for marker in ("Validation Error", "VUID-", "SYNC-HAZARD"):
            self.assertNotIn(marker, log)
        return result.stdout

    def build(self, temp):
        if FIXTURE:
            return Path(FIXTURE).resolve()
        binary = temp / "thor-vulkan-checkpoint"
        self.checked("cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-pthread",
                     "-DTHOR_EXPERIMENTAL_MEMORY_CHECKPOINT", "-I" + HEADERS, "-Igpu/shim", "-Isrc",
                     "gpu/shim/thor_vulkan_checkpoint.c", "src/runtime_memory.c",
                     "tests/test_thor_vulkan_checkpoint.c", "-l:libvulkan.so.1", "-o", binary)
        return binary

    def test_gpu_writes_survive_in_restored_guest_memory(self):
        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            binary = self.build(temp)
            saved = temp / "memory.thor"
            device = self.checked(binary, "memory-capture", saved)
            self.assertIn("Vulkan device:", device)
            print(device.strip(), flush=True)
            if os.environ.get("THOR_VULKAN_VALIDATION"):
                self.assertIn("Vulkan synchronization validation enabled", device)
            self.checked(binary, "memory-restore", saved)
            self.checked(binary, "overlay-capture", saved)
            self.checked(binary, "overlay-restore", saved)

    def test_new_process_uses_restored_images_on_vulkan(self):
        with tempfile.TemporaryDirectory() as directory:
            temp = Path(directory)
            binary = self.build(temp)
            saved = temp / "frame.thor"
            copy = temp / "copied.thor"

            device = self.checked(binary, "capture", saved, copy)
            self.assertIn("Vulkan device:", device)
            print(device.strip(), flush=True)
            original = saved.read_bytes()
            self.assertEqual(copy.read_bytes(), original, "capture must preserve source layout and pixels")
            self.assertEqual(original[:8], b"THORVKI1")
            number, size = struct.unpack_from("<QQ", original, 8)
            self.assertEqual(number, 2)
            self.assertEqual(len(original), 24 + number * 48 + size + 8)
            pixels = bytearray()
            for i, (width, height, levels, layers) in enumerate(((19, 13, 3, 2), (11, 7, 2, 3))):
                for level in range(levels):
                    for layer in range(layers):
                        pixels += bytes((20 + 100 * i, 11 + 30 * level, 3 + layer * 12, 255)) * (
                            max(1, width >> level) * max(1, height >> level))
            start = 24 + number * 48
            self.assertEqual(original[start:start + size], pixels)

            self.checked(binary, "restore", saved, copy)
            self.assertEqual(copy.read_bytes(), original, "a separate Vulkan process must recover every subresource")

            bad_format = bytearray(original)
            struct.pack_into("<Q", bad_format, 24 + 48 + 8, 0)
            bad_size = bytearray(original)
            struct.pack_into("<Q", bad_size, 16, size + 4)
            bad_pixels = bytearray(original)
            bad_pixels[start + 3] ^= 128
            for label, data in {
                "truncation": original[:-1],
                "trailing data": original + b"x",
                "incompatible second image": bad_format,
                "incorrect total size": bad_size,
                "corrupted pixel": bad_pixels,
            }.items():
                with self.subTest(label=label):
                    invalid = temp / "invalid.thor"
                    invalid.write_bytes(data)
                    self.checked(binary, "reject", invalid, copy, saved)
                    self.assertEqual(copy.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
