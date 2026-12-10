"""The input display's parts without a window (runtime/gpu_input_display.c): tests/input_display_test.c,
built here with the host's C compiler - display.ini's input_display* keys read and written, a stick past
its dead zone, and the trail's ring of recent stick positions."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')


@unittest.skipUnless(CC, 'a C compiler')
class InputDisplayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='input-display-')
        cls.exe = Path(cls.temp.name) / 'input_display_test'
        r = subprocess.run([CC, '-O1', '-w', '-I', str(ROOT / 'runtime'), str(ROOT / 'tests/input_display_test.c'),
                            str(ROOT / 'runtime/gpu_input_display.c'), '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_test(self, *args):
        r = subprocess.run([str(self.exe), *args], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout.rstrip('\n'), r.stderr

    def parse(self, *lines):
        out, err = self.run_test('parse', *lines)
        return dict(kv.split('=', 1) for kv in out.split('|')), err

    def test_defaults(self):
        s, _ = self.parse()
        self.assertEqual((s['on'], s['corner'], s['size'], s['opacity']), ('0', '0', '1', '80'))   # (off, bottom left, medium)
        self.assertEqual((s['deadzone'], s['raw'], s['game'], s['percent'], s['trail'], s['buttons']), ('1', '1', '1', '1', '0', '1'))
        self.assertEqual((s['changed'], s['all']), ('', '10'))

    def test_every_key(self):
        s, err = self.parse('input_display=on', 'input_display_corner=top-right', 'input_display_size=small', 'input_display_opacity=55',
                            'input_display_deadzone=off', 'input_display_raw=0', 'input_display_game=no', 'input_display_percent=false',
                            'input_display_trail=yes', 'input_display_buttons=off')
        self.assertEqual(s['known'], '10')
        self.assertEqual((s['on'], s['corner'], s['size'], s['opacity'], s['trail']), ('1', '3', '0', '55', '1'))
        self.assertEqual((s['deadzone'], s['raw'], s['game'], s['percent'], s['buttons']), ('0', '0', '0', '0', '0'))
        self.assertEqual(s['changed'], 'input_display=on,input_display_corner=top-right,input_display_size=small,input_display_opacity=55,'
                                       'input_display_deadzone=off,input_display_raw=off,input_display_game=off,input_display_percent=off,'
                                       'input_display_trail=on,input_display_buttons=off')
        self.assertEqual(err, '')

    def test_case_and_other_keys(self):
        s, _ = self.parse('INPUT_DISPLAY_CORNER=Top-Left', 'window=fullscreen')
        self.assertEqual((s['known'], s['corner'], s['changed']), ('1', '2', 'input_display_corner=top-left'))

    def test_bad_values_keep_the_setting(self):
        s, err = self.parse('input_display=maybe', 'input_display_corner=middle', 'input_display_size=huge', 'input_display_opacity=lots')
        self.assertEqual((s['known'], s['on'], s['corner'], s['size'], s['opacity'], s['changed']), ('4', '0', '0', '1', '80', ''))
        self.assertEqual(err.count('[display]'), 4)

    def test_opacity_kept_in_range(self):
        self.assertEqual(self.parse('input_display_opacity=5')[0]['opacity'], '25')
        self.assertEqual(self.parse('input_display_opacity=250')[0]['opacity'], '100')

    def test_stick_past_dead_zone(self):
        self.assertEqual(self.run_test('stick', '10', '2000', '0')[0], '0,0')   # (inside: nothing)
        self.assertEqual(self.run_test('stick', '0', '1000', '-2000')[0], '1000,-2000')   # (no dead zone: as it is)
        x, y = map(int, self.run_test('stick', '10', '0', '18021')[0].split(','))   # (55% with 10%: 50%, y kept)
        self.assertEqual((x, abs(y - 16384) <= 1), (0, True))
        self.assertEqual(self.run_test('stick', '20', '32767', '32767')[0].split(',')[0], str(round(32767 / 2 ** 0.5)))   # (inside the circle)

    def test_trail_order(self):
        self.assertEqual(self.run_test('trail', '0')[0], 'count=0|raw=')
        self.assertEqual(self.run_test('trail', '3')[0], 'count=3|raw=0,1,2')
        out = self.run_test('trail', '300')[0]   # (wrapped around: the last 128, oldest first)
        count, raw = out.split('|')
        self.assertEqual(count, 'count=128')
        self.assertEqual(raw, 'raw=' + ','.join(str(k) for k in range(172, 300)))


if __name__ == '__main__':
    unittest.main()
