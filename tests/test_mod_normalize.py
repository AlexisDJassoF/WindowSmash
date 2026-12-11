"""The mods normalizer's analysis (runtime/mod_normalize.c, openspec change mod-normalizer): its findings on
mods made here, with a made-up game (banks and sounds written in the formats the game uses), through
tests/mod_normalize_test.c."""
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
VOICE = 'sound/bank/fighter_voice'
APPLIED, FIXABLE, WARNING = 0, 1, 2
NONE, RENAME, REPLACE, ADD, HIDE = range(5)
REGION, NO_SLOT, OWN_BANK, TRACKS, DAMAGED, ALL_COLORS, CHEER, DATABASE, EMPTY, MISSING_TEX, OLD_PRC, MISSING_MESHEX = range(1, 13)


def section(magic, data):
    return magic + struct.pack('<I', len(data)) + data


def bank(name, bank_id, tones):
    """A .nus3bank: BANKTOC, BINF (8 bytes, the name's length, the name, padding, the ID), TONE (a count)"""
    raw = name.encode() + b'\0'
    binf = b'\0' * 8 + bytes([len(raw)]) + raw
    binf += b'\0' * ((4 - len(binf) % 4) % 4) + struct.pack('<I', bank_id) + b'tail'
    secs = [(b'PROP', b'\1' * 8), (b'BINF', binf), (b'TONE', struct.pack('<I', tones) + b'\0' * 4 * tones)]
    toc = struct.pack('<I', len(secs)) + b''.join(m + struct.pack('<I', len(d)) for m, d in secs)
    body = b'BANKTOC ' + struct.pack('<I', len(toc)) + toc + b''.join(section(m, d) for m, d in secs)
    return b'NUS3' + struct.pack('<I', len(body)) + body


def audio(count, bad=False):
    """A .nus3audio of count sounds of 16 bytes each, ADOF's offsets from the file's start"""
    head = b'AUDIINDX' + struct.pack('<II', 4, count)
    tnid = section(b'TNID', b''.join(struct.pack('<I', i) for i in range(count)))
    fixed = 8 + len(head) + len(tnid) + 8 + 8 * count + 8   # (where PACK's data starts)
    adof = section(b'ADOF', b''.join(struct.pack('<II', fixed + 16 * i + (4096 if bad and i == count - 1 else 0), 16) for i in range(count)))
    pack = section(b'PACK', b'\x55' * 16 * count)
    body = head + tnid + adof + pack
    return b'NUS3' + struct.pack('<I', len(body)) + body


