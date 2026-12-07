#!/usr/bin/env python3
"""Read a Thor diagnostic ZIP without extraction or modifying device/game files.

Output only selected measurements and error categories; never copy raw paths,
game contents, saves, account data or arbitrary log text into the report.
"""
import argparse
import csv
import hashlib
import io
import json
import re
import statistics
import zipfile
from pathlib import Path

FRAME = re.compile(r'Frame stats:\s*([\d.]+) FPS,\s*worst frame ([\d.]+) ms')
GPU = re.compile(r'UB2_GPU_SAMPLE source=\S+ busy_pct=([\d.]+).*?clock_hz=(\d+)')
PACING = re.compile(r'Frame pacing: median ([\d.]+) ms, stddev ([\d.]+) ms, p99 ([\d.]+) ms')
START = re.compile(r'UB2_GAME_START started_ms=(\d+)')
END = re.compile(r'UB2_GAME_EXIT code=(-?\d+) started_ms=(\d+) ended_ms=(\d+)')
COPY_CAPACITY = re.compile(r'^(dcb|ccb) copy buffer out of reserved space$')
BUFFER_OOM = re.compile(r'THOR_VULKAN_BUFFER_OOM bytes=(\d{1,20}) type=(HostUncached|HostCached|Stream|DeviceLocal)')
STAGING_RECLAIM = re.compile(r'THOR_VULKAN_STAGING_RECLAIM bytes=([1-9]\d{0,19})')
HEAP_FIELDS = ('index', 'size_bytes', 'vma_budget_bytes', 'vma_usage_bytes',
               'block_bytes', 'allocation_count')
BUFFER_OOM_HEAP = re.compile(r'THOR_VULKAN_HEAP ' + ' '.join(
    field + r'=(\d{1,20})' for field in HEAP_FIELDS))
COPY_MODE = re.compile(r'THOR_COMMAND_COPY mode=(stable_chunks|legacy) chunk_bytes=(\d{1,20}) limit_bytes_per_arena=(\d{1,20})')
COPY_GROW = re.compile(r'THOR_COMMAND_COPY grow dcb_request_words=(\d{1,20}) ccb_request_words=(\d{1,20}) dcb_used_words=(\d{1,20}) ccb_used_words=(\d{1,20}) dcb_allocated_words=(\d{1,20}) ccb_allocated_words=(\d{1,20}) pending_submits=(\d{1,20})')
DRIVER = re.compile(r'^Bionic Vulkan selection: (adreno7xx|gen8|system|custom|mali)\b')
LOAD_RESULT = re.compile(r'^load job result\s*:\s*0x([0-9a-fA-F]+)\s*$')
MAX_ENTRY = 64 * 1024 * 1024


