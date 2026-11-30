"""Window-level smoke test for the official AppImage on a disposable Linux runner."""
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time
from urllib.request import Request, urlopen
import uuid

app = Path(sys.argv[1]).resolve()
home = Path.home()
data = home / ("mk8-qa candidate" if os.environ.get("QA_FIXED") == "1" else "mk8-qa release")
xdg = Path(os.environ.get("XDG_DATA_HOME", home / ".local/share")) / "MK8-online"
xdg.mkdir(parents=True, exist_ok=True)
data.mkdir()
(xdg / "installation.json").write_text(json.dumps({"data": str(data), "desktop": False}))
root = data / "fixture-game"
(root / "extracted/romfs").mkdir(parents=True)
fixture = data / "mk8drecomp"
source = data / "game.c"
source.write_text(r"""
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
int main(int argc, char **argv) {
    struct stat folder;
    if (argc != 2 || stat(argv[1], &folder) != 0 || !S_ISDIR(folder.st_mode)) return 2;
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "%s", SDL_GetError()); return 3; }
    SDL_Window *window = SDL_CreateWindow("MK8 QA game window", 640, 360, 0);
    if (!window) { fprintf(stderr, "%s", SDL_GetError()); return 4; }
    printf("QA window backend=%s SteamAppId=%s SteamGameId=%s\n", SDL_GetCurrentVideoDriver(),
           getenv("SteamAppId") ? getenv("SteamAppId") : "unset",
           getenv("SteamGameId") ? getenv("SteamGameId") : "unset");
    fflush(stdout);
    printf("Synthetic SDL game started on %s with the extracted game directory: %s\n",
           SDL_GetCurrentVideoDriver(), argv[1]);
    for (int i = 0; i < 100; ++i) { SDL_PumpEvents(); SDL_Delay(100); }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
""")
sdk = xdg / "native-tools/linux-sdk"
subprocess.run(["cc", str(source), "-I"+str(sdk/"include"), "-L"+str(sdk/"lib"),
                "-Wl,-rpath,"+str(sdk/"lib"), "-lSDL3", "-o", fixture], check=True)
payload = data / "synthetic-input"
payload.write_text("Authored placeholder for the launch test.")
def entry(path):
    return {"path": str(path), "bytes": path.stat().st_size, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
profile = {"schema": 1, "id": list(uuid.uuid4().bytes), "appearance": {"name": "Test", "color": 3, "gender": 0}}
(data / "mii-profile.json").write_text(json.dumps(profile))
candidate = {"schema": 2, "identity": "fixture", "profile": "mk8d-smm2-experimental", "gameplay_verified": False,
             "menu_themes_supported": True, "menu_light_themes_supported": True, "executable": entry(fixture),
             "files": {key: entry(payload) for key in ("npdm", "main", "sdk", "subsdk0", "gamelib")},
             "data_root": str(root), "shader_root": str(data)}
(data / "candidate.json").write_text(json.dumps(candidate))

def visible(name):
    return subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^"+name+"$"],
                          capture_output=True).returncode == 0

def wait_for(test, process):
    deadline = time.monotonic()+80
    while time.monotonic() < deadline and process.poll() is None:
        if test():
            return
        time.sleep(.15)
    raise RuntimeError(f"Expected window or state missing, child exit {process.poll()}")

def launch_solo():
    state = json.loads((data / "launcher.json").read_text())
    base = state["url"]
    assert base.startswith("http://127.0.0.1:")
    token = re.search(r'name="mk8-token" content="([^"]+)"', urlopen(base, timeout=5).read().decode())[1]
    req = Request(base+"/api/play", data=b"true", headers={"Content-Type":"application/json","X-MK8-Token":token})
    reply = json.load(urlopen(req, timeout=30))
    assert reply["ok"], reply

for mode in ("direct", "ui", "tagged"):
    direct = mode != "ui"
    prefix = ["distrobox", "enter", "--name", "mk8-ubuntu", "--"] if os.environ["QA_CONTEXT"] == "distrobox" else []
    cmd = [*prefix, str(app), "--appimage-extract-and-run", *(["--play"] if direct else [])]
    if mode == "tagged":
        if os.environ.get("QA_FIXED") == "1":
            continue
        cmd = [*prefix, "python3", str(Path(__file__).resolve().with_name("deck_window_232.py")), str(app)]
    inherited = dict(os.environ, SteamGameId="12979583978217406464", SteamAppId="0")
    for key in ("SteamGameId", "SteamAppId"):
        observed = subprocess.check_output([*prefix, "printenv", key], env=inherited, text=True).strip()
        assert observed == inherited[key], (key, observed)
    print("At launcher entry: SteamAppId=0 SteamGameId=12979583978217406464", flush=True)
    print("Running", cmd, flush=True)
    with (data / "appimage-output.log").open("w") as output:
        process = subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT, start_new_session=True, env=inherited)
        try:
            if not direct:
                wait_for(lambda: visible("MK8-online") and (data/"launcher.json").is_file(), process)
                print("CONTROL: visible launcher window before Solo", flush=True)
                launch_solo()
            saw_launcher = False
            def observe():
                global saw_launcher
                saw_launcher |= visible("MK8-online")
                return visible("MK8 QA game window")
            wait_for(observe, process)
            wid = subprocess.check_output(["xdotool","search","--onlyvisible","--name","^MK8 QA game window$"],text=True).splitlines()[-1]
            if mode == "tagged":
                def has_shortcut():
                    return "STEAM_GAME(CARDINAL) = 3022044892" in subprocess.check_output(
                        ["xprop", "-id", wid, "STEAM_GAME"], text=True)
                wait_for(has_shortcut, process)
            subprocess.run(["xprop", "-id", wid, "STEAM_GAME", "WM_CLASS", "_NET_WM_PID"],check=True)
            expected = ("0","12979583978217406464") if os.environ.get("QA_FIXED") == "1" else ("480","480")
            message = "QA window backend=x11 SteamAppId=%s SteamGameId=%s" % expected
            assert message in (data / "game.log").read_text(errors="replace"), message
            assert saw_launcher == (not direct)
            if mode == "direct":
                assert not (data / "launcher.json").exists()
            print("PASS: game window visible; launcher visible =", saw_launcher, flush=True)
            if direct:
                assert process.wait(timeout=35) == 0
            else:
                # Solo intentionally outlives the UI. Let this fixture exit before
                # sampling a different run with the same window title.
                wait_for(lambda: not visible("MK8 QA game window"), process)
                launcher_window = subprocess.check_output(
                    ["xdotool", "search", "--onlyvisible", "--name", "^MK8-online$"], text=True
                ).splitlines()[-1]
                subprocess.run(["xdotool", "windowclose", launcher_window], check=True)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass  # The window is closed; the cleanup below terminates the test launcher.
        finally:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                process.wait(timeout=15)
            for name in ("appimage-output.log","game.log","vulkan-check.log"):
                file = data/name
                if file.exists():
                    print(name, file.read_text(errors="replace")[-2200:])
