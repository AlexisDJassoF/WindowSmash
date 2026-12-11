"""tools/linux/build_appimage.py's refresh_play_folder: the ssbu-linux folder the AppImage is written beside
gets the AppImage's launchers and scripts/, its own lines naming the game's data kept (openspec
mod-room-consistency: that folder's common.sh had been left weeks behind the AppImage's)."""
from pathlib import Path
import importlib.util
import os
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools/linux'))
spec = importlib.util.spec_from_file_location('build_appimage', ROOT / 'tools/linux/build_appimage.py')
build_appimage = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build_appimage)

COMMON = '''# Shared by the launchers
ROMFS_KIND="layered"
ROMFS_OFFSET=""
ROMFS_FILES='SSBU_NCA|base.nca|14531444736|{where}
SSBU_ROMFS_PATCH|romfs_patch.bin|3838656720|{where}'
ROMFS_MAP=dump/modules/romfs.layers

{body}
'''


class RefreshPlayFolderTests(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='refresh-test-')
        self.addCleanup(d.cleanup)
        top = Path(d.name)
        self.game, self.play = top / 'AppDir/game', top / 'ssbu-linux'
        for folder, where, body in ((self.game, '/build/pc', 'mods_elsewhere() { :; }'), (self.play, '/home/me/game', 'old() { :; }')):
            (folder / 'scripts').mkdir(parents=True)
            (folder / 'scripts/common.sh').write_text(COMMON.format(where=where, body=body))
        (self.game / 'scripts/preflight.sh').write_text('preflight_run() { :; }\n')
        (self.game / 'run.sh').write_text('new run\n')
        (self.play / 'run.sh').write_text('old run\n')
        (self.game / 'README-LINUX.md').write_text('doc\n')
        (self.play / 'mods').mkdir()
        (self.play / 'mods/windowsmash.toml').write_text('[mod."Midna"]\n')

    def test_launchers_and_scripts_made_the_appimages(self):
        changed = build_appimage.refresh_play_folder(str(self.game), str(self.play))
        self.assertEqual(changed, ['run.sh', 'scripts/common.sh', 'scripts/preflight.sh'])
        self.assertEqual((self.play / 'run.sh').read_text(), 'new run\n')
        self.assertTrue(os.access(self.play / 'run.sh', os.X_OK))
        common = (self.play / 'scripts/common.sh').read_text()
        self.assertIn('mods_elsewhere() { :; }', common)       # (the AppImage's functions)
        self.assertIn('|/home/me/game', common)                 # (its own game data kept)
        self.assertNotIn('/build/pc', common)
        self.assertEqual((self.play / 'scripts/preflight.sh').read_text(), 'preflight_run() { :; }\n')
        self.assertFalse((self.play / 'README-LINUX.md').exists())   # (only launchers and scripts/)
        self.assertEqual((self.play / 'mods/windowsmash.toml').read_text(), '[mod."Midna"]\n')
        self.assertEqual(build_appimage.refresh_play_folder(str(self.game), str(self.play)), [])   # (the same: nothing again)

    def test_a_folder_that_is_not_a_package_is_left_alone(self):
        (self.play / 'scripts/common.sh').unlink()
        self.assertEqual(build_appimage.refresh_play_folder(str(self.game), str(self.play)), [])
        self.assertEqual((self.play / 'run.sh').read_text(), 'old run\n')


if __name__ == '__main__':
    unittest.main()
