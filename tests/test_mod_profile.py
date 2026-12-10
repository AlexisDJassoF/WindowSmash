"""Mods profiles (runtime/mod_profile.c; openspec change host-mod-profiles): the list and its order, copies made
with hard links and without them, a copy cut short, the names, renaming and deleting - My mods never -, a
host's profile, and a copy that stays as it was when what it was copied from changes. Built with
tests/mod_profile_test.c."""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
CC = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
OWN, CUSTOM, HOST, NONE = range(4)
SKIN = 'fighter/pikachu/model/body/c04/model.numdlb'
DAY = 86400


@unittest.skipUnless(sys.platform.startswith('linux') and CC, 'Linux and a C compiler')
class ProfileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-profile-test-')
        cls.exe = Path(cls.temp.name) / 'mod_profile_test'
        srcs = ['tests/mod_profile_test.c', 'runtime/mod_profile.c', 'runtime/mod_cache.c', 'runtime/mod_fetch.c', 'runtime/mod_sync.c',
                'runtime/mod_zip.c', 'runtime/mod_manifest.c', 'runtime/mod_sha256.c', 'runtime/mod_scan.c', 'runtime/mod_names.c', 'runtime/mod_normalize.c']
        r = subprocess.run([CC, '-O1', '-g', '-w', '-D_GNU_SOURCE', '-pthread', '-I', str(ROOT / 'runtime'), *[str(ROOT / s) for s in srcs],
                            '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-profile-run-')
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.mods = self.dir / 'mods'
        self.mods.mkdir()
        self.profiles = self.dir / 'mods_profiles'

    def run_exe(self, *args, **env):
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_')}
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env={**base, **env}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def put(self, path, data=b'x' * 16):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def own_mods(self):
        self.put(self.mods / 'Pikachu Ice' / SKIN, b'ice' * 100)
        self.put(self.mods / '.Old Link' / 'fighter/link/model/body/c01/model.numdlb', b'old' * 10)
        self.put(self.mods / 'Physics' / 'fighter/mario/param/fighter_param.prc', b'prc' * 10)
        (self.mods / 'windowsmash.toml').write_text('[mod."Pikachu Ice"]\npikachu.c04 = "c06"\n')

    def host(self, host_id, name, last, mods, folder=None):
        """A host kept as mod_cache.c keeps it: its index, its blobs, its view (mods_join/<name>/ with .host_id)"""
        join = self.dir / 'mods_join'
        idx = join / '.hosts' / f'{host_id:016x}' / 'host.toml'
        idx.parent.mkdir(parents=True, exist_ok=True)
        text = f'host_id = "{host_id:016x}"\nname = "{name}"\nlast = {last}\nmanifest = "0000000000000001"\n'
        view = join / (folder or name)
        view.mkdir(parents=True, exist_ok=True)
        (view / '.host_id').write_text(f'{host_id:016x}\n')
        for i, (mod, path, data) in enumerate(mods):
            sha = hashlib.sha256(data).hexdigest()
            self.put(join / '.blobs' / sha, data)
            text += f'\n[[mod]]\nid = "{i + 1:x}"\nname = "{mod}"\nfighter = "pikachu"\nactive = true\nfile = "{sha} {len(data)} {path}"\n'
            dst = view / mod / path
            dst.parent.mkdir(parents=True, exist_ok=True)
            if dst.exists():
                dst.unlink()
            os.link(join / '.blobs' / sha, dst)
        idx.write_text(text)
        return view

    def profiles_list(self, summed=False):
        out = []
        for line in self.run_exe('list', self.mods, *(['sum'] if summed else [])).splitlines():
            f = line[5:].split('|')
            out.append(dict(kind=int(f[0]), name=f[1], root=f[2], host=f[3], last=int(f[4]),
                            **(dict(mods=int(f[5]), gameplay=int(f[6]), total=int(f[7]), own=int(f[8])) if summed else {})))
        return out

    # ---- the list ------------------------------------------------------------------------------
    def test_my_mods_alone_then_the_order(self):
        self.assertEqual([(p['kind'], p['name']) for p in self.profiles_list()], [(OWN, 'My mods')])
        now = int(time.time())
        self.host(0xA1, 'Olecci', now - 5 * DAY, [('Pikachu Ice', SKIN, b'ice')])
        self.host(0xB2, 'Angel', now - DAY, [('Kirby Pink', SKIN, b'pink')])
        for name in ('torneo', 'Beta', '.Half.part'):
            (self.profiles / name).mkdir(parents=True)
        (self.profiles / 'README.txt').write_text('x')
        got = [(p['kind'], p['name']) for p in self.profiles_list()]
        self.assertEqual(got, [(OWN, 'My mods'), (CUSTOM, 'Beta'), (CUSTOM, 'torneo'), (HOST, 'Angel'), (HOST, 'Olecci')])
        olecci = self.profiles_list()[-1]
        self.assertEqual((olecci['host'], olecci['root']), (f'{0xA1:016x}', str(self.dir / 'mods_join' / 'Olecci')))

    def test_resolve(self):
        self.host(0xA1, 'Olecci', 1, [('Pikachu Ice', SKIN, b'ice')])
        (self.profiles / 'Torneo').mkdir(parents=True)
        self.assertEqual(self.run_exe('resolve', self.mods, 'own'), f'found=1 kind={OWN} root={self.mods}')
        self.assertEqual(self.run_exe('resolve', self.mods, 'none'), f'found=1 kind={NONE} root=')
        self.assertEqual(self.run_exe('resolve', self.mods, 'profile:Torneo'), f'found=1 kind={CUSTOM} root={self.profiles / "Torneo"}')
        self.assertEqual(self.run_exe('resolve', self.mods, f'host:{0xA1:016x}'), f'found=1 kind={HOST} root={self.dir / "mods_join" / "Olecci"}')
        self.assertEqual(self.run_exe('resolve', self.mods, 'profile:Gone'), f'found=0 kind={OWN} root={self.mods}')   # (My mods instead)
        self.assertEqual(self.run_exe('resolve', self.mods, 'host:00000000000000ff'), f'found=0 kind={OWN} root={self.mods}')

    # ---- copies --------------------------------------------------------------------------------
    def test_copy_with_hard_links(self):
        self.own_mods()
        self.assertEqual(self.run_exe('copy', self.mods, self.mods, 'Profile 1'), 'ok')
        copy = self.profiles / 'Profile 1'
        self.assertEqual(sorted(p.name for p in copy.iterdir()), ['.Old Link', 'Physics', 'Pikachu Ice', 'windowsmash.toml'])   # (off ones too)
        self.assertEqual((copy / 'Pikachu Ice' / SKIN).stat().st_ino, (self.mods / 'Pikachu Ice' / SKIN).stat().st_ino)
        self.assertIn('pikachu.c04 = "c06"', (copy / 'windowsmash.toml').read_text())
        self.assertIn('hard links', (self.profiles / 'README.txt').read_text())
        prof = next(p for p in self.profiles_list(summed=True) if p['name'] == 'Profile 1')
        self.assertEqual((prof['mods'], prof['gameplay']), (2, 1))   # (Pikachu Ice and Physics on; Physics changes how it plays)
        self.assertEqual(prof['own'], len((copy / 'windowsmash.toml').read_bytes()))   # (the rest linked: on disk once)

    def test_copy_without_links(self):
        self.own_mods()
        self.assertEqual(self.run_exe('copy', self.mods, self.mods, 'Copied', SSBU_PROFILE_COPY='1'), 'ok')
        a, b = self.mods / 'Pikachu Ice' / SKIN, self.profiles / 'Copied' / 'Pikachu Ice' / SKIN
        self.assertNotEqual(a.stat().st_ino, b.stat().st_ino)
        self.assertEqual((a.read_bytes(), a.stat().st_mtime_ns), (b.read_bytes(), b.stat().st_mtime_ns))   # (its date kept: the same mod)
        prof = next(p for p in self.profiles_list(summed=True) if p['name'] == 'Copied')
        self.assertEqual(prof['own'], prof['total'])   # (the real size: nothing shared)

    def test_copy_cut_short(self):
        self.own_mods()
        out = self.run_exe('copy', self.mods, self.mods, 'Half', SSBU_PROFILE_FAIL='1')
        self.assertTrue(out.startswith('err=Cannot copy'), out)
        self.assertEqual(sorted(p.name for p in self.profiles.iterdir()), ['README.txt'])   # (nothing left of it)
        (self.profiles / '.Other.part' / 'x').mkdir(parents=True)   # (a copy a crash cut short)
        self.run_exe('tidy', self.mods)
        self.assertFalse((self.profiles / '.Other.part').exists())

    def test_copy_of_a_hosts_profile_stays_as_it_was(self):
        view = self.host(0xA1, 'Olecci', 1, [('Pikachu Ice', SKIN, b'ice')])
        (view / 'Pikachu Ice' / '.normalize').write_text('1 1 a b\n')
        self.assertEqual(self.run_exe('copy', self.mods, view, 'Olecci (copy)'), 'ok')
        copy = self.profiles / 'Olecci (copy)'
        self.assertFalse((copy / '.host_id').exists())   # (not a host's view any more)
        self.assertEqual((copy / 'Pikachu Ice' / '.normalize').read_text(), '1 1 a b\n')   # (the host's corrections go with it)
        shutil.rmtree(view)   # (Olecci changed: the view made again, as mod_cache_views does)
        self.host(0xA1, 'Olecci', 2, [('Kirby Pink', SKIN, b'pink')])
        self.assertEqual(sorted(p.name for p in copy.iterdir()), ['Pikachu Ice'])
        self.assertEqual((copy / 'Pikachu Ice' / SKIN).read_bytes(), b'ice')

    def test_the_source_changes_the_copy_does_not(self):
        self.own_mods()
        self.run_exe('copy', self.mods, self.mods, 'Frozen')
        (self.mods / 'Pikachu Ice').rename(self.mods / '.Pikachu Ice')   # (disabled in My mods)
        (self.mods / 'windowsmash.toml').write_text('')
        shutil.rmtree(self.mods / 'Physics')
        copy = self.profiles / 'Frozen'
        self.assertTrue((copy / 'Pikachu Ice').is_dir() and (copy / 'Physics').is_dir())
        self.assertIn('c06', (copy / 'windowsmash.toml').read_text())

    # ---- names -----------------------------------------------------------------------------------
    def test_names(self):
        self.assertEqual(self.run_exe('new', self.mods), 'name=Profile 1')
        (self.profiles / 'Profile 1').mkdir(parents=True)
        self.assertEqual(self.run_exe('new', self.mods), 'name=Profile 2')
        self.assertEqual(self.run_exe('copyname', self.mods, 'Olecci'), 'name=Olecci (copy)')
        (self.profiles / 'Olecci (copy)').mkdir()
        self.assertEqual(self.run_exe('copyname', self.mods, 'Olecci'), 'name=Olecci (copy 2)')
        self.assertEqual(len(self.run_exe('copyname', self.mods, 'x' * 60)[5:]), 40)   # (cut to leave room)
        for bad, why in [('', 'Type a name'), ('x' * 41, 'Too long'), ('a/b', 'cannot have /'), ('a\\b', 'cannot have /'),
                         ('.hidden', 'cannot start with a dot'), ('tab\there', 'control characters'), ('profile 1', 'already exists'),
                         ('MY MODS', 'your mods folder')]:
            out = self.run_exe('check', self.mods, bad)
            self.assertTrue(out.startswith('err=') and why in out, (bad, out))
        self.assertEqual(self.run_exe('check', self.mods, 'x' * 40), 'ok')
        self.assertEqual(self.run_exe('check', self.mods, 'PROFILE 1', 'Profile 1'), 'ok')   # (itself, renamed in another case)

    def test_rename(self):
        for name in ('Profile 1', 'Torneo viernes'):
            (self.profiles / name).mkdir(parents=True)
        self.assertEqual(self.run_exe('rename', self.mods, 'Profile 1', 'Torneo sabado'), 'ok')
        self.assertTrue((self.profiles / 'Torneo sabado').is_dir())
        out = self.run_exe('rename', self.mods, 'Torneo sabado', 'torneo viernes')
        self.assertTrue(out.startswith('err=') and 'already exists' in out, out)
        self.assertTrue((self.profiles / 'Torneo sabado').is_dir())
        self.assertEqual(self.run_exe('rename', self.mods, 'Torneo sabado', 'TORNEO SABADO'), 'ok')

    # ---- deleting ---------------------------------------------------------------------------------
    def test_delete(self):
        self.own_mods()
        self.run_exe('copy', self.mods, self.mods, 'Gone')
        self.assertEqual(self.run_exe('delete', self.mods, 'profile:Gone'), 'ok')
        self.assertFalse((self.profiles / 'Gone').exists())
        self.assertTrue((self.mods / 'Pikachu Ice' / SKIN).exists())   # (the files it linked to stay)
        self.assertTrue(self.run_exe('delete', self.mods, 'own').startswith('err=My mods cannot be deleted'))
        self.assertTrue((self.mods / 'Physics').is_dir())

    def test_delete_a_hosts_profile_and_what_it_frees(self):
        shared = b'both' * 50
        self.host(0xA1, 'Olecci', 1, [('Shared', SKIN, shared), ('Only A', 'fighter/link/model/body/c01/model.numdlb', b'a' * 30)])
        self.host(0xB2, 'Angel', 2, [('Shared', SKIN, shared)])
        olecci = next(p for p in self.profiles_list(summed=True) if p['name'] == 'Olecci')
        self.assertEqual((olecci['mods'], olecci['own']), (2, 30))   # (what deleting it frees: its blob alone)
        self.assertEqual(olecci['total'], 230 + len((self.dir / 'mods_join' / 'Olecci' / '.host_id').read_bytes()))
        self.assertEqual(self.run_exe('delete', self.mods, f'host:{0xA1:016x}'), 'ok')
        self.assertFalse((self.dir / 'mods_join' / 'Olecci').exists())
        self.assertFalse((self.dir / 'mods_join' / '.hosts' / f'{0xA1:016x}').exists())
        self.assertEqual([p['name'] for p in self.profiles_list()], ['My mods', 'Angel'])


    def test_hashes_cache_per_profile(self):
        """D6: My mods' hashes.txt, each other profile's hashes-<tag>.txt; a profile gone, its file too"""
        self.put(self.mods / 'Skin' / 'fighter/mario/model/body/c00/model.numdlb')
        self.run_exe('copy', self.mods, self.mods, 'Cup')
        self.run_exe('copy', self.mods, self.mods, 'Old')
        names = self.run_exe('hashes', self.mods, '-', self.profiles / 'Cup', self.profiles / 'Old').splitlines()
        self.assertEqual(names[0], 'hashes.txt')
        self.assertRegex(names[1], r'^hashes-[0-9a-f]{16}\.txt$')
        self.assertNotEqual(names[1], names[2])
        cache = self.dir / 'cache' / 'mods'
        for n in names + ['hashes-0123456789abcdef.txt']:
            self.put(cache / n, b'x')
        self.run_exe('delete', self.mods, 'profile:Old')
        self.run_exe('tidy', self.mods)
        self.assertEqual(sorted(p.name for p in cache.glob('hashes*.txt')), sorted(names[:2]))



if __name__ == '__main__':
    unittest.main()
