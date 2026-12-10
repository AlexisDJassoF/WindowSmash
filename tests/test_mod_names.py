"""Fighters' names per color from the mods (runtime/mod_names.c, openspec change mod-per-slot-names), through
tests/mod_names_test.c: the formats (MSBT read and written back, .xmsbt, ui_chara_db's name indices in a
.prc/.prcx/.prcxml), what each mod names and where, and what the game loads. The game is a small one made
here (a msg_name.msbt and a ui_chara_db.prc of a few fighters); with the game's data (dump/modules/romfs.cfg)
its real msg_name is written back byte for byte too."""
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
ROMFS_CFG = Path(os.environ.get('SSBU_ROMFS_CFG') or ROOT / 'dump' / 'modules' / 'romfs.cfg')

MSG = 'ui/message/msg_name.msbt'
DB = 'ui/param/database/ui_chara_db.prc'


# ---- the formats, written here ------------------------------------------------------------------------
def msbt(entries, buckets=101):
    """An MSBT (LBL1 of `buckets`, ATR1 empty, TXT2) of [(label, text)], in that order"""
    def bucket(s):
        h = 0
        for ch in s.encode():
            h = (h * 0x492 + ch) & 0xFFFFFFFF
        return h % buckets

    def section(magic, data):
        out = magic + struct.pack('<I', len(data)) + b'\0' * 8 + data
        return out + b'\xAB' * (-len(out) % 16)

    by = [[] for _ in range(buckets)]
    for i, (label, _) in enumerate(entries):
        by[bucket(label)].append((label, i))
    head, body = bytearray(struct.pack('<I', buckets)), bytearray()
    for b in by:
        head += struct.pack('<II', len(b), 4 + 8 * buckets + len(body))
        for label, i in b:
            body += bytes([len(label)]) + label.encode() + struct.pack('<I', i)
    texts = [t.encode('utf-16-le') + b'\0\0' for _, t in entries]
    txt, at = bytearray(struct.pack('<I', len(texts))), 4 + 4 * len(texts)
    for t in texts:
        txt += struct.pack('<I', at)
        at += len(t)
    txt += b''.join(texts)
    data = section(b'LBL1', bytes(head + body)) + section(b'ATR1', struct.pack('<II', len(texts), 0)) + section(b'TXT2', bytes(txt))
    hdr = b'MsgStdBn\xFF\xFE\0\0\x01\x03' + struct.pack('<HHI', 3, 0, 0x20 + len(data)) + b'\0' * 10
    return hdr + data


def h40(s):
    s = s.lower().encode()
    return zlib.crc32(s) | len(s) << 32


def paracobn(root):
    """A .prc of nodes: ('struct', [(name, node)]), ('list', [node]), ('u8', v), ('hash', name)"""
    hashes, refs, buf = [], bytearray(), bytearray()

    def H(name):
        h = h40(name)
        if h not in hashes:
            hashes.append(h)
        return hashes.index(h)

    def enc(node):
        start, kind = len(buf), node[0]
        if kind == 'u8':
            buf.extend(bytes([3, node[1]]))
        elif kind == 'hash':
            buf.extend(bytes([9]) + struct.pack('<I', H(node[1])))
        elif kind == 'list':
            buf.extend(bytes([11]) + struct.pack('<I', len(node[1])))
            table = len(buf)
            buf.extend(b'\0' * 4 * len(node[1]))
            for i, item in enumerate(node[1]):
                struct.pack_into('<I', buf, table + 4 * i, len(buf) - start)
                enc(item)
        else:
            ro = len(refs)
            refs.extend(b'\0' * 8 * len(node[1]))
            buf.extend(bytes([12]) + struct.pack('<II', len(node[1]), ro))
            for i, (name, item) in enumerate(node[1]):
                struct.pack_into('<II', refs, ro + 8 * i, H(name), len(buf) - start)
                enc(item)

    enc(root)
    return b'paracobn' + struct.pack('<II', 8 * len(hashes), len(refs)) + b''.join(struct.pack('<Q', h) for h in hashes) + bytes(refs) + bytes(buf)