@unittest.skipUnless(sys.platform.startswith('linux') and CC, 'Linux and a C compiler')
class NormalizeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-normalize-test-')
        cls.exe = Path(cls.temp.name) / 'mod_normalize_test'
        flags = ['-O1', '-w', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime')]
        r = subprocess.run([CC, *flags, str(ROOT / 'tests/mod_normalize_test.c'), str(ROOT / 'runtime/mod_normalize.c'),
                            str(ROOT / 'runtime/mod_scan.c'), str(ROOT / 'runtime/mod_names.c'), '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-normalize-run-')
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.mods, self.game = self.dir / 'mods', self.dir / 'game'
        self.mods.mkdir()
        # the game: Lucina's eight voice banks one bank (4118), Bayonetta's two (4107 even, 4108 odd)
        for c in range(8):
            self.put(self.game, f'{VOICE}/vc_lucina_c{c:02d}.nus3bank', bank('vc_lucina', 4118, 36))
            self.put(self.game, f'{VOICE}/vc_bayonetta_c{c:02d}.nus3bank',
                     bank('vc_bayonetta_c01' if c % 2 else 'vc_bayonetta', 4108 if c % 2 else 4107, 55))

    def put(self, base, path, data=b'x' * 16):
        p = base / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def mod(self, folder, files):
        for path, data in files.items():
            self.put(self.mods / folder, path, data)

    def run_exe(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout

    def report(self):
        """{mod: [(path, rule, kind, fix, served, text)]}"""
        out, cur = {}, None
        for line in self.run_exe(self.mods, self.game).splitlines():
            k, _, v = line.partition('=')
            if k == 'mod':
                cur = out.setdefault(v, [])
            elif k == 'find':
                p, rule, kind, fix, served, text = v.split('|', 5)
                cur.append((p, int(rule), int(kind), int(fix), served, text))
        return out

    def rules(self, findings):
        return sorted((p, rule, kind, fix, served) for p, rule, kind, fix, served, _ in findings)

    # ---- the file formats ----------------------------------------------------------------------
    def test_reads_a_bank_and_sounds(self):
        f = self.dir / 'f'
        f.write_bytes(bank('vc_lucina', 4118, 36))
        self.assertEqual(self.run_exe('--info', f).split(), ['audio=-1', 'bank=vc_lucina|4118|36'])
        f.write_bytes(audio(5))
        self.assertEqual(self.run_exe('--info', f).split(), ['audio=5', 'bank=|0|-1'])
        f.write_bytes(audio(5, bad=True))   # (a sound past PACK)
        self.assertIn('audio=-1', self.run_exe('--info', f))
        f.write_bytes(audio(5)[:-20])       # (cut short)
        self.assertIn('audio=-1', self.run_exe('--info', f))

    def test_a_bank_with_another_name_and_id_keeps_the_rest(self):
        src, out = self.dir / 'in', self.dir / 'out'
        src.write_bytes(bank('vc_lucina', 4118, 36))
        self.run_exe('--rebank', src, 'vc_lucina_c01', 51234, out)
        self.assertEqual(self.run_exe('--info', out).split()[1], 'bank=vc_lucina_c01|51234|36')
        self.assertEqual(out.read_bytes(), bank('vc_lucina_c01', 51234, 36))   # (BINF's tail and the other sections as they were)

    def test_bank_ids_are_the_mods_own_and_in_range(self):
        a = int(self.run_exe('--id', '1122334455667788', f'{VOICE}/vc_lucina_c00.nus3bank'))
        b = int(self.run_exe('--id', '1122334455667788', f'{VOICE}/vc_lucina_c01.nus3bank'))
        c = int(self.run_exe('--id', '99aa334455667788', f'{VOICE}/vc_lucina_c00.nus3bank'))
        self.assertEqual(a, int(self.run_exe('--id', '1122334455667788', f'{VOICE}/vc_lucina_c00.nus3bank')))   # (the same every time)
        self.assertEqual(len({a, b, c}), 3)
        self.assertTrue(all(12288 <= x < 65536 for x in (a, b, c)))

    # ---- the rules -----------------------------------------------------------------------------
    def test_audio_only_gets_a_copy_of_the_games_bank_with_its_own_id(self):
        self.mod('Astolfo', {f'{VOICE}/vc_lucina_c01.nus3audio': audio(36), 'fighter/lucina/model/body/c01/model.numdlb': b'm'})
        (f,) = self.report()['Astolfo']
        self.assertEqual(f[:5], (f'{VOICE}/vc_lucina_c01.nus3audio', OWN_BANK, APPLIED, ADD, f'{VOICE}/vc_lucina_c01.nus3bank'))
        self.assertIn('ID 4118 is shared by 8 colors', f[5])

    def test_the_mods_bank_is_served_with_its_own_id(self):
        self.mod('aMiku', {f'{VOICE}/vc_lucina_c00.nus3audio': audio(36), f'{VOICE}/vc_lucina_c00.nus3bank': bank('vc_lucina', 4118, 36)})
        (f,) = self.report()['aMiku']
        self.assertEqual(f[:5], (f'{VOICE}/vc_lucina_c00.nus3bank', OWN_BANK, APPLIED, REPLACE, f'{VOICE}/vc_lucina_c00.nus3bank'))

    def test_region_suffix(self):
        self.mod('Garfield', {f'{VOICE}/vc_lucina_c04+us_en.nus3audio': audio(36)})
        got = self.rules(self.report()['Garfield'])
        self.assertEqual(got, [(f'{VOICE}/vc_lucina_c04+us_en.nus3audio', REGION, FIXABLE, RENAME, f'{VOICE}/vc_lucina_c04.nus3audio'),
                               (f'{VOICE}/vc_lucina_c04+us_en.nus3audio', OWN_BANK, APPLIED, ADD, f'{VOICE}/vc_lucina_c04.nus3bank')])

    def test_several_regions_us_en_wins(self):
        self.mod('Two', {f'{VOICE}/vc_lucina_c04+jp_ja.nus3audio': audio(36), f'{VOICE}/vc_lucina_c04+us_en.nus3audio': audio(36)})
        got = [(Path(p).name, rule, fix) for p, rule, _, fix, _ in self.rules(self.report()['Two'])]
        self.assertEqual(got, [('vc_lucina_c04+jp_ja.nus3audio', REGION, HIDE), ('vc_lucina_c04+us_en.nus3audio', REGION, RENAME),
                               ('vc_lucina_c04+us_en.nus3audio', OWN_BANK, ADD)])

    def test_fewer_sounds_than_the_bank(self):
        self.mod('Short', {f'{VOICE}/vc_lucina_c02.nus3audio': audio(30)})
        tracks = [f for f in self.report()['Short'] if f[1] == TRACKS]
        self.assertEqual(len(tracks), 1)
        self.assertEqual(tracks[0][2], WARNING)
        self.assertIn('30 sounds where its bank has 36: 6 will not play', tracks[0][5])

    def test_damaged_sounds_and_banks(self):
        self.mod('Broken', {f'{VOICE}/vc_lucina_c02.nus3audio': audio(36, bad=True), f'{VOICE}/vc_lucina_c03.nus3bank': b'NUS3junk'})
        got = self.rules(self.report()['Broken'])
        self.assertEqual([(Path(p).name, rule, kind, fix) for p, rule, kind, fix, _ in got],
                         [('vc_lucina_c02.nus3audio', DAMAGED, WARNING, HIDE), ('vc_lucina_c03.nus3bank', DAMAGED, WARNING, HIDE)])

    def test_voice_of_no_color(self):
        self.mod('One color', {f'{VOICE}/vc_lucina.nus3audio': audio(36), 'fighter/lucina/model/body/c05/model.numdlb': b'm'})
        got = self.rules(self.report()['One color'])
        self.assertEqual(got[0], (f'{VOICE}/vc_lucina.nus3audio', NO_SLOT, FIXABLE, RENAME, f'{VOICE}/vc_lucina_c05.nus3audio'))
        self.assertEqual(got[1][1:4], (OWN_BANK, APPLIED, ADD))
        self.mod('Two colors', {f'{VOICE}/vc_lucina.nus3audio': audio(36), 'fighter/lucina/model/body/c05/model.numdlb': b'm',
                                'fighter/lucina/model/body/c06/model.numdlb': b'm'})
        (f,) = self.report()['Two colors']
        self.assertEqual(f[1:4], (NO_SLOT, WARNING, NONE))
        self.assertIn('every color of Lucina', f[5])

    def test_cheer_and_files_of_no_color(self):
        self.mod('Ahri', {f'{VOICE}/vc_lucina_cheer_c00.nus3audio': audio(1), 'fighter/lucina/model/body/c00/model.numdlb': b'm',
                          'fighter/lucina/param/vl.prc': b'p'})
        got = self.rules(self.report()['Ahri'])
        self.assertEqual([(rule, kind, fix) for _, rule, kind, fix, _ in got], [(ALL_COLORS, WARNING, NONE), (CHEER, APPLIED, HIDE)])

    def test_databases_naming_what_cannot_load(self):
        # "Scott Pilgrim (Complete)": its music in stream:, its series' icons new files, and the databases that
        # name them - the game stayed on its loading screen. Those databases: hidden with Fix; its skin loads.
        self.mod('Scott', {'ui/param/database/ui_bgm_db.prc': b'p', 'ui/param/database/ui_series_db.prc': b'p',
                           'sound/config/bgm_property.bin': b'b', 'ui/param/database/ui_chara_db.prc': b'c',
                           'stream;/sound/bgm/bgm_z81_f_ryu.nus3audio': b'm', 'fighter/ryu/model/body/c00/model.numdlb': b'm'})
        got = sorted((p, rule, kind, fix) for p, rule, kind, fix, _ in self.rules(self.report()['Scott']))
        self.assertEqual(got, [('sound/config/bgm_property.bin', DATABASE, FIXABLE, HIDE), ('ui/param/database/ui_bgm_db.prc', DATABASE, FIXABLE, HIDE),
                               ('ui/param/database/ui_series_db.prc', DATABASE, FIXABLE, HIDE)])
        self.assertIn('its music (stream:) does not load yet', self.report()['Scott'][0][5])
        self.decide('Scott', 'fix')
        files = self.load()[0]
        self.assertNotIn('ui/param/database/ui_bgm_db.prc', files)
        self.assertIn('fighter/ryu/model/body/c00/model.numdlb', files)
        self.assertIn('ui/param/database/ui_chara_db.prc', files)   # (not one of those)
        # a series icon that is not in the game does it too; one that is, not
        self.mod('Series', {'ui/param/database/ui_series_db.prc': b'p', 'ui/replace/series/series_0/series_0_scott.bntx': b'i'})
        self.assertEqual([f[1] for f in self.report()['Series']], [DATABASE])
        self.put(self.game, 'ui/replace/series/series_0/series_0_scott.bntx', b'the game has it')
        self.assertEqual(self.report()['Series'], [])
        # music databases alone (nothing the mod cannot load): nothing said
        self.mod('Music', {'ui/param/database/ui_bgm_db.prc': b'p'})
        self.assertEqual(self.report()['Music'], [])

    def test_a_clean_skin_has_no_findings(self):
        self.mod('Skin', {'fighter/lucina/model/body/c03/model.numdlb': b'm', 'ui/replace/chara/chara_3/chara_3_lucina_03.bntx': b'p'})
        self.assertEqual(self.report()['Skin'], [])

    def test_colors_off_leave_files_of_no_color_unsaid(self):
        self.mod('Miku', {**{f'fighter/lucina/model/body/c{c:02d}/model.numdlb': b'm' for c in range(8)}, 'fighter/lucina/param/vl.prc': b'p'})
        self.assertEqual([f[1] for f in self.report()['Miku']], [ALL_COLORS])
        (self.mods / 'windowsmash.toml').write_text('[mod."Miku"]\n' + ''.join(f'lucina.c{c:02d} = "off"\n' for c in range(1, 8)))
        self.assertEqual(self.report()['Miku'], [])   # (they are not loaded: mod_path_off)

    def test_colors_off_exclude_colorless_fighter_audio_and_effects(self):
        # Colorless fighter voices/sfx/effects/cameras belong to that fighter, so turning a color off
        # excludes them via mod_path_off instead of leaking them into data.arc.
        shared = {
            f'{VOICE}/vc_gaogaen.nus3audio': audio(36),
            f'{VOICE}/vc_gaogaen+us_en.nus3audio': audio(36),
            'sound/bank/fighter/se_gaogaen.nus3audio': audio(36),
            'effect/fighter/gaogaen/ef_gaogaen.eff': b'e',
            'camera/fighter/gaogaen/j02win1.nuanmb': b'c',
        }
        self.mod('Zangief', {f'fighter/gaogaen/model/body/c{c:02d}/model.numdlb': b'm' for c in (0, 6)} | shared)
        files = self.load()[0]
        for p in shared:
            self.assertIn(p, files, p)
        (self.mods / 'windowsmash.toml').write_text('[mod."Zangief"]\ngaogaen.c00 = "off"\n')
        files = self.load()[0]
        self.assertIn('fighter/gaogaen/model/body/c06/model.numdlb', files)
        for p in shared:
            self.assertNotIn(p, files, p)
        self.assertNotIn(ALL_COLORS, [f[1] for f in self.report()['Zangief']])

    def test_hang_risks_detected_before_play(self):
        import json
        # 1. Empty 0-byte file (damaged download)
        self.mod('Half', {'fighter/mario/model/body/c00/model.numdlb': b''})
        self.assertEqual([f[1] for f in self.report()['Half']], [EMPTY])

        # 2. Material naming a new texture missing from config.json (cleared once added via config.txt or config.json)
        mat = 'fighter/inkling/model/body/c06/model.numatb'
        tex = 'fighter/inkling/model/body/c06/def_inkling_new_emi.nutexb'
        self.mod('NoCfg', {mat: b'\x00' * 16 + b'def_inkling_new_emi\x00' + b'\x00' * 8, tex: b't' * 100})
        self.assertEqual([f[1] for f in self.report()['NoCfg']], [MISSING_TEX])
        (self.mods / 'NoCfg' / 'config.txt').write_text(json.dumps({'new-dir-files': {'fighter/inkling/c06': [tex]}}))
        self.assertEqual(self.report()['NoCfg'], [])
        (self.mods / 'NoCfg' / 'config.txt').rename(self.mods / 'NoCfg' / 'config.json')
        self.assertEqual(self.report()['NoCfg'], [])

        # 3. .prc from another game version (missing hash40 keys compared to game's .prc)
        def make_prc(keys):
            return b'paracobn' + struct.pack('<II', len(keys) * 8, 0) + b''.join(struct.pack('<Q', k) for k in keys)
        prc = 'fighter/common/param/effect.prc'
        self.put(self.game, prc, make_prc([11, 22, 33]))
        self.mod('OldPrc', {prc: make_prc([11, 22])})
        self.assertEqual([f[1] for f in self.report()['OldPrc']], [OLD_PRC])
        self.mod('GoodPrc', {prc: make_prc([11, 22, 33])})
        self.assertEqual(self.report()['GoodPrc'], [])

        # 4. .numshb with more meshes than the game's .numshexb and no sibling .numshexb
        def make_mshb(cnt):
            b = bytearray(0xA0)
            b[0:4] = b'HBSS'
            b[0x10:0x14] = b'HSEM'
            struct.pack_into('<Q', b, 0x90, cnt)
            return bytes(b)
        def make_mshx(cnt):
            return struct.pack('<QII', 16, cnt, cnt)
        msh = 'fighter/pacman/model/bigpacman/c00/model.numshb'
        hx = 'fighter/pacman/model/bigpacman/c00/model.numshexb'
        self.put(self.game, hx, make_mshx(1))
        self.mod('NoMeshEx', {msh: make_mshb(2)})
        self.assertEqual([f[1] for f in self.report()['NoMeshEx']], [MISSING_MESHEX])
        self.mod('WithMeshEx', {msh: make_mshb(2), hx: make_mshx(2)})
        self.assertEqual(self.report()['WithMeshEx'], [])
        self.mod('FewerMeshes', {msh: make_mshb(1)})
        self.assertEqual(self.report()['FewerMeshes'], [])

    def test_a_fighter_with_a_bank_of_its_own_per_color(self):
        self.mod('Rebecca', {f'{VOICE}/vc_bayonetta_c07.nus3audio': audio(55)})
        (f,) = self.report()['Rebecca']
        self.assertIn('ID 4108 is shared by 4 colors', f[5])


    # ---- deciding, and what then loads ---------------------------------------------------------
    def decide(self, key, verdict):
        self.assertEqual(self.run_exe('--decide', self.mods, self.game, key, verdict).strip(), 'ok')

    def load(self):
        """({path: (mod, source, bank ID)}, [pending], tidy)"""
        files, pending, tidy = {}, [], None
        for line in self.run_exe('--load', self.mods, self.game).splitlines():
            k, _, v = line.partition('=')
            if k == 'load':
                path, mod, src, bank_id = v.split('|')
                files[path] = (mod, src, int(bank_id))
            elif k == 'pending':
                pending.append(v)
            elif k == 'tidy':
                tidy = int(v)
        return files, pending, tidy

    def garfield(self):
        self.mod('Garfield', {f'{VOICE}/vc_lucina_c04+us_en.nus3audio': audio(36), 'fighter/lucina/model/body/c04/model.numdlb': b'm'})

    def test_undecided_loads_as_it_is_and_is_pending(self):
        self.garfield()
        files, pending, _ = self.load()
        self.assertEqual(pending, ['Garfield'])
        self.assertIn(f'{VOICE}/vc_lucina_c04+us_en.nus3audio', files)   # (as today: the path as the mod has it)
        self.assertNotIn(f'{VOICE}/vc_lucina_c04.nus3bank', files)

    def test_fix_serves_the_normalized_files(self):
        self.garfield()
        before = {p: p.read_bytes() for p in (self.mods / 'Garfield').rglob('*') if p.is_file()}
        self.decide('Garfield', 'fix')
        files, pending, _ = self.load()
        self.assertEqual(pending, [])
        self.assertNotIn(f'{VOICE}/vc_lucina_c04+us_en.nus3audio', files)
        self.assertEqual(files[f'{VOICE}/vc_lucina_c04.nus3audio'][:2], ('Garfield', 'mods'))   # (renamed: read from the mod)
        mod, src, bank_id = files[f'{VOICE}/vc_lucina_c04.nus3bank']                          # (added: the game's bank, copied)
        self.assertEqual((mod, src), ('Garfield', 'normalized'))
        self.assertTrue(12288 <= bank_id < 65536)
        self.assertEqual(files['fighter/lucina/model/body/c04/model.numdlb'][2], 0)
        copies = list((self.dir / 'cache/mods/normalized').rglob('vc_lucina_c04.nus3bank'))
        self.assertEqual([c.read_bytes() for c in copies], [bank('vc_lucina', 4118, 36)])
        # mods/ is untouched
        self.assertEqual({p: p.read_bytes() for p in (self.mods / 'Garfield').rglob('*') if p.is_file()}, before)

    def test_keep_and_back(self):
        self.garfield()
        self.decide('Garfield', 'fix')
        self.decide('Garfield', 'keep')
        files, pending, _ = self.load()
        self.assertEqual(pending, [])
        self.assertIn(f'{VOICE}/vc_lucina_c04+us_en.nus3audio', files)
        self.assertFalse(list((self.dir / 'cache/mods/normalized').rglob('vc_lucina_c04.nus3bank')))   # (its copies gone)
        self.assertIn('\tkeep\tGarfield', (self.dir / 'cache/mods/verdicts.txt').read_text())

    def test_a_changed_mod_is_asked_again(self):
        self.garfield()
        self.decide('Garfield', 'fix')
        self.put(self.mods / 'Garfield', 'fighter/lucina/model/body/c04/model.numdlb', b'changed!')
        files, pending, tidy = self.load()
        self.assertEqual(pending, ['Garfield'])
        self.assertIn(f'{VOICE}/vc_lucina_c04+us_en.nus3audio', files)
        self.assertEqual(tidy, 1)   # (the old hash's folder)
        self.assertNotIn('Garfield', (self.dir / 'cache/mods/verdicts.txt').read_text())

    # ---- profiles (host-mod-profiles D3): one cache beside mods/ for every mods folder --------------
    def test_profiles_share_mods_caches(self):
        d = self.dir
        out = self.run_exe('--cache', self.mods, d / 'mods_profiles' / 'Torneo', d / 'mods_join' / 'Alexis', d / 'elsewhere' / 'root')
        self.assertEqual(out.split(), [f'cache={d}/cache/mods', f'cache={d}/cache/mods', f'cache={d}/cache/mods', f'cache={d}/elsewhere/cache/mods'])
        self.garfield()
        self.decide('Garfield', 'fix')
        copy = d / 'mods_profiles' / 'Torneo'
        for p in (self.mods / 'Garfield').rglob('*'):   # (as a profile is made: hard links)
            if p.is_file():
                q = copy / p.relative_to(self.mods)
                q.parent.mkdir(parents=True, exist_ok=True)
                os.link(p, q)
        same = self.run_exe('--hash', self.mods, 'Garfield'), self.run_exe('--hash', copy, 'Garfield')
        self.assertEqual(same[0], same[1])   # (the same content: the same verdict, the same color plan)
        out = self.run_exe('--load', copy, self.game)
        self.assertNotIn('pending=', out)   # (the verdict made in mods/ holds in the profile)
        self.assertIn(f'load={VOICE}/vc_lucina_c04.nus3bank|Garfield|normalized', out)
        self.assertFalse((d / 'mods_profiles' / 'cache').exists())
        self.assertFalse((copy / 'cache').exists())

    def test_disabling_keeps_the_choice(self):
        self.garfield()
        self.decide('Garfield', 'fix')
        (self.mods / 'Garfield').rename(self.mods / '.Garfield')
        self.assertEqual(self.load()[2], 0)
        (self.mods / '.Garfield').rename(self.mods / 'Garfield')
        self.assertIn(f'{VOICE}/vc_lucina_c04.nus3bank', self.load()[0])

    def test_two_mods_of_one_fighter_get_two_ids(self):
        self.mod('A', {f'{VOICE}/vc_lucina_c00.nus3audio': audio(36), f'{VOICE}/vc_lucina_c00.nus3bank': bank('vc_lucina', 4118, 36)})
        self.mod('B', {f'{VOICE}/vc_lucina_c01.nus3audio': audio(36)})
        self.decide('A', 'fix')
        self.decide('B', 'fix')
        files = self.load()[0]
        a, b = files[f'{VOICE}/vc_lucina_c00.nus3bank'], files[f'{VOICE}/vc_lucina_c01.nus3bank']
        self.assertEqual((a[1], b[1]), ('mods', 'normalized'))   # (A's own bank, B's a copy of the game's)
        self.assertNotEqual(a[2], b[2])
        self.assertTrue(a[2] >= 12288 and b[2] >= 12288)

    def test_the_folder_is_made_again_when_gone(self):
        self.garfield()
        self.decide('Garfield', 'fix')
        shutil.rmtree(self.dir / 'cache/mods/normalized')
        self.assertEqual(self.load()[0][f'{VOICE}/vc_lucina_c04.nus3bank'][1], 'normalized')

    def test_normalize_off(self):
        self.garfield()
        self.decide('Garfield', 'fix')
        r = subprocess.run([str(self.exe), '--load', str(self.mods), str(self.game)], capture_output=True, text=True,
                           env={**os.environ, 'SSBU_MODS_NORMALIZE': '0'}, timeout=30)
        self.assertIn(f'load={VOICE}/vc_lucina_c04+us_en.nus3audio|', r.stdout)


    def test_the_same_every_time(self):
        # deterministic (the same mod: the same report and corrections) and idempotent (deciding again
        # changes nothing)
        self.garfield()
        self.mod('Two', {f'{VOICE}/vc_lucina_c04+jp_ja.nus3audio': audio(36), f'{VOICE}/vc_lucina_c04+us_en.nus3audio': audio(36)})
        first = self.report()
        self.assertEqual(self.report(), first)
        self.decide('Garfield', 'fix')
        manifest = next((self.dir / 'cache/mods/normalized').rglob('manifest.txt'))
        once = manifest.read_bytes()
        files = self.load()[0]
        self.decide('Garfield', 'fix')
        self.assertEqual(manifest.read_bytes(), once)
        self.assertEqual(self.load()[0], files)
        shutil.rmtree(self.dir / 'cache')   # (kept nothing: the same again)
        self.assertEqual(self.report(), first)

    # ---- a bank of its own always (openspec mod-room-consistency) ----------------------------------
    def lucas_room(self, base):
        """Angel's room of 11-Dec: Skull Kid (Lucas c06) and Midna (Lucas c00 moved to c04), each with its
        voice and no bank, in mods folder base; the game's eight Lucas voice banks one (4040)"""
        for c in range(8):
            self.put(self.game, f'{VOICE}/vc_lucas_c{c:02d}.nus3bank', bank('vc_lucas', 4040, 35))
        for folder, c in (('Skull Kid', 6), ('Midna', 0)):
            for path, data in {f'{VOICE}/vc_lucas_c{c:02d}.nus3audio': audio(35), f'fighter/lucas/model/body/c{c:02d}/model.numdlb': b'm'}.items():
                self.put(base / folder, path, data)
        (base / 'windowsmash.toml').write_text('[mod."Midna"]\nlucas.c00 = "c04"\n')

    def load_from(self, base):
        return {path: (mod, src, int(bank_id)) for k, _, v in (l.partition('=') for l in self.run_exe('--load', base, self.game).splitlines())
                if k == 'load' for path, mod, src, bank_id in [v.split('|')]}

    def assert_lucas_voices_apart(self, files):
        skull, midna = files[f'{VOICE}/vc_lucas_c06.nus3bank'], files[f'{VOICE}/vc_lucas_c04.nus3bank']
        self.assertEqual((skull[:2], midna[:2]), (('Skull Kid', 'normalized'), ('Midna', 'normalized')))
        self.assertNotEqual(skull[2], midna[2])
        self.assertTrue(all(12288 <= x[2] < 65536 for x in (skull, midna)))
        self.assertEqual(files[f'{VOICE}/vc_lucas_c04.nus3audio'][0], 'Midna')   # (its voice at the color it moved to)
        self.assertFalse([p for p in files if p.startswith(f'{VOICE}/vc_lucas_c00.')])   # (nothing left at c00)

    def test_a_shared_bank_id_is_a_rule_always_applied(self):
        self.lucas_room(self.mods)
        found = self.report()
        for key in ('Skull Kid', 'Midna'):
            (f,) = found[key]
            self.assertEqual(f[1:4], (OWN_BANK, APPLIED, ADD))
        self.assertEqual(self.load()[1], [])   # (nothing to ask the player)

    def test_leave_as_is_still_gets_banks_of_their_own(self):
        self.lucas_room(self.mods)
        self.decide('Skull Kid', 'keep')
        self.decide('Midna', 'keep')
        self.assert_lucas_voices_apart(self.load()[0])

    def test_undecided_gets_banks_of_their_own(self):
        self.lucas_room(self.mods)
        self.assert_lucas_voices_apart(self.load()[0])

    def test_a_rooms_mod_without_the_hosts_plan_gets_banks_of_their_own(self):
        view = self.dir / 'mods_join' / 'Angel'   # (no .normalize in either folder: Angel never chose Fix)
        self.lucas_room(view)
        self.assert_lucas_voices_apart(self.load_from(view))

    def test_an_old_hosts_plan_and_the_rule_give_one_bank(self):
        view = self.dir / 'mods_join' / 'Angel'
        self.lucas_room(view)
        (view / 'Skull Kid' / '.normalize').write_text(f'{ADD} {OWN_BANK} {VOICE}/vc_lucas_c06.nus3audio {VOICE}/vc_lucas_c06.nus3bank\n')
        out = self.run_exe('--load', view, self.game)
        self.assertEqual(out.count(f'load={VOICE}/vc_lucas_c06.nus3bank|'), 1)
        self.assert_lucas_voices_apart(self.load_from(view))

    def test_a_voice_left_at_a_region_path_gets_no_bank(self):
        # (undecided Garfield: its +us_en voice is not served at the color's path, so no bank is added there)
        self.garfield()
        self.assertNotIn(f'{VOICE}/vc_lucina_c04.nus3bank', self.load()[0])


if __name__ == '__main__':
    unittest.main()
