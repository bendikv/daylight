"""Exercise the embedded phone-test page with Chromium and a simulated CoreS3.

Run with python3 tests/phone_browser.py. Set DAYLIGHT_CHROMIUM to use an
installed browser instead of Playwright's bundled Chromium.
"""

import json
import os
from pathlib import Path
import subprocess
import tempfile
from urllib.parse import urlsplit
import zlib

from playwright.sync_api import sync_playwright


FIXTURE = bytes((i * 29 + 17) & 255 for i in range(1537))
CRC = f"{zlib.crc32(FIXTURE):08x}"
URL = "http://192.168.4.1:8080/"
CODES = {"download": "00234567", "upload": "00045678"}


def embedded_page():
    include = Path(__file__).resolve().parents[1] / "main"
    source = """
        #include <stdio.h>
        #include "phone_test_page.h"
        int main(void) {
            fputs(phone_test_header, stdout);
            fputs(phone_test_script, stdout);
            return 0;
        }
    """
    with tempfile.TemporaryDirectory() as temp:
        binary = Path(temp) / "page"
        subprocess.run(["cc", "-I", str(include), "-x", "c", "-", "-o", str(binary)],
                       input=source, text=True, check=True)
        return subprocess.check_output([str(binary)])


class Hotspot:
    def __init__(self, html, *, corrupt=False, restarted=False, interrupt=False):
        self.html = html
        self.corrupt = corrupt
        self.restarted = restarted
        self.interrupt = interrupt
        self.phase = "download"
        self.gets = 0
        self.puts = []

    def handle(self, route):
        req = route.request
        path = urlsplit(req.url)
        assert path.netloc == "192.168.4.1:8080"
        if path.path == "/" and req.resource_type == "document":
            return route.fulfill(content_type="text/html; charset=utf-8", body=self.html)
        if path.path == "/":
            assert req.method == "GET" and req.headers.get("x-daylight-test") == "ready"
            session = "a1234567" if self.restarted and self.gets else "d1234567"
            state = {"phase": self.phase, "code": CODES[self.phase], "session": session}
            return route.fulfill(content_type="application/json", body=json.dumps(state))
        if path.path != "/file":
            return route.fulfill(status=404, body="")
        assert req.headers.get("x-daylight-code") == CODES[self.phase]
        if req.method == "GET":
            assert self.phase == "download"
            self.gets += 1
            self.phase = "upload"
            return route.fulfill(content_type="application/octet-stream", body=FIXTURE,
                                 headers={"X-CRC32": "00000000" if self.corrupt else CRC})
        assert req.method == "PUT" and self.phase == "upload"
        assert req.headers.get("x-crc32") == CRC
        if self.interrupt:
            self.interrupt = False
            return route.fulfill(status=503, body="Try again")
        self.puts.append(req.post_data_buffer)
        return route.fulfill(body="Saved")


def run():
    html = embedded_page()
    with sync_playwright() as playwright:
        chrome = playwright.chromium.launch(executable_path=os.getenv("DAYLIGHT_CHROMIUM"))
        for case in ("round trip", "retry after reload", "corrupt checksum", "different session"):
            with chrome.new_context(viewport={"width": 360, "height": 640}, has_touch=True) as ctx:
                hotspot = Hotspot(html, corrupt=case == "corrupt checksum",
                                  restarted=case == "different session", interrupt=case == "retry after reload")
                ctx.route("**/*", hotspot.handle)
                page = ctx.new_page()
                page.goto(URL)
                assert page.locator("input").count() == 0
                page.locator("#run").click()
                if case == "retry after reload":
                    page.wait_for_function("!document.getElementById('run').disabled")
                    page.reload()
                    page.locator("#run").click()
                succeeds = case in ("round trip", "retry after reload")
                if succeeds:
                    page.get_by_role("button", name="Transfer complete").wait_for()
                    assert "1537 bytes" in page.locator("#m").inner_text()
                else:
                    page.wait_for_function("!document.getElementById('run').disabled")
                    status = page.locator("#m").inner_text().lower()
                    assert ("checksum" if hotspot.corrupt else "restarted") in status
                assert hotspot.gets == 1, case
                assert hotspot.puts == ([FIXTURE] if succeeds else []), case
        chrome.close()
    print("Phone browser passed round trip, retry after reload, checksum mismatch and session replacement.")


if __name__ == "__main__":
    run()