def chara_db(charas, partial=None):
    """ui_chara_db: [(fighter, n[8], group[8])]; partial: {position: fields} instead (a .prcx: dummies elsewhere)"""
    if partial is not None:
        n = max(partial) + 1
        items = [('struct', partial[i]) if i in partial else ('hash', 'dummy') for i in range(n)]
    else:
        items = [('struct', [('ui_chara_id', ('hash', f'ui_chara_{f}'))] + [(f'n{c:02d}_index', ('u8', nn[c])) for c in range(8)]
                  + [(f'c{c:02d}_group', ('u8', g[c])) for c in range(8)]) for f, nn, g in charas]
    return paracobn(('struct', [('db_root', ('list', items))]))


ZERO = [0] * 8
FIGHTERS = [('mario', ZERO, ZERO), ('ganon', ZERO, ZERO), ('ness', ZERO, ZERO), ('gaogaen', ZERO, ZERO),
            ('koopajr', list(range(8)), ZERO)]
NAMES = {'mario': 'Mario', 'ganon': 'Ganondorf', 'ness': 'Ness', 'gaogaen': 'Incineroar', 'koopajr': 'Bowser Jr.'}


def game_names():
    out = []
    for f, name in NAMES.items():
        out += [(f'nam_chr0_00_{f}', name), (f'nam_chr1_00_{f}', name), (f'nam_chr2_00_{f}', name.upper()),
                (f'nam_chr3_00_{f}', name.upper()), (f'nam_stage_name_00_{f}', f'{name} stage'), (f'nam_chr_no_00_{f}', '1'),
                (f'nam_final_arts_{f}', f'{name} final')]
    out += [(f'nam_chr1_{i:02d}_koopajr', k) for i, k in list(enumerate(['Bowser Jr.', 'Larry', 'Roy', 'Wendy', 'Iggy', 'Morton', 'Lemmy', 'Ludwig']))[1:]]
    out += [('nam_chr1_00_ganonboss', 'Ganon')]
    return out


def xmsbt(entries, utf16=True):
    body = '<?xml version="1.0" encoding="utf-16"?>\n<xmsbt>\n' + ''.join(
        f'  <entry label="{l}">\n    <text>{t}</text>\n  </entry>\n' for l, t in entries) + '</xmsbt>\n'
    return b'\xff\xfe' + body.encode('utf-16-le') if utf16 else body.encode()


def prcxml(pos, fields):
    rows = ''.join(f'    <hash40 index="{i}">dummy</hash40>\n' for i in range(pos))
    inner = ''.join(f'      <byte hash="{k}">{v}</byte>\n' for k, v in fields.items())
    return (f'<?xml version="1.0" encoding="utf-8"?>\n<struct>\n  <list hash="db_root">\n{rows}'
            f'    <struct index="{pos}">\n{inner}    </struct>\n  </list>\n</struct>\n').encode()


