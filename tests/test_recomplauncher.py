"""(#207) The RecompLauncher manifest shipped with each release."""
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import recomplauncher  # noqa: E402


class RecompLauncherManifestTests(unittest.TestCase):
    def test_manifest_starts_the_packaged_launcher_and_backs_up_small_user_files(self):
        manifest = recomplauncher.manifest("1.2.3")
        self.assertEqual(manifest["format"], 1)
        self.assertEqual(manifest["repo"], "Vnnc1/MK8-online")
        # Windows zip root, the Linux AppImage asset (rebound by RecompLauncher) and the tarball's AppRun.
        self.assertEqual(manifest["start"]["program"],
                         ["Launcher.exe", "MK8-online-1.2.3-linux-x86_64.AppImage", "AppRun"])
        self.assertNotIn("args", manifest["start"])
        for path in manifest["saves"]:
            self.assertRegex(path, r"^\{(install|home)\}/")
            self.assertNotIn("..", path)
            # Saves, settings and Mii profiles only: never imports, builds, tools or keys.
            self.assertFalse(re.search(r"imports|builds|native-tools|prod\.keys|game-data", path), path)
        self.assertIn("{install}/portable/data/user*/save", manifest["saves"])
        self.assertIn("{home}/.local/share/MK8-online/user*/save", manifest["saves"])
        self.assertEqual(manifest["exit_codes"], {"0": "ok"})
        allowed = {"$schema", "format", "name", "repo", "inputs", "start", "prepare", "config", "settings", "groups",
                   "folders", "saves", "games", "actions", "exit_codes", "looks", "mods", "system"}
        self.assertFalse(set(manifest) - allowed)

    def test_write_places_the_file_at_the_package_root(self):
        with tempfile.TemporaryDirectory() as folder:
            path = recomplauncher.write(folder, "1.2.3")
            self.assertEqual(path, Path(folder) / "recomplauncher.json")
            self.assertEqual(json.loads(path.read_text(encoding="utf-8")), recomplauncher.manifest("1.2.3"))
            self.assertLess(path.stat().st_size, 1024 * 1024)

    def test_packagers_ship_the_manifest(self):
        windows = (ROOT / "scripts/package-launcher.py").read_text(encoding="utf-8")
        self.assertIn("archive.writestr(RECOMPLAUNCHER", windows)
        linux = (ROOT / "scripts/release-linux.py").read_text(encoding="utf-8")
        self.assertIn("write_recomplauncher(app, version)", linux)


if __name__ == "__main__":
    unittest.main()
