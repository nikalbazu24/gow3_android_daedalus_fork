# Thor Performance Edition — development baseline

Upstream baseline: c09b82fbea4415490b7f19c5053cf7f84d1f9e2f (android). Preserve upstream license and attribution. Do not distribute game assets, saves, or keys. This branch is experimental; no performance gain has yet been measured.

## Acceptance targets
AYN Thor Pro / Snapdragon 8 Gen 2 / Adreno 740 / 12 GB. Aim for 1080p native, 60 unique rendered frames/s (16.67 ms/frame), no generated frames in measurements, 1% low >=55 FPS, zero crashes or graphical/audio regressions, 60-minute sustained test without sustained thermal throttling. Fixed-rate pre-rendered video is evaluated separately. These are goals, not guarantees.

## 0.0.1: baseline build
Build the unmodified native Bionic runtime with the upstream pinned toolchain and tests. Record commit, artifact SHA256, driver, and build result. Do not install over a differently signed upstream APK; export saves first and verify package identity. CI validates build/package only, not gameplay.

## 0.1: benchmark
On original APK, record game title ID, driver version, Android version, exact settings, battery level, ambient temperature if known, fan/power profile. Disable frame generation, choose 60 engine FPS (if supported), 60 Hz display, secondary display off, and keep other settings unchanged across trials. Test 1080p then 720p, same save/scene, 3 x 5 minutes each; then repeat a warm-cache run and a 60-minute sustained run when appropriate. Record FPS, frame-time percentiles if available, CPU/GPU utilization and frequency if available, temperature sensor name and readings, battery drain and graphical/audio issues. Never clear app data to simulate cold cache. Use existing log export. Do not force temperature, root, or bypass thermal protection. If only FPS overlay is available, note limitations; no invented percentiles.

## 0.2: shader prewarming
Existing upstream code already exposes PipelineCache::WarmUp, StartBackgroundWarmUp, StartOnDemand, ReportCompilerStats, and binary-cache serialization. First map their actual configuration/call paths, then measure existing behavior. Improve coverage and progress visibility, track cache hits/misses and compile durations, handle cancellation and invalidation, and limit background contention. Driver/device UUID, shader/pipeline schema, game version, settings affecting pipeline state, and cache format must be considered for compatibility. Compile known pipelines before gameplay; unseen pipelines cannot be guaranteed precompiled without validated captured metadata. Do not skip rendering or introduce incorrect fallback draws to inflate FPS. Compare cold/warm runs on the same driver and scene. Keep game assets local.

## Subsequent phases
CPU profiling and AOT; Vulkan bottlenecks; memory allocation; sustained energy/thermal behavior; frame pacing; resolution. One measured change per experiment. Preserve visual correctness and save compatibility. Revert regressions.
