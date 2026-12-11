"""tools/linux/bundle/scripts/preflight.sh: the AppImage's check before the game starts and its
--check (see tools/linux/appimage/AppRun). A made-up data folder whose game data is two small files,
and a PATH of its own: the dialog programs (zenity, kdialog, notify-send) and xdg-open are fakes that
write down how they were called and answer as the test says."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / 'tools/linux/bundle/scripts'
SAVE = 'save/0123456789abcdeffedcba9876543210'
# the programs the scripts use, linked into the test's PATH (the dialog programs left out: faked)
TOOLS = ('awk', 'find', 'date', 'mkdir', 'cp', 'mv', 'ls', 'stat', 'readlink', 'head', 'tail', 'dirname',
         'cat', 'mktemp', 'rm', 'grep', 'sed', 'sort', 'printf', 'env', 'bash', 'sh', 'touch', 'basename', 'tr')
FAKE = '''#!/bin/sh
{ printf '%s' "$(basename "$0") $*" | tr '\\n' ' '; echo; } >> "$FAKE_LOG"
name=$(basename "$0" | tr - _)
eval "out=\\${FAKE_OUT_$name:-}; rc=\\${FAKE_RC_$name:-0}"
[ -n "$out" ] && printf '%s\\n' "$out"
exit "$rc"
'''


@unittest.skipUnless(sys.platform.startswith('linux'), 'bash and a Linux layout')
class PreflightTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='preflight-test-')
        self.addCleanup(self.temp.cleanup)
        top = Path(self.temp.name)
        self.data, self.home, self.bin = top / 'data', top / 'home', top / 'bin'
        for d in (self.data / 'scripts', self.data / 'dump/modules', self.data / 'game', self.data / 'save',
                  self.home, self.bin):
            d.mkdir(parents=True)
        files = 'SSBU_NCA|pftest-base.nca|10|/nowhere\nSSBU_ROMFS_PATCH|pftest-patch.bin|6|/nowhere'
        common = (SCRIPTS / 'common.sh').read_text().replace('@ROMFS_KIND@', 'layered') \
            .replace('@ROMFS_OFFSET@', '0').replace('@ROMFS_FILES@', files)
        (self.data / 'scripts/common.sh').write_text(common)
        shutil.copy(SCRIPTS / 'preflight.sh', self.data / 'scripts/preflight.sh')
        (self.data / 'dump/modules/romfs.layers').write_bytes(b'map')
        (self.data / 'dump/modules/aoc.cfg').write_text('# add-on content\n1 01006A800016F001 v1\n2 x\n')
        for tool in TOOLS:
            path = shutil.which(tool)
            if path:
                (self.bin / tool).symlink_to(path)
        self.log = top / 'fake.log'

    # the game's files, the save, the dialog programs this "PC" has
    def game(self, patch_size=6):
        (self.data / 'game/pftest-base.nca').write_bytes(b'0' * 10)
        (self.data / 'game/pftest-patch.bin').write_bytes(b'0' * patch_size)

    def save(self):
        (self.data / SAVE / 'save_data').mkdir(parents=True)
        (self.data / SAVE / 'save_data/system_data.bin').write_bytes(b's')

    def fakes(self, *names):
        for name in names:
            (self.bin / name).write_text(FAKE)
            (self.bin / name).chmod(0o755)

    def run_check(self, call='preflight_run', tty=False, answers=None, stdin='', display=True):
        env = {'PATH': str(self.bin), 'HOME': str(self.home), 'FAKE_LOG': str(self.log),
               'PREFLIGHT_TTY': '1' if tty else '0', 'LC_ALL': 'C'}
        if display:
            env['DISPLAY'] = ':0'
        for prog, (out, rc) in (answers or {}).items():
            env[f'FAKE_OUT_{prog.replace("-", "_")}'] = out
            env[f'FAKE_RC_{prog.replace("-", "_")}'] = str(rc)
        script = ('set +u; . ./scripts/common.sh; . ./scripts/preflight.sh; '
                  'check_libraries() { return 0; }; ' + call)
        r = subprocess.run([shutil.which('bash'), '-c', script], cwd=self.data, env=env, input=stdin,
                           capture_output=True, text=True, timeout=60)
        return r

    def calls(self):
        """The fakes' calls, but for the note that the game's data is being searched for (each PC's
        first start: romfs.cfg not written yet)."""
        lines = self.log.read_text().splitlines() if self.log.exists() else []
        return [c for c in lines if 'Looking for the game data' not in c]

    # ---- the game --------------------------------------------------------------------------------

    def test_all_well_starts_without_a_dialog(self):
        self.game()
        self.save()
        self.fakes('zenity', 'notify-send')
        r = self.run_check()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.calls(), [])
        self.assertIn('pftest-patch.bin', (self.data / 'dump/modules/romfs.cfg').read_text())

    def test_game_missing_is_an_error_dialog_and_no_start(self):
        (self.data / 'game/pftest-base.nca').write_bytes(b'0' * 10)
        self.save()
        self.fakes('zenity', 'notify-send')
        r = self.run_check()
        self.assertEqual(r.returncode, 1)
        zen = [c for c in self.calls() if c.startswith('zenity')]
        self.assertEqual(len(zen), 1, self.calls())
        self.assertIn('--error', zen[0])
        self.assertIn('pftest-patch.bin (0.0 GB)', zen[0])
        self.assertNotIn('pftest-base.nca (', zen[0])
        self.assertIn(f'{self.data}/game/', zen[0])
        self.assertIn('--extra-button=Open the game folder', zen[0])
        self.assertIn('[error] The game data is missing', (self.data / 'build/preflight.log').read_text())

    def test_game_missing_offers_to_open_its_folder(self):
        self.fakes('zenity', 'xdg-open')
        self.run_check(answers={'zenity': ('Open the game folder', 1)})
        self.assertIn(f'xdg-open {self.data}/game', self.calls())

    def test_game_missing_offers_the_save_and_cache_folders(self):
        self.fakes('zenity', 'xdg-open')
        self.run_check(answers={'zenity': ('Open the save and cache folders', 1)})
        opened = [c for c in self.calls() if c.startswith('xdg-open')]
        self.assertEqual(sorted(opened), sorted(f'xdg-open {self.data}/{d}' for d in ('game', 'save', 'dump')))
        self.assertTrue((self.data / 'dump/spirvcache').is_dir())

    def test_game_of_another_version(self):
        self.game(patch_size=4)
        self.fakes('zenity')
        r = self.run_check()
        self.assertEqual(r.returncode, 1)
        self.assertIn(f'{self.data}/game/pftest-patch.bin is 0.0 GB: another version of the game', self.calls()[0])

    def test_game_missing_in_a_terminal_is_text(self):
        self.fakes('zenity')
        r = self.run_check(tty=True)
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.calls(), [])
        self.assertIn('ERROR: The game data is missing', r.stdout)
        self.assertIn(f'game:   {self.data}/game/', r.stdout)

    def test_skipped_on_request(self):
        self.fakes('zenity')
        r = subprocess.run([shutil.which('bash'), '-c', 'set +u; . ./scripts/common.sh; . ./scripts/preflight.sh; '
                            'preflight_run'], cwd=self.data, capture_output=True, text=True,
                           env={'PATH': str(self.bin), 'HOME': str(self.home), 'FAKE_LOG': str(self.log),
                                'WINDOWSMASH_NO_PREFLIGHT': '1', 'DISPLAY': ':0'})
        self.assertEqual(r.returncode, 0)
        self.assertEqual(self.calls(), [])

    def test_game_found_in_the_data_folder_before_a_removable_drive(self):
        usb = Path(self.temp.name) / 'media/USB'
        usb.mkdir(parents=True)
        (usb / 'pftest-base.nca').write_bytes(b'0' * 10)
        (usb / 'pftest-patch.bin').write_bytes(b'0' * 6)
        self.game()
        self.save()
        self.fakes('zenity')
        r = self.run_check(f'GAME_SEARCH_DIRS=("$PWD/game" "{usb.parent}"); REMOVABLE_DIRS=("{usb.parent}"); preflight_run')
        self.assertEqual(r.returncode, 0)
        self.assertEqual(self.calls(), [])
        self.assertIn(f'{self.data}/game/pftest-base.nca', (self.data / 'dump/modules/romfs.cfg').read_text())

    def test_game_on_a_removable_drive_warns(self):
        usb = Path(self.temp.name) / 'media/USB'
        usb.mkdir(parents=True)
        (usb / 'pftest-base.nca').write_bytes(b'0' * 10)
        (usb / 'pftest-patch.bin').write_bytes(b'0' * 6)
        self.save()
        self.fakes('zenity')
        r = self.run_check(f'GAME_SEARCH_DIRS=("$PWD/game" "{usb.parent}"); REMOVABLE_DIRS=("{usb.parent}"); preflight_run')
        self.assertEqual(r.returncode, 0)
        [zen] = self.calls()
        self.assertIn('--warning', zen)
        self.assertIn('read from a removable drive', zen)
        r = self.run_check(f'REMOVABLE_DIRS=("{usb.parent}"); preflight_report', tty=True)
        self.assertEqual(r.returncode, 2)
        self.assertIn('[WARN] Game data', r.stdout)

    # ---- the DLC ---------------------------------------------------------------------------------

    def dlc_dialog(self):
        return [c for c in self.calls() if c.startswith('zenity')]

    def test_dlc_listed_no_warning(self):
        self.game()
        self.save()
        self.fakes('zenity')
        self.assertEqual(self.run_check().returncode, 0)
        self.assertEqual(self.dlc_dialog(), [])

    def test_no_aoc_cfg_warns_and_starts(self):
        self.game()
        self.save()
        (self.data / 'dump/modules/aoc.cfg').unlink()
        self.fakes('zenity')
        r = self.run_check()
        self.assertEqual(r.returncode, 0)
        [zen] = self.dlc_dialog()
        self.assertIn('--warning', zen)
        self.assertIn('is missing', zen)
        self.assertIn("--extra-button=Don't warn about DLC again", zen)

    def test_comments_only_aoc_cfg_warns(self):
        self.game()
        self.save()
        (self.data / 'dump/modules/aoc.cfg').write_text('# nothing\n0 zero\n')
        self.fakes('zenity')
        self.run_check()
        self.assertIn('lists none', self.dlc_dialog()[0])

    def test_dlc_warning_turned_off(self):
        self.game()
        self.save()
        (self.data / 'dump/modules/aoc.cfg').unlink()
        self.fakes('zenity')
        self.run_check(answers={'zenity': ("Don't warn about DLC again", 1)})
        self.assertTrue((self.data / '.preflight-no-dlc').exists())
        self.log.unlink()
        self.assertEqual(self.run_check().returncode, 0)
        self.assertEqual(self.calls(), [])
        r = self.run_check('preflight_report', tty=True)
        self.assertIn('[WARN] No DLC', r.stdout)

    # ---- the save --------------------------------------------------------------------------------

    def test_no_save_is_a_note_and_starts(self):
        self.game()
        self.fakes('zenity')
        r = self.run_check()
        self.assertEqual(r.returncode, 0)
        [zen] = self.calls()
        self.assertIn('--info', zen)
        self.assertIn('the game makes a new one', zen)
        self.assertIn('--extra-button=Open the save and cache folders', zen)

    def test_no_save_open_folders_does_not_start(self):
        self.game()
        self.fakes('zenity', 'xdg-open')
        r = self.run_check(answers={'zenity': ('Open the save and cache folders', 1)})
        self.assertEqual(r.returncode, 1)
        self.assertIn(f'xdg-open {self.data}/save', self.calls())
        self.assertIn(f'xdg-open {self.data}/dump', self.calls())

    def test_save_and_dlc_notes_in_one_dialog(self):
        self.game()
        (self.data / 'dump/modules/aoc.cfg').unlink()
        self.fakes('zenity')
        self.run_check()
        [zen] = self.calls()
        self.assertIn('--warning', zen)
        self.assertIn('the game makes a new one', zen)
        self.assertIn('No DLC', zen)

    def stray(self):
        (self.data / 'save/save_data').mkdir()
        (self.data / 'save/save_data/system_data.bin').write_bytes(b'mine')

    def test_stray_save_moved_into_place(self):
        self.game()
        self.stray()
        self.fakes('zenity')
        r = self.run_check(answers={'zenity': ('Move save_data into place', 1)})
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / SAVE / 'save_data/system_data.bin').read_bytes(), b'mine')
        self.assertFalse((self.data / 'save/save_data').exists())
        [backup] = (self.data / 'save_backups').iterdir()
        self.assertTrue(backup.name.startswith('preflight-'))
        self.assertEqual((backup / 'save_data/system_data.bin').read_bytes(), b'mine')

    def test_stray_save_quit_changes_nothing(self):
        self.game()
        self.stray()
        self.fakes('zenity')
        r = self.run_check(answers={'zenity': ('Quit', 1)})
        self.assertEqual(r.returncode, 1)
        self.assertTrue((self.data / 'save/save_data/system_data.bin').exists())
        self.assertFalse((self.data / SAVE).exists())
        self.assertFalse((self.data / 'save_backups').exists())

    def test_stray_save_continue(self):
        self.game()
        self.stray()
        self.fakes('zenity')
        r = self.run_check()   # (OK: the default)
        self.assertEqual(r.returncode, 0)
        self.assertTrue((self.data / 'save/save_data').exists())

    def test_stray_other_folder_offers_no_move(self):
        self.game()
        (self.data / 'save/somethingelse').mkdir()
        self.fakes('zenity')
        self.run_check()
        [zen] = self.calls()
        self.assertIn('somethingelse', zen)
        self.assertNotIn('Move save_data', zen)

    def test_stray_save_no_way_to_ask(self):
        self.game()
        self.stray()
        self.fakes('notify-send')
        r = self.run_check()
        self.assertEqual(r.returncode, 0)
        self.assertTrue((self.data / 'save/save_data').exists())
        self.assertIn('chosen: Continue with a new save', (self.data / 'build/preflight.log').read_text())

    def test_stray_save_in_a_terminal(self):
        self.game()
        self.stray()
        r = self.run_check(tty=True, stdin='1\n')
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue((self.data / SAVE / 'save_data').exists())

    # ---- how notices are shown -------------------------------------------------------------------

    def test_kdialog_without_zenity(self):
        self.game()
        self.fakes('kdialog')
        self.run_check()
        [kd] = self.calls()
        self.assertTrue(kd.startswith('kdialog'), kd)
        self.assertIn('the game makes a new one', kd)

    def test_notify_send_last(self):
        self.fakes('notify-send')
        self.assertEqual(self.run_check().returncode, 1)
        self.assertTrue(any('-u critical' in c for c in self.calls()), self.calls())

    def test_no_display_only_the_log(self):
        self.fakes('zenity', 'kdialog', 'notify-send')
        self.assertEqual(self.run_check(display=False).returncode, 1)
        self.assertEqual(self.calls(), [])
        self.assertIn('The game data is missing', (self.data / 'build/preflight.log').read_text())

    # ---- --check ---------------------------------------------------------------------------------

    def test_report_all_well(self):
        self.game()
        self.save()
        (self.data / 'netplay_id.txt').write_text('aaaa bbbb\n')
        r = self.run_check('preflight_report', tty=True)
        self.assertEqual(r.returncode, 0, r.stdout)
        out = r.stdout
        self.assertIn(f'data folder: {self.data}', out)
        self.assertIn('[ OK ] Game data: pftest-base.nca', out)
        self.assertIn('[ OK ] DLC: 2', out)
        self.assertIn('[ OK ] Save:', out)
        self.assertIn('[ OK ] Libraries and Vulkan driver', out)
        self.assertIn('[INFO] Netplay id: aaaa bbbb', out)

    def test_report_warnings(self):
        self.game()
        r = self.run_check('preflight_report', tty=True)
        self.assertEqual(r.returncode, 0)   # (no save: INFO only)
        (self.data / 'dump/modules/aoc.cfg').unlink()
        r = self.run_check('preflight_report', tty=True)
        self.assertEqual(r.returncode, 2)

    def test_report_game_missing(self):
        r = self.run_check('preflight_report', tty=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn('[FAIL] The game data is missing', r.stdout)
        self.assertIn('         - pftest-base.nca', r.stdout)

    def test_report_changes_nothing(self):
        self.game()
        self.stray()
        self.fakes('zenity')
        r = self.run_check('preflight_report')
        self.assertEqual(r.returncode, 2)
        self.assertTrue((self.data / 'save/save_data').exists())
        self.assertTrue(any(c.startswith('zenity --text-info') for c in self.calls()), self.calls())

    def test_report_libraries_missing(self):
        self.game()
        self.save()
        r = self.run_check('check_libraries() { echo "No Vulkan driver"; return 1; }; preflight_report', tty=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn('[FAIL] No Vulkan driver', r.stdout)


if __name__ == '__main__':
    unittest.main()


@unittest.skipUnless(sys.platform.startswith('linux'), 'bash and a Linux layout')
class PrepareTests(unittest.TestCase):
    """AppRun's prepare: the data folder laid out once for each AppImage, its links through .appimage."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='prepare-test-')
        self.addCleanup(self.temp.cleanup)
        top = Path(self.temp.name)
        self.appdir, self.data, self.image = top / 'AppDir', top / 'data', top / 'WindowSmash.AppImage'
        game = self.appdir / 'game'
        for d in ('dump/modules', 'dump/shadercache', 'scripts'):
            (game / d).mkdir(parents=True)
        (game / 'ssbu').write_bytes(b'elf')
        (game / 'dump/modules/main.reloc.bin').write_bytes(b'reloc')
        (game / 'dump/shadercache/v13_a.dxbc').write_bytes(b'shader')
        (game / 'run.sh').write_text('echo run\n')
        (game / 'display.ini').write_text('renderer = vulkan\n')
        (game / '.appimage-files').write_text('link ssbu\nlink dump/modules/main.reloc.bin\ncopy run.sh\n'
                                              'keep display.ini\nseed dump/shadercache\n')
        shutil.copy(ROOT / 'tools/linux/appimage/AppRun', self.appdir / 'AppRun')
        self.image.write_bytes(b'appimage v1')

    def prepare(self):
        env = dict(os.environ, APPDIR=str(self.appdir), APPIMAGE=str(self.image),
                   WINDOWSMASH_HOME=str(self.data), HOME=self.temp.name)
        r = subprocess.run(['bash', str(self.appdir / 'AppRun'), '--prepare'], env=env,
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_links_go_through_the_mount_link(self):
        self.prepare()
        self.assertEqual(os.readlink(self.data / '.appimage'), str(self.appdir))
        self.assertEqual(os.readlink(self.data / 'dump/modules/main.reloc.bin'),
                         '../../.appimage/game/dump/modules/main.reloc.bin')
        self.assertEqual((self.data / 'dump/modules/main.reloc.bin').read_bytes(), b'reloc')
        self.assertEqual(os.readlink(self.data / 'ssbu'), '.appimage/game/ssbu')
        self.assertTrue((self.data / 'dump/shadercache/v13_a.dxbc').is_file())
        self.assertTrue((self.data / '.appimage-stamp').is_file())

    def test_same_appimage_only_the_mount_link(self):
        self.prepare()
        (self.data / 'run.sh').write_text('mine\n')               # (not copied again: the same AppImage)
        (self.data / 'dump/shadercache/v13_a.dxbc').unlink()       # (not seeded again)
        (self.data / 'display.ini').unlink()                       # (a setting: brought back)
        moved = Path(self.temp.name) / 'mount2'
        self.appdir.rename(moved)                                  # (the mount, somewhere else this time)
        self.appdir = moved
        self.prepare()
        self.assertEqual((self.data / 'run.sh').read_text(), 'mine\n')
        self.assertFalse((self.data / 'dump/shadercache/v13_a.dxbc').exists())
        self.assertEqual((self.data / 'display.ini').read_text(), 'renderer = vulkan\n')
        self.assertEqual((self.data / 'dump/modules/main.reloc.bin').read_bytes(), b'reloc')

    def test_another_appimage_lays_it_out_again(self):
        self.prepare()
        (self.data / 'run.sh').write_text('old\n')
        self.image.write_bytes(b'appimage v2, longer')
        self.prepare()
        self.assertEqual((self.data / 'run.sh').read_text(), 'echo run\n')

    def test_old_absolute_links_made_again(self):
        (self.data / 'dump/modules').mkdir(parents=True)
        (self.data / 'dump/modules/main.reloc.bin').symlink_to('/tmp/.mount_gone/game/dump/modules/main.reloc.bin')
        (self.data / '.appimage-files').write_text('link dump/modules/main.reloc.bin\n')
        self.prepare()
        self.assertEqual((self.data / 'dump/modules/main.reloc.bin').read_bytes(), b'reloc')

    def test_without_an_appimage_file_laid_out_each_time(self):
        self.image.unlink()
        self.prepare()
        self.assertFalse((self.data / '.appimage-stamp').exists())
        (self.data / 'run.sh').write_text('old\n')
        self.prepare()
        self.assertEqual((self.data / 'run.sh').read_text(), 'echo run\n')

    # ---- --import brings the mods and their settings (openspec mod-room-consistency) ---------------
    def test_import_brings_the_mods_and_their_settings(self):
        pkg = Path(self.temp.name) / 'ssbu-linux'
        for path, text in {'mods/Midna/fighter/lucas/model/body/c00/model.numdlb': 'midna',
                           'mods/.Mettaton NEO/fighter/samus/model/body/c00/model.numdlb': 'off',
                           'mods/KitBodega/fighter/rockman/model/body/c01/model.numdlb': 'theirs',
                           'mods/windowsmash.toml': '[mod."Midna"]\nlucas.c00 = "c04"\n',
                           'cache/mods/verdicts.txt': '0000000000000001\tfix\tMidna\n'}.items():
            (pkg / path).parent.mkdir(parents=True, exist_ok=True)
            (pkg / path).write_text(text)
        mine = self.data / 'mods/KitBodega/fighter/rockman/model/body/c01/model.numdlb'
        mine.parent.mkdir(parents=True)
        mine.write_text('mine')
        (self.data / 'mods/windowsmash.toml').write_text('[mod."Midna"]\nlucas.c00 = "c05"\n')
        env = dict(os.environ, APPDIR=str(self.appdir), APPIMAGE=str(self.image), WINDOWSMASH_HOME=str(self.data), HOME=self.temp.name)
        r = subprocess.run(['bash', str(self.appdir / 'AppRun'), '--import', str(pkg)], env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn('2 mods copied', r.stdout)
        self.assertEqual((self.data / 'mods/Midna/fighter/lucas/model/body/c00/model.numdlb').read_text(), 'midna')
        self.assertTrue((self.data / 'mods/.Mettaton NEO').is_dir())     # (a disabled one too, still disabled)
        self.assertEqual(mine.read_text(), 'mine')                       # (a mod it has: not mixed with the other's)
        self.assertEqual((self.data / 'mods/windowsmash.toml').read_text(), '[mod."Midna"]\nlucas.c00 = "c04"\n')
        self.assertEqual((self.data / 'mods/windowsmash.toml.before-import').read_text(), '[mod."Midna"]\nlucas.c00 = "c05"\n')
        self.assertEqual((self.data / 'cache/mods/verdicts.txt').read_text(), '0000000000000001\tfix\tMidna\n')
        self.assertFalse((self.data / 'cache/mods/verdicts.txt.before-import').exists())   # (none here before)
        self.assertEqual((self.data / '.package-folder').read_text().strip(), str(pkg))


@unittest.skipUnless(sys.platform.startswith('linux'), 'bash and a Linux layout')
class ModsElsewhereTests(unittest.TestCase):
    """scripts/common.sh's mods_elsewhere: the AppImage's data folder and an ssbu-linux folder, their mods set
    otherwise, said (openspec mod-room-consistency)."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='elsewhere-test-')
        self.addCleanup(self.temp.cleanup)
        top = Path(self.temp.name)
        self.pkg, self.data = top / 'ssbu-linux', top / 'data'
        for d in (self.pkg, self.data):
            (d / 'scripts').mkdir(parents=True)
            shutil.copy(SCRIPTS / 'common.sh', d / 'scripts/common.sh')
            for m in ('Midna', 'Skull Kid', 'Only Here'):
                (d / 'mods' / m).mkdir(parents=True)
        (self.data / '.appimage-files').write_text('copy run.sh\n')

    def put(self, folder, toml=None, verdicts=None):
        if toml is not None:
            (folder / 'mods/windowsmash.toml').write_text(toml)
        if verdicts is not None:
            (folder / 'cache/mods').mkdir(parents=True, exist_ok=True)
            (folder / 'cache/mods/verdicts.txt').write_text('# WindowSmash: ...\n' + verdicts)

    def elsewhere(self, folder):
        env = {'PATH': os.environ['PATH'], 'HOME': self.temp.name, 'WINDOWSMASH_HOME': str(self.data), 'LC_ALL': 'C'}
        r = subprocess.run(['bash', '-c', 'set +u; . ./scripts/common.sh; mods_elsewhere'], cwd=folder, env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.stderr, '')
        return r.stdout.splitlines()

    def test_the_package_tells_the_appimages_differences(self):
        self.put(self.pkg, '[mod."Midna"]\nlucas.c00 = "c04"\nlucas.c00.name = "Midna"\n', '00aa\tfix\tMidna\n00bb\tfix\tSkull Kid\n')
        self.put(self.data, '[mod."Midna"]\nlucas.c00 = "c05"\nlucas.c00.name = "Other"\n', '00aa\tkeep\tMidna\n00bb\tfix\tSkull Kid\n')
        out = self.elsewhere(self.pkg)
        self.assertTrue(out[0].startswith(f'Mods set otherwise in {self.data} '), out)
        self.assertEqual(out[1:], [f'  Midna: check fix here, keep in {self.data}', f'  Midna: lucas.c00 c04 here, c05 in {self.data}'])
        self.assertEqual((self.data / '.package-folder').read_text().strip(), str(self.pkg))   # (the AppImage's knows of it now)
        back = self.elsewhere(self.data)
        self.assertEqual(back[1:], [f'  Midna: check keep here, fix in {self.pkg}', f'  Midna: lucas.c00 c05 here, c04 in {self.pkg}'])

    def test_a_move_in_one_only_and_a_mod_in_one_only(self):
        self.put(self.pkg, '[mod."Midna"]\nlucas.c00 = "c04"\n[mod."Only Here"]\nmario.c01 = "off"\n')
        (self.data / 'mods/Only Here').rmdir()
        self.assertEqual(self.elsewhere(self.pkg)[1:], [f'  Midna: lucas.c00 c04 here, as it is in {self.data}'])

    def test_the_same_says_nothing(self):
        for d in (self.pkg, self.data):
            self.put(d, '[mod."Midna"]\nlucas.c00 = "c04"\n', '00aa\tfix\tMidna\n')
        self.assertEqual(self.elsewhere(self.pkg), [])

    def test_no_other_folder_says_nothing(self):
        (self.data / '.appimage-files').unlink()   # (not an AppImage's data folder)
        self.put(self.pkg, '[mod."Midna"]\nlucas.c00 = "c04"\n')
        self.assertEqual(self.elsewhere(self.pkg), [])
        self.assertEqual(self.elsewhere(self.data), [])   # (the data folder knows of no package)
