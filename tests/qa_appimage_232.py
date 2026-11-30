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
data = home / "mk8-qa data"
xdg = Path(os.environ.get("XDG_DATA_HOME", home / ".local/share")) / "MK8-online"
xdg.mkdir(parents=True, exist_ok=True)
data.mkdir()
(xdg / "installation.json").write_text(json.dumps({"data": str(data), "desktop": False}))
root = data / "fixture-game"
(root / "extracted/romfs").mkdir(parents=True)
fixture = data / "fixture-game-window"
fixture.write_text("""#!/bin/sh
set -eu
test -d "$1/romfs"
echo "Game child received the extracted game directory"
exec xmessage -title 'MK8 QA game window' -buttons OK:0 -timeout 15 'Synthetic game started'
""")
fixture.chmod(0o755)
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

for direct in (True, False):
    prefix = ["distrobox", "enter", "--name", "mk8-ubuntu", "--"] if os.environ["QA_CONTEXT"] == "distrobox" else []
    cmd = [*prefix, str(app), "--appimage-extract-and-run", *(["--play"] if direct else [])]
    print("Running", cmd, flush=True)
    with (data / "appimage-output.log").open("w") as output:
        process = subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT, start_new_session=True)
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
            assert saw_launcher == (not direct)
            assert not direct or not (data / "launcher.json").exists()
            print("PASS: game window visible; launcher visible =", saw_launcher, flush=True)
            if direct:
                assert process.wait(timeout=35) == 0
        finally:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                process.wait(timeout=15)
            for name in ("appimage-output.log","game.log","vulkan-check.log"):
                file = data/name
                if file.exists():
                    print(name, file.read_text(errors="replace")[-2200:])
