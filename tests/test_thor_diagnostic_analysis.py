import importlib.util
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('thor_diagnostics', ROOT/'tools/analysis/thor_diagnostics.py')
ANALYSIS = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ANALYSIS)


class DiagnosticAnalysisTest(unittest.TestCase):
    def test_vulkan_buffer_failure_keeps_request_and_allocator_estimates(self):
        log = (
            'UB2_GAME_START started_ms=1\n'
            'THOR_VULKAN_BUFFER_OOM bytes=67108864 type=DeviceLocal\n'
            'THOR_VULKAN_HEAP index=0 size_bytes=4294967296 vma_budget_bytes=3435973836 '
            'vma_usage_bytes=3355443200 block_bytes=3355443200 allocation_count=61\n'
            'STOP: GPU library assertion failed\n'
        )
        result = ANALYSIS.parse_game(log)
        self.assertEqual(result['failure_reason'], 'gpu_buffer_allocation_failed')
        self.assertEqual(result['failed_allocation_bytes'], 67108864)
        self.assertEqual(result['vulkan_buffer_oom']['memory_type'], 'DeviceLocal')
        self.assertEqual(result['vulkan_buffer_oom']['vma_heaps'][0]['allocation_count'], 61)
        self.assertEqual(result['vulkan_buffer_oom']['vma_heaps'][0]['vma_budget_bytes'], 3435973836)
        self.assertIsNone(result['gpu_heap_budget_bytes'])
        self.assertIsNone(ANALYSIS.parse_game(log + 'UB2_GAME_START started_ms=2\n')['vulkan_buffer_oom'])

    def test_vulkan_reclaim_counts_retry_without_marking_a_crash(self):
        log = ('UB2_GAME_START started_ms=1\n'
               'THOR_VULKAN_STAGING_RECLAIM bytes=16777216\n'
               'THOR_VULKAN_STAGING_RECLAIM bytes=33554432\n'
               'UB2_GAME_EXIT code=0 started_ms=1 ended_ms=2\n')
        report = ANALYSIS.parse_game(log)
        self.assertEqual(report['failure_reason'], 'normal_exit')
        self.assertEqual(report['vulkan_staging_reclaim_attempts'], 2)
        self.assertEqual(report['vulkan_staging_reclaimed_bytes'], 50331648)
        self.assertFalse(report['device_memory_allocation_error_observed'])
        reset = ANALYSIS.parse_game(log + 'UB2_GAME_START started_ms=3\n')
        self.assertIsNone(reset['vulkan_staging_reclaimed_bytes'])

    def test_candidate_counters_are_observed_and_reset_with_the_session(self):
        log = ('UB2_GAME_START started_ms=1\n'
               'THOR_COMMAND_COPY mode=stable_chunks chunk_bytes=2097152 limit_bytes_per_arena=33554432\n'
               'THOR_COMMAND_COPY grow dcb_request_words=400000 ccb_request_words=0 dcb_used_words=800000 ccb_used_words=0 dcb_allocated_words=1048576 ccb_allocated_words=0 pending_submits=2\n')
        result = ANALYSIS.parse_game(log)
        self.assertEqual(result['command_copy_runtime']['mode'], 'stable_chunks')
        self.assertEqual(result['command_copy_runtime']['growth_events'], 1)
        self.assertEqual(result['command_copy_runtime']['last_growth']['dcb_allocated_words'], 1048576)
        self.assertIsNone(result['command_copy_capacity_bytes'])  # legacy capacity still unmeasured
        failed = ANALYSIS.parse_game(log+'THOR_COMMAND_COPY failed: Command copy storage exceeds budget\nSTOP: GPU library assertion failed')
        self.assertEqual(failed['failure_reason'], 'gpu_command_arena_failed')
        self.assertFalse(failed['device_memory_allocation_error_observed'])
        reset = ANALYSIS.parse_game(log+'UB2_GAME_START started_ms=2\n')
        self.assertIsNone(reset['command_copy_runtime'])
        self.assertFalse(reset['command_arena_failure_observed'])

    def test_command_copy_capacity_is_not_vulkan_out_of_memory(self):
        for kind in ('dcb', 'ccb'):
            with self.subTest(kind=kind):
                log = 'UB2_GAME_START started_ms=1000\n'
                log += 'GPU [Debug] <Critical> liverpool.cpp:1836 CopyCmdBuffers: Assertion Failed!\n'
                log += f'{kind} copy buffer out of reserved space\n'
                log += 'STOP: GPU library assertion failed\n'
                log += 'UB2_GAME_EXIT code=23 started_ms=1000 ended_ms=592182'
                result = ANALYSIS.parse_game(log)
                self.assertEqual(result['failure_reason'], 'gpu_command_copy_capacity_exceeded')
                self.assertEqual(result['command_copy_buffer_types'], [kind])
                self.assertFalse(result['device_memory_allocation_error_observed'])
                self.assertIsNone(result['command_copy_capacity_bytes'])
                self.assertEqual(result['session_duration_seconds'], 591.182)
        # A reported limit without the GPU stop does not identify the cause of exit.
        partial = 'UB2_GAME_START started_ms=1\ndcb copy buffer out of reserved space\nUB2_GAME_EXIT code=23 started_ms=1 ended_ms=2'
        self.assertEqual(ANALYSIS.parse_game(partial)['failure_reason'], 'unknown_failure')

    def test_save_load_and_driver_are_evidence_not_scene_or_autosave_success(self):
        log = '''UB2_GAME_START started_ms=1
Bionic Vulkan selection: custom (/private/driver.so)
load job result : 0x0
int SaveDataUtil::Start_AutoSaveHDD(args) - starting
dcb copy buffer out of reserved space
STOP: GPU library assertion failed
UB2_GAME_START started_ms=2
Bionic Vulkan selection: adreno7xx (/private/driver.so)
Runtime: SaveDataDialog list (Load): 2 entries shown
Runtime: SaveDataDialog list: chose PRIVATE-SLOT
Runtime: save data 'PRIVATE-SLOT' mounted at /savedata0 (existing, read-only)
load job result : 0x0
load job result : 0x80000001
int SaveDataUtil::Start_AutoSaveHDD(args) - starting
int SaveDataUtil::Start_AutoSaveHDD(args) - starting
'''
        result = ANALYSIS.parse_game(log)
        self.assertEqual(result['runtime_driver_family'], 'adreno7xx')
        self.assertEqual(result['successful_save_loads'], 1)
        self.assertEqual(result['failed_save_loads'], 1)
        self.assertEqual(result['autosave_requests'], 2)
        self.assertEqual(result['command_copy_buffer_types'], [])
        self.assertIsNone(result['autosave_completion_verified'])
        self.assertNotIn('/private', str(result))
        self.assertNotIn('PRIVATE-SLOT', str(result))

    def test_multiple_failure_signatures_do_not_choose_one_cause(self):
        log = ('UB2_GAME_START started_ms=1\n'
               'Failed allocating buffer with error ErrorOutOfDeviceMemory\n'
               'dcb copy buffer out of reserved space\n'
               'STOP: GPU library assertion failed\n'
               'UB2_GAME_EXIT code=23 started_ms=1 ended_ms=2')
        self.assertEqual(ANALYSIS.parse_game(log)['failure_reason'], 'multiple_gpu_failure_signatures')

    def test_observed_allocation_failure_is_not_generic_exit_23(self):
        header = 'UB2_GAME_START started_ms=1000\n'
        footer = '\nUB2_GAME_EXIT code=23 started_ms=1000 ended_ms=6000'
        self.assertEqual(ANALYSIS.parse_game(header+footer)['failure_reason'], 'unknown_failure')
        real = header+'GPU [Debug] <Critical> buffer.cpp:152 Create: Assertion Failed!\n'
        real += 'Failed allocating buffer with error ErrorOutOfDeviceMemory\nSTOP: GPU library assertion failed'+footer
        result = ANALYSIS.parse_game(real)
        self.assertEqual(result['failure_reason'], 'gpu_buffer_allocation_failed')
        self.assertEqual(result['session_duration_seconds'], 5)
        self.assertIsNone(result['failed_allocation_bytes'])
        self.assertIsNone(result['gpu_heap_budget_bytes'])

    def test_new_session_does_not_inherit_old_failure_or_exit(self):
        text = 'UB2_GAME_START started_ms=1\nFailed allocating buffer with error ErrorOutOfDeviceMemory\nSTOP: GPU library assertion failed\n'
        text += 'UB2_GAME_START started_ms=2\nUB2_GAME_EXIT code=23 started_ms=1 ended_ms=3'
        result = ANALYSIS.parse_game(text)
        self.assertEqual(result['failure_reason'], 'unavailable')
        self.assertIsNone(result['exit_code'])
        self.assertFalse(result['device_memory_allocation_error_observed'])

    def test_window_percentile_is_not_global_and_no_data_is_null(self):
        result = ANALYSIS.parse_game('Frame stats: 35.2 FPS, worst frame 200.0 ms\nFrame pacing: median 16.67 ms, stddev 5.99 ms, p99 50.01 ms')
        self.assertEqual(result['last_native_window_p99_ms'], 50.01)
        self.assertIsNone(result['global_frametime_p99_ms'])
        self.assertEqual(result['minimum_interval_fps'], 35.2)
        self.assertIsNone(ANALYSIS.parse_game('')['minimum_interval_fps'])

    def test_zip_report_keeps_only_current_session_and_no_raw_paths(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)/'diagnostics.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('logs/android-game.log', 'UB2_GAME_START started_ms=10\nprivate path /storage/private/Name\nUB2_GAME_EXIT code=0 started_ms=10 ended_ms=1010')
                archive.writestr('logs/thor-device-10.csv', 'session_started_ms,system_available_ram_bytes,battery_temp_c\n9,999,90\n10,1234,29\n10,1200,30\n')
                archive.writestr('diagnostics/arm64-prepare.log', 'UB2_AOT_EXIT code=0 validated=true')
                archive.writestr('diagnostics/device.json', '{"version":"0.4.0-alpha02","account":"do-not-export"}')
            result = ANALYSIS.read_zip(path)
            self.assertEqual(result['device_samples'], 2)
            self.assertEqual(result['device_metrics']['system_available_ram_bytes']['min'], 1200)
            self.assertEqual(result['failure_reason'], 'normal_exit')
            self.assertTrue(result['aot_validated'])
            self.assertNotIn('/storage/private', str(result))
            self.assertNotIn('do-not-export', str(result))


if __name__ == '__main__':
    unittest.main()
