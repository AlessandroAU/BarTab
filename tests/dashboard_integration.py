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
from urllib.error import HTTPError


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
    def get(url):
        with urlopen(url, timeout=2) as response:
            return json.load(response)

    def publish(path, packet):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.connect(str(path))
            client.sendall((json.dumps(packet, separators=(",", ":")) + "\n").encode())

    dashboard_env = dict(os.environ, BARTAB_DASHBOARD_HISTORY=str(root / "mirror.db"))
    dashboard_cmd = [dashboard, "-listen", "127.0.0.1:0", "-interface", "127.0.0.1", "-no-browser"]
    now = int(time.time())
    user = str(os.getuid())
    for i in range(2):
        folder = root / str(i)
        folder.mkdir()
        path = folder / "usage.sock"
        agent_cmd = [agent, "-listen", "127.0.0.1:0"]
        agent_env = dict(os.environ, BARTAB_USAGE_API_SOCKET=str(path), BARTAB_AGENT_HISTORY=str(folder / "agent.db"))
        agent_url = start(children, agent_cmd, agent_env)
        wait_for(path.is_socket)
        provider = {"status": "ok", "interval_seconds": 60, "last_success_at": now,
                    "windows": [{"label": "Weekly", "remaining_percent": 37 + i, "resets_at": 1900000000}]}
        snapshot = {"codex": provider, "claude": {"status": "disabled", "interval_seconds": 60}}
        if i:
            snapshot["codex_resets"] = {"available_count": 3, "credits": [
                {"status": "available", "title": "Weekly grant", "expires_at": 1900000010}]}
            # Backfill across a page boundary while the dashboard is down.
            for t in range(now - 259, now):
                publish(path, dict(snapshot, codex=dict(provider, last_success_at=t)))
                if t % 16 == 0:
                    time.sleep(.02)
        publish(path, snapshot)
        publish(path, snapshot)
        wait_for(lambda: any(u.get("history_seq", 0) >= (260 if i else 1)
                             for u in get(agent_url + "/v1/usage")["users"]))
        if i:
            source = get(agent_url + "/v1/usage")["history_source"]
            old_agent = children[-1]
            old_agent.terminate()
            old_agent.wait(timeout=6)
            children.pop()
            agent_url = start(children, agent_cmd, agent_env)
            assert get(agent_url + "/v1/usage")["history_source"] == source
            publish(path, snapshot)
    url = start(children, dashboard_cmd, dashboard_env)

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
    def synced_counts():
        series = get(url + "/api/history/series")
        counts = sorted(sum(b["count"] for b in get(url + "/api/history/trend?days=1&series=" +
                        str(s["id"]))["buckets"]) for s in series)
        return counts if counts == [1, 260] else None
    wait_for(synced_counts)
    # A restart resumes the persisted cursor and adds only the new sample.
    children[-1].terminate()
    children[-1].wait(timeout=6)
    snapshot["codex"]["last_success_at"] = int(time.time())
    if snapshot["codex"]["last_success_at"] == now:
        time.sleep(1)
        snapshot["codex"]["last_success_at"] = int(time.time())
    publish(path, snapshot)
    url = start(children, dashboard_cmd, dashboard_env)
    def caught_up():
        return any(sum(b["count"] for b in get(url + "/api/history/trend?days=1&series=" +
                   str(s["id"]))["buckets"]) == 261 for s in get(url + "/api/history/series"))
    wait_for(caught_up)
    publish(path, {"withdraw": True})
    def withdrawn():
        try:
            get(agent_url + "/v1/users/" + user + "/history")
        except HTTPError as error:
            return error.code == 404
    wait_for(withdrawn)
    for proc in children[:2]:
        proc.terminate()
        proc.wait(timeout=6)
    assert caught_up(), "Offline analytics should read the dashboard's local database"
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
