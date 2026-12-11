"""A room's mods for who joins (runtime/mod_room.c; openspec change netplay-mod-sync): the dialog - what it
lists and says, Play without them chosen when it opens, the mode, Menu -, the download and what this
start then loads, the next visit applied without asking, netplay.ini's never and always, a host that
is an older game, and the online lobby's way: over the game, behind it, then Restart and rejoin.
Built with tests/mod_room_test.c (host and guest in one process)."""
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

SKIN = 'fighter/pikachu/model/body/c04/model.numdlb'
PARAM = 'fighter/mario/param/fighter_param.prc'
# mod_room.h's
IDLE, ASKING, DIALOG, FETCHING, AFTER, READY = range(6)
EV_NONE, EV_PLAY, EV_MENU, EV_RESTART = range(4)


@unittest.skipUnless(sys.platform.startswith('linux') and CC and (DXVK_INCLUDE / 'directx').is_dir(),
                     'Linux, a C compiler and the Linux toolchain\'s DXVK headers')
class RoomTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mod-room-test-')
        cls.exe = Path(cls.temp.name) / 'mod_room_test'
        flags = ['-O1', '-g', '-w', '-D_GNU_SOURCE', '-pthread', '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/linux/include'),
                 '-I', str(DXVK_INCLUDE / 'windows'), '-I', str(DXVK_INCLUDE / 'directx')]
        srcs = ['tests/mod_room_test.c'] + [f'runtime/{f}' for f in ('mod_room.c', 'mod_cache.c', 'mod_fetch.c', 'mod_sync.c', 'mod_zip.c',
                                                                       'mod_manifest.c', 'mod_sha256.c', 'mod_scan.c', 'mod_names.c', 'mod_normalize.c', 'mod_menu.c', 'mod_roster.c', 'mod_recovery.c', 'net_menu.c', 'mod_profile.c')]
        r = subprocess.run([CC, *flags, *[str(ROOT / s) for s in srcs], '-lm', '-o', str(cls.exe)], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='mod-room-run-')
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.host = self.dir / 'host' / 'mods'
        self.mine = self.dir / 'me' / 'mods'
        self.host.mkdir(parents=True)
        self.mine.mkdir(parents=True)

    def host_mod(self, folder, files):
        for path, data in files.items():
            p = self.host / folder / path
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)

    def run_room(self, script, *opts, extra_env=None):
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_')}
        if extra_env:
            base.update(extra_env)
        r = subprocess.run([str(self.exe), str(self.host), str(self.mine), script, *opts], capture_output=True, text=True, env=base,
                           timeout=60, cwd=self.dir)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = {'steps': [], 'lines': [], 'buttons': [], 'log': r.stderr}
        for line in r.stdout.splitlines():
            key, _, rest = line.partition(' ')
            if key == 'stage':
                w = rest.split()
                out['steps'].append((int(w[0]), int(w[2]), int(w[4])))
            elif key == 'line':
                out['lines'].append((rest[0], rest[2:]))
            elif key == 'button':
                out['buttons'].append(rest.split(' ', 1)[1])
            else:
                out[key] = rest
        return out

    def skins(self):
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        self.host_mod('Physics', {PARAM: b'prc' * 100})

    def test_dialog_opens_on_play_without_them(self):
        self.skins()
        out = self.run_room('w')
        self.assertEqual(out['steps'][-1], (DIALOG, EV_NONE, 1))
        self.assertIn("Alexis's room uses 2 mods", out['title'])
        texts = dict((t.split(' - ')[0], (k, t)) for k, t in out['lines'])
        self.assertEqual(texts['Pikachu Ice (Pikachu, color 5)'][0], '+')
        self.assertEqual(texts['Physics (Mario)'][0], '!')   # (it changes how the game plays)
        self.assertIn('changes how the game plays', texts['Physics (Mario)'][1])
        self.assertEqual(out['buttons'], ['Download and apply', 'Play without them', 'Menu'])
        self.assertIn('Mirror You play and see exactly what the host has.', out['mode'])
        self.assertTrue(any('Downloaded from the host' in t for _, t in out['lines']))

    def test_a_copy_of_ones_own_that_differs_is_said(self):
        # (openspec mod-room-consistency: Kit Bodega - Samus in three versions on three PCs)
        kit = {'fighter/samus/model/body/c05/model.numdlb': b'kit' * 500, 'fighter/samus/model/gun/c05/model.nusktb': b'host gun' * 50}
        self.host_mod('Kit Bodega', kit)
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        for folder, files in (('Kit Bodega', {**kit, 'fighter/samus/model/gun/c05/model.nusktb': b'my gun' * 50,
                                               'fighter/samus/model/gun/c05/model.numdlb': b'my extra mesh'}),
                              ('Pikachu Ice', {SKIN: b'ice' * 2000})):
            for path, data in files.items():
                p = self.mine / folder / path
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(data)
        out = self.run_room('w')
        texts = dict((t.split(' - ')[0], t) for _, t in out['lines'])
        kit_line = next(t for k, t in texts.items() if k.startswith('Kit Bodega'))
        self.assertIn('your copy of it differs (1 file)', kit_line)          # (its gun: another content; its extra mesh not counted)
        self.assertNotIn('differs', next(t for k, t in texts.items() if k.startswith('Pikachu Ice')))
        self.assertIn("[mods] Kit Bodega: the host's copy differs from yours (1 file); the room plays the host's", out['log'])
        self.assertNotIn("Pikachu Ice: the host's copy differs", out['log'])

    def test_play_without_them(self):
        self.skins()
        out = self.run_room('wb')   # (Back: as Play without them)
        self.assertEqual(out['steps'][-1][:2], (READY, EV_PLAY))
        self.assertEqual(out['env'], '')
        self.assertFalse((self.dir / 'me' / 'mods_join' / '.hosts').exists())
        out = self.run_room('wa')   # (Accept on the button chosen when it opens: the same)
        self.assertEqual(out['steps'][-1][:2], (READY, EV_PLAY))
        self.assertEqual(out['env'], '')

    def test_download_and_apply_then_next_time_without_asking(self):
        self.skins()
        out = self.run_room('wlaw')   # (left: Download and apply)
        self.assertEqual([s for s, _, _ in out['steps']], [DIALOG, DIALOG, FETCHING, READY])
        self.assertEqual(out['env'], '0000000000001234:mirror')
        self.assertTrue((self.dir / 'me' / 'mods_join' / '.hosts' / '0000000000001234' / 'host.toml').exists())
        self.assertEqual(len(list((self.dir / 'me' / 'mods_join' / '.blobs').iterdir())), 2)
        self.assertTrue((self.dir / 'me' / 'mods_join' / 'Alexis' / 'Pikachu Ice' / SKIN).exists())   # (the folder to look at)
        out = self.run_room('w')   # (the same mods: applied without the dialog)
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual(out['env'], '0000000000001234:mirror')
        self.assertIn('2 mods as last time', out['note'])

    def test_overlay_chosen_in_the_dialog(self):
        self.skins()
        out = self.run_room('wurdla')   # (up to the mode, right: Overlay; down, left: Download and apply)
        self.assertEqual(out['steps'][1][2], -1)
        out_mode = self.run_room('wur')['mode']
        self.assertIn('Overlay You play with the host', out_mode)
        self.assertEqual(self.run_room('wurdlaw')['env'], '0000000000001234:overlay')

    def test_menu(self):
        self.skins()
        out = self.run_room('wra')   # (right: Menu)
        self.assertEqual(out['steps'][-1][:2], (IDLE, EV_MENU))
        self.assertEqual(out['env'], '')
        self.assertEqual(self.run_room('w2')['steps'][-1][1], EV_MENU)   # (clicked)

    def test_never_and_always(self):
        self.skins()
        out = self.run_room('t', 'never')
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertNotIn('room manifest', out['log'])   # (not even asked)
        out = self.run_room('ww', 'always')
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual(out['env'], '0000000000001234:mirror')
        self.assertEqual(self.run_room('ww', 'always', 'overlay')['env'], '0000000000001234:overlay')

    def test_host_without_mods_or_older(self):
        out = self.run_room('w')
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual(out['env'], '')
        self.skins()
        out = self.run_room('w', 'old')
        self.assertEqual(out['steps'][-1][0], READY)   # (3 s without an answer: as before)
        self.assertEqual(out['env'], '')

    # ---- the saved profile of a host (host-mod-profiles D11) ----

    def index(self):
        return (self.dir / 'me' / 'mods_join' / '.hosts' / '0000000000001234' / 'host.toml').read_text()

    def mods_of(self, toml):
        """The index less its time of the last join (what a decline must leave as it was)"""
        return re.sub(r'(?m)^last = .*$', '', toml)

    def test_moved_mod_asks_before_overwriting(self):
        self.host_mod('Link Dark', {'fighter/link/model/body/c05/model.numdlb': b'dark' * 100})
        self.run_room('wlaw')
        (self.host / 'windowsmash.toml').write_text('[mod."Link Dark"]\nlink.c05 = "c06"\n')
        out = self.run_room('w')   # (nothing to download, but the saved profile changes: asked)
        self.assertEqual(out['steps'][-1][0], DIALOG)
        self.assertIn(('>', 'Link Dark (Link, color 7) - moved from color 6, nothing to download'), out['lines'])
        self.assertIn(('!', 'Accepting overwrites your saved profile Alexis'), out['lines'])
        self.assertEqual(out['buttons'][0], 'Apply')
        out = self.run_room('wlaw')   # (Apply: the saved profile overwritten)
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertIn('to = [-1, -1, -1, -1, -1, 6, -1, -1]', self.index())

    def test_new_mods_ask_and_decline_keeps_the_profile(self):
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        self.run_room('wlaw')
        view = self.dir / 'me' / 'mods_join' / 'Alexis'
        copy = self.dir / 'me' / 'mods_profiles' / 'Alexis (copy)'   # (a profile duplicated from it: hard links, as mod_profile_copy)
        for f in view.rglob('*'):
            if f.is_file() and f.name != '.host_id':
                (copy / f.relative_to(view)).parent.mkdir(parents=True, exist_ok=True)
                os.link(f, copy / f.relative_to(view))
        before = self.index()
        self.host_mod('Physics', {PARAM: b'prc' * 100})
        self.host_mod('Pikachu Ice', {SKIN: b'ice2' * 2000})
        ini = self.dir / 'netplay.ini'
        ini.write_text('host_profile = host:0000000000001234\n')
        out = self.run_room('w', extra_env={'SSBU_NETPLAY_INI': str(ini)})
        self.assertEqual(out['steps'][-1][0], DIALOG)
        self.assertIn(('!', 'Accepting overwrites your saved profile Alexis (the profile you host with)'), out['lines'])
        out = self.run_room('wb')   # (Play without them: the profile as it was, but the time of the last join)
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual(self.mods_of(self.index()), self.mods_of(before))
        self.assertGreaterEqual(int(re.search(r'(?m)^last = (\d+)', self.index()).group(1)), int(re.search(r'(?m)^last = (\d+)', before).group(1)))
        self.assertEqual((view / 'Pikachu Ice' / SKIN).read_bytes(), b'ice' * 2000)
        self.run_room('wra')   # (Menu: the same)
        self.assertEqual(self.mods_of(self.index()), self.mods_of(before))
        out = self.run_room('wlaw')   # (Download and apply: overwritten)
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual((view / 'Pikachu Ice' / SKIN).read_bytes(), b'ice2' * 2000)
        self.assertTrue((view / 'Physics').is_dir())
        self.assertEqual((copy / 'Pikachu Ice' / SKIN).read_bytes(), b'ice' * 2000)   # (the duplicate: as it was)
        self.assertFalse((copy / 'Physics').exists())
        out = self.run_room('w')   # (no difference now: no question)
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertNotIn('overwrites', ' '.join(t for _, t in out['lines']))

    def test_always_overwrites_and_says_so(self):
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        self.run_room('ww', 'always')
        out = self.run_room('ww', 'always')
        self.assertNotIn('updated', out['note'])   # (as last time: nothing changed)
        self.host_mod('Fox Blue', {'fighter/fox/model/body/c02/model.numdlb': b'fox' * 100})
        out = self.run_room('ww', 'always')
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertIn("Alexis's profile updated", out['note'])
        self.assertIn('Fox Blue', self.index())
        out = self.run_room('ww', 'never')   # (never: not even asked - the profile as it is)
        self.assertNotIn('updated', out.get('note', ''))

    def test_hosting_with_a_hosts_profile(self):
        """host-mod-profiles: who joined Alexis hosts with "Alexis" (mods_join/Alexis/, what net_relay.c announces then);
        Alexis joins that room and finds every file among its own mods - nothing downloaded"""
        self.skins()
        self.run_room('wlaw')
        view = self.dir / 'me' / 'mods_join' / 'Alexis'
        self.assertTrue((view / 'Pikachu Ice' / SKIN).exists())
        self.host, self.mine = view, self.host   # (the room hosted with the view; Alexis's own mods join it)
        out = self.run_room('w')
        self.assertIn(('i', '2 files copied from your own mods'), out['lines'])
        self.assertTrue(all(t.endswith('(0 KB)') or '(0 KB) -' in t for k, t in out['lines'] if k in '+!'), out['lines'])
        out = self.run_room('wlaw')
        self.assertEqual(out['steps'][-1][0], READY)
        self.assertEqual(out['env'], '0000000000001234:mirror')

    def test_lobby(self):
        self.skins()
        out = self.run_room('wla', 'lobby')   # (the room entered: the dialog over the game)
        self.assertEqual([s for s, _, _ in out['steps']], [DIALOG, DIALOG, FETCHING])
        self.assertEqual(out['steps'][-1][1], EV_PLAY)   # (Download and apply closes it: behind the game)
        self.assertEqual(out['show'], '2')               # (a line over the game, not a panel)
        # the lobby: the gameplay mod is told without its files, and the dialog warns
        out = self.run_room('w', 'gameplay-lobby')
        self.assertTrue(any('may desync' in t for _, t in out['lines']), out['lines'])
        self.assertTrue(any('cannot be had here' in t for _, t in out['lines']))

    def test_lobby_download_then_restart(self):
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        out = self.run_room('wlaw', 'lobby')
        self.assertEqual(out['steps'][-1][0], AFTER)
        self.assertEqual(out['buttons'], ['Restart and rejoin', 'Later'])
        shutil.rmtree(self.dir / 'me' / 'mods_join')
        out = self.run_room('wlawa', 'lobby')   # (Restart and rejoin: chosen when it opens)
        self.assertEqual(out['steps'][-1][1], EV_RESTART)
        self.assertEqual((out['env'], out['keep']), ('0000000000001234:mirror', '1'))

    def test_lobby_later(self):
        self.host_mod('Pikachu Ice', {SKIN: b'ice' * 2000})
        out = self.run_room('wlawb', 'lobby')   # (Later)
        self.assertEqual(out['steps'][-1][:2], (IDLE, EV_PLAY))
        self.assertEqual(out['env'], '')
        self.assertIn('Kept for the next time', out['note'])
        out = self.run_room('w', 'lobby')   # (the next time: nothing to download - Restart and rejoin offered)
        self.assertEqual(out['steps'][-1][0], AFTER)
        self.assertIn('are here', out['title'])

    def test_private_room_joined_in_game_dialog_download_and_restart(self):
        # Joining a private host while the game is already running (e.g. via F9): dialog opens over the game
        # (including gameplay mods), downloads behind the game, then offers Restart and rejoin.
        self.skins()
        out = self.run_room('wla', 'private-live')
        self.assertEqual([s for s, _, _ in out['steps']], [DIALOG, DIALOG, FETCHING])
        self.assertEqual(out['steps'][-1][1], EV_PLAY)
        self.assertEqual(out['show'], '2')
        self.assertFalse(any('cannot be had here' in t for _, t in out['lines']))
        shutil.rmtree(self.dir / 'me' / 'mods_join', ignore_errors=True)
        out = self.run_room('wlaw', 'private-live')
        self.assertEqual(out['steps'][-1][0], AFTER)
        self.assertEqual(out['buttons'], ['Restart and rejoin', 'Later'])
        self.assertTrue(any('restarts directly into this room' in t for _, t in out['lines']), out['lines'])
        shutil.rmtree(self.dir / 'me' / 'mods_join')
        out = self.run_room('wlawa', 'private-live')
        self.assertEqual(out['steps'][-1][1], EV_RESTART)
        self.assertEqual((out['env'], out['keep']), ('0000000000001234:mirror', '1'))
        # After restarting with SSBU_ROOM_MODS active, rejoining the same host stays silent (IDLE).
        out = self.run_room('w', 'private-live', extra_env={'SSBU_ROOM_MODS': '0000000000001234:mirror'})
        self.assertEqual(out['steps'][-1][0], IDLE)


if __name__ == '__main__':
    unittest.main()
