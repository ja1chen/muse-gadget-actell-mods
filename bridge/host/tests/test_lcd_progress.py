"""Run the patched SDK LCD sender under synthetic completion/stall schedules."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
STAGE = ROOT / 'bridge/tools/stage-lcd-progress.py'
SOURCE = Path('esp32/components/muse/boards/muse_lcd_bands.c')


class LCDProgressTests(unittest.TestCase):
    def setUp(self):
        spec = json.loads((ROOT / 'upstream/sources.json').read_text())['muse_sdk']
        archive = ROOT / spec['archive_path']
        if not archive.is_file():
            self.skipTest('Pinned SDK archive unavailable')
        self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(), spec['archive_sha256'])
        temporary = ROOT / 'local/build/tmp'
        temporary.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(prefix='lcd-test-', dir=temporary)
        self.addCleanup(self.temp.cleanup)
        self.sdk = Path(self.temp.name)
        self.file = self.sdk / SOURCE
        self.file.parent.mkdir(parents=True)
        with tarfile.open(archive) as tar:
            self.original = tar.extractfile(str(SOURCE)).read()
        self.file.write_bytes(self.original)

    def stage(self, *flags, success=True):
        result = subprocess.run([sys.executable, str(STAGE), str(self.sdk), *flags],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return result

    def test_pinned_staging_check_idempotence_reverse_and_conflict(self):
        self.stage('--check')
        self.assertEqual(self.file.read_bytes(), self.original)
        self.stage()
        patched = self.file.read_bytes()
        self.assertNotEqual(patched, self.original)
        self.stage()
        self.assertEqual(self.file.read_bytes(), patched)
        self.file.write_bytes(patched + b'/* unrelated source edit */\n')
        self.stage('--reverse', success=False)
        self.assertEqual(self.file.read_bytes(), patched + b'/* unrelated source edit */\n')
        self.file.write_bytes(patched)
        self.stage('--reverse', '--check')
        self.assertEqual(self.file.read_bytes(), patched)
        self.stage('--reverse')
        self.assertEqual(self.file.read_bytes(), self.original)
        self.file.write_bytes(self.original + b'/* unrelated source edit */\n')
        self.stage(success=False)
        self.assertTrue(self.file.read_bytes().endswith(b'/* unrelated source edit */\n'))

    def test_sender_fault_injection(self):
        self.stage()
        # Strip only includes: compile the real sender and observer functions,
        # replacing the platform with deterministic synthetic RTOS/IO functions.
        code = '\n'.join(line for line in self.file.read_text().splitlines()
                         if not line.startswith('#include '))
        harness = (ROOT / 'bridge/host/tests/native/lcd_progress_test.c').read_text()
        other_board = harness.split('/* PATCHED_SOURCE */')[0] + code + r'''
static void deliver(void) {
    assert(pending_dma); pending_dma = 0; done_cb(NULL, NULL, NULL);
}
int main(void) {
    assert(muse_lcd_bands_register((esp_lv_adapter_display_config_t){0}, 8, 32));
    static uint8_t pixels[128];
    assert(queue_band(&display, NULL, 0, 0, 4, 16, pixels, NULL) == ESP_OK);
    int result = setjmp(escape);
    if (!result) send_bands(NULL);
    assert(result == 1 && s_chunks_out == 1 && pending_dma && !flush_ready);
    deliver();
    assert(s_chunks_out == 0 && flush_ready == 1 && !wait_hooks);
    free(s_bands); free(s_call_lock); free(s_call_done); free(s_chunk_free);
    free(s_chunk[0]); free(s_chunk[1]);
    puts("PASS LCD: other board keeps original completion path");
}
'''
        for enabled, source in [(1, harness.replace('/* PATCHED_SOURCE */', code)), (0, other_board)]:
            with self.subTest(waveshare_216=enabled):
                unit = self.sdk / f'lcd_test_{enabled}.c'
                unit.write_text(source)
                exe = self.sdk / f'lcd_test_{enabled}'
                result = subprocess.run(['cc', '-std=c11', '-g', '-O1', '-Wall', '-Wextra',
                                         '-Wno-unused-function', '-Wno-unused-variable',
                                         '-fsanitize=address,undefined',
                                         f'-DCONFIG_MUSE_BOARD_WAVESHARE_S3_216={enabled}',
                                         str(unit), '-o', str(exe)], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                result = subprocess.run([str(exe)], capture_output=True, text=True,
                                        env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('PASS LCD:', result.stdout)


if __name__ == '__main__':
    unittest.main()
