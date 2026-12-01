"""Discover two real agents on Linux loopback and read their data over the dashboard HTTP API."""
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.request import urlopen


def wait_for(read):
    until = time.monotonic() + 15
    while time.monotonic() < until:
        value = read()
        if value:
            return value
        time.sleep(0.1)
    raise AssertionError("Timed out waiting for " + read.__name__)


def start(children, cmd, env):
    proc = subprocess.Popen(cmd, env=env, stderr=subprocess.PIPE, universal_newlines=True)
    children.append(proc)
    line = proc.stderr.readline()
    url = re.search(r"http://127\.0\.0\.1:(\d+)/", line)
    if not url:
        raise AssertionError("Startup failed: " + line)
    return "http://127.0.0.1:" + url.group(1)


def run(root, children):
    agent, dashboard = sys.argv[1:]
    for i in range(2):
        folder = root / str(i)
        folder.mkdir()
        path = folder / "usage.sock"
        start(children, [agent, "-listen", "127.0.0.1:0"], dict(os.environ, BARTAB_USAGE_API_SOCKET=str(path)))
        wait_for(path.is_socket)
        provider = {"status": "ok", "interval_seconds": 60, "last_success_at": int(time.time()),
                    "windows": [{"label": "Weekly", "remaining_percent": 37 + i, "resets_at": 1900000000}]}
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.connect(str(path))
            snapshot = {"codex": provider, "claude": {"status": "disabled", "interval_seconds": 60}}
            if i:
                snapshot["codex_resets"] = {"available_count": 3, "credits": [
                    {"status": "available", "title": "Weekly grant", "expires_at": 1900000010}]}
            client.sendall((json.dumps(snapshot) + "\n").encode())
    url = start(children, [dashboard, "-listen", "127.0.0.1:0", "-interface", "127.0.0.1"], os.environ)

    def two_online_machines():
        with urlopen(url + "/api/fleet", timeout=2) as response:
            machines = json.load(response)["machines"]
        if len(machines) == 2 and all(m["status"] == "online" and m["usage"]["users"] for m in machines):
            return machines

    machines = wait_for(two_online_machines)
    assert len({m["endpoint"] for m in machines}) == 2
    users = [m["usage"]["users"][0] for m in machines]
    assert all(u["user_id"] == str(os.getuid()) for u in users)
    assert sorted(u["providers"]["codex"]["windows"][0]["remaining_percent"] for u in users) == [37, 38]
    assert all(u["providers"]["claude"]["status"] == "disabled" for u in users)
    assert [u["codex_resets"] for u in users if "codex_resets" in u] == [snapshot["codex_resets"]]
    for path, expected in [("/", b'<table class="fleet">'), ("/dashboard.js", b"/api/fleet"), ("/dashboard.css", b".machine")]:
        with urlopen(url + path, timeout=2) as response:
            assert expected in response.read()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="bartab-dashboard-") as directory:
        children = []
        try:
            run(Path(directory), children)
        finally:
            for child in reversed(children):
                child.terminate()
                try:
                    child.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
