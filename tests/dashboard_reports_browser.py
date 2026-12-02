"""Optional browser check: python tests/dashboard_reports_browser.py <BarTabDashboard executable>.

Requires Playwright and Chromium (or BARTAB_TEST_CHROMIUM pointing to a browser).
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from playwright.sync_api import sync_playwright


with tempfile.TemporaryDirectory(prefix="bartab-report-") as temp:
    process = subprocess.Popen(
        [sys.argv[1], "-listen", "127.0.0.1:0", "-interface", "127.0.0.1", "-no-browser"],
        stderr=subprocess.PIPE, text=True,
        env=dict(os.environ, BARTAB_DASHBOARD_HISTORY=str(Path(temp) / "history.sqlite3")),
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    try:
        line = process.stderr.readline()
        url = re.search(r"http://127\.0\.0\.1:\d+/", line)
        assert url, line
        now = int(time.time())
        snapshot = {"machines": [{"endpoint": "127.0.0.1:8787", "instance": "test", "status": "online",
            "last_seen_at": now, "usage": {"device_id": "TEST-LINUX", "users": [{
                "user_id": "1000", "username": "Test member", "last_seen_at": now,
                "providers": {"codex": {"status": "ok", "last_success_at": now, "interval_seconds": 60,
                    "windows": [{"label": "Weekly", "remaining_percent": 1, "resets_at": now + 90000}]},
                    "claude": {"status": "disabled", "interval_seconds": 60}},
                "codex_resets": {"available_count": 2, "credits": [
                    {"status": "available", "expires_at": now + 3600},
                    {"status": "available", "expires_at": now + 90000}]}}]}}], "discovery_error": ""}
        snapshot["machines"][0]["usage"]["users"][0]["providers"]["codex"]["details"] = {
            "account": {"userId": "user-test", "account": {"type": "chatgpt", "email": "member@example.com", "workspaceName": "Test workspace"}},
            "usage": {"accountId": "account-test"}}
        with sync_playwright() as p:
            browser = p.chromium.launch(executable_path=os.environ.get("BARTAB_TEST_CHROMIUM"))
            page = browser.new_page(viewport={"width": 1440, "height": 1000})
            errors = []
            page.on("pageerror", lambda error: errors.append(str(error)))
            page.route("**/api/fleet", lambda route: route.fulfill(json=snapshot))
            page.goto(url.group() + "#reports")
            assert page.locator("#reports-view").is_visible()
            assert not page.locator("#live-view").is_visible()
            page.wait_for_function("() => !document.getElementById('report-export').disabled")
            assert "member@example.com" in page.locator("#report-output").inner_text()
            assert page.locator("#report-generate").count() == 0
            page.locator("#report-zone").fill("Australia/Brisbane")
            page.locator("#report-zone").press("Tab")
            page.wait_for_function("() => !document.getElementById('report-export').disabled")
            content = page.locator("#report-output").inner_text()
            assert "member@example.com" in content and "user-test" in content and "account-test" in content and "1%" in content
            assert "Australia/Brisbane" in content and "Expiry priorities" in content
            assert page.locator("#report-output table").count() == 2
            assert page.locator("#report-output table").first.locator("thead th").count() == 4
            evidence = page.locator("#report-output details").first
            assert not evidence.locator("dl").is_visible()
            evidence.locator("summary").click()
            assert evidence.locator("dl").is_visible()
            assert "TEST-LINUX" in evidence.inner_text()
            evidence.locator("summary").click()
            with page.expect_download() as saved:
                page.locator("#report-export").click()
            exported = Path(saved.value.path()).read_text(encoding="utf-8")
            assert "member@example.com" in exported and "user-test" in exported and "account-test" in exported
            page.locator("#live-link").click()
            page.wait_for_selector("#rows .account")
            for value in ["member@example.com", "user-test", "account-test"]:
                assert value in page.locator("#rows .account").inner_text()
                page.locator("#search").fill(value)
                assert page.locator("#rows .data-row").count() == 1
            page.locator("#search").fill("does-not-exist")
            assert page.locator("#rows .data-row").count() == 0
            page.locator("#search").fill("")
            page.locator("#reports-link").click()
            page.wait_for_function("() => !document.getElementById('report-export').disabled")
            content = page.locator("#report-output").inner_text()
            snapshot["machines"] = []
            page.wait_for_timeout(5200)
            assert page.locator("#report-output").inner_text() == content, "Report must remain frozen"
            page.locator("#reports-link").click()
            page.wait_for_function("() => !document.getElementById('report-export').disabled")
            page.wait_for_function("() => document.getElementById('report-output').textContent.includes('0 discovered account/profile rows')")
            assert "0 discovered account/profile rows" in page.locator("#report-output").inner_text()
            page.set_viewport_size({"width": 390, "height": 844})
            assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "Mobile page should not overflow"
            page.locator("#live-link").click()
            assert page.locator("#live-view").is_visible()
            page.locator("#reports-link").click()
            page.wait_for_function("() => !document.getElementById('report-export').disabled")
            page.wait_for_function("() => document.getElementById('report-output').textContent.includes('0 discovered account/profile rows')")
            assert "0 discovered account/profile rows" in page.locator("#report-output").inner_text()
            assert page.locator("#report-import").count() == 0
            assert not errors, errors
            browser.close()
        print("Report browser checks passed: identity display/search, render, export, frozen snapshot, navigation and mobile layout.")
    finally:
        process.terminate()
        process.wait(timeout=10)
