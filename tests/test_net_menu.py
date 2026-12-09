"""The start-up menu's Network page (runtime/net_menu.c) without a window: tests/net_menu_test.c, built
here with the host's C compiler, plays scripts of keys against it and prints the page, netplay.ini's
effect and the SSBU_NET_* variables it sets."""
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


@unittest.skipUnless(sys.platform.startswith('linux') and CC and (DXVK_INCLUDE / 'directx').is_dir(),
                     'Linux, a C compiler and the Linux toolchain\'s DXVK headers')
class NetMenuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='net-menu-test-')
        cls.exe = Path(cls.temp.name) / 'net_menu_test'
        flags = ['-O1', '-w', '-D_GNU_SOURCE', '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/linux/include'),
                 '-I', str(DXVK_INCLUDE / 'windows'), '-I', str(DXVK_INCLUDE / 'directx')]
        r = subprocess.run([CC, *flags, str(ROOT / 'tests/net_menu_test.c'), str(ROOT / 'runtime/net_menu.c'), '-o', str(cls.exe)],
                           capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(f'compiling the test failed:\n{r.stdout}{r.stderr}')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix='net-menu-run-')
        self.addCleanup(self.dir.cleanup)
        self.ini = Path(self.dir.name) / 'netplay.ini'

    def run_menu(self, script, **env):
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_NET')}
        base.update(USER='tester', SSBU_NETPLAY_INI=str(self.ini))
        r = subprocess.run([str(self.exe), script], capture_output=True, text=True, cwd=self.dir.name, env={**base, **env}, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        return dict(kv.split('=', 1) for kv in r.stdout.rstrip('\n').split('|'))

    def type(self, text):
        return ''.join('k' + c for c in text)

    def test_defaults(self):
        out = self.run_menu('')
        self.assertEqual((out['row'], out['mode'], out['name'], out['room'], out['port']), ('Play', 'As launched', 'tester', 'smash', '39420'))
        self.assertEqual(out['launched'], 'Offline')
        self.assertEqual(self.run_menu('a')['plays'], '1')

    def test_name_from_launcher_and_online_name(self):
        self.assertEqual(self.run_menu('', SSBU_NET_NAME='Alpha')['name'], 'Alpha')
        (Path(self.dir.name) / 'online_name.txt').write_text('Bravo\n')
        self.assertEqual(self.run_menu('')['name'], 'Bravo')

    def test_modes_cycle(self):
        self.assertEqual(self.run_menu('dr')['mode'], 'Create a room (host)')   # (down from Play wraps to Connection)
        self.assertEqual(self.run_menu('drr')['mode'], 'Join a room')
        self.assertEqual(self.run_menu('dl')['mode'], 'Join a room')
        self.assertEqual(self.run_menu('drrr')['mode'], 'As launched')

    def test_host_rows(self):
        rows = [self.run_menu('dr' + 'd' * i)['row'] for i in range(1, 9)]
        self.assertEqual(rows, ['Your name', 'Room name', 'UDP port', 'Mods size limit', 'Max size (GB)', 'Mods speed limit',
                                'Max speed (MB/s)', 'Play'])   # (information rows skipped)

    def test_join_rows_and_no_play_without_address(self):
        rows = [self.run_menu('drr' + 'd' * i)['row'] for i in range(1, 6)]
        self.assertEqual(rows, ['Your name', 'Room name', 'Host address', 'Refresh', 'Play'])   # (no rooms listed yet)
        out = self.run_menu('drrua')   # (up from Connection: Play) - nothing to join yet
        self.assertEqual((out['plays'], out['row']), ('0', 'Host address'))

    def test_typing(self):
        out = self.run_menu('dd' + 'e' * 10 + self.type('Kim Lee'))
        self.assertEqual((out['row'], out['name'], out['text']), ('Your name', 'Kim Lee', '1'))
        out = self.run_menu('drrddd' + self.type('10.0.0.2:39420 x'))   # (no spaces in an address)
        self.assertEqual(out['host'], '10.0.0.2:39420x')
        out = self.run_menu('drddd' + 'eeeee' + self.type('70000'))   # (a port up to 65535)
        self.assertEqual(out['port'], '7000')
        self.assertEqual(self.run_menu('drdddr')['port'], '39421')
        self.assertEqual(self.run_menu('')['text'], '0')
        self.assertEqual(self.run_menu('d' + self.type('x'))['mode'], 'As launched')   # (Connection takes no text)

    def test_found_room(self):
        out = self.run_menu('drrdddfr')   # (the Host address row, a room found, > picks it)
        self.assertEqual((out['host'], out['room']), ('192.168.1.9:39420', 'dojo'))
        out = self.run_menu('drrdddfrp0')
        self.assertEqual(out['tip'], 'Kim\'s room "dojo" on your network')
        self.assertEqual(out['lan'], '1 room on your network: pick one and Join')
        self.assertEqual(self.run_menu('drrdddfrda')['plays'], '1')

    def test_saved_and_recent(self):
        self.run_menu('drrddd' + self.type('10.0.0.2:39420') + 'u' + 'e' * 5 + self.type('club') + 'W')
        text = self.ini.read_text()
        self.assertIn('mode = join', text)
        self.assertIn('recent = 10.0.0.2:39420 club', text)
        out = self.run_menu('')
        self.assertEqual((out['mode'], out['host'], out['room'], out['recent']), ('Join a room', '10.0.0.2:39420', 'club', '1'))
        out = self.run_menu('dddd' + 'e' * 20 + 'r')   # (the address cleared, > offers the recent one)
        self.assertEqual((out['host'], out['room']), ('10.0.0.2:39420', 'club'))
        self.run_menu('dddd' + 'e' * 20 + self.type('10.0.0.3') + 'W')
        self.assertEqual(self.run_menu('')['recent'], '2')
        self.assertLess(self.ini.read_text().index('10.0.0.3'), self.ini.read_text().index('10.0.0.2'))   # (newest first)

    def test_launcher_choice_over_saved_mode(self):
        self.run_menu('drW')   # (hosting saved)
        self.assertEqual(self.run_menu('')['mode'], 'Create a room (host)')
        self.assertEqual(self.run_menu('', SSBU_NET_MODE='launcher')['mode'], 'As launched')   # (join-netplay.sh...)
        self.run_menu('W', SSBU_NET_MODE='launcher')   # (played as launched: saved untouched... by gpu_menu.c, file_mode)
        out = self.run_menu('A')
        self.assertEqual(out['MENU_MODE'], 'host')
        self.assertEqual(self.run_menu('', SSBU_NET_MENU_MODE='join')['mode'], 'Join a room')   # (F8: the mode in use)

    def test_apply_host_and_join(self):
        out = self.run_menu('drA', SSBU_NET_RELAY='lobby.example:1')
        self.assertEqual((out['HOST'], out['RELAY'], out['PORT'], out['ROOM'], out['NAME']), ('1', '(unset)', '39420', 'smash', 'tester'))
        out = self.run_menu('drrddd' + self.type('10.0.0.2') + 'A', SSBU_NET_LAN='1')
        self.assertEqual((out['HOST'], out['RELAY'], out['LAN']), ('(unset)', '10.0.0.2', '(unset)'))

    def test_as_launched_restores_the_launcher(self):
        env = dict(SSBU_NET_RELAY='smash.recomps.wtf:39420', SSBU_NET_ROOM='ourcode')
        out = self.run_menu('SdrAlA', **env)   # kept aside, hosted, then back to As launched
        self.assertEqual((out['mode'], out['HOST'], out['RELAY'], out['ROOM']), ('As launched', '(unset)', 'smash.recomps.wtf:39420', 'ourcode'))
        self.assertEqual(out['launched'], 'Online: smash.recomps.wtf:39420, code ourcode')
        self.assertEqual(self.run_menu('', SSBU_NET_LAN='1')['launched'], 'LAN mode (with a Switch)')
        self.assertEqual(self.run_menu('', SSBU_NET_HOST='1', SSBU_NET_ROOM='x')['launched'], 'Hosting room x')
        # started again (F8): the launcher's variables as kept, not as the last mode left them
        out = self.run_menu('A', SSBU_NET_LAUNCH_SAVED='1', SSBU_NET_LAUNCH_RELAY='=lobby:5', SSBU_NET_HOST='1')
        self.assertEqual((out['launched'], out['HOST'], out['RELAY']), ('Online: lobby:5', '(unset)', 'lobby:5'))

    def test_router_and_tips(self):
        out = self.run_menu('drp1')
        self.assertEqual(out['addrs'], '192.168.1.5:39420')
        self.assertEqual(out['router'], 'UPnP works - internet: 203.0.113.7:39420')
        self.assertIn('203.0.113.7:39420', out['tip'])
        out = self.run_menu('drp4', TEST_WAN='100.70.1.2')
        self.assertEqual(out['router'], 'behind another NAT / CGNAT (100.70.1.2)')
        self.assertIn('VPN', out['tip'])
        out = self.run_menu('drp2', TEST_VPN='100.101.1.1')
        self.assertEqual(out['addrs'], '192.168.1.5:39420   VPN 100.101.1.1:39420')
        self.assertIn('100.101.1.1:39420', out['tip'])
        self.assertEqual(self.run_menu('drp0')['router'], 'checking the router (UPnP)...')
        self.assertIn('Type the host', self.run_menu('drrp0')['tip'])


    def test_own_address_never_offered(self):
        out = self.run_menu('drrg')   # (this PC's room left out: the full one and "dojo")
        self.assertEqual(out['choices'], '2')
        self.ini.write_text('mode = join\nhost = 192.168.1.5:39420\nrecent = 127.0.0.1:39420 x\n')
        out = self.run_menu('gj0p0')   # (the last one is this PC: not chosen, nor offered)
        self.assertEqual((out['host'], out['choices']), ('192.168.1.9:39420', '2'))
        self.ini.unlink()
        out = self.run_menu('drrddd' + self.type('192.168.1.5') + 'p0')
        self.assertEqual(out['kind'], '3')
        self.assertIn('is this PC', out['tip'])

    def test_join_chooses_the_first_open_room(self):
        out = self.run_menu('drrgj0p0')   # (no last room: the first found with room for another, not the full one)
        self.assertEqual((out['host'], out['room'], out['auto'], out['kind']), ('192.168.1.9:39420', 'dojo', '3', '4'))
        self.assertIn('(2/8 players)', out['tip'])
        self.assertEqual(self.run_menu('drrgj0ua')['plays'], '1')   # (Play, from Connection: up)

    def test_room_list(self):
        rows = [self.run_menu('drrg' + 'd' * i)['row'] for i in range(4, 8)]
        self.assertEqual(rows, ['Room', 'Room', 'Refresh', 'Play'])   # (the full room and "dojo", this PC's left out)
        self.assertIn('\tfull\tFull\t', self.run_menu('drrg')['room0'])   # (the full one: first)
        out = self.run_menu('drrgdddddap0')   # (Join on it: chosen, and the game starts)
        self.assertEqual((out['plays'], out['host'], out['room'], out['row']), ('1', '192.168.1.9:39420', 'dojo', 'Play'))
        out = self.run_menu('drrgddddap0')   # (Join on the full one: chosen, no game)
        self.assertEqual((out['plays'], out['host'], out['row']), ('0', '192.168.1.7:39420', 'Room'))

    def test_no_play_row(self):
        out = self.run_menu('Ndrrgdddddap0')   # (Join on "dojo", no Play row: the room chosen, and the game starts)
        self.assertEqual((out['plays'], out['host'], out['room'], out['row']), ('1', '192.168.1.9:39420', 'dojo', 'Room'))
        out = self.run_menu('Ndrrgddddap0')    # (Join on the full one: chosen, no game)
        self.assertEqual((out['plays'], out['host']), ('0', '192.168.1.7:39420'))
        rows = [self.run_menu('Nudrr' + 'd' * i)['row'] for i in range(1, 6)]
        self.assertEqual(rows, ['Your name', 'Room name', 'Host address', 'Refresh', 'Connection'])   # (around, no Play)

    def test_room_pages(self):
        out = self.run_menu('drrm')   # (6 rooms: two pages of 4)
        self.assertEqual((out['pages'], out['page']), ('2', '1'))
        out = self.run_menu('drrmddddddddr')   # (Refresh's row, > : the second page)
        self.assertEqual((out['row'], out['page']), ('Refresh', '2'))
        self.assertIn('\troom4\t', out['room0'])
        out = self.run_menu('drrmddddddddrud')   # (the second page: 2 rooms, then Refresh)
        self.assertEqual(out['row'], 'Refresh')
        self.assertEqual(self.run_menu('drrmdddddddl')['page'], '2')   # (< on a room: around to the last page)
        out = self.run_menu('drrmdddddddr' + 'f')   # (on page 2, the rooms down to one: page 1, on that room)
        self.assertEqual((out['page'], out['row'], out['host']), ('1', 'Room', ''))
        self.assertIn('\tdojo\tOnline\tKim\'s room/192.168.1.9:39420\t2/8\tJoin', out['room0'])

    def test_refresh(self):
        self.assertEqual(self.run_menu('drrdddda')['refreshes'], '1')   # (Enter on Refresh)
        self.assertEqual(self.run_menu('drrdddda')['plays'], '0')

    def test_join_chooses_the_last_room(self):
        self.ini.write_text('mode = join\nhost = 10.0.0.2\nroom = club\nrecent = 10.0.0.2 club\n')
        out = self.run_menu('gj1p0')   # (asked, no answer yet)
        self.assertEqual((out['host'], out['auto'], out['kind']), ('10.0.0.2', '1', '5'))
        self.assertIn('Looking for the last room', out['tip'])
        out = self.run_menu('gj2p0')   # (it answers)
        self.assertEqual((out['host'], out['room'], out['auto'], out['kind']), ('10.0.0.2', 'club', '2', '4'))
        out = self.run_menu('gj3p0')   # (no room there: said, and the first open one instead)
        self.assertEqual((out['host'], out['auto'], out['kind']), ('192.168.1.9:39420', '3', '3'))
        self.assertIn('No room exists at 10.0.0.2', out['tip'])
        out = self.run_menu('j3p0')   # (no room there, none found either)
        self.assertEqual((out['host'], out['auto'], out['kind']), ('10.0.0.2', '4', '3'))
        self.assertIn('No room exists at 10.0.0.2', out['tip'])
        out = self.run_menu('j3j2p0')   # (back: chosen again)
        self.assertEqual((out['host'], out['auto']), ('10.0.0.2', '2'))

    def test_typed_address_is_kept_and_checked(self):
        out = self.run_menu('drrddd' + self.type('10.0.0.9') + 'gj3p0')
        self.assertEqual((out['host'], out['auto'], out['kind']), ('10.0.0.9', '0', '3'))
        self.assertEqual(out['tip'], 'No room exists at 10.0.0.9')
        out = self.run_menu('drrddd' + self.type('10.0.0.9') + 'gj2p0')
        self.assertEqual(out['kind'], '4')

    def run_logged(self, script, **env):
        base = {k: v for k, v in os.environ.items() if not k.startswith('SSBU_NET')}
        base.update(USER='tester', SSBU_NETPLAY_INI=str(self.ini))
        r = subprocess.run([str(self.exe), script], capture_output=True, text=True, cwd=self.dir.name, env={**base, **env}, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        return dict(kv.split('=', 1) for kv in r.stdout.rstrip('\n').split('|')), r.stderr

    def test_room_mods_defaults(self):
        out = self.run_menu('')
        self.assertEqual((out['share_mods'], out['room_mods'], out['room_mods_mode'], out['room_mods_rate'], out['host_id']),
                         ('1', '0', '0', str(4 << 20), ''))

    def test_room_mods_settings_read_and_kept(self):
        self.ini.write_text('mode = host\nroom_mods = never\nroom_mods_mode = overlay\nshare_mods = off\n'
                            'room_mods_rate = 512K\nhost_id = 9f3a00000000c1\n')
        out = self.run_menu('W')
        self.assertEqual((out['share_mods'], out['room_mods'], out['room_mods_mode'], out['room_mods_rate'], out['host_id']),
                         ('0', '2', '1', str(512 << 10), '009f3a00000000c1'))
        text = self.ini.read_text()   # (saved again: every key kept)
        for line in ('room_mods = never', 'room_mods_mode = overlay', 'share_mods = off', 'room_mods_rate = 512K', 'host_id = 009f3a00000000c1'):
            self.assertIn(line, text)
        self.assertEqual(self.run_menu('')['room_mods'], '2')

    def test_room_mods_bad_values(self):
        self.ini.write_text('room_mods = maybe\nroom_mods_mode = sideways\nshare_mods = yes\nroom_mods_rate = fast\nhost_id = xyz\n')
        out, log = self.run_logged('')
        self.assertEqual((out['share_mods'], out['room_mods'], out['room_mods_mode'], out['room_mods_rate'], out['host_id']),
                         ('1', '0', '0', str(4 << 20), ''))
        for key in ('room_mods = maybe', 'room_mods_mode = sideways', 'share_mods = yes', 'room_mods_rate = fast', 'host_id = xyz'):
            self.assertIn(key, log)
        self.assertEqual(self.run_menu('', )['room_mods_rate'], str(4 << 20))
        self.ini.write_text('room_mods_rate = 1K\n')   # (too slow to be meant)
        self.assertEqual(self.run_menu('')['room_mods_rate'], str(4 << 20))
        self.ini.write_text('room_mods_rate = 1.5M\n')
        self.assertEqual(self.run_menu('')['room_mods_rate'], str(int(1.5 * (1 << 20))))

    # ---- the Room mods row (host-mod-profiles) ----

    def test_room_mods_row_only_when_hosting(self):
        self.assertEqual(self.run_menu('P')['profile'], '(hidden)')       # (As launched)
        self.assertEqual(self.run_menu('Pdrr')['profile'], '(hidden)')    # (Join: the host decides)
        out = self.run_menu('Pdr')
        self.assertEqual((out['profile'], out['profile_info'], out['profile_warn'], out['host_profile']),
                         ('My mods', '2 mods, 3 MB', '0', 'own'))
        rows = [self.run_menu('Pdr' + 'd' * i)['row'] for i in range(1, 5)]
        self.assertEqual(rows, ['Your name', 'Room name', 'Room mods', 'UDP port'])   # (its line under it: not selectable)
        self.assertEqual(self.run_menu('dr')['profile'], '(hidden)')     # (no list: no row)

    def test_room_mods_row_cycles_and_is_saved(self):
        out = self.run_menu('Pdrddd' + 'r')
        self.assertEqual((out['profile'], out['profile_info'], out['host_profile']), ('Cup', '1 mod, 1 MB, 1 affects gameplay', 'profile:Cup'))
        out = self.run_menu('Pdrddd' + 'rr')
        self.assertEqual((out['profile'], out['profile_warn'], out['host_profile']), ('Olecci (host)', '1', 'host:00000000000000a1'))
        self.assertEqual(out['profile_info'], '5 mods, 40 MB - 41 days since you joined - deleting frees 12 MB')
        out = self.run_menu('Pdrddd' + 'l')   # (around: No mods last)
        self.assertEqual((out['profile'], out['host_profile']), ('No mods', 'none'))
        self.run_menu('Pdrddd' + 'rrW')
        self.assertIn('host_profile = host:00000000000000a1', self.ini.read_text())
        out = self.run_menu('P')   # (read back, hosting: chosen again)
        self.assertEqual((out['profile'], out['host_profile']), ('Olecci (host)', 'host:00000000000000a1'))

    def test_room_mods_profile_gone_or_not_understood(self):
        self.ini.write_text('mode = host\nhost_profile = profile:Torneo\n')
        out, log = self.run_logged('P')
        self.assertEqual((out['profile'], out['host_profile']), ('My mods', 'own'))
        self.assertIn('[mods] host profile profile:Torneo not found', log)
        self.assertEqual(self.run_menu('')['host_profile'], 'profile:Torneo')   # (no list yet: as netplay.ini says)
        for bad in ('mine', 'host:zz', 'host:0', 'profile:', 'profile:../x'):
            self.ini.write_text(f'mode = host\nhost_profile = {bad}\n')
            out, log = self.run_logged('')
            self.assertEqual(out['host_profile'], 'own', bad)
            self.assertIn(f'host_profile = {bad} not understood', log)

    def test_host_id_made_once(self):
        self.ini.write_text('mode = join\nname = Ana\nhost = 10.0.0.2\n')
        first = self.run_menu('I')['id']
        self.assertRegex(first, '^[0-9a-f]{16}$')
        self.assertNotEqual(first, '0' * 16)
        text = self.ini.read_text()
        self.assertIn(f'host_id = {first}', text)
        self.assertIn('mode = join', text)   # (the rest as it was)
        self.assertIn('name = Ana', text)
        self.assertEqual(self.run_menu('I')['id'], first)   # (the same one after)
        self.ini.write_text('name = Ana\n')                 # (the line deleted: another one)
        self.assertNotEqual(self.run_menu('I')['id'], first)

    def test_mods_that_can_desync_are_said(self):
        self.assertEqual(self.run_menu('')['mods'], '(hidden)')
        out = self.run_menu('', TEST_MODS_WARN='Online play can desync: Params changes more than looks')
        self.assertEqual(out['mods'], 'Online play can desync: Params changes more than looks')

if __name__ == '__main__':
    unittest.main()

    # The room's mods' limits on the host's page (a switch each, its number only while it is on)
    SIZE_ON, SIZE, RATE_ON, RATE = 'dr' + 'd' * 4, 'dr' + 'd' * 5, 'dr' + 'd' * 6, 'dr' + 'd' * 7

    def test_limits_shown_to_the_host_only(self):
        out = self.run_menu('dr')
        self.assertEqual((out['size_on'], out['size'], out['rate_on'], out['rate']), ('Limited', '4', 'Limited', '4'))
        for script in ('', 'drr'):   # (as launched, join)
            out = self.run_menu(script)
            self.assertEqual((out['size_on'], out['rate_on']), ('(hidden)', '(hidden)'))

    def test_switching_the_size_limit_off_greys_its_field(self):
        out = self.run_menu(self.SIZE_ON + 'r')
        self.assertEqual((out['size_on'], out['size_limit'], out['size_sel']), ('No limit', '0', '0'))
        self.assertTrue(out['size'].startswith('\x01No limit'), out['size'])
        out = self.run_menu(self.SIZE_ON + 'rd')   # (down skips the greyed field)
        self.assertEqual(out['row'], 'Mods speed limit')
        out = self.run_menu(self.SIZE_ON + 'a')    # (A turns a switch too, and stays on it)
        self.assertEqual((out['size_limit'], out['row']), ('0', 'Mods size limit'))
        self.assertEqual(self.run_menu(self.SIZE_ON + 'aa')['size_limit'], '1')

    def test_no_typing_while_there_is_no_limit(self):
        out = self.run_menu(self.RATE_ON + 'r' + 'd' + self.type('9'))
        self.assertEqual((out['rate_limit'], out['rate_sel'], out['row'], out['text'], out['room_mods_rate']), ('0', '0', 'Play', '0', str(4 << 20)))

    def test_typing_and_stepping_the_numbers(self):
        out = self.run_menu(self.SIZE + 'e' + self.type('16'))
        self.assertEqual((out['size'], out['room_mods_size'], out['text']), ('16_', '16', '1'))
        out = self.run_menu(self.SIZE + 'rr')
        self.assertEqual(out['room_mods_size'], '6')
        out = self.run_menu(self.SIZE + 'e' + self.type('x0'))   # (only digits; 0 is not a size: the last one stays)
        self.assertEqual((out['size'], out['room_mods_size']), ('0_', '4'))
        out = self.run_menu(self.RATE + 'e' + self.type('1.5'))
        self.assertEqual((out['rate'], out['room_mods_rate']), ('1.5_', str(int(1.5 * (1 << 20)))))
        out = self.run_menu(self.RATE + 'e' + self.type('1.5') + 'l')
        self.assertEqual((out['rate'], out['room_mods_rate']), ('1_', str(1 << 20)))
        self.assertEqual(self.run_menu(self.RATE + 'r')['room_mods_rate'], str(5 << 20))

    def test_limits_saved_and_read(self):
        out = self.run_menu(self.SIZE_ON + 'r' + 'dd' + 'r' + 'W')
        self.assertEqual((out['size_limit'], out['rate_limit']), ('0', '0'))
        text = self.ini.read_text()
        for line in ('room_mods_limit = off', 'room_mods_size = 4G', 'room_mods_rate_limit = off', 'room_mods_rate = 4M'):
            self.assertIn(line, text)
        self.ini.write_text('mode = host\nroom_mods_limit = on\nroom_mods_size = 12G\nroom_mods_rate_limit = off\nroom_mods_rate = 2M\n')
        out = self.run_menu('')
        self.assertEqual((out['size_limit'], out['room_mods_size'], out['rate_limit'], out['room_mods_rate']), ('1', '12', '0', str(2 << 20)))
        self.ini.write_text('room_mods_limit = maybe\nroom_mods_size = lots\n')
        out, log = self.run_logged('')
        self.assertEqual((out['size_limit'], out['room_mods_size']), ('1', '4'))
        self.assertIn('room_mods_limit = maybe', log)
        self.assertIn('room_mods_size = lots', log)
