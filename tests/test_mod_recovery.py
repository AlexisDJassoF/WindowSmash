"""The recovery from a mod that breaks the game (runtime/mod_recovery.c; openspec mod-support,
mod-recovery): tests/mod_recovery_test.c plays sessions over a cache folder, one process each - begun,
running, closed, crashed, frozen - and the next one reads what was left. The menu's question
(runtime/mod_menu.c) through tests/mod_menu_test.c."""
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
LINK = 'fighter/link/model/body/c05/model.numshb'


@unittest.skipUnless(sys.platform.startswith('linux') and CC and (DXVK_INCLUDE / 'directx').is_dir(),
                     'Linux, a C compiler and the Linux toolchain\'s DXVK headers')
class RecoveryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-recovery-test-')
        t = Path(cls.temp.name)
        flags = ['-O1', '-w', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/linux/include'),
                 '-I', str(DXVK_INCLUDE / 'windows'), '-I', str(DXVK_INCLUDE / 'directx')]
        mods = [str(ROOT / 'runtime' / f) for f in ('mod_scan.c', 'mod_names.c', 'mod_normalize.c', 'mod_roster.c', 'mod_recovery.c', 'mod_cache.c', 'mod_fetch.c', 'mod_sync.c',
                                                     'mod_zip.c', 'mod_manifest.c', 'mod_sha256.c', 'mod_profile.c')]
        for exe, main, extra in (('rec', 'tests/mod_recovery_test.c', ['runtime/mod_recovery.c', 'runtime/mod_scan.c', 'runtime/mod_names.c', 'runtime/mod_normalize.c']),
                                 ('menu', 'tests/mod_menu_test.c', None)):
            srcs = [str(ROOT / f) for f in extra] if extra else [str(ROOT / 'runtime/mod_menu.c'), *mods]
            r = subprocess.run([CC, *flags, '-pthread', str(ROOT / main), *srcs, '-lm', '-o', str(t / exe)], capture_output=True, text=True)
            if r.returncode:
                raise AssertionError(f'compiling {main} failed:\n{r.stdout}{r.stderr}')
        cls.rec_exe, cls.menu_exe = t / 'rec', t / 'menu'

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-recovery-run-')
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.cache = self.root / 'cache' / 'mods'
        self.cache.mkdir(parents=True)
        self.mods = self.root / 'mods'

    def session(self, *steps):
        """One process's session: {key: value} of what it printed"""
        r = subprocess.run([str(self.rec_exe), str(self.cache), *steps], capture_output=True, text=True, timeout=30)
        out = {}
        for line in r.stdout.splitlines():
            for kv in line.split(' '):
                k, _, v = kv.partition('=')
                out[k] = v
        return out

    def last(self):
        return self.session('read')

    def test_good_start_and_normal_close(self):
        self.session('begin', 'A:1,B:2')
        self.assertEqual((self.cache / 'session.txt').read_text().splitlines()[0], 'state = starting')
        self.session('begin', 'A:1,B:2', 'running', 'end')
        self.assertFalse((self.cache / 'session.txt').exists())
        self.assertEqual(self.session('good')['good'], 'A,B')
        self.assertEqual(self.last()['failed'], '0')

    def test_without_mods_nothing_is_written(self):
        self.assertEqual(self.session('begin', '')['begin'], '0')
        self.assertFalse((self.cache / 'session.txt').exists())

    def test_did_not_start(self):
        self.session('begin', 'A:1')   # (the process ends without a word: killed, or closed while loading)
        got = self.last()
        self.assertEqual((got['failed'], got['running']), ('1', '0'))
        self.assertFalse((self.cache / 'session.txt').exists())   # (read once: the next start sees nothing)
        self.assertEqual(self.last()['failed'], '0')

    def test_crash_loading_a_fight_names_the_mod_and_color(self):
        self.session('begin', 'A:1,LinkOscuro:2', 'running', 'file', 'A', 'fighter/mario/model/body/c00/a', 'file', 'LinkOscuro', LINK, 'crash')
        got = self.last()
        self.assertEqual((got['failed'], got['running'], got['suspect'], got['path']), ('2', '1', 'LinkOscuro', LINK))
        self.session('begin', 'A:1', 'fatal')
        self.assertEqual(self.last()['failed'], '3')

    def test_no_file_read(self):
        self.session('begin', 'A:1', 'running', 'end')   # (A worked)
        self.session('begin', 'A:1', 'crash')
        got = self.last()
        self.assertEqual((got['suspect'], got['suspect_new'], got['new']), ('', '0', ''))   # (probably not the mods)
        self.session('begin', 'A:1,C:3', 'crash')
        got = self.last()
        self.assertEqual((got['suspect'], got['suspect_new'], got['new']), ('C', '1', 'C'))   # (the new one)
        self.session('begin', 'A:2,C:3,D:4', 'crash')   # (A changed, C and D new)
        got = self.last()
        self.assertEqual((got['suspect'], got['suspect_new'], got['new']), ('', '1', 'A,C,D'))

    def test_started_means_the_menus_loaded(self):
        # frames alone are not enough: a loading screen makes frames too ("Scott Pilgrim (Complete)": 19
        # textures for minutes); a start that works has hundreds
        out = self.session('begin', 'A:1', 'frames', '20', '19', 'frames', '60', '19')
        self.assertEqual(out['progress'], '0')
        self.assertEqual(self.last()['failed'], '1')   # (not "running": killed then is "did not start")
        out = self.session('begin', 'A:1', 'frames', '20', '450', 'end')
        self.assertEqual(out['progress'], '1')
        self.assertEqual(self.session('good')['good'], 'A')
        self.assertEqual(self.last()['failed'], '0')

    def test_stuck_on_the_loading_screen_then_closed(self):
        scott = 'sound/bank/narration/vc_narration_characall.nus3bank'
        out = self.session('begin', 'Clark:1,Scott:2', 'file', 'Scott', scott, 'frames', '90', '19', 'end')
        self.assertEqual(out['progress'], '2')
        self.assertEqual((self.cache / 'session.txt').read_text().splitlines()[0], 'state = stuck')   # (a normal close kept it)
        got = self.last()
        self.assertEqual((got['failed'], got['running'], got['suspect'], got['path']), ('5', '0', 'Scott', scott))
        self.assertNotIn('Scott', self.session('good').get('good', ''))   # (never "these mods work")

    # ---- a battle's load that never ends (openspec mod-room-consistency) ---------------------------
    def battle(self, *steps):
        """([battle=... each], reads=... or None) of one session"""
        r = subprocess.run([str(self.rec_exe), str(self.cache), *steps], capture_output=True, text=True, timeout=30)
        lines = r.stdout.splitlines()
        reads = next((l[6:] for l in lines if l.startswith('reads=')), None)
        return [int(l[7:]) for l in lines if l.startswith('battle=')], reads

    MIDNA = ('file', 'Skull Kid', 'fighter/lucas/model/body/c06/model.numdlb', 'file', 'Midna', 'fighter/lucas/model/body/c04/model.numdlb',
             'file', 'Midna', 'sound/bank/fighter_voice/vc_lucas_c04.nus3audio')

    def test_a_battle_that_never_loads_is_told_once(self):
        # (Martin's log: Lucas's models read, then frames and no compute launch for minutes)
        got, reads = self.battle('begin', 'Midna:1,Skull Kid:2', 'running', 'battle', '100', '1510804', *self.MIDNA,
                                 'battle', '101', '1510804', 'battle', '160', '1510804', 'battle', '161', '1510804', 'battle', '230', '1510804')
        self.assertEqual(got, [0, 0, 0, 1, 0])   # (armed at 101: 59 s nothing, 60 s told, then not again)
        self.assertEqual(reads, 'Skull Kid: fighter/lucas/model/body/c06/model.numdlb; Midna: fighter/lucas/model/body/c04/model.numdlb; '
                                'Midna: sound/bank/fighter_voice/vc_lucas_c04.nus3audio')
        self.assertEqual(self.last()['failed'], '1')   # (only told: the session file as it was, not a failure of its own)

    def test_a_battle_that_starts_is_not_told(self):
        got, _ = self.battle('begin', 'Midna:1', 'running', *self.MIDNA, 'battle', '100', '5', 'battle', '101', '1600',
                             'battle', '200', '1600', 'battle', '300', '1600')   # (a battle: some 1500 launches a second; then menus)
        self.assertEqual(got, [0, 0, 0, 0])

    def test_a_slow_loading_screen_still_tells_it(self):
        # (Kit Bodega on Samus c00 with the fix of 2.4: 56 launches, then 285 over half a minute of loading)
        steps = ['battle', '55', '0', 'file', 'Kit Bodega', 'fighter/samus/model/body/c00/model.numdlb']
        steps += [x for t, c in zip(range(56, 86, 2), range(19, 286, 19)) for x in ('battle', str(t), str(c))]
        got, _ = self.battle('begin', 'Kit Bodega:1', 'running', *steps, 'battle', '143', '285', 'battle', '144', '285')   # (the last launch at 84: told 60 s on)
        self.assertEqual(got[-2:], [0, 1])
        self.assertEqual(sum(got), 1)

    def test_the_loading_screens_launches_still_tell_it(self):
        # (Samus Kit Bodega's log: 285 launches while loading, then none for good)
        got, reads = self.battle('begin', 'Kit Bodega:1', 'running', 'battle', '70', '0',
                                 'file', 'Kit Bodega', 'fighter/samus/model/gun/c00/model.nusktb', 'battle', '71', '0',
                                 'battle', '72', '120', 'battle', '73', '285', 'battle', '120', '285', 'battle', '133', '285')
        self.assertEqual(got, [0, 0, 0, 0, 0, 1])   # (60 s from the last launch)
        self.assertEqual(reads, 'Kit Bodega: fighter/samus/model/gun/c00/model.nusktb')

    def test_the_start_ups_reads_are_not_a_battle(self):
        # (the game reads fighters' models before its menus: the title's scene)
        got, _ = self.battle('begin', 'Midna:1', *self.MIDNA, 'battle', '10', '0', 'running', 'battle', '30', '0', 'battle', '200', '0')
        self.assertEqual(got, [0, 0, 0])

    def test_portraits_alone_do_not_arm_it(self):
        got, _ = self.battle('begin', 'Midna:1', 'running', 'battle', '20', '0', 'file', 'Midna', 'ui/replace/chara/chara_0/chara_0_lucas_04.bntx',
                             'battle', '21', '0', 'battle', '200', '0')
        self.assertEqual(got, [0, 0, 0])

    def test_stuck_then_killed(self):
        self.session('begin', 'Scott:2', 'file', 'Scott', 'ui/param/database/ui_bgm_db.prc', 'frames', '95', '12')
        self.assertEqual(self.last()['failed'], '5')

    def test_the_question_says_it_stayed_loading(self):
        self.mod('Scott', 'sound/bank/narration/vc_narration_characall.nus3bank')
        self.session('begin', 'Scott:1', 'file', 'Scott', 'sound/bank/narration/vc_narration_characall.nus3bank', 'frames', '90', '19', 'end')
        out = self.menu()
        self.assertIn('The game stayed loading', out['question'])
        self.assertIn('Last time the game stayed on its loading screen with mods. It was loading Scott', out['question'])
        self.assertIn('Disable Scott', out['question'])

    def test_frozen(self):
        self.session('begin', 'A:1', 'running', 'frozen')
        self.assertEqual(self.last()['failed'], '4')

    def test_the_last_of_eight_files_read(self):
        steps = []
        for k in range(11):
            steps += ['file', f'M{k}', f'fighter/mario/model/body/c0{k % 8}/f{k}']
        self.session('begin', 'M0:1', *steps, 'crash')
        text = (self.cache / 'session.txt').read_text()
        self.assertEqual(text.count('read = '), 8)
        self.assertIn('read = M3\t', text)
        self.assertNotIn('read = M2\t', text)
        self.assertEqual(self.last()['suspect'], 'M10')

    def test_two_failures_in_a_row_then_without_mods(self):
        self.session('begin', 'A:1,B:2', 'crash')
        got = self.session('read', 'begin', 'A:1,B:2', 'crash')
        self.assertEqual(got['fails'], '1')
        got = self.session('read', 'begin', 'A:1,B:2')
        self.assertEqual((got['fails'], got['no_mods'], got['begin']), ('2', '1', '1'))   # (without mods, they stay enabled)
        self.assertFalse((self.cache / 'session.txt').exists())
        self.assertEqual(self.last()['failed'], '0')   # (the next start: with them again)

    def test_a_choice_or_other_mods_lift_the_rule(self):
        self.session('begin', 'A:1', 'crash')
        self.session('read', 'begin', 'A:1', 'crash')
        self.assertEqual(self.session('read', 'chosen', 'begin', 'A:1')['begin'], '0')   # (the menu's choice: with them)
        self.session('begin', 'A:1', 'crash')
        self.session('read', 'begin', 'A:1', 'crash')
        self.assertEqual(self.session('read', 'begin', 'A:2')['begin'], '0')   # (other mods: counted again)
        self.assertIn('fails = 0', (self.cache / 'session.txt').read_text())

    # ---- the menu's question ----

    def mod(self, name, path=LINK):
        p = self.mods / name / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b'x' * 16)

    def menu(self, script='', **env):
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_')}
        r = subprocess.run([str(self.menu_exe), str(self.mods), script], capture_output=True, text=True, timeout=30,
                           env={**base, 'TEST_RECOVERY_DIR': str(self.cache), **env})
        self.assertEqual(r.returncode, 0, r.stderr)
        return dict(line.split('=', 1) for line in r.stdout.splitlines() if '=' in line and not line.startswith('row'))

    def crashed_on_link(self):
        self.session('begin', 'Clark:1,LinkOscuro:2', 'running', 'file', 'LinkOscuro', LINK, 'crash')

    def test_question_disable_the_suspect(self):
        self.mod('Clark', 'fighter/mario/model/body/c00/model.numdlb')
        self.mod('LinkOscuro')
        self.crashed_on_link()
        out = self.menu()
        self.assertEqual((out['dialog'][0], out['tile']), ('2', '2:Link'))
        self.assertIn('The game crashed', out['question'])
        self.assertIn('crashed while playing with mods. It was loading LinkOscuro (Link color 6)', out['question'])
        self.assertIn('Disable LinkOscuro|Back to the mods that last worked|Start without mods this time|Ignore', out['question'])
        self.crashed_on_link()
        out = self.menu('a')
        self.assertTrue((self.mods / '.LinkOscuro').is_dir() and (self.mods / 'Clark').is_dir())
        self.assertIn('LinkOscuro disabled', out['note'])

    def test_question_back_to_what_worked_without_mods_and_ignore(self):
        self.mod('Clark', 'fighter/mario/model/body/c00/model.numdlb')
        self.session('begin', 'Clark:1', 'running', 'end')   # (Clark worked)
        for name in ('New1', 'New2', 'New3'):
            self.mod(name, f'fighter/fox/model/body/c0{name[-1]}/model.numdlb')
        self.session('begin', 'Clark:1,New1:1,New2:1,New3:1', 'crash')
        out = self.menu()
        self.assertIn('3 mods are new since the last start that worked', out['question'])
        self.assertTrue(out['question'].endswith('Back to the mods that last worked|Start without mods this time|Ignore'))   # (no one to disable)
        self.session('begin', 'Clark:1,New1:1,New2:1,New3:1', 'crash')
        out = self.menu('a')
        self.assertEqual(sorted(p.name for p in self.mods.iterdir()), ['.New1', '.New2', '.New3', 'Clark'])
        for name in ('New1', 'New2', 'New3'):
            (self.mods / f'.{name}').rename(self.mods / name)
        self.session('begin', 'Clark:1', 'crash')
        out = self.menu('da')   # (without mods: nothing touched)
        self.assertEqual(out['no_mods'], '1')
        self.assertEqual(sorted(p.name for p in self.mods.iterdir()), ['Clark', 'New1', 'New2', 'New3'])
        self.session('begin', 'Clark:1', 'crash')
        out = self.menu('b')   # (ignore)
        self.assertEqual((out['dialog'][0], out['no_mods']), ('0', '0'))
        self.assertEqual(sorted(p.name for p in self.mods.iterdir()), ['Clark', 'New1', 'New2', 'New3'])

    def test_question_says_probably_not_the_mods_and_the_two_failures(self):
        self.mod('Clark', 'fighter/mario/model/body/c00/model.numdlb')
        self.session('begin', 'Clark:1', 'running', 'end')
        self.session('begin', 'Clark:1', 'crash')
        self.session('read', 'begin', 'Clark:1', 'crash')
        out = self.menu()
        self.assertIn('no mod is new: probably not the mods', out['question'])
        self.assertIn('It failed twice in a row with these mods', out['question'])

    def test_question_over_the_profile_the_session_loaded(self):
        """A session hosted with a profile (host-mod-profiles): its question opens over that profile; a host's
        is read only - no disabling, no going back"""
        self.mod('Clark', 'fighter/mario/model/body/c00/model.numdlb')
        view = self.root / 'mods_join' / 'Alexis'
        (view / 'LinkOscuro' / LINK).parent.mkdir(parents=True)
        (view / 'LinkOscuro' / LINK).write_bytes(b'x' * 16)
        (view / '.host_id').write_text('00000000000000a1\n')
        idx = self.root / 'mods_join' / '.hosts' / '00000000000000a1'
        idx.mkdir(parents=True)
        (idx / 'host.toml').write_text('host_id = "00000000000000a1"\nname = "Alexis"\nlast = 1\n')
        self.session('root', str(view), 'begin', 'LinkOscuro:2', 'running', 'file', 'LinkOscuro', LINK, 'crash')
        self.assertIn(f'root = {view}', (self.cache / 'session.txt').read_text())
        out = self.menu()
        self.assertEqual((out['root'], out['dialog'][0], out['tile']), (str(view), '2', '2:Link'))
        self.assertTrue(out['question'].endswith('Start without mods this time|Ignore'), out['question'])
        self.assertNotIn('Disable', out['question'])
        prof = self.root / 'mods_profiles' / 'Cup'   # (a profile of its own: as My mods)
        (prof / 'LinkOscuro' / LINK).parent.mkdir(parents=True)
        (prof / 'LinkOscuro' / LINK).write_bytes(b'x' * 16)
        self.session('root', str(prof), 'begin', 'LinkOscuro:2', 'running', 'file', 'LinkOscuro', LINK, 'crash')
        out = self.menu('a')
        self.assertTrue((prof / '.LinkOscuro').is_dir())
        self.assertEqual(out['root'], str(prof))

    def test_safe_mode(self):
        self.mod('Clark', 'fighter/mario/model/body/c00/model.numdlb')
        out = self.menu('', TEST_RECOVERY_SAFE='1')
        self.assertTrue(out['question'].startswith('Safe mode'))
        self.assertTrue(out['question'].endswith('\t'.replace('\t', ' | ') + 'Start without mods this time|Ignore'), out['question'])
        self.assertEqual(out['dialog'], '2 0')   # (without mods: chosen at first)
        self.assertEqual(self.menu('a', TEST_RECOVERY_SAFE='1')['no_mods'], '1')
        self.assertEqual(self.menu('', )['dialog'][0], '0')   # (nothing failed, no safe mode: no question)


if __name__ == '__main__':
    unittest.main()
