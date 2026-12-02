"""(#207) recomplauncher.json for each release: RecompLauncher (https://recomplauncher.com/sdk) starts the
launcher, backs up the saves and leaves updates to itself (apps/launcher/src/update.rs RECOMPLAUNCHER=1).

The launcher keeps preparing the game from the player's own files; there is no Easy Setup step yet.
Packaging writes the file beside Launcher.exe in the Windows zip (scripts/package-launcher.py) and at the
AppDir root of the Linux AppImage and tarball (scripts/release-linux.py).
"""
import json
from pathlib import Path
import sys

SCHEMA = "https://recomplauncher.com/schema/recomplauncher.json"
REPO = "Vnnc1/MK8-online"
NAME = "recomplauncher.json"
# Account saves, game settings and Mii profiles; small files only (tools, imports and builds stay out).
KEEP = ("user*/save", "user*/mk8d.ini", "mii-profile.json", "profiles")
# Windows portable data (apps/launcher/src/main.rs: portable/data); Linux default data root
# (apps/launcher/src/installer_linux.rs: $HOME/.local/share/MK8-online).
DATA = ("{install}/portable/data", "{home}/.local/share/MK8-online")


def manifest(version):
    return {
        "$schema": SCHEMA,
        "format": 1,
        "name": "MK8-online",
        "repo": REPO,
        "start": {"program": ["Launcher.exe", f"MK8-online-{version}-linux-x86_64.AppImage", "AppRun"]},
        "saves": [f"{root}/{path}" for root in DATA for path in KEEP],
        "exit_codes": {"0": "ok"},
        # Vulkan 1.3: upstream runtime/nvn/vulkan/device.c skips older devices. Linux builds on Ubuntu 24.04.
        "system": {"windows": {"version": "10", "graphics": {"vulkan": "1.3"}},
                   "linux": {"glibc": "2.39", "graphics": {"vulkan": "1.3"}}},
    }


def write(folder, version):
    path = Path(folder) / NAME
    path.write_text(json.dumps(manifest(version), indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return path


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: recomplauncher.py <folder> <version>")
    print(write(sys.argv[1], sys.argv[2]))
