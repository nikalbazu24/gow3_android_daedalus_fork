"""Source contract checks only; not a device or visual-equivalence test."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "gpu/shadps4/video_core"

class FullscreenPassContract(unittest.TestCase):
    def test_clear_elision_contract(self):
        pp = (ROOT / "renderer_vulkan/host_passes/pp_pass.cpp").read_text()
        vert = (ROOT / "host_shaders/fs_tri.vert").read_text()
        frag = (ROOT / "host_shaders/post_process.frag").read_text()
        self.assertIn("vk::AttachmentLoadOp::eDontCare : vk::AttachmentLoadOp::eClear", pp)
        self.assertIn('std::getenv("GOW3_THOR_KEEP_PP_CLEAR") == nullptr', pp)
        self.assertIn('std::getenv("GOW3_ANDROID_PORT") != nullptr', pp)
        self.assertIn(".blendEnable = false", pp)
        self.assertIn("cmdbuf.draw(3, 1, 0, 0)", pp)
        self.assertIn(".width = frame.width", pp)
        self.assertIn(".height = frame.height", pp)
        self.assertIn("gl_Position = vec4(pos - vec2(1.0, 1.0)", vert)
        self.assertNotRegex(frag, r"\bdiscard\s*;")
        self.assertNotRegex(frag, r"\bdemote\b")

if __name__ == "__main__":
    unittest.main()
