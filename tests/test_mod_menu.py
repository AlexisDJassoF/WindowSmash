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
                            str(ROOT / 'runtime/mod_scan.c'), str(ROOT / 'runtime/mod_names.c'), str(ROOT / 'runtime/mod_normalize.c'), str(ROOT / 'runtime/mod_roster.c'), str(ROOT / 'runtime/mod_recovery.c'),
                            *[str(ROOT / 'runtime' / f) for f in ('mod_cache.c', 'mod_fetch.c', 'mod_sync.c', 'mod_zip.c', 'mod_manifest.c', 'mod_sha256.c', 'mod_profile.c')],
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
        self.game_dir = None   # (the game's files: self.game)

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
        if self.game_dir:
            base['TEST_GAME_DIR'] = str(self.game_dir)
        r = subprocess.run([str(self.exe), str(self.mods), script], capture_output=True, text=True, env={**base, **env}, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = {'mods': [], 'rows': [], 'sums': {}, 'overlaps': {}, 'profiles': []}
        for line in r.stdout.splitlines():
            k, _, v = line.partition('=')
            if k == 'mod':
                out['mods'].append(v)
            elif k == 'profile':
                out['profiles'].append(v)
            elif k == 'overlap':
                key, mask, other, shown = v.split(':', 3)
                out['overlaps'][key] = (int(mask, 16), other, int(shown))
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
        out = self.page('palutena', 'zrrra')   # c03 -> c06, where B is: asked first
        self.assertEqual(out['dialog'], '4 0')
        self.assertIn('Disable B Other|Swap: B Other to color 4|Place anyway (both there)|Cancel', out['question'])
        out = self.page('palutena', 'zrrrada')   # Swap: B to c03
        self.assertEqual(out['mods'], ['A Frieren:E:palutena:c06:0:0:A Frieren', 'B Other:E:palutena:c03:0:0:B Other'])
        self.assertIn('Moved to color 7, B Other to its place', out['note'])
        slots = (self.mods / 'windowsmash.toml').read_text()
        self.assertIn('[mod."A Frieren"]\npalutena.c03 = "c06"', slots)
        self.assertIn('[mod."B Other"]\npalutena.c06 = "c03"', slots)
        self.assertEqual(self.run_menu()['mods'][0], 'A Frieren:E:palutena:c06:0:0:A Frieren')   # read back

    def load(self, *off):
        """What the game would load ({path: mod}); off: (key, color, on) to leave out first"""
        args = ['--off', str(self.mods), *map(str, off)] if off else ['--load', str(self.mods)]
        env = {**os.environ, 'TEST_GAME_DIR': str(self.game_dir)} if self.game_dir else None
        r = subprocess.run([str(self.exe), *args], capture_output=True, text=True, timeout=30, env=env)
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
        out = self.page('wiifit', 'zrra')   # the one left moves: c03 -> c05 (no other skin there: no question)
        self.assertEqual(out['mods'][0].split(':')[3], 'c05')
        self.assertIn('fighter/wiifit/model/body/c05/model.numdlb', self.load())
        self.assertIn('sound/bank/fighter_voice/vc_wiifit_c05.nus3audio', self.load())

    def test_leave_colors_out_from_the_page(self):
        self.eight_slots()
        out = self.page('wiifit')   # (its accordion closed)
        self.assertTrue(out['rows'][1].startswith(': \\17E!  +W') and out['rows'][1].endswith(' | 8'), out['rows'][1])
        self.assertEqual(out['acc'], '-1 -')
        self.assertFalse(any('\\25' in r for r in out['rows']))
        out = self.page('wiifit', 'r')   # (right: its eight colors under its card)
        self.assertEqual(out['acc'], '-1 Miku')
        self.assertTrue(out['rows'][1].startswith(': \\17E!  -W'), out['rows'][1])
        self.assertTrue(out['rows'][2].startswith(': \\25E   | Color 1 |  | On | arc:ui/replace/chara/chara_2/chara_2_wiifit_00.bntx'), out['rows'][2])
        self.assertEqual(sum('\\25' in r for r in out['rows']), 8)
        out = self.page('wiifit', 'rd')   # (down: its first color's row)
        self.assertEqual((out['acc'], out['selrow']), ('0 Miku', '2'))
        self.assertIn('|MMMMMMMM|0:0|', out['rows'][0])
        detail = out['rows'][-2].replace(' | ', '\t')
        self.assertIn('A=Turn color 1 off\tRT=Move this color\tX=Delete', detail)
        out = self.page('wiifit', 'rda')   # color 1 off (the first: its shared files stop too)
        self.assertIn("Its color 1 off - its shared Wii Fit Trainer files (no color) stop loading too", out['note'])
        self.assertIn('\\24Wii Fit Trainer|xMMMMMMM|0:0|', out['rows'][0])
        self.assertTrue(out['rows'][2].startswith(': \\25D   | Color 1 | left out | Off'), out['rows'][2])
        self.assertIn('A=Turn color 1 on', out['rows'][-2])
        self.assertIn('wiifit.c00 = "off"', self.slots())
        out = self.page('wiifit', 'rddda')   # (down three times: color 3) off too
        self.assertEqual(out['note'], 'Its color 3 off - at the next Play')
        self.assertIn('|xMxMMMMM|0:2|', out['rows'][0])
        self.assertNotIn('fighter/wiifit/model/body/c02/model.numdlb', self.load())
        out = self.page('wiifit', 'rddda')   # on again
        self.assertEqual(out['note'], 'Its color 3 on - at the next Play')
        self.assertIn('|xMMMMMMM|0:2|', out['rows'][0])
        self.assertIn('fighter/wiifit/model/body/c02/model.numdlb', self.load())
        self.assertIn('-1 of its colors left out', out['rows'][-2])

    def test_a_mod_of_several_colors_says_how_to_open_it(self):
        self.eight_slots()
        detail = self.page('wiifit')['rows'][-2]
        self.assertIn('-8 colors: right shows them, each one on its own row', detail)
        self.assertIn('RT=Move\t', detail.replace(' | ', '\t'))
        self.assertNotIn('-8 colors', self.page('wiifit', 'r')['rows'][-2])
        self.skin('One', color=2)
        out = self.page('palutena', 'r')   # (one color: no accordion)
        self.assertEqual(out['acc'], '-1 -')
        self.assertTrue(out['rows'][1].startswith(': \\17E    P') and out['rows'][1].endswith(' | 0'), out['rows'][1])
        self.assertIn('RT=Move\t', out['rows'][-2].replace(' | ', '\t'))

    def test_keep_one_color_and_move_it(self):
        self.eight_slots()
        out = self.page('wiifit', 'r' + 'da' + 'da' + 'dda' + 'da' * 4)   # every one but c02
        self.assertEqual(out['mods'][0].split(':')[3], 'c02')
        out = self.page('wiifit', 'zrrrrra')   # the pack's card: the one left, c02 -> c07
        self.assertEqual(out['mods'][0].split(':')[3], 'c07')
        got = self.load()
        self.assertIn('fighter/wiifit/model/body/c07/model.numdlb', got)
        self.assertIn('sound/bank/fighter_voice/vc_wiifit_c07.nus3audio', got)
        self.assertEqual(sum(p.startswith('fighter/wiifit/model/') for p in got), 1)
        out = self.page('wiifit', 'r' + 'd' * 7)   # (its rows in load order: the ones off at their own, c02 at 8)
        self.assertTrue(out['rows'][8].startswith(': \\25E   | Color 3 | in slot 8 | On'), out['rows'][8])
        self.assertEqual(out['acc'], '2 Miku')
        out = self.page('wiifit', 'r' + 'd' * 7 + 'a')   # (the one it keeps: not off)
        self.assertIn('its only color on', out['note'])
        self.assertTrue(out['rows'][8].startswith(': \\25E   | Color 3'), out['rows'][8])

    def test_a_click_on_the_action_leaves_it_out(self):
        self.eight_slots()
        out = self.page('wiifit', 'rdA0;')   # (a row's actions: On/Off, Move this color, Delete)
        self.assertIn('wiifit.c00 = "off"', self.slots())
        out = self.page('wiifit', 'rddA1;')
        self.assertEqual((out['moving'], out['slot']), ('2 0', '1 1'))
        out = self.page('wiifit', 'rddA2;')
        self.assertEqual(out['dialog'], '1 0')

    def test_one_color_mod_shows_no_choice(self):
        self.skin('Only', color=2)
        out = self.page('palutena', 'z')
        self.assertNotIn('color', out['rows'][-2].split(' | ')[-1])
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
        out = self.run_menu()   # B's c03 is A's too: an overlap, not a conflict
        self.assertEqual([m.split(':')[4] for m in out['mods']], ['0', '0'])
        self.assertEqual(out['overlaps'], {'A Miku': (0x08, 'B Wii', 1), 'B Wii': (0x08, 'A Miku', 0)})
        self.load('A Miku', 3, 1)
        self.assertEqual(self.run_menu()['overlaps'], {})
        mods = self.run_menu()['mods']
        self.assertEqual([m.split(':')[4] for m in mods], ['0', '0'])
        self.assertEqual(self.load()['fighter/wiifit/model/body/c03/model.numdlb'], 'B Wii')
        self.assertNotIn('fighter/wiifit/param/vl.prc', self.load())   # (a color off: its files of no color too)
        self.load('A Miku', 3, 0)
        self.assertFalse((self.mods / 'windowsmash.toml').exists())
        self.assertIn('fighter/wiifit/param/vl.prc', self.load())

    def test_colorless_fighter_audio_and_effect_paths_follow_off(self):
        # Colorless fighter voice/sfx/effect/camera paths belong to that fighter: turning any color off
        # excludes them too, and a voice-only mod is filed under that fighter's roster tile.
        shared = [
            'sound/bank/fighter_voice/vc_gaogaen.nus3audio',
            'sound/bank/fighter_voice/vc_gaogaen+us_en.nus3audio',
            'sound/bank/fighter/se_gaogaen.nus3audio',
            'effect/fighter/gaogaen/ef_gaogaen.eff',
            'camera/fighter/gaogaen/j02win1.nuanmb',
        ]
        self.mod('Zangief', [f'fighter/gaogaen/model/body/c{c:02d}/model.numdlb' for c in (0, 6)] + shared)
        got = self.load()
        for p in shared:
            self.assertEqual(got.get(p), 'Zangief', p)
        got = self.load('Zangief', 0, 1)   # color 0 off -> all colorless gaogaen files off too
        self.assertEqual(got.get('fighter/gaogaen/model/body/c06/model.numdlb'), 'Zangief')
        for p in shared:
            self.assertNotIn(p, got, p)
        # A voice-only mod without model files still lands on Incineroar's tile (not Other)
        self.mod('Voice Only', ['sound/bank/fighter_voice/vc_gaogaen.nus3audio'])
        out = self.run_menu()
        self.assertEqual(out['sums']['Incineroar'][0], 2)
        self.assertNotIn('Other', out['sums'])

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
        # (with ARCropolis' region suffix: a fix to choose. A voice alone is not one any more - its bank of
        # its own is applied always, openspec mod-room-consistency)
        p = self.mods / folder / f'sound/bank/fighter_voice/vc_{fighter}_c{color:02d}+us_en.nus3audio'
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
        self.assertTrue(q.startswith('Check a mod | A Astolfo (Lucina) loads better with fixes: region suffix (+us_en...).'), q)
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
                         sorted(['A Astolfo/sound/bank/fighter_voice/vc_lucina_c01+us_en.nus3audio', f'A Astolfo/{SKIN.replace("palutena", "lucina").replace("c03", "c01")}/model.numdlb',
                                 'A Astolfo/ui/replace/chara/chara_3/chara_3_lucina_01.bntx',
                                 'B Clark/sound/bank/fighter_voice/vc_mario_c06+us_en.nus3audio', 'B Clark/fighter/mario/model/body/c06/model.numdlb',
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
        self.assertIn('the region suffix +us_en is ARCropolis\'; served as sound/bank/fighter_voice/vc_lucina_c01.nus3audio', detail)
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
        # Multi-body fighters without cross-body cloning (e.g. Wii Fit: even=female, odd=male) skip the
        # other body; Inkling supports cross-body cloning so girl c06 can move onto boy c05.
        self.mod('Trainer', ['fighter/wiifit/model/body/c06/model.numdlb'])
        out = self.page('wiifit', 'zla', TEST_BODY_PARITY='1')
        self.assertEqual(out['mods'][0].split(':')[2:4], ['wiifit', 'c04'])
        out = self.page('wiifit', 'zrrrr', TEST_BODY_PARITY='1')   # (from c04: c06, then nothing further of hers)
        self.assertEqual(out['moving'], '1 2')
        self.mod('Splatsune', ['fighter/inkling/model/body/c06/model.numdlb'])
        out = self.page('inkling', 'zla', TEST_BODY_PARITY='1')
        self.assertEqual(out['mods'][0].split(':')[2:4], ['inkling', 'c05'])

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
        out = self.page('palutena')   # (both in c03: the overlap's mark, not files also in B)
        self.assertEqual([m.split(':')[4] for m in out['mods']], ['0', '0'])
        self.assertEqual(out['overlaps'], {'A': (0x08, 'B', 1), 'B': (0x08, 'A', 0)})
        self.assertIn('oColor 4 shared with B: the game shows A', out['rows'][-2])
        self.assertNotIn('files also in', out['rows'][-2])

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

    def host(self, name='Alexis', host_id=0xa1, days=3):
        """A host kept as mod_cache.c keeps it (its index, its view mods_join/<name>/ with .host_id): a Pikachu skin"""
        import time as _t
        join = self.mods.parent / 'mods_join'
        idx = join / '.hosts' / f'{host_id:016x}'
        idx.mkdir(parents=True)
        (idx / 'host.toml').write_text(f'host_id = "{host_id:016x}"\nname = "{name}"\nlast = {int(_t.time()) - days * 86400}\n'
                                       '\n[[mod]]\nid = "1"\nname = "Pikachu Ice"\nfighter = "pikachu"\nactive = true\n'
                                       f'file = "{"ab" * 32} 16 fighter/pikachu/model/body/c04/model.numdlb"\n')
        view = join / name
        f = view / 'Pikachu Ice' / 'fighter/pikachu/model/body/c04/model.numdlb'
        f.parent.mkdir(parents=True)
        f.write_bytes(b'x' * 16)
        (view / '.host_id').write_text(f'{host_id:016x}\n')
        return view

    # ---- the profile bar (host-mod-profiles) ----

    def test_bar_over_the_grid(self):
        self.skin('Frieren')
        out = self.run_menu()
        self.assertEqual(out['profiles'], ['*My mods:O'])
        self.assertEqual(len(out['rows']), 3)   # (the bar, the grid, the button)
        self.assertTrue(out['rows'][0].startswith(': \\26O H0 | My mods | Your mods folder | 1/1 | 1 mod, '), out['rows'][0])
        self.assertTrue(out['rows'][0].endswith(' | New|Duplicate'), out['rows'][0])
        self.assertEqual(out['selrow'], '1')
        out = self.run_menu('C12;rru')   # (up from the first row: the bar)
        self.assertEqual((out['sel'], out['selrow']), ('(bar)', '0'))
        self.assertIn('\\26O H1 |', out['rows'][0])
        self.assertTrue(out['rows'][1].startswith(': \\232\t1\t'.replace('\t', ' | ')), out['rows'][1])   # (the grid: its tile not lit)
        out = self.run_menu('C12;rrud')   # (down: the grid, where it was)
        self.assertEqual((out['sel'], out['tile']), ('(grid)', '2:Link'))
        self.assertEqual(self.run_menu('C12;uS0,1,2;')['sel'], '(grid)')   # (the stick down too)
        self.assertEqual(self.run_menu('C12;k0,0;')['sel'], '(bar)')        # (a click on it)
        out = self.run_menu('C12;ux')   # (My mods: never deleted)
        self.assertEqual((out['dialog'], out['note']), ('0 0', '!My mods cannot be deleted'))
        self.assertEqual(self.run_menu('C12;ub')['backs'], '1')

    def test_duplicate_my_mods(self):
        self.skin('Frieren')
        out = self.run_menu('uara')   # (its actions: right to Duplicate)
        prof = self.mods.parent / 'mods_profiles' / 'My mods (copy)'
        self.assertTrue((prof / 'Frieren').is_dir())
        self.assertEqual((out['profiles'], out['root']), (['My mods:O', '*My mods (copy):C'], str(prof)))
        self.assertEqual(out['note'], 'My mods (copy) made - a copy of My mods')

    def test_profile_new_edit_rename_delete(self):
        self.skin('Frieren')
        out = self.run_menu('ua')   # (its actions: My mods' New and Duplicate)
        self.assertEqual(out['dialog'], '6 0')
        self.assertTrue(out['question'].endswith(' | New|Duplicate|Cancel'), out['question'])
        out = self.run_menu('uaa')
        prof = self.mods.parent / 'mods_profiles' / 'Profile 1'
        self.assertTrue((prof / 'Frieren').is_dir())
        self.assertEqual(out['profiles'], ['My mods:O', '*Profile 1:C'])
        self.assertEqual((out['root'], out['sel'], out['profiles_changed']), (str(prof), '(bar)', '1'))
        self.assertEqual(out['note'], 'Profile 1 made - a copy of My mods')
        self.assertIn('\\26C  1 | Profile 1 | Your profile | 2/2 |', out['rows'][0])
        self.assertTrue(out['rows'][0].endswith(' | New|Duplicate|Rename|Delete'), out['rows'][0])
        # (edited in the profile: mods/ as it was)
        out = self.run_menu('p1;Tpalutena;a')
        self.assertTrue((prof / '.Frieren').is_dir())
        self.assertTrue((self.mods / 'Frieren').is_dir())
        self.assertEqual(out['mods'][0].split(':')[1], 'D')
        self.assertEqual(self.run_menu('Tpalutena;')['mods'][0].split(':')[1], 'E')   # (the menu opens on My mods)
        # (rename: its name typed over the old one)
        out = self.run_menu('p1;uB4;')
        self.assertEqual(out['dialog'], '5 1')
        self.assertIn('Name: Profile 1_', out['question'])
        out = self.run_menu('p1;uB4;' + 'e' * 9 + 'cFriday cup;a', TEST_HOST_PROFILE='profile:Profile 1')
        self.assertFalse(prof.exists())
        self.assertTrue((prof.parent / 'Friday cup' / '.Frieren').is_dir())
        self.assertEqual(out['profiles'], ['My mods:O', '*Friday cup:C'])
        self.assertEqual(out['host_profile'], 'profile:Friday cup')   # (the rooms you host: still it)
        self.assertEqual(out['note'], 'Profile 1 renamed to Friday cup')
        out = self.run_menu('uaa' + 'p2;uB4;' + 'e' * 9 + 'cfriday CUP;a')   # (another one's name, case ignored: refused)
        self.assertTrue((prof.parent / 'Profile 1').is_dir())
        self.assertTrue(out['note'].startswith('!'), out['note'])
        self.assertIn('exists', out['note'])
        out = self.run_menu('p1;uB4;' + 'e' * 20 + 'a')   # (empty: refused)
        self.assertTrue(out['note'].startswith('!'), out['note'])
        self.assertEqual(self.run_menu('p1;uB4;cxyz;b')['profiles'][1], '*Friday cup:C')   # (B: as it was)
        # (delete: Cancel chosen; the rooms you host back to My mods)
        out = self.run_menu('p1;ux')
        self.assertEqual(out['dialog'], '1 0')
        self.assertIn('Delete the profile "Friday cup" and its files?', out['question'])
        self.assertTrue((prof.parent / 'Friday cup').is_dir())
        out = self.run_menu('p1;uxra', TEST_HOST_PROFILE='profile:Friday cup')
        self.assertFalse((prof.parent / 'Friday cup').exists())
        self.assertTrue((self.mods / 'Frieren').is_dir())
        self.assertEqual((out['host_profile'], out['root']), ('own', str(self.mods)))
        self.assertEqual(out['note'], 'Friday cup deleted - the rooms you host use My mods now')
        self.assertEqual(out['profiles'], ['*My mods:O', 'Profile 1:C'])

    def test_host_profile_read_only(self):
        self.skin('Frieren')
        view = self.host()
        out = self.run_menu()
        self.assertEqual(out['profiles'], ['*My mods:O', 'Alexis:H'])
        self.assertNotIn('Pikachu', out['sums'])
        out = self.run_menu('ur')   # (the bar to Alexis: the grid is of its mods)
        self.assertEqual((out['root'], out['sel']), (str(view), '(bar)'))
        self.assertEqual(out['sums']['Pikachu'][:2], (1, 0))
        self.assertNotIn('Palutena', out['sums'])
        self.assertIn('\\26HL 1 | Alexis | Host\'s mods - read only | 2/2 | 1 mod, ', out['rows'][0])
        self.assertIn('last joined 3 days ago', out['rows'][0])
        self.assertTrue(out['rows'][0].endswith(' | New|Duplicate|Delete'), out['rows'][0])
        out = self.run_menu('urTpikachu;')   # (its mods seen, no actions)
        self.assertEqual(out['sel'], 'Pikachu Ice')
        self.assertIn('Duplicate this profile to edit it', out['rows'][-2])
        self.assertEqual(self.run_menu('urK86;')['sel'], '(button)')   # (Other: no hosts any more)
        for keys in ('a', 'x', 'z', 'h', 'P2;'):
            out = self.run_menu('urTpikachu;' + keys)
            self.assertEqual(out['note'], '!Duplicate this profile to edit it', keys)
            self.assertEqual((out['dialog'], out['moving']), ('0 0', '0 0'), keys)
            self.assertEqual(out['mods'], ['Pikachu Ice:E:pikachu:c04:0:0:Pikachu Ice'], keys)
        self.assertEqual(sorted(p.name for p in view.iterdir()), ['.host_id', 'Pikachu Ice'])
        # (duplicated: a profile of its own, changed there)
        out = self.run_menu('urB3;Tpikachu;a')
        copy = self.mods.parent / 'mods_profiles' / 'Alexis (copy)'
        self.assertTrue((copy / '.Pikachu Ice').is_dir())
        self.assertFalse((copy / '.host_id').exists())
        self.assertTrue((view / 'Pikachu Ice').is_dir())
        self.assertEqual(out['profiles'], ['My mods:O', '*Alexis (copy):C', 'Alexis:H'])
        # (deleted: the host and its view)
        out = self.run_menu('p2;ux')
        self.assertIn("Delete the mods kept from Alexis's room?", out['question'])
        out = self.run_menu('p2;uxra', TEST_HOST_PROFILE='host:00000000000000a1')
        self.assertFalse(view.exists())
        self.assertEqual(out['host_profile'], 'own')
        self.assertEqual(out['profiles'], ['*My mods:O', 'Alexis (copy):C'])

    def test_old_host_warned(self):
        self.host(days=45)
        out = self.run_menu('ur')
        self.assertIn('45 days since you joined - deleting frees ', out['rows'][0])
        self.assertIn('last joined 45 days ago', out['rows'][0])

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
        self.assertEqual(sums['Fox'][:3], (2, 1, 'o'))
        self.assertIn('Fox A and Fox B are both in color 4', sums['Fox'][3])
        self.assertEqual(sums['Mario'][:3], (1, 0, '!'))
        self.assertIn('changes more than looks', sums['Mario'][3])
        self.assertEqual(sums['Link'][:3], (0, 1, '-'))   # (its c08+ mod disabled: no mark)
        self.assertEqual(sums['Pokemon Trainer'][:3], (2, 0, '-'))
        self.assertEqual(sums['Other'][:3], (1, 0, '-'))
        self.assertNotIn('Luigi', sums)
        row = self.run_menu()['rows'][1]
        self.assertIn('Ao2,fox,Fox', row)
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
        self.assertEqual(len(out['rows']), 3)   # (the profile bar, the grid, the button)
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
        self.assertIn('Meta Knight | No mods', out['rows'][1])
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
        self.host()   # (a host kept: a profile of the bar, not a card of Other)
        out = self.run_menu(f'K{86};')
        self.assertEqual(out['sel'], 'Mario and Luigi')
        self.assertTrue(out['rows'][0].startswith(': \\17'), out['rows'][0])   # (no colors' row)
        self.assertEqual(len(out['rows']), 3)   # (its card, the detail, the button)
        self.assertNotIn('Alexis', ''.join(out['rows']))
        self.assertNotIn('Mario', self.run_menu()['sums'])

    def test_empty_grid(self):
        out = self.run_menu()
        self.assertEqual(out['sums'], {})
        self.assertNotIn('A', [f[0] for f in out['rows'][1].split(' | ')[8:]])
        self.assertEqual(out['rows'][2], 'Open Mods Folder: ')
        self.assertEqual(self.run_menu('dddddddd')['sel'], '(button)')

    def test_each_color_says_which_mods_are_there(self):
        # (list order: the one the game shows first; the selected one's marked '\\35'; '\\37' between, '\\36' between colors)
        self.mod('Floragato', ['fighter/ness/model/body/c01/model.numdlb'])
        self.mod('Sonic over Ness - v2 (c01, c05)', ['fighter/ness/model/body/c01/model.numdlb', 'fighter/ness/model/body/c05/model.numdlb'])
        self.mod('Ness - c06 - Mother 3 Ness v1.0.2', ['fighter/ness/model/body/c06/model.numdlb'])
        self.mod('Skull Kid', ['fighter/ness/model/body/c01/model.numdlb'])
        self.mod('Panda|Ness', ['fighter/ness/model/body/c03/model.numdlb'])
        def who(script):
            row = self.run_menu('Tness;' + script)['rows'][0]
            return [c.split('\\37') if c else [] for c in row.split('|^', 1)[1].split('|~')[0].split('\\36')]
        got = who('')   # (Floragato selected: the first card)
        self.assertEqual(len(got), 8)
        self.assertEqual(got[1], ['\\35Floragato', 'Skull Kid', 'Sonic'])
        self.assertEqual(got[3], ['Panda/Ness'])   # (no '|' in a name: the field's separator)
        self.assertEqual(got[5], ['Sonic'])
        self.assertEqual(got[6], ['Mother 3'])   # (short: what every mod of the page has left out)
        self.assertEqual((got[0], got[7]), ([], []))
        got = who('dd')   # (two cards down: Panda|Ness's)
        self.assertEqual((got[1], got[3]), (['Floragato', 'Skull Kid', 'Sonic'], ['\\35Panda/Ness']))

    def test_pictures_keys(self):
        """The keys of the pictures the view asks gpu_menu_pics.h for: the game's in data.arc, a mod's own"""
        self.mod('Frieren', ['fighter/palutena/model/body/c03/model.numdlb', 'ui/replace/chara/chara_2/chara_2_palutena_03.bntx',
                             'ui/replace/chara/chara_3/chara_3_palutena_03.bntx'])
        self.mod('Model only', ['fighter/palutena/model/body/c05/model.numdlb'])
        out = self.run_menu('Tpalutena;')
        colors = out['rows'][0].split('|')
        self.assertEqual(colors[2:4], ['0', 'palutena'])
        icons = colors[4:12]
        self.assertEqual(len(icons), 8)
        self.assertTrue(colors[12].startswith('^'), colors[12])   # (then who is in each color)
        self.assertTrue(icons[3].startswith('file:') and icons[3].endswith('/Frieren/ui/replace/chara/chara_2/chara_2_palutena_03.bntx'), icons[3])
        self.assertEqual(icons[5], '')   # (Model only brings no icon: the game's)
        card = out['rows'][1].rsplit(' | ', 1)[0]   # (then its colors in an accordion: none)
        self.assertTrue(card.endswith('/Frieren/ui/replace/chara/chara_2/chara_2_palutena_03.bntx'), card)
        orig, mine, note, caption = out['rows'][-2].split(' | ')[7].split('|')   # (the preview: the detail's field 7)
        self.assertEqual(orig, 'arc:ui/replace/chara/chara_3/chara_3_palutena_03.bntx')
        self.assertTrue(mine.endswith('/Frieren/ui/replace/chara/chara_3/chara_3_palutena_03.bntx'))
        self.assertEqual((note, caption), ('', 'Palutena - color 4'))
        out = self.run_menu('Tpalutena;d')   # (Model only: the game's icon, no portrait of its own)
        self.assertTrue(out['rows'][2].endswith('arc:ui/replace/chara/chara_2/chara_2_palutena_05.bntx | 0'), out['rows'][2])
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

    def test_preview_follows_the_row(self):
        self.mod('All of them', [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in range(8)])
        caption = lambda out: out['rows'][-2].split(' | ')[7].split('|')[3]
        self.assertEqual(caption(self.run_menu('Tmario;')), 'Mario - color 1')
        self.assertEqual(caption(self.run_menu('Tmario;rr')), 'Mario - color 1')   # (left/right: no more preview of its colors)
        self.assertEqual(caption(self.run_menu('Tmario;rddd')), 'Mario - color 3')   # (its row's color)
        self.assertEqual(caption(self.run_menu('Tmario;r' + 'd' * 8)), 'Mario - color 8')
        self.assertEqual(caption(self.run_menu('Tmario;rdddzr')), 'Mario - color 4')   # (moved alone: where it goes)
        self.assertEqual(caption(self.run_menu('Tmario;rdddbTmario;')), 'Mario - color 1')   # (another time: closed, its card)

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

    # ---- a skin over another, one color moved alone, the placement's question (mod-slot-overlap-and-split) ----
    def pack(self, folder='Mario Pack', colors=(1, 2, 5), extra=()):
        self.mod(folder, [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in colors] + list(extra))

    def slots(self):
        f = self.mods / 'windowsmash.toml'
        return f.read_text() if f.exists() else ''

    def test_overlap_marks_cards_grid_detail_and_colors(self):
        self.pack()
        self.skin('Mario Rojo', fighter='mario', color=2)
        out = self.page('mario')
        self.assertEqual(out['overlaps'], {'Mario Pack': (0x04, 'Mario Rojo', 1), 'Mario Rojo': (0x04, 'Mario Pack', 0)})
        self.assertTrue(out['rows'][1].startswith(': \\17E o +M'), out['rows'][1])   # (no warning, the overlap's mark, an accordion)
        self.assertTrue(out['rows'][2].startswith(': \\17E o  M'), out['rows'][2])
        self.assertIn('Mario|.MW..M..|0', out['rows'][0])
        self.assertIn('oColor 3 shared with Mario Rojo: the game shows Mario Pack', out['rows'][-2])
        self.assertEqual(out['sums']['Mario'][2], 'o')
        self.assertIn('Mario Pack and Mario Rojo are both in color 3', out['sums']['Mario'][3])
        self.assertIn('oColor 3 shared with Mario Pack: the game shows Mario Pack', self.page('mario', 'd')['rows'][-2])
        rows = self.page('mario', 'r')['rows']   # (its rows: the overlap's mark on color 3's)
        self.assertTrue(rows[2].startswith(': \\25E   | Color 2'), rows[2])
        self.assertTrue(rows[3].startswith(': \\25Eo  | Color 3'), rows[3])

    def test_no_overlap_disabled_or_left_out(self):
        self.pack()
        self.skin('.Mario Rojo', fighter='mario', color=2)
        out = self.page('mario')
        self.assertEqual(out['overlaps'], {})
        self.assertTrue(out['rows'][1].startswith(': \\17E   +M'), out['rows'][1])
        (self.mods / '.Mario Rojo').rename(self.mods / 'Mario Rojo')
        (self.mods / 'windowsmash.toml').write_text('[mod."Mario Pack"]\nmario.c02 = "off"\n')
        self.assertEqual(self.page('mario')['overlaps'], {})

    def test_overlap_with_a_warning_and_another_file(self):
        self.pack(extra=['fighter/mario/param/vl.prc'])   # (more than looks: the warning too)
        self.mod('Mario Rojo', ['fighter/mario/model/body/c02/model.numdlb', 'fighter/mario/param/vl.prc'])
        out = self.page('mario')
        self.assertTrue(out['rows'][1].startswith(': \\17E!o +M'), out['rows'][1])
        self.assertEqual([m.split(':')[4] for m in out['mods']], ['1', '1'])   # (vl.prc: the one file not of the overlap)
        self.assertIn('!1 file also in Mario Rojo', out['rows'][-2])

    def test_move_one_color_to_a_free_one(self):
        self.pack()
        out = self.page('mario', 'rddz')   # its c02's row (color 3), then moved alone
        self.assertEqual((out['moving'], out['slot']), ('2 0', '2 2'))
        self.assertIn('A=place color 3 here\tB=cancel', out['rows'][-2].replace(' | ', '\t'))
        self.assertTrue(out['rows'][3].startswith(': \\25E > | Color 3'), out['rows'][3])
        out = self.page('mario', 'rddz' + 'rrrrr')
        self.assertEqual(out['slot'], '2 7')
        self.assertIn('Mario|.M...M.M|2:7|', out['rows'][0])
        self.assertTrue(out['rows'][3].startswith(': \\25E > | Color 3 | in slot 8'), out['rows'][3])
        out = self.page('mario', 'rddz' + 'rrrrr' + 'a')
        self.assertEqual((out['dialog'], out['moving'], out['slot'].split()[0]), ('0 0', '0 0', '-1'))   # (out of moving)
        self.assertEqual(out['mods'][0].split(':')[3], 'c01,c07,c05')
        self.assertIn('mario.c02 = "c07"', self.slots())
        self.assertNotIn('mario.c01', self.slots())
        self.assertIn('Its color 3 moved to color 8', out['note'])
        self.assertIn('fighter/mario/model/body/c07/model.numdlb', self.load())
        self.assertEqual((out['acc'], out['selrow']), ('2 Mario Pack', '4'))   # (its row, last now: loaded in color 8)
        self.assertTrue(out['rows'][4].startswith(': \\25E   | Color 3 | in slot 8 | On'), out['rows'][4])

    def test_move_one_color_onto_another_of_its_own_swaps(self):
        self.pack()
        out = self.page('mario', 'rddz' + 'rrr' + 'a')   # its c02 to c05, its own: the two swap
        self.assertEqual(out['dialog'], '0 0')
        self.assertEqual(out['mods'][0].split(':')[3], 'c01,c05,c02')
        self.assertIn('mario.c02 = "c05"', self.slots())
        self.assertIn('mario.c05 = "c02"', self.slots())

    def test_move_one_color_back_and_limits(self):
        self.pack()
        out = self.page('mario', 'rddz' + 'rr' + 'b')   # undone: out of moving, on its row
        self.assertEqual((out['moving'], out['mods'][0].split(':')[3]), ('0 0', 'c01,c02,c05'))
        self.assertEqual((out['acc'], out['selrow']), ('2 Mario Pack', '3'))
        self.assertEqual(self.slots(), '')
        out = self.page('mario', 'zdx' + 'ux')   # (moving the pack: up/down and X do nothing)
        self.assertEqual((out['moving'], out['dialog'], out['acc']), ('1 0', '0 0', '-1 -'))
        self.assertEqual(self.slots(), '')
        self.page('mario', 'rdda')   # (a color off does not move)
        out = self.page('mario', 'rddz')
        self.assertEqual(out['moving'], '0 0')
        self.assertEqual(out['note'], '!Its color 3 is off: turn it on first to move it')
        self.mod('Fits', [f'fighter/wiifit/model/body/c{c:02d}/model.numdlb' for c in (0, 2)])
        out = self.page('wiifit', 'rddz' + 'r', TEST_BODY_PARITY='1')   # (its c02 alone: c03 is the other body)
        self.assertEqual(out['slot'], '2 4')

    def test_a_click_on_a_color_moves_the_one_chosen(self):
        self.pack()
        out = self.page('mario', 'rddP7;')   # (its row selected: that color alone)
        self.assertEqual((out['moving'], out['slot']), ('2 0', '2 7'))
        out = self.page('mario', 'rddP7;A0;')
        self.assertEqual(out['mods'][0].split(':')[3], 'c01,c07,c05')
        self.assertEqual(out['acc'], '2 Mario Pack')

    # ---- the accordion (mod-slot-accordion) ----
    def test_accordions_closed_at_first(self):
        self.pack()
        self.skin('Mario Rojo', fighter='mario', color=3)
        out = self.page('mario')
        self.assertTrue(out['rows'][1].startswith(': \\17E   +M') and out['rows'][1].endswith(' | 3'), out['rows'][1])
        self.assertTrue(out['rows'][2].startswith(': \\17E    M') and out['rows'][2].endswith(' | 0'), out['rows'][2])
        self.assertFalse(any('\\25' in r for r in out['rows']))
        self.assertEqual(self.page('mario', 'dr')['acc'], '-1 -')   # (one color: right does nothing)

    def test_open_and_go_through_its_colors(self):
        self.pack()
        out = self.page('mario', 'rd')
        self.assertEqual([r.split(' | ')[1:4] for r in out['rows'][2:5]],
                         [['Color 2', '', 'On'], ['Color 3', '', 'On'], ['Color 6', '', 'On']])
        self.assertEqual((out['acc'], out['selrow']), ('1 Mario Pack', '2'))
        self.assertEqual(out['rows'][-2].split(' | ')[7].split('|')[3], 'Mario - color 2')
        out = self.page('mario', 'rdddd')   # (past its last color: the button)
        self.assertEqual(out['sel'], '(button)')
        out = self.page('mario', 'rdddl')   # (left on a row: closed, its card selected)
        self.assertEqual((out['acc'], out['selrow'], out['sel']), ('-1 -', '1', 'Mario Pack'))
        out = self.page('mario', 'rdu')
        self.assertEqual((out['acc'], out['selrow']), ('-1 Mario Pack', '1'))

    def test_only_one_open(self):
        self.pack()
        self.pack('Mario Z', colors=(0, 7))
        out = self.page('mario', 'r' + 'dddd' + 'r')   # (Mario Z's card, under the pack's three rows)
        self.assertEqual((out['sel'], out['acc']), ('Mario Z', '-1 Mario Z'))
        self.assertEqual(sum('\\25' in r for r in out['rows']), 2)
        self.assertTrue(out['rows'][1].startswith(': \\17E   +M'), out['rows'][1])

    def test_off_notes_with_and_without_shared_files(self):
        self.pack()
        self.assertEqual(self.page('mario', 'rda')['note'], 'Its color 2 off - at the next Play')
        (self.mods / 'windowsmash.toml').unlink()
        self.pack('Mario Pack', extra=['fighter/mario/param/vl.prc'])
        self.assertIn("its shared Mario files (no color) stop loading too, in all its colors", self.page('mario', 'rda')['note'])
        out = self.page('mario', 'rdda' + 'da')   # (the last one on: not off)
        self.assertIn('its only color on: disable the mod instead', out['note'])
        self.assertTrue(out['rows'][4].startswith(': \\25E   | Color 6'), out['rows'][4])

    def test_clicks_on_rows_and_the_pack(self):
        self.pack()
        out = self.page('mario', 'k1,0;')   # (its card, selected already: opened)
        self.assertEqual(out['acc'], '-1 Mario Pack')
        self.assertEqual(self.page('mario', 'k1,0;k1,0;')['acc'], '-1 -')   # (again: closed)
        out = self.page('mario', 'rk3,0;')   # (a row: selected)
        self.assertEqual((out['acc'], out['selrow']), ('2 Mario Pack', '3'))
        out = self.page('mario', 'rk3,0;k3,1;')   # (its tag: off)
        self.assertIn('mario.c02 = "off"', self.slots())
        self.assertIn('Its color 3 off', out['note'])
        out = self.page('mario', 'k1,1;')   # (the card's tag: the mod disabled, as before)
        self.assertTrue((self.mods / '.Mario Pack').is_dir())

    def test_placing_on_a_pack_asks(self):
        self.pack(extra=['fighter/mario/param/vl.prc'])
        self.skin('Mario Rojo', fighter='mario', color=3)
        out = self.page('mario', 'dzl')   # Rojo to c02, Pack's
        self.assertIn('oMario Pack loads in color 3: placing it here asks what to do with it', out['rows'][-2])
        out = self.page('mario', 'dzla')
        self.assertEqual(out['dialog'], '4 0')
        q = out['question']
        self.assertTrue(q.startswith('\\01Color 3 is taken | Mario Pack already loads in color 3, where you are placing Mario Rojo.'), q)
        self.assertIn("Leaving a color out also stops Mario Pack's shared Mario files (no color) from loading", q)
        self.assertIn("| Leave out Mario Pack's color 3|Swap: Mario Pack to color 4|Place anyway (both there)|Cancel", q)

    def test_placing_leaves_the_others_color_out(self):
        self.pack()
        self.skin('Mario Rojo', fighter='mario', color=3)
        out = self.page('mario', 'dzla' + 'a')
        self.assertEqual((out['dialog'], out['moving']), ('0 0', '0 0'))
        self.assertIn('[mod."Mario Pack"]\nmario.c02 = "off"', self.slots())
        self.assertIn('[mod."Mario Rojo"]\nmario.c03 = "c02"', self.slots())
        self.assertEqual(out['overlaps'], {})
        self.assertIn("Moved to color 3, Mario Pack's color 3 left out", out['note'])

    def test_placing_swaps_anyway_or_cancels(self):
        self.pack()
        self.skin('Mario Rojo', fighter='mario', color=3)
        out = self.page('mario', 'dzla' + 'da')   # Swap: Pack's c02 to c03
        self.assertIn('[mod."Mario Pack"]\nmario.c02 = "c03"', self.slots())
        self.assertEqual(out['overlaps'], {})
        (self.mods / 'windowsmash.toml').unlink()
        out = self.page('mario', 'dzla' + 'dda')   # Place anyway
        self.assertEqual(set(out['overlaps']), {'Mario Pack', 'Mario Rojo'})
        self.assertNotIn('Mario Pack', self.slots())
        (self.mods / 'windowsmash.toml').unlink()
        for script in ('dzla' + 'ddda', 'dzla' + 'b'):   # Cancel: nothing written, still moving there
            out = self.page('mario', script)
            self.assertEqual((out['dialog'], out['moving'], self.slots()), ('0 0', '1 -1', ''))
            self.assertEqual(out['note'], 'Not moved')

    def test_placing_on_a_single_color_offers_disable(self):
        self.skin('A Frieren')
        self.skin('B Other', color=6)
        self.page('palutena', 'zrrra' + 'a')
        self.assertTrue((self.mods / '.B Other').is_dir())
        self.assertIn('palutena.c03 = "c06"', self.slots())

    def test_placing_over_several_asks_each_and_cancel_keeps_the_first(self):
        self.pack()
        self.skin('Mario Rojo', fighter='mario', color=3)
        self.skin('Mario Verde', fighter='mario', color=6)
        out = self.page('mario', 'zra')   # the pack to c02, c03, c06: Rojo first
        self.assertIn('Mario Rojo already loads in color 4', out['question'])
        out = self.page('mario', 'zra' + 'a' + 'b')   # Rojo disabled (its only color); then Verde's question: cancelled
        self.assertTrue((self.mods / '.Mario Rojo').is_dir())
        self.assertNotIn('Mario Pack', self.slots())
        self.assertEqual(out['note'], 'Not moved - what was chosen for the others stays')
        out = self.page('mario', 'zra')   # (Rojo off now: Verde is the one asked about)
        self.assertIn('Mario Verde already loads in color 7', out['question'])

    # ---- the colors row's transitions (mod-slot-overlap-and-split D9) ----
    @staticmethod
    def anim(row):
        """The colors row's transitions: (ghost mask, {target: (x, lift, dim, flash)}), None when there are none"""
        if '|~' not in row:
            return None
        ghost, *boxes = row.split('|~', 1)[1].split()
        got = {}
        for b in boxes:
            t, x, lift, dim, flash = b.split(',')
            got[int(t)] = (float(x), float(lift), float(dim), float(flash))
        return int(ghost, 16), got

    def test_moving_a_color_lifts_it_and_dims_the_others(self):
        self.pack()
        self.assertIsNone(self.anim(self.page('mario', 'rdd')['rows'][0]))   # (nothing moves yet)
        ghost, boxes = self.anim(self.page('mario', 'rddz' + 't60;')['rows'][0])
        self.assertEqual((ghost, boxes[2][1], boxes[1][2]), (0, 0.5, 0.5))   # (half way up)
        ghost, boxes = self.anim(self.page('mario', 'rddz' + 't120;')['rows'][0])
        self.assertEqual(boxes, {1: (1, 0, 1, 0), 2: (2, 1, 0, 0), 5: (5, 0, 1, 0)})
        self.assertIsNone(self.anim(self.page('mario', 'rddz' + 't120;' + 'b' + 't120;')['rows'][0]))   # (out of moving: down)

    def test_a_box_slides_without_jumping(self):
        self.pack()
        _, boxes = self.anim(self.page('mario', 'rddz' + 't120;' + 'r')['rows'][0])
        self.assertEqual(boxes[3][0], 2)   # (it starts where it was seen)
        ghost, boxes = self.anim(self.page('mario', 'rddz' + 't120;' + 'r' + 't60;')['rows'][0])
        self.assertTrue(2.5 < boxes[3][0] < 3, boxes)   # (ease-out: past half way at half the time)
        self.assertEqual(ghost, 0x04)   # (where it loads now: its outline)
        half = boxes[3][0]
        _, boxes = self.anim(self.page('mario', 'rddz' + 't120;' + 'r' + 't60;' + 'r')['rows'][0])
        self.assertEqual(boxes[4][0], half)   # (another press: on from there, no jump)
        _, boxes = self.anim(self.page('mario', 'rddz' + 't120;' + 'r' + 't60;' + 'r' + 't120;')['rows'][0])
        self.assertEqual(boxes[4][0], 4)

    def test_fast_presses_end_at_the_last_one(self):
        self.pack()
        _, boxes = self.anim(self.page('mario', 'rddz' + 't120;' + 'rrr' + 't120;')['rows'][0])
        self.assertEqual((boxes[5][0], boxes[2][0]), (5, 2))   # (onto its own c05: that one slides to 3)

    def test_all_of_them_slide_together(self):
        self.pack()
        ghost, boxes = self.anim(self.page('mario', 'zr')['rows'][0])
        self.assertEqual(sorted((t, b[0]) for t, b in boxes.items()), [(2, 1), (3, 2), (6, 5)])
        self.assertEqual(ghost, 0x22)   # (colors 2 and 6 left: their outline)
        _, boxes = self.anim(self.page('mario', 'zr' + 't120;')['rows'][0])
        self.assertEqual(sorted((t, b[0]) for t, b in boxes.items()), [(2, 2), (3, 3), (6, 6)])

    def test_it_lands_with_a_flash_and_cancel_does_not(self):
        self.pack()
        slots = self.mods / 'windowsmash.toml'

        def placed(then=''):   # (from where it was each time: the move written by the last one undone)
            out = self.page('mario', 'rddz' + 'rrrrr' + 't120;' + 'a' + then)
            slots.unlink()
            return self.anim(out['rows'][0])
        _, boxes = placed()
        self.assertEqual((boxes[7][3], boxes[1][3]), (1, 0))   # (the color placed flashes)
        self.assertEqual(placed('t125;')[1][7][3], 0.5)
        self.assertIsNone(placed('t250;'))
        self.skin('Mario Rojo', fighter='mario', color=3)
        out = self.page('mario', 'dzl' + 't120;' + 'a' + 'b')   # (the question, cancelled)
        _, boxes = self.anim(out['rows'][0])
        self.assertEqual([b[3] for b in boxes.values()], [0])

    # ---- each color whole (mod-self-contained-colors) ----
    def game(self, files):
        """The game's files (mod_game_file_hook): {path: bytes}"""
        self.game_dir = self.mods.parent / 'game'
        for p, b in files.items():
            f = self.game_dir / p
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(b)

    def ui_game(self, fighter, kinds=(0, 1, 2, 3, 4, 6), colors=range(8), only_00=(7,)):
        """The game's portraits and icons: kinds per color, only_00 only in _00 (chara_7)"""
        files = {f'ui/replace/chara/chara_{k}/chara_{k}_{fighter}_{c:02d}.bntx': b'u' for k in kinds for c in colors}
        files.update({f'ui/replace/chara/chara_{k}/chara_{k}_{fighter}_00.bntx': b'u' for k in only_00})
        return files

    def plans(self):
        d = self.mods.parent / 'cache' / 'mods' / 'colors'
        return {p.parent.name: p.read_text() for p in d.glob('*/plan.txt')} if d.is_dir() else {}

    def primo(self):
        self.mod('el primo', [f'fighter/gaogaen/model/{part}/c00/{part}.numdlb' for part in ('championbelt', 'rope')] +
                 [f'fighter/gaogaen/model/body/c{c:02d}/model.numdlb' for c in (5, 6)] +
                 [f'ui/replace/chara/chara_3/chara_3_gaogaen_{c:02d}.bntx' for c in (5, 6)])

    def test_occupied_colors_and_their_dependencies(self):
        self.game(self.ui_game('gaogaen') | self.ui_game('ganon'))
        self.primo()   # accessories in c00: not a color of its
        self.mod('BigSmoke', ['boss/ganonboss/model/body/c00/model.numdlb'] + [f'fighter/ganon/model/body/c{c:02d}/model.numdlb' for c in (2, 3)])
        self.mod('Robotnik', ['ui/replace/chara/chara_7/chara_7_ganon_00.bntx', 'fighter/ganon/model/body/c06/model.numdlb',
                              'ui/replace/chara/chara_3/chara_3_ganon_06.bntx'])
        self.mod('Voice only', ['sound/bank/fighter_voice/vc_mario_c03.nus3audio', 'sound/bank/fighter_voice/vc_mario_c03.nus3bank'])
        self.mod('Zangief', [f'fighter/gaogaen/model/body/c{c:02d}/model.numdlb' for c in range(8)])
        colors = {m.split(':')[0]: m.split(':')[3] for m in self.run_menu()['mods']}
        self.assertEqual(colors, {'BigSmoke': 'c02,c03', 'Robotnik': 'c06', 'Voice only': 'c03', 'el primo': 'c05,c06',
                                  'Zangief': ','.join(f'c{c:02d}' for c in range(8))})
        self.skin('A Rojo', fighter='gaogaen', color=0)   # (color 1: the primo's accessories are not a skin there)
        out = self.page('gaogaen', 'dr')
        self.assertEqual(out['overlaps']['el primo'][0], 0x60)   # (Zangief's colors 6 and 7: not A Rojo's 1)
        self.assertEqual(out['overlaps']['A Rojo'], (0x01, 'Zangief', 1))
        self.assertEqual(sum('\\25' in r for r in out['rows']), 2)   # (its two skins in its accordion)
        self.game_dir = None   # (without the game: every portrait a color's, as before)
        colors = {m.split(':')[0]: m.split(':')[3] for m in self.run_menu()['mods']}
        self.assertEqual(colors['Robotnik'], 'c00,c06')

    def test_a_setting_of_a_color_with_no_skin_is_ignored(self):
        self.game(self.ui_game('gaogaen'))
        self.primo()
        (self.mods / 'windowsmash.toml').write_text('[mod."el primo"]\ngaogaen.c00 = "off"\n')
        got = self.load()
        self.assertIn('fighter/gaogaen/model/championbelt/c05/championbelt.numdlb', got)   # (not "off": its accessories still go)

    def zangief(self):
        """A pack whose c00 is whole and the other colors bring what changes (a model.numdlb)"""
        body = 'fighter/mario/model/body/c{:02d}/'
        vc = 'sound/bank/fighter_voice/vc_mario_c{:02d}.'
        self.mod('Zangief', [body.format(0) + f for f in ('model.numdlb', 'model.numshb', 'model.numatb', 'alp_x_col.nutexb')] +
                 [vc.format(0) + 'nus3audio', vc.format(0) + 'nus3bank'] + [body.format(c) + 'model.numdlb' for c in (1, 2)])
        game = {}
        for c in range(8):
            game[body.format(c) + 'model.numshb'] = b'mesh'       # (shared by every color)
            game[body.format(c) + 'model.numatb'] = b'materials'
            game[body.format(c) + 'alp_x_col.nutexb'] = b'tex%d' % c   # (each color's own)
            game[vc.format(c) + 'nus3audio'] = b'voice'
            game[vc.format(c) + 'nus3bank'] = b'bank' if c != 2 else b'bank2'   # (color 3's bank its own: neither half)
        self.game(game)

    def test_each_color_gets_what_the_game_shares(self):
        self.zangief()
        got = self.load()
        for c in (1, 2):
            self.assertEqual(got.get(f'fighter/mario/model/body/c{c:02d}/model.numshb'), 'Zangief')
            self.assertEqual(got.get(f'fighter/mario/model/body/c{c:02d}/model.numatb'), 'Zangief')
            self.assertNotIn(f'fighter/mario/model/body/c{c:02d}/alp_x_col.nutexb', got)   # (the game's differs there)
        self.assertIn('sound/bank/fighter_voice/vc_mario_c01.nus3audio', got)
        self.assertIn('sound/bank/fighter_voice/vc_mario_c01.nus3bank', got)
        self.assertNotIn('sound/bank/fighter_voice/vc_mario_c02.nus3audio', got)   # (a half alone: not given)
        self.assertNotIn('sound/bank/fighter_voice/vc_mario_c02.nus3bank', got)
        plan, = self.plans().values()
        self.assertIn('# reference c00', plan)
        self.assertIn('c01\tfighter/mario/model/body/c01/model.numshb\tfighter/mario/model/body/c00/model.numshb\tshared', plan)

    def test_turning_off_or_moving_a_color_keeps_what_it_got(self):
        self.zangief()
        before = sorted((p, p.stat().st_mtime_ns) for p in (self.mods / 'Zangief').rglob('*'))
        got = self.load('Zangief', 0, 1)   # (its reference off)
        self.assertNotIn('fighter/mario/model/body/c00/model.numshb', got)
        self.assertEqual(got.get('fighter/mario/model/body/c01/model.numshb'), 'Zangief')
        (self.mods / 'windowsmash.toml').write_text('[mod."Zangief"]\nmario.c00 = "off"\nmario.c01 = "c05"\n')
        got = self.load()
        self.assertIn('fighter/mario/model/body/c05/model.numshb', got)   # (moved with its color)
        self.assertNotIn('fighter/mario/model/body/c01/model.numshb', got)
        self.assertEqual(sorted((p, p.stat().st_mtime_ns) for p in (self.mods / 'Zangief').rglob('*')), before)   # (the mod untouched)

    def test_dependencies_go_with_the_skins(self):
        self.game(self.ui_game('gaogaen') | self.ui_game('ganon'))
        self.primo()
        self.mod('BigSmoke', ['boss/ganonboss/model/body/c00/model.numdlb'] + [f'fighter/ganon/model/body/c{c:02d}/model.numdlb' for c in (2, 3)])
        got = self.load()
        for c in (5, 6):
            self.assertIn(f'fighter/gaogaen/model/championbelt/c{c:02d}/championbelt.numdlb', got)
        self.assertNotIn('fighter/gaogaen/model/championbelt/c00/championbelt.numdlb', got)
        self.assertIn('boss/ganonboss/model/body/c02/model.numdlb', got)
        self.assertIn('boss/ganonboss/model/body/c03/model.numdlb', got)
        self.assertNotIn('boss/ganonboss/model/body/c00/model.numdlb', got)
        (self.mods / 'windowsmash.toml').write_text('[mod."el primo"]\ngaogaen.c05 = "c07"\n')
        got = self.load()
        self.assertIn('fighter/gaogaen/model/championbelt/c07/championbelt.numdlb', got)
        self.assertNotIn('fighter/gaogaen/model/championbelt/c05/championbelt.numdlb', got)

    def test_portraits_only_in_00_stay_there(self):
        self.game(self.ui_game('ganon'))
        self.mod('Robotnik', ['ui/replace/chara/chara_7/chara_7_ganon_00.bntx', 'fighter/ganon/model/body/c06/model.numdlb'])
        got = self.load()
        self.assertIn('ui/replace/chara/chara_7/chara_7_ganon_00.bntx', got)
        self.assertNotIn('ui/replace/chara/chara_7/chara_7_ganon_06.bntx', got)

    def test_plans_of_mods_gone_are_removed(self):
        self.zangief()
        self.load()
        self.assertEqual(len(self.plans()), 1)
        (self.mods / 'Zangief' / 'fighter/mario/model/body/c02/model.numdlb').write_bytes(b'changed!')   # (another hash: made again)
        self.load()
        self.assertEqual(len(self.plans()), 1)
        import shutil
        self.skin('Another')   # (a folder with mods: read, so what is not any mod's goes)
        shutil.rmtree(self.mods / 'Zangief')
        self.load()
        self.assertEqual(self.plans(), {})

    def test_the_detail_says_what_its_colors_get(self):
        self.zangief()
        out = self.page('mario')
        self.assertIn('-Each color loads whole: 4 files of its color 1 go with its other colors', out['rows'][-2])
        out = self.page('mario', 'r')
        self.assertEqual(out['rows'][3].split(' | ')[1:3], ['Color 2', 'gets 4 files'])   # (numshb, numatb, the voice's two)
        self.assertEqual(out['rows'][4].split(' | ')[1:3], ['Color 3', 'gets 2 files'])
        self.game(self.ui_game('gaogaen'))
        self.primo()
        detail = self.page('gaogaen')['rows'][-2]
        self.assertRegex(detail, r'-Its (championbelt, rope|rope, championbelt) \(color 1\) go with each of its colors')

    def test_the_detail_says_the_name_of_its_color(self):
        """mod-per-slot-names: a whole msg_name.msbt names only the color its skin loads in, moved with it"""
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from test_mod_names import FIGHTERS, chara_db, game_names, msbt
        self.game({'ui/message/msg_name+us_en.msbt': msbt(game_names()), 'ui/param/database/ui_chara_db.prc': chara_db(FIGHTERS)})
        self.skin('Robotnik', fighter='ganon', color=6)
        names = dict(game_names())
        names['nam_chr1_00_ganon'] = 'Dr. Eggman'
        p = self.mods / 'Robotnik' / 'ui/message/msg_name.msbt'
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(msbt(list(names.items())))
        self.assertIn('-Named "Dr. Eggman" in color 7', self.page('ganon')['rows'][-2])
        (self.mods / 'windowsmash.toml').write_text('[mod."Robotnik"]\nganon.c06 = "c02"\n')
        detail = self.page('ganon')['rows'][-2]
        self.assertIn('-Named "Dr. Eggman" in color 3', detail)
        self.assertNotIn('in color 7', detail)

    def names_game(self):
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from test_mod_names import FIGHTERS, chara_db, game_names, msbt
        self.game({'ui/message/msg_name+us_en.msbt': msbt(game_names()), 'ui/param/database/ui_chara_db.prc': chara_db(FIGHTERS)})
        return msbt, game_names

    def test_a_skin_of_one_color_is_named_with_r(self):
        """mod-per-slot-names: R names its color (over the name its files give it), empty gives its own back"""
        msbt, game_names = self.names_game()
        self.skin('Big Smoke', fighter='ganon', color=2)
        names = dict(game_names())
        names['nam_chr1_00_ganon'] = 'Big Smoke'
        p = self.mods / 'Big Smoke' / 'ui/message/msg_name.msbt'
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(msbt(list(names.items())))
        out = self.page('ganon', 'cR;')
        self.assertEqual(out['dialog'], '7 1')
        self.assertIn('Name of color 3 | Name: Big Smoke_', out['question'])
        self.assertIn('Empty: "Big Smoke", the name Big Smoke gives it.', out['question'])
        self.assertIn('RS=Name it', out['rows'][-2])
        out = self.page('ganon', 'cR;' + 'e' * 5 + 'cWalker;a')
        self.assertEqual(out['note'], 'Its color 3 named "Big Walker" - at the next Play')
        self.assertIn('ganon.c02.name = "Big Walker"', (self.mods / 'windowsmash.toml').read_text())
        self.assertIn('-Named "Big Walker" in color 3 (your name)', out['rows'][-2])
        out = self.page('ganon', 'cR;cX;b')   # (B: as it was)
        self.assertIn('-Named "Big Walker" in color 3 (your name)', out['rows'][-2])
        out = self.page('ganon', 'cR;' + 'x' * 10 + 'a')   # (Del, a character each: all of it - its own name again)
        self.assertEqual(out['note'], 'Its color 3 with its own name again - at the next Play')
        self.assertFalse((self.mods / 'windowsmash.toml').exists())
        self.assertIn('-Named "Big Smoke" in color 3', out['rows'][-2])

    def test_a_color_is_named_with_the_pads_keyboard(self):
        """R3 opens it; the D-pad chooses a key, A presses it, the west button erases, the north one a space, Start saves"""
        self.names_game()
        self.skin('Plain', fighter='ness', color=2)
        out = self.page('ness', 'n')
        self.assertEqual(out['dialog'], '7 1')
        self.assertEqual(out['keyboard'], '43 1|2|3|4|5|6|7|8|9|0/Q|W|E|R|T|Y|U|I|O|P/A|S|D|F|G|H|J|K|L|\'/Z|X|C|V|B|N|M|-|.|&/abc|Space|Erase|Save')
        out = self.page('ness', 'n' + 'u' + 'l' * 5 + 'a')   # (Save, up: & - five to the left: B, in capitals)
        self.assertIn('Name: B_', out['question'])
        self.assertTrue(out['keyboard'].startswith('34 1|2|3|4|5|6|7|8|9|0/q|w|'), out['keyboard'])   # (then small letters)
        out = self.page('ness', 'n' + 'u' + 'l' * 5 + 'a' + 'ra' + 'u' * 2 + 'a')   # (n; up twice: y)
        self.assertIn('Name: Bny_', out['question'])
        out = self.page('ness', 'n' + 'u' + 'l' * 5 + 'a' + 'ra' + 'x' + 'y' + 'Q11;' + 'Q41;' + 'o')   # (erase, space, W, space, Start)
        self.assertEqual(out['dialog'], '0 0')
        self.assertIn('ness.c02.name = "B W"', (self.mods / 'windowsmash.toml').read_text())
        self.assertEqual(out['note'], 'Its color 3 named "B W" - at the next Play')
        out = self.page('ness', 'n' + 'd' + 'l' * 3 + 'a')   # (Save, down: around to 1 2 3 ... 0; left 3 times: 7)
        self.assertIn('Name: B W7_', out['question'])
        self.assertTrue(self.page('ness', 'nQ40;')['keyboard'].startswith('40 1|2|3|4|5|6|7|8|9|0/Q|W|'))   # (Shift)
        self.assertEqual(self.page('ness', 'ncxyz;b')['note'], '')   # (B: nothing saved)
        self.assertIn('ness.c02.name = "B W"', (self.mods / 'windowsmash.toml').read_text())

    def test_a_packs_color_is_named_from_its_row(self):
        self.names_game()
        self.mod('Pack', [f'fighter/ness/model/body/c{c:02d}/model.numdlb' for c in (1, 5)])
        out = self.page('ness', 'cR;')
        self.assertEqual(out['dialog'], '0 0')
        self.assertEqual(out['note'], '!Choose one of its colors (Right) to name it')
        out = self.page('ness', 'rd' + 'cR;')   # (its colors shown, the first one's row)
        self.assertEqual(out['dialog'], '7 1')
        self.assertIn('Name of color 2 | Name: _', out['question'])
        self.assertIn("Empty: the game's name.", out['question'])
        out = self.page('ness', 'rd' + 'A3;' + 'cPan Daness;a')   # (its row's 4th action: Name this color)
        self.assertEqual(out['note'], 'Its color 2 named "Pan Daness" - at the next Play')
        self.assertIn('ness.c01.name = "Pan Daness"', (self.mods / 'windowsmash.toml').read_text())
        self.assertIn('-Named "Pan Daness" in color 2 (your name)', out['rows'][-2])
        self.assertTrue(any('Color 2 | "Pan Daness"' in r for r in out['rows']), out['rows'])
        out = self.page('ness', 'rdz' + 'r' * 2 + 'a')   # (moved alone to color 4: the name with it)
        self.assertIn('-Named "Pan Daness" in color 4 (your name)', out['rows'][-2])

    def test_a_color_off_shows_the_icon_of_the_one_there_now(self):
        self.mod('A Pack', [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in (5, 6)] +
                 [f'ui/replace/chara/chara_2/chara_2_mario_{c:02d}.bntx' for c in (5, 6)])
        self.mod('Z Pack', [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in (0, 1)] +
                 [f'ui/replace/chara/chara_2/chara_2_mario_{c:02d}.bntx' for c in (0, 1)])
        (self.mods / 'windowsmash.toml').write_text('[mod."A Pack"]\nmario.c06 = "off"\n\n[mod."Z Pack"]\nmario.c00 = "c06"\n')
        icons = self.page('mario')['rows'][0].split('|')[4:12]
        self.assertTrue(icons[6].endswith('/Z Pack/ui/replace/chara/chara_2/chara_2_mario_00.bntx'), icons[6])   # (A's off: Z's there)
        self.assertTrue(icons[5].endswith('/A Pack/ui/replace/chara/chara_2/chara_2_mario_05.bntx'), icons[5])

    def test_moved_color_over_off_color_shows_right_preview(self):
        # Multi-slot mod with c01 off and c05 moved into c01: top bar icon, card preview, and
        # accordion row preview must show c05's portrait (not the disabled c01's portrait).
        self.mod('Multi', [f'fighter/mario/model/body/c{c:02d}/model.numdlb' for c in (1, 5)] +
                 [f'ui/replace/chara/chara_2/chara_2_mario_{c:02d}.bntx' for c in (1, 5)] +
                 [f'ui/replace/chara/chara_3/chara_3_mario_{c:02d}.bntx' for c in (1, 5)])
        (self.mods / 'windowsmash.toml').write_text('[mod."Multi"]\nmario.c01 = "off"\nmario.c05 = "c01"\n')
        out = self.page('mario')
        icons = out['rows'][0].split('|')[4:12]
        self.assertTrue(icons[1].endswith('/Multi/ui/replace/chara/chara_2/chara_2_mario_05.bntx'), icons[1])
        detail_preview = out['rows'][-2].split(' | ')[7]
        self.assertIn('/Multi/ui/replace/chara/chara_3/chara_3_mario_05.bntx', detail_preview)
        # Opening accordion: row for c01 (off) shows c01's own portrait, row for c05 (moved to c01) shows c05's
        out_r1 = self.page('mario', 'rd')
        out_r2 = self.page('mario', 'rdd')
        previews = {out_r1['acc'].split()[0]: out_r1['rows'][-2].split(' | ')[7],
                    out_r2['acc'].split()[0]: out_r2['rows'][-2].split(' | ')[7]}
        self.assertIn('/Multi/ui/replace/chara/chara_3/chara_3_mario_01.bntx', previews['1'])
        self.assertIn('/Multi/ui/replace/chara/chara_3/chara_3_mario_05.bntx', previews['5'])

if __name__ == '__main__':
    unittest.main()
