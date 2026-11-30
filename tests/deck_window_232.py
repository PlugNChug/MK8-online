"""One-run Steam Deck probe: mark only this launch's game window for Gamescope."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time


def shortcut_id():
    game = os.environ.get("SteamGameId", "")
    if game.isdecimal():
        packed = int(game)
        if packed < 1 << 64 and packed & 0xffffffff == 0x02000000:
            return packed >> 32
    app = os.environ.get("SteamAppId", "")
    return int(app) if app.isdecimal() and 0 < int(app) < 1 << 32 else 0


def our_game(pid, launcher):
    try:
        if Path(f"/proc/{pid}/exe").resolve(strict=True).name != "mk8drecomp":
            return False
        while pid > 1 and pid != launcher:
            status = Path(f"/proc/{pid}/status").read_text()
            pid = int(next(s.split()[1] for s in status.splitlines() if s.startswith("PPid:")))
        return pid == launcher
    except (OSError, ValueError, StopIteration):
        return False


def mark_window(launcher, app_id):
    found = subprocess.run(["xdotool", "search", "--onlyvisible", "--classname", ".*"],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    for window in found.stdout.split():
        pid = subprocess.run(["xdotool", "getwindowpid", window], capture_output=True, text=True)
        if not pid.stdout.strip().isdecimal() or not our_game(int(pid.stdout), launcher):
            continue
        command = ["xprop", "-id", window]
        before = subprocess.check_output([*command, "STEAM_GAME"], text=True).strip()
        subprocess.run([*command, "-f", "STEAM_GAME", "32c", "-set", "STEAM_GAME", str(app_id)], check=True)
        after = subprocess.check_output([*command, "STEAM_GAME"], text=True).strip()
        print(f"Window {window}: {before} -> {after}", flush=True)
        return after == f"STEAM_GAME(CARDINAL) = {app_id}"
    return False


def main():
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 deck_window_232.py /path/to/launcher.AppImage")
    app_id = shortcut_id()
    if not app_id:
        sys.exit("Start this test from the existing Steam shortcut so it receives the shortcut ID.")
    if not all(shutil.which(command) for command in ("xdotool", "xprop")):
        sys.exit("This test uses xdotool and x11-utils inside the Ubuntu container.")
    with subprocess.Popen([sys.argv[1], "--appimage-extract-and-run", "--play"]) as launcher:
        deadline = time.monotonic() + 120
        while launcher.poll() is None and time.monotonic() < deadline:
            if mark_window(launcher.pid, app_id):
                break
            time.sleep(.5)
        else:
            print("No visible X11 window owned by this game's process was found.", flush=True)
        return launcher.wait()


if __name__ == "__main__":
    sys.exit(main())