def parse_game(text):
    frames, gpu, pacing = [], [], []
    started = ended = code = None
    allocation_failure = gpu_stop = False
    buffer_oom = None
    staging_reclaims = []
    copy_capacity = set()
    command_copy = None
    arena_failure = False
    driver = None
    load_successes = load_failures = autosave_requests = 0
    for line in text.splitlines():
        if match := START.search(line):
            started = int(match[1])
            ended = code = None
            frames, gpu, pacing = [], [], []
            allocation_failure = gpu_stop = False
            buffer_oom = None
            staging_reclaims = []
            copy_capacity = set()
            command_copy = None
            arena_failure = False
            driver = None
            load_successes = load_failures = autosave_requests = 0
        if match := FRAME.search(line):
            frames.append(tuple(map(float, match.groups())))
        if match := GPU.search(line):
            busy, clock = float(match[1]), int(match[2])
            if 0 <= busy <= 100:
                gpu.append((busy, clock))
        if match := PACING.search(line):
            pacing.append(tuple(map(float, match.groups())))
        if 'Failed allocating buffer with error ErrorOutOfDeviceMemory' in line:
            allocation_failure = True
        if match := BUFFER_OOM.fullmatch(line):
            allocation_failure = True
            buffer_oom = {'requested_buffer_bytes': int(match[1]), 'memory_type': match[2],
                          'vma_heaps': {}}
        if match := STAGING_RECLAIM.fullmatch(line):
            staging_reclaims.append(int(match[1]))
        if buffer_oom is not None and (match := BUFFER_OOM_HEAP.fullmatch(line)):
            heap = dict(zip(HEAP_FIELDS, map(int, match.groups())))
            if heap['index'] < 16:  # VK_MAX_MEMORY_HEAPS
                buffer_oom['vma_heaps'][heap['index']] = heap
        if 'STOP: GPU library assertion failed' in line:
            gpu_stop = True
        if match := COPY_CAPACITY.fullmatch(line.strip()):
            copy_capacity.add(match[1])
        if match := COPY_MODE.search(line):
            command_copy = {'mode': match[1], 'chunk_bytes': int(match[2]),
                            'limit_bytes_per_arena': int(match[3]), 'growth_events': 0,
                            'last_growth': None}
        if match := COPY_GROW.search(line):
            if command_copy is not None:
                command_copy['growth_events'] += 1
                command_copy['last_growth'] = dict(zip(
                    ('dcb_request_words', 'ccb_request_words', 'dcb_used_words', 'ccb_used_words',
                     'dcb_allocated_words', 'ccb_allocated_words', 'pending_submits'), map(int, match.groups())))
        if 'THOR_COMMAND_COPY failed:' in line:
            arena_failure = True
        if match := DRIVER.match(line):
            driver = match[1]
        if match := LOAD_RESULT.fullmatch(line.strip()):
            if int(match[1], 16) == 0:
                load_successes += 1
            else:
                load_failures += 1
        if 'SaveDataUtil::Start_AutoSaveHDD(' in line and line.endswith(' - starting'):
            autosave_requests += 1
        if match := END.search(line):
            # A historical or mismatched exit must not terminate the current session.
            if started is not None and int(match[2]) == started:
                code, ended = int(match[1]), int(match[3])
    reason = 'unavailable'
    if code == 0:
        reason = 'normal_exit'
    elif code is not None or gpu_stop:
        reason = 'unknown_failure'
        if gpu_stop:
            if sum((bool(allocation_failure), bool(copy_capacity), arena_failure)) > 1:
                reason = 'multiple_gpu_failure_signatures'
            elif allocation_failure:
                reason = 'gpu_buffer_allocation_failed'
            elif copy_capacity:
                reason = 'gpu_command_copy_capacity_exceeded'
            elif arena_failure:
                reason = 'gpu_command_arena_failed'
    if buffer_oom is not None:
        buffer_oom['vma_heaps'] = sorted(buffer_oom['vma_heaps'].values(), key=lambda heap: heap['index'])
    return {
        'session_started_ms': started,
        'session_duration_seconds': (ended-started)/1000 if ended is not None and ended >= started else None,
        'exit_code': code,
        'failure_reason': reason,
        'device_memory_allocation_error_observed': allocation_failure,
        'gpu_assertion_stop_observed': gpu_stop,
        'command_copy_buffer_types': sorted(copy_capacity),
        # The stock log has no offset/request/capacity counters. Do not inject a
        # source-code default as if the device had measured its actual capacity.
        'command_copy_capacity_bytes': None,
        'command_copy_runtime': command_copy,
        'command_arena_failure_observed': arena_failure,
        'runtime_driver_family': driver,
        'successful_save_loads': load_successes,
        'failed_save_loads': load_failures,
        'autosave_requests': autosave_requests,
        'autosave_completion_verified': None,
        'frame_intervals': len(frames),
        'mean_interval_fps': statistics.mean(f[0] for f in frames) if frames else None,
        'minimum_interval_fps': min((f[0] for f in frames), default=None),
        'maximum_interval_fps': max((f[0] for f in frames), default=None),
        'worst_reported_frame_ms': max((f[1] for f in frames), default=None),
        'gpu_samples': len(gpu),
        'mean_sampled_gpu_busy_pct': statistics.mean(g[0] for g in gpu) if gpu else None,
        'peak_sampled_gpu_busy_pct': max((g[0] for g in gpu), default=None),
        'native_pacing_windows': len(pacing),
        'last_native_window_p99_ms': pacing[-1][2] if pacing else None,
        'global_frametime_p99_ms': None,
        'gpu_heap_budget_bytes': None,
        'failed_allocation_bytes': buffer_oom['requested_buffer_bytes'] if buffer_oom else None,
        'vulkan_buffer_oom': buffer_oom,
        'vulkan_staging_reclaim_attempts': len(staging_reclaims),
        'vulkan_staging_reclaimed_bytes': sum(staging_reclaims) if staging_reclaims else None,
        'limits': 'Intervals include menus/video; not gameplay FPS or 1% lows. Native p99 is per window, never a global percentile. Failure does not prove a driver bug, memory leak, or exhausted system RAM. A load result does not identify the scene. Autosave requests do not verify completed or recoverable saves.',
    }


def read_zip(path):
    with path.open('rb') as source:
        digest = hashlib.file_digest(source, 'sha256').hexdigest()
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)):
            raise ValueError('Ambiguous duplicate ZIP entries')
        def read(name):
            if name not in names:
                return ''
            if archive.getinfo(name).file_size > MAX_ENTRY:
                raise ValueError('Diagnostic entry exceeds size limit')
            return archive.read(name).decode('utf-8', errors='replace')
        result = parse_game(read('logs/android-game.log'))
        result['archive_sha256'] = digest
        metadata = json.loads(read('diagnostics/device.json') or '{}')
        result['application'] = {k: metadata.get(k) for k in ('version', 'version_code', 'commit', 'driver_selection')}
        aot = read('diagnostics/arm64-prepare.log')
        result['aot_validated'] = bool(re.search(r'UB2_AOT_EXIT code=0 validated=true', aot))
        # Bind device samples to the current game session, not a leftover CSV.
        session = result['session_started_ms']
        rows = list(csv.DictReader(io.StringIO(read(f'logs/thor-device-{session}.csv')))) if session else []
        rows = [r for r in rows if r.get('session_started_ms') == str(session)]
        metrics = {}
        for column in ('system_available_ram_bytes', 'battery_temp_c', 'android_thermal_status'):
            values = []
            for row in rows:
                try:
                    value = float(row.get(column, ''))
                    if value >= 0 and value < float('inf'):
                        values.append(value)
                except (TypeError, ValueError):
                    pass
            metrics[column] = {'first': values[0], 'last': values[-1], 'min': min(values), 'max': max(values)} if values else None
        result['device_samples'] = len(rows)
        result['device_metrics'] = metrics
        return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('zip', type=Path)
    args = parser.parse_args()
    print(json.dumps(read_zip(args.zip), indent=2, allow_nan=False))