@unittest.skipUnless(sys.platform.startswith('linux') and CC, 'Linux and a C compiler')
class ModNamesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-names-test-')
        cls.exe = Path(cls.temp.name) / 'mod_names_test'
        r = subprocess.run([CC, '-O1', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), str(ROOT / 'tests/mod_names_test.c'),
                            *(str(ROOT / 'runtime' / f) for f in ('mod_names.c', 'mod_scan.c', 'mod_normalize.c')), '-lm',
                            '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-names-run-')
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.mods = self.dir / 'mods'
        self.mods.mkdir()
        self.game = self.dir / 'game'
        self.put_game(f'{MSG[:-5]}+us_en.msbt', msbt(game_names()))
        self.put_game(DB, chara_db(FIGHTERS))

    def put_game(self, path, data):
        p = self.game / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def put(self, mod, path, data=b'x'):
        p = self.mods / mod / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def skin(self, mod, f, colors):
        for c in colors:
            self.put(mod, f'fighter/{f}/model/body/c{c:02d}/model.numdlb')
            self.put(mod, f'ui/replace/chara/chara_1/chara_1_{f}_{c:02d}.bntx')

    def run_exe(self, *args, **env):
        e = {**{k: v for k, v in os.environ.items() if not k.startswith('SSBU_')}, 'TEST_GAME_DIR': str(self.game), **env}
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, timeout=60, env=e, cwd=self.dir)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r

    def load(self, **env):
        """({dest: (src, mod)}, the log)"""
        r = self.run_exe('--load', self.mods, **env)
        out = {}
        for line in r.stdout.splitlines():
            if line.startswith('load='):
                dest, src, mod = line[5:].split('|')
                out[dest] = (src, mod)
        return out, r.stderr

    def dump(self, path, needle=''):
        r = self.run_exe('dump', path, *([needle] if needle else []))
        return dict(l.split('=', 1) for l in r.stdout.splitlines() if '=' in l)

    def chara(self, path, fighter, pos=-1):
        """(found, n[8], group[8])"""
        out = self.run_exe('prc', path, f'ui_chara_{fighter}' if fighter else '-', pos).stdout.split()
        return out[0] == 'found', [int(x) for x in out[1][2:].split(',')], [int(x) for x in out[2][6:].split(',')]

    def names_of(self, key):
        r = self.run_exe('--names', self.mods, key)
        return {int(l[4]): l[6:] for l in r.stdout.splitlines() if l.startswith('name') and l[4].isdigit()}

    def made(self, loaded):
        """the msg_name and the ganon/ness/... name indices of what is loaded"""
        msg, db = Path(loaded[MSG][0]), Path(loaded[DB][0])
        return self.dump(msg), db

    def robotnik(self, key='Robotnik', color=6):
        """a skin of Ganondorf in one color with a whole msg_name.msbt renaming every Ganondorf"""
        self.skin(key, 'ganon', [color])
        names = dict(game_names())
        names.update({'nam_chr0_00_ganon': 'Dr. Eggman', 'nam_chr1_00_ganon': 'Dr. Eggman', 'nam_chr2_00_ganon': 'DR. EGGMAN',
                      'nam_chr3_00_ganon': 'DR. EGGMAN', 'nam_chr1_00_mario': 'Not Mario'})
        self.put(key, MSG, msbt(list(names.items())))

    # ---- the formats ----
    def test_msbt_written_back_is_the_same(self):
        p = self.dir / 'a.msbt'
        p.write_bytes(msbt(game_names()))
        self.assertEqual(self.run_exe('roundtrip', p).stdout.split()[0], 'same')

    def test_msbt_label_added_reads_back(self):
        p, q = self.dir / 'a.msbt', self.dir / 'b.msbt'
        p.write_bytes(msbt(game_names()))
        self.run_exe('set', p, q, 'nam_chr1_64_ganon', 'Dr. Eggman ñ')
        self.run_exe('set', q, q, 'nam_chr1_00_mario', 'Mario 2')
        got = self.dump(q)
        self.assertEqual(got['nam_chr1_64_ganon'], 'Dr. Eggman ñ')
        self.assertEqual(got['nam_chr1_00_mario'], 'Mario 2')
        self.assertEqual(got['nam_chr1_03_koopajr'], 'Wendy')
        self.assertEqual(len(got), len(game_names()) + 1)
        self.assertEqual(self.run_exe('roundtrip', q).stdout.split()[0], 'same')

    def test_xmsbt_utf16_and_utf8(self):
        for utf16 in (True, False):
            p = self.dir / f'n{utf16}.xmsbt'
            p.write_bytes(xmsbt([('nam_chr1_01_ness', 'Pan &amp; Daness'), ('nam_chr2_01_ness', 'PAN&#33;')], utf16))
            self.assertEqual(self.dump(p), {'nam_chr1_01_ness': 'Pan & Daness', 'nam_chr2_01_ness': 'PAN!'})

    def test_name_indices_of_prc_prcx_prcxml(self):
        p = self.dir / 'db.prc'
        p.write_bytes(chara_db(FIGHTERS))
        self.assertEqual(self.chara(p, 'koopajr'), (True, list(range(8)), ZERO))
        x = self.dir / 'db.prcx'   # (by position: dummies before it)
        x.write_bytes(chara_db(None, {1: [('n02_index', ('u8', 10)), ('n03_index', ('u8', 11))]}))
        self.assertEqual(self.chara(x, 'ganon', 1), (True, [-1, -1, 10, 11, -1, -1, -1, -1], [-1] * 8))
        self.assertFalse(self.chara(x, 'ganon', 2)[0])
        xml = self.dir / 'db.prcxml'
        xml.write_bytes(prcxml(2, {'n01_index': 1, 'c02_group': 10}))
        self.assertEqual(self.chara(xml, 'ness', 2), (True, [-1, 1, -1, -1, -1, -1, -1, -1], [-1, -1, 10, -1, -1, -1, -1, -1]))

    # ---- what is named, and where ----
    def test_whole_msbt_names_only_its_color(self):
        self.robotnik()
        loaded, log = self.load()
        self.assertEqual(loaded[MSG][1], 'Robotnik')
        self.assertIn('names', loaded[MSG][0])   # (the one made, not the mod's)
        msg, db = self.made(loaded)
        found, n, _ = self.chara(db, 'ganon')
        self.assertEqual(n, [0, 0, 0, 0, 0, 0, 64, 0])
        self.assertEqual(msg['nam_chr1_64_ganon'], 'Dr. Eggman')
        self.assertEqual(msg['nam_chr2_64_ganon'], 'DR. EGGMAN')
        self.assertEqual(msg['nam_stage_name_64_ganon'], 'Ganondorf stage')   # (the game's, copied)
        self.assertEqual(msg['nam_chr1_00_ganon'], 'Ganondorf')
        self.assertEqual(msg['nam_chr0_00_ganon'], 'Ganondorf')   # (no index: not with one color)
        self.assertEqual(msg['nam_chr1_00_mario'], 'Mario')       # (another fighter's: left out)
        self.assertIn('1 name of other fighters left out', log)
        self.assertIn('Ganondorf\'s color 7 named "Dr. Eggman"', log)
        self.assertEqual(self.names_of('Robotnik'), {6: 'Dr. Eggman'})

    def test_name_moves_with_the_color(self):
        self.robotnik()
        (self.mods / 'windowsmash.toml').write_text('[mod."Robotnik"]\nganon.c06 = "c02"\n')
        loaded, _ = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 64, 0, 0, 0, 0, 0])
        self.assertEqual(msg['nam_chr1_64_ganon'], 'Dr. Eggman')
        self.assertEqual(self.names_of('Robotnik'), {2: 'Dr. Eggman'})

    def test_your_name_over_its_own_goes_with_the_color(self):
        self.robotnik()
        (self.mods / 'windowsmash.toml').write_text('[mod."Robotnik"]\nganon.c06 = "c02"\nganon.c06.name = "Eggman \\"Nega\\""\n')
        loaded, log = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 64, 0, 0, 0, 0, 0])
        self.assertEqual((msg['nam_chr1_64_ganon'], msg['nam_chr2_64_ganon'], msg['nam_chr3_64_ganon']),
                         ('Eggman "Nega"', 'EGGMAN "NEGA"', 'EGGMAN "NEGA"'))
        self.assertEqual(msg['nam_chr1_00_ganon'], 'Ganondorf')
        self.assertIn('Ganondorf\'s color 3 named "Eggman "Nega"" (the name you gave it)', log)
        self.assertEqual(self.names_of('Robotnik'), {2: 'Eggman "Nega"'})

    def test_your_name_for_a_skin_with_no_name_files(self):
        self.skin('Plain', 'ness', [4])
        (self.mods / 'windowsmash.toml').write_text('[mod."Plain"]\nness.c04.name = "Lucas Jr"\nness.c03.name = "Not its color"\n')
        loaded, log = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ness')[1], [0, 0, 0, 0, 64, 0, 0, 0])
        self.assertEqual((msg['nam_chr1_64_ness'], msg['nam_chr2_64_ness']), ('Lucas Jr', 'LUCAS JR'))
        self.assertEqual(msg['nam_stage_name_64_ness'], 'Ness stage')   # (the game's, copied)
        self.assertIn('ness.c03.name: it has no skin in that color; ignored', log)
        (self.mods / 'windowsmash.toml').write_text('[mod."Plain"]\nness.c04.name = "Lucas Jr"\nness.c04 = "off"\n')
        loaded, _ = self.load()
        self.assertNotIn(MSG, loaded)   # (its color off: nothing named)

    def test_color_left_out_names_nothing(self):
        self.robotnik()
        self.skin('Robotnik', 'ganon', [5])
        (self.mods / 'windowsmash.toml').write_text('[mod."Robotnik"]\nganon.c06 = "off"\n')
        loaded, _ = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 0, 0, 0, 64, 0, 0])
        (self.mods / 'windowsmash.toml').write_text('[mod."Robotnik"]\nganon.c06 = "off"\nganon.c05 = "off"\n')
        loaded, _ = self.load()
        self.assertNotIn(MSG, loaded)
        self.assertNotIn(DB, loaded)

    def test_xmsbt_and_prcxml_name_their_color(self):
        self.skin('Panda', 'ness', [1])
        self.put('Panda', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_01_ness', 'Pan Daness'), ('nam_chr2_01_ness', 'PAN DANESS')]))
        self.put('Panda', 'ui/param/database/ui_chara_db.prcxml', prcxml(2, {'n01_index': 1}))
        loaded, log = self.load()
        self.assertNotIn('ui/message/msg_name.xmsbt', loaded)
        self.assertNotIn('ui/param/database/ui_chara_db.prcxml', loaded)
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ness')[1], [0, 64, 0, 0, 0, 0, 0, 0])
        self.assertEqual(msg['nam_chr1_64_ness'], 'Pan Daness')
        self.assertEqual(msg['nam_chr3_64_ness'], 'NESS')
        self.assertEqual(msg['nam_chr1_00_ness'], 'Ness')

    def test_group_index_when_its_name_index_has_none(self):
        """Peterroar: c02_group = 10 and its names at _10_"""
        self.skin('Peter', 'gaogaen', [2])
        self.put('Peter', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_10_gaogaen', 'Peter')]))
        self.put('Peter', 'ui/param/database/ui_chara_db.prcxml', prcxml(3, {'c02_group': 10}))
        self.assertEqual(self.names_of('Peter'), {2: 'Peter'})

    def test_one_color_takes_the_one_index_no_color_has(self):
        self.skin('Solo', 'gaogaen', [4])
        self.put('Solo', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_12_gaogaen', 'Solo')]))
        self.assertEqual(self.names_of('Solo'), {4: 'Solo'})

    def test_two_mods_two_colors_and_two_whole_files(self):
        self.robotnik('A Robotnik', 6)
        self.skin('B Smoke', 'ganon', [2])
        self.put('B Smoke', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_10_ganon', 'Big Smoke')]))
        self.put('B Smoke', 'ui/param/database/ui_chara_db.prcx', chara_db(None, {1: [('n02_index', ('u8', 10))]}))
        self.skin('C Ness', 'ness', [0])
        names = dict(game_names())
        names['nam_chr1_00_ness'] = 'Other Ness'
        self.put('C Ness', MSG, msbt(list(names.items())))
        loaded, _ = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 65, 0, 0, 0, 64, 0])
        self.assertEqual(self.chara(db, 'ness')[1], [64, 0, 0, 0, 0, 0, 0, 0])
        self.assertEqual((msg['nam_chr1_64_ganon'], msg['nam_chr1_65_ganon'], msg['nam_chr1_64_ness']), ('Dr. Eggman', 'Big Smoke', 'Other Ness'))

    def test_same_color_first_mod_wins(self):
        self.robotnik('A Robotnik', 6)
        self.skin('B Other', 'ganon', [6])
        self.put('B Other', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_00_ganon', 'Other')]))
        loaded, log = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 0, 0, 0, 0, 64, 0])
        self.assertEqual(msg['nam_chr1_64_ganon'], 'Dr. Eggman')
        self.assertIn('named by A Robotnik (that mod comes first)', log)

    def test_all_eight_colors_take_the_names_of_no_index(self):
        self.skin('Doom', 'ganon', range(8))
        self.put('Doom', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr0_00_ganon', 'Doom Slayer'), ('nam_chr1_00_ganon', 'Doom Slayer')]))
        loaded, _ = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'ganon')[1], list(range(64, 72)))
        self.assertEqual(msg['nam_chr0_00_ganon'], 'Doom Slayer')
        self.assertTrue(all(msg[f'nam_chr1_{k}_ganon'] == 'Doom Slayer' for k in range(64, 72)))

    def test_koopaling_index_is_copied_from_its_own(self):
        self.skin('Jr', 'koopajr', [3])
        self.put('Jr', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr2_03_koopajr', 'WENDY O')]))
        loaded, _ = self.load()
        msg, db = self.made(loaded)
        self.assertEqual(self.chara(db, 'koopajr')[1], [0, 1, 2, 64, 4, 5, 6, 7])
        self.assertEqual((msg['nam_chr1_64_koopajr'], msg['nam_chr2_64_koopajr']), ('Wendy', 'WENDY O'))

    def test_names_equal_to_the_game_change_nothing(self):
        self.skin('Same', 'ness', [6])
        self.put('Same', 'ui/message/msg_name.xmsbt', xmsbt([('nam_chr1_00_ness', 'Ness'), ('nam_chr1_00_mario', 'X')]))
        loaded, log = self.load()
        self.assertNotIn(MSG, loaded)
        self.assertNotIn('ui/message/msg_name.xmsbt', loaded)

    def test_mod_whole_ui_chara_db_is_the_base(self):
        self.robotnik()
        mine = [(f, [0, 0, 0, 0, 0, 3, 0, 0] if f == 'ganon' else nn, g) for f, nn, g in FIGHTERS]
        self.put('Robotnik', DB, chara_db(mine))
        loaded, _ = self.load()
        self.assertEqual(self.chara(Path(loaded[DB][0]), 'ganon')[1], [0, 0, 0, 0, 0, 3, 64, 0])
        self.assertEqual(loaded[DB][1], 'Robotnik')

    def test_mod_ui_chara_db_of_another_version_names_go_on_the_games(self):
        """("Afro Falcon SSBU": a whole ui_chara_db of an older game, that would not be loaded, names and all)"""
        self.robotnik()
        self.skin('Old', 'mario', [1])
        self.put('Old', DB, chara_db([('mario', [3] * 8, ZERO), ('ganon', ZERO, ZERO)]))
        loaded, log = self.load()
        db = Path(loaded[DB][0])
        self.assertEqual(self.chara(db, 'ganon')[1], [0, 0, 0, 0, 0, 0, 64, 0])
        self.assertEqual(self.chara(db, 'mario')[1], ZERO)   # (the game's: the old one's not)
        self.assertTrue(self.chara(db, 'koopajr')[0])
        self.assertEqual(loaded[DB][1], 'Robotnik')
        self.assertIn('Old: ui/param/database/ui_chara_db.prc was made for another version of the game (3 of its names missing)', log)

    def test_off_loads_the_files_as_they_are(self):
        self.robotnik()
        loaded, _ = self.load(SSBU_MODS_NAMES='0')
        self.assertEqual(Path(loaded[MSG][0]).parent.parent.parent.name, 'Robotnik')

    def test_without_the_game_files_names_are_left_out(self):
        self.robotnik()
        (self.game / DB).unlink()
        loaded, log = self.load()
        self.assertNotIn(MSG, loaded)
        self.assertIn('cannot be read', log)


@unittest.skipUnless(sys.platform.startswith('linux') and CC and ROMFS_CFG.is_file(), 'Linux, a C compiler and the game\'s data')
class ModNamesGameTests(unittest.TestCase):
    """The game's own msg_name (us_en) and ui_chara_db"""
    def test_game_msg_name_written_back_is_the_same(self):
        sys.path.insert(0, str(ROOT / 'tools'))
        try:
            import arc as A
        except ImportError as e:
            self.skipTest(f'tools/arc.py: {e}')
        a = A.Arc(str(ROMFS_CFG))
        h = A.hash40(MSG)
        start, count = struct.unpack_from('<2I', a.t, a.bucket_table + (h % a.buckets) * 8)
        v = next(v for v in (a._entry('hash_to_path', i, '<Q')[0] for i in range(start, start + count)) if v & A.LOW40 == h)
        info = a._entry('info_indices', a._entry('paths', v >> 40, '<Q')[0] >> 40, '<2I')[1]
        to_data = a._entry('infos', info, '<4I')[2]
        off, stored, size, flags = a._data(to_data + 2)   # (us_en)
        data = a.read(off, stored)
        data = A.zstd_decompress(data) if flags & 3 else data
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d) / 't'
            subprocess.run([CC, '-O1', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), str(ROOT / 'tests/mod_names_test.c'),
                            *(str(ROOT / 'runtime' / f) for f in ('mod_names.c', 'mod_scan.c', 'mod_normalize.c')), '-lm', '-o', str(exe)], check=True)
            (Path(d) / 'm.msbt').write_bytes(data)
            r = subprocess.run([str(exe), 'roundtrip', str(Path(d) / 'm.msbt')], capture_output=True, text=True)
            self.assertEqual(r.stdout.split()[:2], ['same', 'count=3839'])
            (Path(d) / 'db.prc').write_bytes(a.get(DB))
            r = subprocess.run([str(exe), 'prc', str(Path(d) / 'db.prc'), 'ui_chara_koopajr', '-1'], capture_output=True, text=True)
            self.assertTrue(r.stdout.startswith('found n=0,1,2,3,4,5,6,7'))


if __name__ == '__main__':
    unittest.main()
