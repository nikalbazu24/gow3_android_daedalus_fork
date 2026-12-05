# Thor 0.3 — Render Optimization / experiment 1

Base: Thor 0.2 packaging commit 8f4ef38c07d1eaf12ce6daa2e7de9cacb9e3030f. This branch compiles a native renderer from the repository source; it does not prove binary compatibility with the official 3.0.0 APK. No APK is produced or signed by this experiment.

## Implemented
Android fullscreen post-process color attachment loadOp changes from CLEAR to DONT_CARE. The pass draws a fullscreen triangle, has no fragment discard, disables blending and writes all color components. The output store, shaders, color conversions and barriers remain unchanged. Desktop retains CLEAR. Set GOW3_THOR_KEEP_PP_CLEAR (presence, regardless of value) in the native process environment before launch to restore CLEAR for A/B tests. Logs print THOR_RENDER pp_clear=dont_care or clear once per process. This is not yet a launcher setting.

Source checks and an ARM64 Bionic GPU build are wired into GitHub Actions. A successful build is not proof of runtime stability, visual equivalence, or FPS improvement. Compare same save, driver, resolution, GPU clocks, thermal conditions and fan mode; capture GPU time and frame time distribution, screenshots, menus and cutscenes. A tile GPU may already optimize the clear, so the impact may be zero.

## Not implemented
GSR2: requires a licensed compatible shader/provider, validated input depth/motion/jitter/history conventions, Android feature checks and fallback. No provider or shader is integrated here.
Other render passes and copies: no removal without dependency/layout and format proof. The additional sharpening pass changes image quality and is not redundant by definition.
Packaging: do not substitute this library into Thor 0.2 until exact source provenance, ABI/dependencies, launcher integration, runtime payload verification and signing are confirmed. Preserve Thor 0.2 as baseline.
