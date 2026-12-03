"""The start-up menu's Mods page (runtime/mod_menu.c) and the mods folder (runtime/mod_scan.c) without
a window: tests/mod_menu_test.c, built here with the host's C compiler, plays scripts of keys against a
mods folder made for each test and prints the page."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
TOOLCHAIN = Path(os.environ.get('SSBU_LINUX_TOOLCHAIN') or ROOT.parent / 'linux-toolchain')
DXVK_INCLUDE = TOOLCHAIN / 'dxvk-headers' / 'include' / 'native'

SKIN = 'fighter/palutena/model/body/c03'
OTHER = 86   # (the Other tile)


@unittest.skipUnless(sys.platform.startswith('linux') and CC and (DXVK_INCLUDE / 'directx').is_dir(),
                     'Linux, a C compiler and the Linux toolchain\'s DXVK headers')
class ModMenuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-menu-test-')
        cls.exe = Path(cls.temp.name) / 'mod_menu_test'
        flags = ['-O1', '-w', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/linux/include'),
                 '-I', str(DXVK_INCLUDE / 'windows'), '-I', str(DXVK_INCLUDE / 'directx')]
        r = subprocess.run([CC, *flags, '-pthread', str(ROOT / 'tests/mod_menu_test.c'), str(ROOT / 'runtime/mod_menu.c'),
                            str(ROOT / 'runtime/mod_scan.c'), str(ROOT / 'runtime/mod_normalize.c'), str(ROOT / 'runtime/mod_roster.c'), str(ROOT / 'runtime/mod_recovery.c'),
                            *[str(ROOT / 'runtime' / f) for f in ('mod_cache.c', 'mod_fetch.c', 'mod_sync.c', 'mod_zip.c', 'mod_manifest.c', 'mod_sha256.c')],
                            '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-menu-run-')
        self.addCleanup(d.cleanup)
        self.mods = Path(d.name) / 'mods'

    def mod(self, folder, files, info=None):
        for f in files:
            p = self.mods / folder / f
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b'x' * 16)
        if info:
            (self.mods / folder / 'info.toml').write_text(info)

    def skin(self, folder, fighter='palutena', color=3, **kw):
        self.mod(folder, [f'fighter/{fighter}/model/body/c{color:02d}/model.numdlb',
                          f'ui/replace/chara/chara_3/chara_3_{fighter}_{color:02d}.bntx'], **kw)

    def run_menu(self, script='', **env):
        """The page after script: the grid of fighters, or the tile's page script opened (T<fighter>; K<tile>;)"""
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_')}
        r = subprocess.run([str(self.exe), str(self.mods), script], capture_output=True, text=True, env={**base, **env}, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = {'mods': [], 'rows': [], 'sums': {}}
        for line in r.stdout.splitlines():
            k, _, v = line.partition('=')
            if k == 'mod':
                out['mods'].append(v)
            elif k == 'sum':
                name, on, off, mark, why = v.split(':', 4)
                out['sums'][name] = (int(on), int(off), mark, why)
            elif k.startswith('row'):
                out['rows'].append(v)
            else:
                out[k] = v
        return out

    def page(self, fighter, script='', **env):
        """The fighter's page opened, then script"""
        return self.run_menu(f'T{fighter};{script}', **env)

    def other(self, script=''):
        """The Other tile's page opened (mods of several fighters, rooms' mods), then script"""
        return self.run_menu(f'K{OTHER};{script}')

    def cursor(self, out):
        x, y, shown = out['cursor'].split(',')
        return float(x), float(y), int(shown)

    def test_empty_folder_is_made(self):
        out = self.page('palutena')
        self.assertTrue(self.mods.is_dir())
        self.assertEqual(out['sel'], '(button)')
        self.assertIn('No Palutena mods yet', out['rows'][1])
        self.assertEqual(self.page('palutena', 'a')['folder'], '1')

    def test_list_info_and_classification(self):
        self.skin('Frieren over Palutena', info='display_name = "Ancient Magus Frieren"\nauthor = "Sombra"\nversion = "1.0.0"\n'
                                              'description = """\nFrieren ends\nher journey\n"""\n')
        self.mod('Params', ['fighter/mario/param/vl.prc'])
        self.mod('.Old skin', [f'{SKIN}/a.nutexb'])
        out = self.page('palutena')
        self.assertEqual(out['mods'], ['Frieren over Palutena:E:palutena:c03:0:0:Ancient Magus Frieren',
                                       'Old skin:D:palutena:c03:0:0:Old skin',
                                       'Params:E:mario::0:1:Params'])
        self.assertIn('Ancient Magus Frieren | Palutena - color 4 | Enabled', out['rows'][1])
        self.assertTrue(out['rows'][0].startswith(': \\24Palutena|...M....|0|'), out['rows'][0])   # (the disabled one: not there)
        detail = out['rows'][-2]
        self.assertIn('Frieren ends her journey', detail)
        self.assertIn('Author: Sombra     Version: 1.0.0', detail)
        self.assertIn('Palutena - color 4 - model, portraits', detail)
        self.assertIn('Visual only', detail)
        params = self.page('mario')['rows'][-2]
        self.assertIn('it can desync online play', params)

    def test_enable_disable_and_name_taken(self):
        self.skin('Skin')
        out = self.page('palutena', 'a')
        self.assertTrue((self.mods / '.Skin').is_dir())
        self.assertEqual(out['mods'][0][:7], 'Skin:D:')
        self.assertIn('Skin disabled', out['note'])
        self.assertTrue(self.page('palutena', 'a')['mods'][0].startswith('Skin:E:'))
        self.skin('.Skin')   # both: disabling would overwrite
        sel = self.page('palutena')['sel']
        out = self.page('palutena', 'a' if sel == 'Skin' else 'da')
        self.assertTrue(out['note'].startswith('!Cannot rename'), out['note'])
        self.assertTrue((self.mods / 'Skin').is_dir() and (self.mods / '.Skin').is_dir())

    def test_delete_asks_first(self):
        self.skin('Doomed')
        out = self.page('palutena', 'x')
        self.assertEqual(out['dialog'], '1 0')
        self.assertIn('Delete "Doomed" and all its files?', out['question'])
        self.page('palutena', 'xa')   # Cancel is chosen at first
        self.assertTrue((self.mods / 'Doomed').is_dir())
        self.page('palutena', 'xrb')   # Esc never deletes
        self.assertTrue((self.mods / 'Doomed').is_dir())
        out = self.page('palutena', 'xra')
        self.assertFalse((self.mods / 'Doomed').exists())
        self.assertEqual(out['mods'], [])
        self.assertIn('Doomed deleted', out['note'])

    def test_delete_a_link_keeps_what_it_points_to(self):
        elsewhere = self.mods.parent / 'elsewhere'
        (elsewhere / SKIN).mkdir(parents=True)
        (elsewhere / SKIN / 'model.numdlb').write_bytes(b'x')
        self.mods.mkdir()
        (self.mods / 'Linked').symlink_to(elsewhere)
        self.page('palutena', 'xra')
        self.assertFalse((self.mods / 'Linked').exists())
        self.assertTrue((elsewhere / SKIN / 'model.numdlb').exists())

    def test_move_and_swap(self):
        self.skin('A Frieren')
        self.skin('B Other', color=6)
        out = self.page('palutena', 'zrrra')   # c03 -> c06, where B is: B to c03
        self.assertEqual(out['mods'], ['A Frieren:E:palutena:c06:0:0:A Frieren', 'B Other:E:palutena:c03:0:0:B Other'])
        self.assertIn('Moved to color 7, B Other to its place', out['note'])
        slots = (self.mods / 'windowsmash.toml').read_text()
        self.assertIn('[mod."A Frieren"]\npalutena.c03 = "c06"', slots)
        self.assertIn('[mod."B Other"]\npalutena.c06 = "c03"', slots)
        self.assertEqual(self.run_menu()['mods'][0], 'A Frieren:E:palutena:c06:0:0:A Frieren')   # read back

    def load(self, *off):
        """What the game would load ({path: mod}); off: (key, color, on) to leave out first"""
        args = ['--off', str(self.mods), *map(str, off)] if off else ['--load', str(self.mods)]
        r = subprocess.run([str(self.exe), *args], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        if off:
            self.assertEqual(lines[0], 'ok')
        return dict(l[5:].rsplit(':', 1) for l in lines if l.startswith('load='))

    def eight_slots(self, folder='Miku'):
        self.mod(folder, [f'fighter/wiifit/model/body/c{c:02d}/model.numdlb' for c in range(8)] +
                 [f'sound/bank/fighter_voice/vc_wiifit_c{c:02d}.nus3audio' for c in range(8)] +
                 ['fighter/wiifit/param/vl.prc', 'ui/param/database/ui_chara_db.prc'])

    def test_one_slot_of_a_mod_of_eight(self):
        self.eight_slots()
        self.assertEqual(len(self.load()), 18)
        for c in (0, 1, 2, 4, 5, 6, 7):
            self.load('Miku', c, 1)
        got = self.load()
        self.assertEqual(sorted(got), ['fighter/wiifit/model/body/c03/model.numdlb',
                                       'sound/bank/fighter_voice/vc_wiifit_c03.nus3audio',
                                       'ui/param/database/ui_chara_db.prc'])   # (no color, not of the fighter: stays)
        slots = (self.mods / 'windowsmash.toml').read_text()
        self.assertIn('wiifit.c00 = "off"', slots)
        self.assertNotIn('wiifit.c03', slots)
        self.assertEqual(self.run_menu()['mods'][0].split(':')[3], 'c03')   # read back: only c03 is its color
        out = self.page('wiifit', 'zrra')   # the one left moves: c03 -> c05
        self.assertEqual(out['mods'][0].split(':')[3], 'c05')
        self.assertIn('fighter/wiifit/model/body/c05/model.numdlb', self.load())
        self.assertIn('sound/bank/fighter_voice/vc_wiifit_c05.nus3audio', self.load())

    def test_leave_colors_out_from_the_page(self):
        self.eight_slots()
        out = self.page('wiifit', 'z')   # (moving: the cursor on its first color)
        self.assertIn('|11111111'.replace('1', 'M')[1:], out['rows'][0])
        self.assertIn('|1:0|', out['rows'][0])
        self.assertIn('X=leave out color 1', out['rows'][-2])
        out = self.page('wiifit', 'zx')   # color 1 left out
        self.assertIn('Its color 1 left out', out['note'])
        self.assertIn('\\24Wii Fit Trainer|xMMMMMMM|1:0|', out['rows'][0])
        self.assertIn('X=take back color 1', out['rows'][-2])
        self.assertIn('wiifit.c00 = "off"', (self.mods / 'windowsmash.toml').read_text())
        out = self.page('wiifit', 'zdx')   # (the cursor on its first color loaded, 2; down: color 3) left out too
        self.assertIn('|xMxMMMMM|1:2|', out['rows'][0])
        self.assertNotIn('fighter/wiifit/model/body/c02/model.numdlb', self.load())
        out = self.page('wiifit', 'zdx')   # taken back
        self.assertIn('|xMMMMMMM|1:2|', out['rows'][0])
        self.assertIn('fighter/wiifit/model/body/c02/model.numdlb', self.load())
        self.assertIn('-1 of its colors left out', out['rows'][-2])

    def test_keep_one_color_and_move_it(self):
        self.eight_slots()
        out = self.page('wiifit', 'zx' + 'dx' + 'ddx' + 'dx' + 'dx' + 'dx' + 'dx')   # c00, c01, (skip c02) c03.. no: every one but c02
        mods = out['mods'][0].split(':')
        self.assertEqual(mods[3], 'c02')
        out = self.page('wiifit', 'zrrrrra')   # the one left: c02 -> c07
        self.assertEqual(out['mods'][0].split(':')[3], 'c07')
        got = self.load()
        self.assertIn('fighter/wiifit/model/body/c07/model.numdlb', got)
        self.assertIn('sound/bank/fighter_voice/vc_wiifit_c07.nus3audio', got)
        self.assertEqual(sum(p.startswith('fighter/wiifit/model/') for p in got), 1)
        out = self.page('wiifit', 'zx')   # (the cursor on the one it keeps: not left out)
        self.assertIn('its only color left', out['note'])

    def test_a_click_on_the_action_leaves_it_out(self):
        self.eight_slots()
        out = self.page('wiifit', 'zA2;')
        self.assertIn('wiifit.c00 = "off"', (self.mods / 'windowsmash.toml').read_text())

    def test_one_color_mod_shows_no_choice(self):
        self.skin('Only', color=2)
        out = self.page('palutena', 'z')
        self.assertNotIn('leave out', out['rows'][-2])
        self.assertNotIn('|1:', out['rows'][0])

    def test_a_colors_sound_comes_from_one_mod(self):
        voice = 'sound/bank/fighter_voice/vc_lucina_c00'
        self.mod('A Bank', [voice + '.nus3bank'])                     # (first: its bank wins the path)
        self.mod('B Voice', [voice + '.nus3audio', voice + '.nus3bank'])
        self.mod('C Mine', ['sound/bank/fighter/se_lucina_c01.nus3audio', 'sound/bank/fighter/se_lucina_c01.nus3bank'])
        self.mod('D Alone', ['sound/bank/fighter_voice/vc_mario_c02.nus3audio'])
        got = self.load()
        self.assertNotIn(voice + '.nus3audio', got)   # (B's samples with A's bank: neither)
        self.assertNotIn(voice + '.nus3bank', got)
        self.assertEqual(got['sound/bank/fighter/se_lucina_c01.nus3bank'], 'C Mine')   # (one mod's pair: both)
        self.assertEqual(got['sound/bank/fighter/se_lucina_c01.nus3audio'], 'C Mine')
        self.assertEqual(got['sound/bank/fighter_voice/vc_mario_c02.nus3audio'], 'D Alone')   # (samples alone: as today)

    def test_colors_off_have_no_conflicts_and_come_back(self):
        self.eight_slots('A Miku')
        self.skin('B Wii', fighter='wiifit', color=3)
        self.assertEqual(self.run_menu()['mods'][1].split(':')[4], '1')   # B's c03 is A's too
        self.load('A Miku', 3, 1)
        mods = self.run_menu()['mods']
        self.assertEqual([m.split(':')[4] for m in mods], ['0', '0'])
        self.assertEqual(self.load()['fighter/wiifit/model/body/c03/model.numdlb'], 'B Wii')
        self.assertNotIn('fighter/wiifit/param/vl.prc', self.load())   # (a color off: its files of no color too)
        self.load('A Miku', 3, 0)
        self.assertFalse((self.mods / 'windowsmash.toml').exists())
        self.assertIn('fighter/wiifit/param/vl.prc', self.load())

    def test_every_color_off_loads_nothing(self):
        self.skin('Only', color=2)
        self.load('Only', 2, 1)
        self.assertEqual(self.load(), {})
        self.assertEqual(self.run_menu()['mods'][0].split(':')[1], 'E')   # (the folder is not renamed)

    # ---- the normalizer's questions (openspec change mod-normalizer) ------------------------------
    @staticmethod
    def sounds(count=36):
        """A .nus3audio of count sounds (as tests/test_mod_normalize.py's)"""
        import struct
        head = b'AUDIINDX' + struct.pack('<II', 4, count)
        tnid = b'TNID' + struct.pack('<I', 4 * count) + b''.join(struct.pack('<I', i) for i in range(count))
        fixed = 8 + len(head) + len(tnid) + 8 + 8 * count + 8
        adof = b'ADOF' + struct.pack('<I', 8 * count) + b''.join(struct.pack('<II', fixed + 16 * i, 16) for i in range(count))
        body = head + tnid + adof + b'PACK' + struct.pack('<I', 16 * count) + b'U' * 16 * count
        return b'NUS3' + struct.pack('<I', len(body)) + body

    def voice(self, folder, fighter, color):
        p = self.mods / folder / f'sound/bank/fighter_voice/vc_{fighter}_c{color:02d}.nus3audio'
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(self.sounds())
        self.skin(folder, fighter=fighter, color=color)

    def check(self, script=''):
        return self.run_menu(script, TEST_NORMALIZE='1')

    def verdicts(self):
        f = self.mods.parent / 'cache/mods/verdicts.txt'
        return sorted(l.split('\t')[1:] for l in f.read_text().splitlines() if not l.startswith('#')) if f.exists() else []

    def test_normalizer_asks_each_mod_in_turn(self):
        self.voice('A Astolfo', 'lucina', 1)
        self.voice('B Clark', 'mario', 6)
        out = self.check()
        self.assertEqual((out['normalize'], out['dialog']), ('1', '3 0'))
        self.assertEqual((out['level'], out['sel']), ('1', 'A Astolfo'))   # (its page under the question)
        q = out['question']
        self.assertTrue(q.startswith('Check a mod | A Astolfo (Lucina) loads better with fixes: a sound bank of its own.'), q)
        self.assertTrue(q.endswith(' | Fix|Disable|Leave as is'), q)
        out = self.check('a')   # Fix A: B's question
        self.assertEqual((out['dialog'], out['sel']), ('3 0', 'B Clark'))
        self.assertIn('A Astolfo fixed', out['note'])
        out = self.check('dda')   # B: Leave as is
        self.assertEqual((out['dialog'], out['sel']), ('0 0', 'B Clark'))
        self.assertEqual(self.verdicts(), [['fix', 'A Astolfo'], ['keep', 'B Clark']])
        out = self.check()
        self.assertEqual((out['normalize'], out['dialog']), ('0', '0 0'))   # (nothing asked again)
        self.assertEqual(sorted(p.relative_to(self.mods).as_posix() for p in self.mods.rglob('*') if p.is_file()),
                         sorted(['A Astolfo/sound/bank/fighter_voice/vc_lucina_c01.nus3audio', f'A Astolfo/{SKIN.replace("palutena", "lucina").replace("c03", "c01")}/model.numdlb',
                                 'A Astolfo/ui/replace/chara/chara_3/chara_3_lucina_01.bntx',
                                 'B Clark/sound/bank/fighter_voice/vc_mario_c06.nus3audio', 'B Clark/fighter/mario/model/body/c06/model.numdlb',
                                 'B Clark/ui/replace/chara/chara_3/chara_3_mario_06.bntx']))   # (mods/ as it was)

    def test_back_leaves_it_this_once_and_marks_the_tile(self):
        self.voice('Astolfo', 'lucina', 1)
        out = self.check('b')
        self.assertEqual(out['dialog'], '0 0')
        self.assertEqual(self.verdicts(), [])
        self.assertEqual(out['sums']['Lucina'][2:], ('!', 'Astolfo: its check has something to choose'))
        self.assertEqual(self.check()['dialog'], '3 0')   # (asked again next time)

    def test_disable_from_the_question(self):
        self.voice('Astolfo', 'lucina', 1)
        out = self.check('da')
        self.assertEqual(out['mods'][0].split(':')[:2], ['Astolfo', 'D'])
        self.assertTrue((self.mods / '.Astolfo').is_dir())
        self.assertEqual(self.check()['normalize'], '0')   # (disabled: not asked)

    def test_fix_all(self):
        for k, (f, c) in enumerate([('lucina', 0), ('lucina', 1), ('mario', 6), ('ness', 0), ('link', 3)]):
            self.voice(f'{k} {f}', f, c)
        out = self.check('daa')   # (the summary first: Review one by one) the first fixed; four left
        self.assertTrue(out['question'].endswith('Fix|Disable|Leave as is|Fix all 4 left'), out['question'])
        out = self.check('daddda')
        self.assertEqual(out['dialog'], '0 0')
        self.assertEqual([v[0] for v in self.verdicts()], ['fix'] * 5)

    def many(self):
        for k, (f, c) in enumerate([('lucina', 0), ('lucina', 1), ('mario', 6), ('ness', 0)]):
            self.voice(f'{k} {f}', f, c)
        self.mod('9 Params', ['fighter/ness/model/body/c03/model.numdlb', 'fighter/ness/param/vl.prc'])   # (a warning only)

    def test_many_to_ask_about_one_summary_first(self):
        self.many()
        out = self.check()
        self.assertEqual((out['dialog'], out['level']), ('3 0', '0'))   # (over the grid)
        q = out['question']
        self.assertTrue(q.startswith('Check your mods | 4 mods load better with fixes'), q)
        self.assertIn('1 more has warnings only.', q)
        self.assertTrue(q.endswith(' | Fix all|Review one by one|Leave all as is'), q)
        out = self.check('a')   # Fix all
        self.assertEqual(out['dialog'], '0 0')
        self.assertIn('4 mods fixed, 1 left as they are', out['note'])
        self.assertEqual(sorted(self.verdicts()), [['fix', '0 lucina'], ['fix', '1 lucina'], ['fix', '2 mario'], ['fix', '3 ness'], ['keep', '9 Params']])
        self.assertEqual(self.check()['normalize'], '0')

    def test_summary_leave_all_and_back(self):
        self.many()
        out = self.check('b')   # (this time only)
        self.assertEqual(out['dialog'], '0 0')
        self.assertIn('asked again next time', out['note'])
        self.assertEqual(self.verdicts(), [])
        out = self.check('dda')   # Leave all as is
        self.assertEqual([v[0] for v in self.verdicts()], ['keep'] * 5)
        self.assertEqual(self.check()['normalize'], '0')

    def test_few_to_ask_about_no_summary(self):
        for k, (f, c) in enumerate([('lucina', 0), ('lucina', 1), ('mario', 6)]):
            self.voice(f'{k} {f}', f, c)
        self.assertTrue(self.check()['question'].startswith('Check a mod | 0 lucina'))

    def test_detail_says_it_and_check_asks_again(self):
        self.voice('Astolfo', 'lucina', 1)
        out = self.check('a')   # fixed
        detail = out['rows'][-2]
        self.assertIn('-Check: fixed (1 fix; the fixed files in cache/mods)', detail)
        self.assertIn('a copy of the game\'s bank served with an ID of the mod\'s own', detail)
        self.assertIn('View=Check', detail)
        self.assertEqual(self.check('v')['dialog'], '0 0')   # (the grid: no mod selected)
        out = self.check('Tlucina;v')
        self.assertEqual(out['dialog'], '3 0')
        self.assertTrue(out['question'].startswith('Check again | Astolfo'), out['question'])
        self.assertIn('Now: fixed.', out['question'])
        out = self.check('Tlucina;vdda')   # Leave as is now
        self.assertEqual(self.verdicts(), [['keep', 'Astolfo']])
        self.assertFalse(list((self.mods.parent / 'cache/mods/normalized').rglob('*.nus3bank')))

    def test_the_recoverys_question_comes_first(self):
        self.voice('Astolfo', 'lucina', 1)
        rec = self.mods.parent / 'rec'
        rec.mkdir()
        safe = dict(TEST_NORMALIZE='1', TEST_RECOVERY_DIR=str(rec), TEST_RECOVERY_SAFE='1')
        out = self.run_menu('', **safe)
        self.assertEqual((out['normalize'], out['dialog'].split()[0]), ('1', '2'))
        out = self.run_menu('b', **safe)   # (the recovery ignored: the check's question next)
        self.assertEqual(out['dialog'], '3 0')
        self.assertIn('Astolfo', out['question'])

    def test_a_mod_with_nothing_to_say_is_not_asked(self):
        self.skin('Skin')
        out = self.check('Tpalutena;v')
        self.assertEqual((out['normalize'], out['dialog']), ('0', '0 0'))
        self.assertIn('nothing to fix or say', out['note'])

    def test_move_cancel_and_limits(self):
        self.skin('Skin', color=6)
        out = self.page('palutena', 'zrrrr')
        self.assertEqual(out['moving'], '1 1')   # only up to c07
        self.assertIn('\\24Palutena|.......M|1', out['rows'][0])
        out = self.page('palutena', 'zrrb')
        self.assertEqual((out['moving'], out['mods'][0].split(':')[3]), ('0 0', 'c06'))
        self.assertFalse((self.mods / 'windowsmash.toml').exists())
        self.mod('Two fighters', ['fighter/mario/model/body/c00/a', 'fighter/luigi/model/body/c00/a'])
        out = self.other('z')
        self.assertEqual(out['moving'], '0 0')
        self.assertIn('more than one fighter', out['note'])

    def test_kirby_copy_voice_and_camera_belong_to_the_fighter(self):
        # (aMiku: Lucina c03 with Kirby's copy of her, her voice, sounds, camera and effects)
        self.mod('Miku', ['fighter/lucina/model/body/c03/model.numdlb', 'fighter/kirby/model/copy_lucina_mask/c03/model.numdlb',
                          'fighter/kirby/model/copy_lucina_sword/c03/model.numdlb', 'sound/bank/fighter_voice/vc_lucina_c03.nus3audio',
                          'sound/bank/fighter/se_lucina_c03.nus3audio', 'camera/fighter/lucina/c03/j02win1.nuanmb',
                          'effect/fighter/lucina/ef_lucina_c03.eff', 'effect/fighter/lucina/trail_c03/tex_lucina_sword1.nutexb'])
        self.assertEqual(self.run_menu()['mods'][0].split(':')[2:4], ['lucina', 'c03'])
        out = self.page('lucina', 'zrrra')   # moved by three: c06
        self.assertEqual(out['mods'][0].split(':')[3], 'c06')

    def test_a_skin_with_common_files_moves(self):
        # (Splatsune Inku: Inkling c06 and fighter/common/param/effect.prc - common is no fighter's)
        self.mod('Splatsune', ['fighter/inkling/model/body/c06/model.numdlb', 'fighter/common/param/effect.prc',
                               'ui/replace/chara/chara_0/chara_0_inkling_06.bntx'])
        out = self.page('inkling', 'zlla')   # moved by two down: c04
        self.assertEqual(out['mods'][0].split(':')[2:4], ['inkling', 'c04'])
        self.assertIn('inkling.c06 = "c04"', (self.mods / 'windowsmash.toml').read_text())

    def test_a_move_keeps_the_body(self):
        # Inkling's even colors are the girl, the odd ones the boy (their skeletons and animations): a
        # girl's skin moved to c05 hung the fight's loading. Left from c06 passes over c05, to c04.
        self.mod('Splatsune', ['fighter/inkling/model/body/c06/model.numdlb'])
        out = self.page('inkling', 'zla', TEST_BODY_PARITY='1')
        self.assertEqual(out['mods'][0].split(':')[2:4], ['inkling', 'c04'])
        out = self.page('inkling', 'zrrrr', TEST_BODY_PARITY='1')   # (from c04: c06, then nothing further of hers)
        self.assertEqual(out['moving'], '1 2')

    def test_color_from_the_folder_name(self):
        self.skin('palutena-frieren-c06')
        self.assertEqual(self.run_menu()['mods'][0].split(':')[3], 'c06')
        self.skin('bad-c09')
        self.assertEqual(self.run_menu()['mods'][0].split(':')[3], 'c03')
        # windowsmash.toml wins over the name
        (self.mods / 'windowsmash.toml').write_text('[mod."palutena-frieren-c06"]\npalutena.c03 = "c01"\n')
        self.assertEqual(self.run_menu()['mods'][1].split(':')[3], 'c01')

    def test_conflicts_after_moving(self):
        self.skin('A')
        self.skin('B', color=5)
        self.assertEqual([m.split(':')[4] for m in self.run_menu()['mods']], ['0', '0'])
        (self.mods / 'windowsmash.toml').write_text('[mod."B"]\npalutena.c05 = "c03"\n')
        out = self.page('palutena')
        self.assertEqual([m.split(':')[4] for m in out['mods']], ['2', '2'])
        self.assertIn('2 files also in B', out['rows'][-2])

    def test_mods_off(self):
        self.skin('Skin')
        out = self.page('palutena', SSBU_MODS='0')
        self.assertEqual(out['mods'], [])
        self.assertIn('Mods are off', out['rows'][1])

    def test_navigation_wraps_through_the_button(self):
        self.skin('A')
        self.skin('B')
        self.assertEqual(self.page('palutena', 'd')['sel'], 'B')
        self.assertEqual(self.page('palutena', 'dd')['sel'], '(button)')
        self.assertEqual(self.page('palutena', 'ddd')['sel'], 'A')
        self.assertEqual(self.page('palutena', 'u')['sel'], '(button)')
        out = self.page('palutena', 'b')   # (the page: back to the grid; the grid: nothing to go back from)
        self.assertEqual((out['level'], out['backs']), ('0', '0'))
        self.assertEqual(self.page('palutena', 'bb')['backs'], '1')
        self.assertEqual(self.page('palutena', 'y')['folder'], '1')


    def test_share_in_rooms(self):
        self.skin('palutena-frieren-c06')   # (moved by its name: share = false alone must not undo that)
        self.mod('Params', ['fighter/mario/param/vl.prc'])
        out = self.page('palutena', 'h')
        self.assertEqual(out['mods'][0], 'palutena-frieren-c06:E:palutena:c06:0:0:palutena-frieren-c06:noshare')
        self.assertIn('not shared in the rooms you host', out['note'])
        self.assertIn('LT=Share', out['rows'][-2])
        self.assertIn('who joins your room does not get it', out['rows'][-2])
        self.assertIn('share = false', (self.mods / 'windowsmash.toml').read_text())
        out = self.run_menu('')   # (read again: kept, and still moved)
        self.assertEqual(out['mods'][0], 'palutena-frieren-c06:E:palutena:c06:0:0:palutena-frieren-c06:noshare')
        out = self.page('mario', 'h')   # (Params: a gameplay mod, its name still told)
        self.assertTrue(out['mods'][1].endswith(':noshare'))
        self.assertIn('is told its name, not given its files', out['rows'][-2])
        out = self.page('palutena', 'h')   # (the skin back on)
        self.assertFalse(out['mods'][0].endswith(':noshare'))
        self.assertIn("LT=Don't share", out['rows'][-2])

    def test_room_hosts_listed_and_deleted(self):
        self.skin('Frieren')
        host = self.mods.parent / 'mods_join' / '.hosts' / '00000000000000a1'
        host.mkdir(parents=True)
        import time as _t
        (host / 'host.toml').write_text(f'host_id = "00000000000000a1"\nname = "Alexis"\nlast = {int(_t.time()) - 3 * 86400}\n'
                                        '\n[[mod]]\nid = "1"\nname = "Pikachu Ice"\nfighter = "pikachu"\nactive = true\n'
                                        f'file = "{"ab" * 32} 10 fighter/pikachu/model/body/c04/model.numdlb"\n')
        out = self.other()   # (the host's card: on the Other page)
        self.assertEqual(len(out['mods']), 1)   # (mods/.netplay is not a mod)
        self.assertEqual(out['sel'], '(host)')
        self.assertIn("Alexis's room mods", out['rows'][1])   # (under the note: no mods of its own)
        self.assertIn('last joined 3 days ago', out['rows'][1])
        self.assertIn('X=Delete', out['rows'][-2])
        out = self.other('x')
        self.assertIn("Delete the mods kept from Alexis's room?", out['question'])
        out = self.other('xb')   # (Cancel: kept)
        self.assertTrue(host.exists())
        out = self.other('xra')   # (Delete)
        self.assertFalse(host.exists())
        self.assertIn("Alexis's room mods deleted", out['note'])


    # ---- the grid of fighters (mod-roster-grid) ----

    def test_roster_holds_every_fighter_once(self):
        names = re.findall(r'\{"(\w+)", "', (ROOT / 'runtime/mod_scan.c').read_text().split('FIGHTERS[][2] = {')[1].split('};')[0])
        self.assertGreater(len(names), 90)
        r = subprocess.run([str(self.exe), '--roster'], capture_output=True, text=True, timeout=30)
        tiles = [line.partition('=')[2].split(':') for line in r.stdout.splitlines()]
        held = [n for _, internal, _ in tiles for n in internal.split(',') if n]
        for n in names:
            self.assertEqual(held.count(n), 1, n)
        self.assertEqual([t[0] for t in tiles[:5]], ['Mario', 'Donkey Kong', 'Link', 'Samus', 'Dark Samus'])
        self.assertEqual(tiles[-1][0], 'Other')
        by = {t[0]: t[1].split(',') for t in tiles}
        self.assertEqual(by['Pokemon Trainer'], ['ptrainer', 'pzenigame', 'pfushigisou', 'plizardon'])
        self.assertEqual(by['Ice Climbers'], ['ice_climber', 'popo', 'nana'])
        self.assertEqual(by['Pyra & Mythra'], ['element', 'eflame', 'elight'])
        self.assertNotIn('Charizard', by)
        self.assertEqual([t[0] for t in tiles[-4:-1]], ['Mii Brawler', 'Mii Swordfighter', 'Mii Gunner'])

    def test_grid_sums_and_marks(self):
        self.skin('Fox A', fighter='fox', color=3)
        self.skin('Fox B', fighter='fox', color=3)   # (both in color 4: a problem of colors)
        self.skin('.Fox C', fighter='fox', color=5)
        self.mod('Mario params', ['fighter/mario/param/vl.prc', 'fighter/mario/model/body/c00/model.numdlb'])
        self.mod('.Link new colors', ['fighter/link/model/body/c09/model.numdlb'])
        self.skin('Zard', fighter='plizardon', color=1)
        self.skin('Squirtle', fighter='pzenigame', color=2)
        self.mod('Mario and Luigi', ['fighter/mario/model/body/c00/a', 'fighter/luigi/model/body/c00/a'])
        self.mod('Inkling and common', ['fighter/inkling/model/body/c06/a', 'fighter/common/param/x.prc'])   # (common: no one's)
        sums = self.run_menu()['sums']
        self.assertEqual(sums['Inkling'][:2], (1, 0))
        self.assertEqual(sums['Fox'][:3], (2, 1, 'x'))
        self.assertIn('Fox A and Fox B are both in color 4', sums['Fox'][3])
        self.assertEqual(sums['Mario'][:3], (1, 0, '!'))
        self.assertIn('changes more than looks', sums['Mario'][3])
        self.assertEqual(sums['Link'][:3], (0, 1, '-'))   # (its c08+ mod disabled: no mark)
        self.assertEqual(sums['Pokemon Trainer'][:3], (2, 0, '-'))
        self.assertEqual(sums['Other'][:3], (1, 0, '-'))
        self.assertNotIn('Luigi', sums)
        row = self.run_menu()['rows'][0]
        self.assertIn('Ax2,fox,Fox', row)
        self.assertIn('A!1,mario,Mario', row)
        self.assertIn('D 0,link,Link', row)
        self.assertIn('N 0,donkey,Donkey Kong', row)
        self.assertIn('A 2,ptrainer,Pokemon Trainer', row)
        self.assertIn('N 0,eflame_first,Pyra & Mythra', row)   # (the select screen's picture of both)
        self.assertTrue(row.endswith('A 1,,Other'))

    def test_grid_opens_and_goes_back(self):
        self.skin('Frieren')
        out = self.run_menu()
        self.assertEqual((out['level'], out['tile'], out['sel']), ('0', '0:Mario', '(grid)'))
        self.assertEqual(self.cursor(out), (0.5, 0.5, 1))
        self.assertEqual(len(out['rows']), 2)   # (the grid, the button)
        out = self.run_menu('Tpalutena;')
        self.assertEqual((out['level'], out['sel']), ('1', 'Frieren'))
        self.assertTrue(out['rows'][0].startswith(': \\24Palutena|...M....|0|palutena'), out['rows'][0])
        self.assertIn('Frieren | Palutena - color 4 | Enabled', out['rows'][1])
        self.assertNotIn('Palutena|...M....', out['rows'][2])   # (the detail: no colors of its own)
        out = self.run_menu('Tpalutena;a')   # (A on the page: the mod disabled, as before)
        self.assertTrue((self.mods / '.Frieren').is_dir())
        self.assertEqual(out['sums']['Palutena'][:2], (0, 1))
        out = self.run_menu('Tpalutena;b')
        self.assertEqual((out['level'], out['tile']), ('0', '53:Palutena'))
        self.assertEqual(self.cursor(out), (53 % 12 + 0.5, 53 // 12 + 0.5, 1))
        out = self.run_menu('C12;rrdda')   # (D-pad: Link, down twice; A opens it)
        self.assertEqual((out['level'], out['tile']), ('1', '26:Mewtwo'))
        self.assertEqual(out['sel'], '(button)')   # (no mods: its page empty)
        self.assertIn('No Mewtwo mods yet', out['rows'][1])

    def test_grid_dpad_to_the_button_and_back(self):
        out = self.run_menu('C12;' + 'd' * 7)
        self.assertEqual(out['tile'], '84:Mii Swordfighter')   # (86 tiles + Other: the last row has 3)
        out = self.run_menu('C12;' + 'd' * 8)
        self.assertEqual(out['sel'], '(button)')
        out = self.run_menu('C12;' + 'd' * 8 + 'u')
        self.assertEqual((out['sel'], out['tile']), ('(grid)', '84:Mii Swordfighter'))
        self.assertEqual(self.run_menu('C12;' + 'd' * 8 + 'a')['folder'], '1')
        out = self.run_menu('C12;' + 'd' * 6 + 'r' * 11 + 'd')
        self.assertEqual(out['tile'], '86:Other')

    def test_cursor_with_the_stick(self):
        out = self.run_menu('C12;S1,0,30;')
        x, y, shown = self.cursor(out)
        self.assertGreater(x, 3)   # (half a second all the way: several tiles)
        self.assertEqual(out['tile'], f'{int(x)}:' + out['tile'].split(':')[1])
        self.assertEqual(self.run_menu('C12;S1,0,30;')['cursor'], out['cursor'])   # (the same every run)
        slow = self.cursor(self.run_menu('C12;S0.5,0,30;'))[0]
        self.assertLess(slow - 0.5, (x - 0.5) / 3)   # (half the tilt: a quarter of the speed)
        out = self.run_menu('C12;S1,0,600;')   # (the edge: it stays there)
        self.assertEqual(out['tile'], '11:Captain Falcon')
        self.assertAlmostEqual(self.cursor(out)[0], 11.999, places=3)
        out = self.run_menu('C12;S0,1,600;')   # (down: the last row has 3 tiles, column 0 is one of them)
        self.assertEqual(out['tile'], '84:Mii Swordfighter')
        out = self.run_menu('C12;S1,1,600;')   # (down-right: the row above the last one's empty end)
        self.assertEqual(out['tile'], '83:Mii Brawler')

    def test_cursor_ignores_drift(self):
        out = self.run_menu('C12;W2500,-1500,0,120;')   # (inside the least dead zone, controllers.ini at 0)
        self.assertEqual(self.cursor(out), (0.5, 0.5, 1))
        out = self.run_menu('C12;W6000,0,20,120;')   # (inside a 20% one)
        self.assertEqual(self.cursor(out), (0.5, 0.5, 1))
        self.assertGreater(self.cursor(self.run_menu('C12;W32767,0,20,30;'))[0], 3)

    def test_dpad_from_between_tiles_and_the_mouse(self):
        out = self.run_menu('C12;S1,0,9;')   # (between Mario and Donkey Kong, or just past)
        x = self.cursor(out)[0]
        t = int(x)
        out = self.run_menu('C12;S1,0,9;r')
        self.assertEqual(self.cursor(out), (t + 1.5, 0.5, 1))
        out = self.run_menu('C12;H30;')
        self.assertEqual((out['tile'], self.cursor(out)[2]), ('30:Meta Knight', 0))
        self.assertIn('Meta Knight | No mods', out['rows'][0])
        out = self.run_menu('C12;H30;S1,0,1;')   # (the stick again: shown, from Meta Knight's centre)
        x, y, shown = self.cursor(out)
        self.assertEqual((shown, round(y, 3)), (1, 2.5))
        self.assertTrue(6.5 < x < 6.7, x)
        self.assertEqual(self.run_menu('C12;K2;')['level'], '1')

    def test_page_move_on_the_colors(self):
        self.skin('Frieren', color=3)
        self.skin('Other skin', color=6)
        out = self.run_menu('Tpalutena;zrr')
        self.assertEqual(out['moving'], '1 2')
        self.assertIn('\\24Palutena|.....Mo.|1|palutena', out['rows'][0])
        out = self.run_menu('Tpalutena;zrra')
        self.assertEqual(out['mods'][0].split(':')[3], 'c05')
        out = self.run_menu('Tpalutena;d')   # (the second mod's colors: the first one's, moved to color 6, another's)
        self.assertIn('Palutena|.....oM.|0', out['rows'][0])

    def test_shared_color_and_other_page(self):
        self.skin('A', color=3)
        self.skin('B', color=3)
        out = self.run_menu('Tpalutena;')
        self.assertIn('Palutena|...W....|0', out['rows'][0])
        self.mod('Mario and Luigi', ['fighter/mario/model/body/c00/a', 'fighter/luigi/model/body/c00/a'])
        host = self.mods.parent / 'mods_join' / '.hosts' / '00000000000000a1'
        host.mkdir(parents=True)
        (host / 'host.toml').write_text('host_id = "00000000000000a1"\nname = "Alexis"\nlast = 1\n'
                                        '\n[[mod]]\nid = "1"\nname = "Pikachu Ice"\nfighter = "pikachu"\nactive = true\n'
                                        f'file = "{"ab" * 32} 10 fighter/pikachu/model/body/c04/model.numdlb"\n')
        out = self.run_menu(f'K{86};')
        self.assertEqual(out['sel'], 'Mario and Luigi')
        self.assertTrue(out['rows'][0].startswith(': \\17'), out['rows'][0])   # (no colors' row)
        self.assertIn("Alexis's room mods", out['rows'][1])
        out = self.run_menu('K86;dx')
        self.assertIn("Delete the mods kept from Alexis's room?", out['question'])
        self.assertIn('Mario and Luigi', [m.split(':')[0] for m in out['mods']])
        self.assertNotIn('Mario', self.run_menu()['sums'])

    def test_empty_grid(self):
        out = self.run_menu()
        self.assertEqual(out['sums'], {})
        self.assertNotIn('A', [f[0] for f in out['rows'][0].split(' | ')[8:]])
        self.assertEqual(out['rows'][1], 'Open Mods Folder: ')
        self.assertEqual(self.run_menu('dddddddd')['sel'], '(button)')

    def test_pictures_keys(self):
        """The keys of the pictures the view asks gpu_menu_pics.h for: the game's in data.arc, a mod's own"""
        self.mod('Frieren', ['fighter/palutena/model/body/c03/model.numdlb', 'ui/replace/chara/chara_2/chara_2_palutena_03.bntx',
                             'ui/replace/chara/chara_3/chara_3_palutena_03.bntx'])
        self.mod('Model only', ['fighter/palutena/model/body/c05/model.numdlb'])
        out = self.run_menu('Tpalutena;')
        colors = out['rows'][0].split('|')
        self.assertEqual(colors[2:4], ['0', 'palutena'])
        icons = colors[4:]
        self.assertEqual(len(icons), 8)
        self.assertTrue(icons[3].startswith('file:') and icons[3].endswith('/Frieren/ui/replace/chara/chara_2/chara_2_palutena_03.bntx'), icons[3])
        self.assertEqual(icons[5], '')   # (Model only brings no icon: the game's)
        card = out['rows'][1]
        self.assertTrue(card.endswith('/Frieren/ui/replace/chara/chara_2/chara_2_palutena_03.bntx'), card)
        orig, mine, note, caption = out['rows'][-2].split(' | ')[7].split('|')   # (the preview: the detail's field 7)
        self.assertEqual(orig, 'arc:ui/replace/chara/chara_3/chara_3_palutena_03.bntx')
        self.assertTrue(mine.endswith('/Frieren/ui/replace/chara/chara_3/chara_3_palutena_03.bntx'))
        self.assertEqual((note, caption), ('', 'Palutena - color 4'))
        out = self.run_menu('Tpalutena;d')   # (Model only: the game's icon, no portrait of its own)
        self.assertTrue(out['rows'][2].endswith('arc:ui/replace/chara/chara_2/chara_2_palutena_05.bntx'), out['rows'][2])
        orig, mine, note, caption = out['rows'][-2].split(' | ')[7].split('|')
        self.assertEqual((mine, note), ('', 'No portrait'))
        self.skin('Pyra', fighter='eflame', color=1)   # (the menus' names: Pyra's eflame_first, a Pokemon's the Trainer's)
        self.skin('Zard', fighter='plizardon', color=2)
        self.assertIn('arc:ui/replace/chara/chara_2/chara_2_eflame_first_01.bntx', self.run_menu('Teflame;')['rows'][1])
        self.assertIn('arc:ui/replace/chara/chara_2/chara_2_ptrainer_02.bntx', self.run_menu('Tplizardon;')['rows'][1])

    def test_preview_falls_back_to_preview_png(self):
        self.mod('Model and picture', ['fighter/mario/model/body/c02/model.numdlb'])
        (self.mods / 'Model and picture' / 'Preview.PNG').write_bytes(b'x')   # (its name's case kept)
        orig, mine, note, caption = self.run_menu('Tmario;')['rows'][-2].split(' | ')[7].split('|')
        self.assertTrue(mine.startswith('file:') and mine.endswith('/Model and picture/Preview.PNG'), mine)
        self.assertEqual((note, caption), ('', 'Mario - color 3'))

    def test_preview_goes_through_the_colors(self):
        self.mod('All of them', [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in range(8)])
        caption = lambda out: out['rows'][-2].split(' | ')[7].split('|')[3]
        self.assertEqual(caption(self.run_menu('Tmario;')), 'Mario - color 1 (1/8)')
        self.assertEqual(caption(self.run_menu('Tmario;rr')), 'Mario - color 3 (3/8)')
        self.assertEqual(caption(self.run_menu('Tmario;' + 'r' * 12)), 'Mario - color 8 (8/8)')
        self.assertEqual(caption(self.run_menu('Tmario;rrl')), 'Mario - color 2 (2/8)')
        self.assertEqual(caption(self.run_menu('Tmario;rrbTmario;')), 'Mario - color 1 (1/8)')   # (another time: from the first)

    def test_gameplay_warning(self):
        self.mod('Params', ['fighter/mario/param/vl.prc'])
        self.assertEqual(self.run_menu()['gameplay'], 'Online play can desync: Params changes more than looks')
        self.mod('Motion', ['fighter/fox/motion/body/c00/a.nuanmb'])
        self.mod('Skin', ['fighter/fox/model/body/c00/model.numdlb'])
        self.assertEqual(self.run_menu()['gameplay'], 'Online play can desync: 2 mods change more than looks, like Motion')
        (self.mods / 'Motion').rename(self.mods / '.Motion')
        (self.mods / 'Params').rename(self.mods / '.Params')
        self.assertEqual(self.run_menu()['gameplay'], '')   # (disabled ones: no warning)

    def test_clicks_on_the_details_actions_and_colors(self):
        self.skin('Frieren')
        out = self.run_menu('Tpalutena;A0;')   # (Disable)
        self.assertTrue((self.mods / '.Frieren').is_dir())
        out = self.run_menu('Tpalutena;A0;')   # (Enable again)
        self.assertTrue((self.mods / 'Frieren').is_dir())
        out = self.run_menu('Tpalutena;A1;')   # (Move)
        self.assertEqual(out['moving'], '1 0')
        out = self.run_menu('Tpalutena;A1;A1;')   # (moving: the second is "cancel")
        self.assertEqual(out['moving'], '0 0')
        out = self.run_menu('Tpalutena;A2;')   # (Share or not)
        self.assertIn('not shared', out['note'])
        out = self.run_menu('Tpalutena;A3;')   # (Delete: the question, Cancel chosen)
        self.assertEqual(out['dialog'], '1 0')
        out = self.run_menu('Tpalutena;P6;')   # (a color clicked: moving there, A places it)
        self.assertEqual(out['moving'], '1 3')
        out = self.run_menu('Tpalutena;P6;A0;')
        self.assertEqual(out['mods'][0].split(':')[3], 'c06')
        out = self.run_menu('Tmario;A0;')   # (no mods on the page: the action is Open the mods folder)
        self.assertEqual(out['folder'], '1')

if __name__ == '__main__':
    unittest.main()
