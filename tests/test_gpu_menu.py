"""The start-up settings menu's model (runtime/gpu_menu.c) without a window: tests/gpu_menu_test.c,
built here with the host's C compiler, plays scripts of keys, clicks and time against it."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
TOOLCHAIN = Path(os.environ.get('SSBU_LINUX_TOOLCHAIN') or ROOT.parent / 'linux-toolchain')
DXVK_INCLUDE = TOOLCHAIN / 'dxvk-headers' / 'include' / 'native'
OPEN, PLAY, KEEP = 0, 1, 2


@unittest.skipUnless(sys.platform.startswith('linux') and CC and (DXVK_INCLUDE / 'directx').is_dir(),
                     'Linux, a C compiler and the Linux toolchain\'s DXVK headers')
class MenuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='menu-test-')
        cls.exe = Path(cls.temp.name) / 'gpu_menu_test'
        flags = ['-O1', '-w', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/linux/include'),
                 '-I', str(DXVK_INCLUDE / 'windows'), '-I', str(DXVK_INCLUDE / 'directx')]
        r = subprocess.run([CC, *flags, str(ROOT / 'tests/gpu_menu_test.c'), str(ROOT / 'runtime/gpu_menu.c'),
                            str(ROOT / 'runtime/gpu_scale.c'), str(ROOT / 'runtime/net_menu.c'), str(ROOT / 'runtime/pad_menu.c'), str(ROOT / 'runtime/gpu_input_display.c'), str(ROOT / 'runtime/mod_menu.c'), str(ROOT / 'runtime/mod_scan.c'), str(ROOT / 'runtime/mod_names.c'), str(ROOT / 'runtime/mod_normalize.c'), str(ROOT / 'runtime/mod_roster.c'), str(ROOT / 'runtime/mod_recovery.c'),
                            *[str(ROOT / 'runtime' / f) for f in ('mod_room.c', 'mod_cache.c', 'mod_fetch.c', 'mod_sync.c', 'mod_zip.c', 'mod_manifest.c', 'mod_sha256.c', 'mod_profile.c')],
                            '-lm', '-pthread', '-o', str(cls.exe)],
                           capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_menu(self, script, **env):
        r = subprocess.run([str(self.exe), script], capture_output=True, text=True, env={**os.environ, **env}, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        return dict(kv.split('=', 1) for kv in r.stdout.strip().split('|'))

    def test_accept_on_play_does_not_play(self):
        out = self.run_menu('a')   # (it opens on Play)
        self.assertEqual((int(out['state']), out['row'], out['hint']), (OPEN, 'Play', '1'))   # "Press Start to play"
        self.assertEqual(self.run_menu('at3')['hint'], '0')   # (for 2 s)

    def test_start_plays(self):
        self.assertEqual(int(self.run_menu('s')['state']), PLAY)
        out = self.run_menu('drs')   # down from Play wraps to Mode; right; Start plays from any row
        self.assertEqual((int(out['state']), out['row'], out['mode']), (PLAY, 'Mode', 'Handheld (720p)'))

    def test_change_mode_and_play(self):
        out = self.run_menu('dra')   # Mode is not Play, so a moves down
        self.assertEqual(out['mode'], 'Handheld (720p)')
        self.assertEqual(int(out['state']), OPEN)
        out = self.run_menu('dr' + 'd' * 6 + 'a')   # on down to Play (Sharpness hidden: 6 rows): accept still does not play
        self.assertEqual((int(out['state']), out['mode']), (OPEN, 'Handheld (720p)'))
        out = self.run_menu('dr' + 'd' * 6 + 's')
        self.assertEqual((int(out['state']), out['mode']), (PLAY, 'Handheld (720p)'))

    def test_play_label(self):
        self.assertEqual(self.run_menu('')['play'], 'F5/Play')
        self.assertEqual(self.run_menu('uuul')['play'], 'F5/Apply and Play')   # VSync Off -> On
        self.assertEqual(self.run_menu('uuulr')['play'], 'F5/Play')            # and back: nothing to apply
        self.assertEqual(self.run_menu('', TEST_DEVICE='1')['play'], '^XM/Play')   # (Xbox: its Menu button)
        self.assertEqual(self.run_menu('', TEST_DEVICE='2')['play'], '^PM/Play')   # (PlayStation: OPTIONS)
        self.assertEqual(self.run_menu('', TEST_DEVICE='3')['play'], '^NM/Play')   # (Nintendo: +)
        self.assertEqual(self.run_menu('dddrdrl')['play'], 'F5/Apply and Play')    # (FSR on; Sharpness up and down: FSR still)
        self.assertEqual(self.run_menu('dddrdrll' + 'r')['play'], 'F5/Apply and Play')

    def test_sharpness_only_with_fsr(self):
        out = self.run_menu('ddd')   # Mode, Resolution scale, then Upscaling
        self.assertEqual((out['row'], out['sharp_shown']), ('Upscaling', '0'))
        out = self.run_menu('dddrd')   # FSR on: the next row is Sharpness
        self.assertEqual((out['upscale'], out['row'], out['sharp_shown']), ('FSR', 'Sharpness', '1'))
        out = self.run_menu('dddrdrrr')
        self.assertEqual(out['sharpness'], '0.5')
        out = self.run_menu('dddrd' + 'l' * 30)
        self.assertEqual(out['sharpness'], '0.0')

    def test_vsync_cycles(self):
        self.assertEqual(self.run_menu('uuur')['vsync'], 'VRR')        # (up from Play: Renderer, Window, then VSync; Off -> VRR)
        self.assertEqual(self.run_menu('uuul')['vsync'], 'On')
        self.assertEqual(self.run_menu('uuu', TEST_PACING='2')['vsync'], 'Display')
        self.assertEqual(self.run_menu('uuul', TEST_PACING='2')['vsync'], 'On')    # display paces as Off: stepped from there
        self.assertEqual(self.run_menu('uuur', TEST_PACING='2')['vsync'], 'VRR')

    def test_window_toggles(self):
        self.assertEqual(self.run_menu('uur')['window'], 'Windowed (Maximized)')
        self.assertEqual(self.run_menu('uurr')['window'], 'Fullscreen')
        self.assertEqual(self.run_menu('uurrr')['window'], 'Windowed')   # (around)
        self.assertEqual(self.run_menu('uul')['window'], 'Fullscreen')

    def test_renderer_toggles(self):
        self.assertEqual(self.run_menu('')['renderer'], 'DXVK')
        out = self.run_menu('ur')   # (up from Play: Renderer)
        self.assertEqual((out['row'], out['renderer']), ('Renderer', 'Vulkan (experimental)'))
        self.assertEqual(self.run_menu('url')['renderer'], 'DXVK')
        self.assertEqual(self.run_menu('ur', TEST_LOCKED='32')['renderer'], 'DXVK (set by SSBU_RENDERER)')

    def test_untouched_starts_itself(self):
        self.assertEqual(int(self.run_menu('t9.9')['state']), OPEN)
        self.assertEqual(int(self.run_menu('t10')['state']), KEEP)

    def test_touched_waits(self):
        self.assertEqual(int(self.run_menu('ut60')['state']), OPEN)

    def test_back_at_the_top_does_nothing(self):
        out = self.run_menu('drb')
        self.assertEqual((int(out['state']), out['mode']), (OPEN, 'Handheld (720p)'))
        self.assertEqual(int(self.run_menu('bt60')['state']), OPEN)   # (touched: no countdown either)

    def test_locked_row_does_not_change(self):
        out = self.run_menu('dr', TEST_LOCKED='2')   # LOCK_MODE
        self.assertEqual(out['mode'], 'Docked (1080p) (set by SSBU_MODE)')

    def test_resolution_scale(self):
        self.assertEqual(self.run_menu('')['scale'], '100% (1920 x 1080)')
        out = self.run_menu('ddl')   # Resolution scale, one step down
        self.assertEqual((out['row'], out['scale'], out['fsr_hint']), ('Resolution scale', '75% (1440 x 810)', '1'))
        self.assertEqual(self.run_menu('ddll')['scale'], '50% (960 x 540)')
        self.assertEqual(self.run_menu('ddlllll')['scale'], '50% (960 x 540)')   # (no wrapping)
        self.assertEqual(self.run_menu('ddrrrr')['scale'], '200% (3840 x 2160)')
        self.assertEqual(self.run_menu('drdl')['scale'], '75% (960 x 540)')   # handheld: of 720p
        self.assertEqual(self.run_menu('ddldr')['fsr_hint'], '0')   # (FSR on: no hint)
        self.assertEqual(self.run_menu('ddl', TEST_LOCKED='16')['scale'], '100% (1920 x 1080) (set by SSBU_SCALE)')

    def test_clicks(self):
        # row 0 (Mode) at y 100-140: its value's right half steps it
        out = self.run_menu('c500,120')
        self.assertEqual((out['row'], out['mode']), ('Mode', 'Handheld (720p)'))
        out = self.run_menu('c100,120')   # the label: selects only
        self.assertEqual((out['row'], out['mode']), ('Mode', 'Docked (1080p)'))
        self.assertEqual(int(self.run_menu('c300,400')['state']), PLAY)   # (Play: row 7, y 380-420)


if __name__ == '__main__':
    unittest.main()
