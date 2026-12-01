"""Exercise the production widget defaults on an isolated Linux loopback interface."""
import json
import os
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.request import urlopen


def check_launch(widget, env, enabled):
    proc = subprocess.Popen([widget], env=env)
    try:
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            assert proc.poll() is None, "Widget exited during startup"
            try:
                with urlopen("http://127.0.0.1:8787/v1/usage", timeout=0.5) as response:
                    rows = json.load(response)["users"]
                assert enabled, "A saved opt-out opened the Usage API"
                if any(row["user_id"] == str(os.getuid()) and row["providers"]["codex"]["status"] == "ok"
                       for row in rows):
                    return
            except OSError:
                pass
            time.sleep(0.1)
        assert not enabled, "Default launch did not publish the signed-in account"
    finally:
        proc.terminate()
        proc.wait(timeout=5)


def main():
    if sys.argv[1] != "--isolated":
        widget, xvfb, unshare, ip = sys.argv[1:]
        # Some CI containers disable user/network namespaces. Only run this
        # real listener test when we can isolate the desktop from the host LAN.
        if subprocess.call([unshare, "-Urn", "true"]):
            return 77
        return subprocess.call([unshare, "-Urn", xvfb, "-a", "-s", "-screen 0 1280x800x24",
                                sys.executable, __file__, "--isolated", widget, ip])
    widget, ip = sys.argv[2:]
    subprocess.run([ip, "link", "set", "lo", "up"], check=True)
    with tempfile.TemporaryDirectory() as home:
        env = dict(os.environ, HOME=home, XDG_RUNTIME_DIR=home, XDG_CONFIG_HOME=home,
                   PATH="/usr/bin:/bin", LIBGL_ALWAYS_SOFTWARE="1", NO_PROXY="*", no_proxy="*")
        cli = Path(home) / "codex"
        cli.write_text("""#!/usr/bin/python3
import json, os, sys
for line in sys.stdin:
    request = json.loads(line)
    if request.get("id") == 1:
        print(json.dumps({"id": 1, "result": {}}), flush=True)
    elif request.get("id") == 2:
        window = {"usedPercent": int(os.environ["TEST_USED"]), "windowDurationMins": 300}
        print(json.dumps({"id": 2, "result": {"rateLimits": {"primary": window}}}), flush=True)
""")
        cli.chmod(0o700)
        database = Path(home) / "usage.sqlite3"
        env.update(BARTAB_CODEX=str(cli), BARTAB_AGENT_HISTORY=str(database), TEST_USED="25")
        # Use the normal widget with no settings file, no daemon and no external connectivity.
        check_launch(widget, env, True)
        folder = Path(home) / "BarTab"
        folder.mkdir(exist_ok=True)
        settings = folder / "settings.ini"
        settings.write_text("[UsageApi]\nEnabled=0\n[Updates]\nCheck=0\n")
        env["TEST_USED"] = "50"
        check_launch(widget, env, False)
        settings.write_text("[UsageApi]\nEnabled=1\n[UsageHistory]\nEnabled=0\n[Updates]\nCheck=0\n")
        env["TEST_USED"] = "75"
        check_launch(widget, env, True)
        with sqlite3.connect(database) as db:
            for table, expected in (("journal", 75), ("private_readings", 50)):
                assert db.execute("SELECT DISTINCT remaining_percent FROM " + table).fetchall() == [(expected,)]
    return 0


if __name__ == "__main__":
    sys.exit(main())
