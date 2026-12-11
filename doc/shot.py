"""Capture the console screenshots the docs embed.

The console is a live page, so a screenshot is only honest if it is taken from a
running deployment with data in it. This script drives a headless browser against
a console already serving on 127.0.0.1:PORT, logs in, opens a tab, and writes a
JPEG at the size the existing images use.

    python3 doc/shot.py --port 8123 --tab ops --lang zh --out doc/images/console-ops-zh.jpg

Only the ops page is captured by default; pass --tab for another one.
"""

from __future__ import annotations

import argparse
import os
import sys


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8123)
    ap.add_argument("--user", default="admin")
    ap.add_argument("--password", default="pitlane")
    ap.add_argument("--mode", default="test")
    ap.add_argument("--tab", default="ops")
    ap.add_argument("--open-app", default="", help="process whose configuration pane to open")
    ap.add_argument("--click", action="append", default=[],
                    help="button text to click before the capture; repeat for several steps")
    ap.add_argument("--lang", default="zh", choices=("zh", "en"))
    ap.add_argument("--out", required=True)
    ap.add_argument("--width", type=int, default=1440)
    ap.add_argument("--height", type=int, default=900)
    ap.add_argument("--wait", type=int, default=3500, help="ms to let the page settle")
    args = ap.parse_args()

    try:
        from playwright.sync_api import sync_playwright
    except ImportError:
        print("playwright is not installed; pip install playwright && playwright install chromium")
        return 2

    url = f"http://127.0.0.1:{args.port}/"
    with sync_playwright() as p:
        browser = p.chromium.launch(args=["--force-device-scale-factor=1"])
        page = browser.new_page(viewport={"width": args.width, "height": args.height},
                                device_scale_factor=1)
        page.goto(url, wait_until="domcontentloaded")
        # The console stores the language and the last tab locally, so both are set
        # before the app boots rather than clicked afterwards.
        page.evaluate(
            """([lang, tab]) => {
                localStorage.setItem('pitlane_lang', lang);
                localStorage.setItem('pitlane_tab', tab);
            }""",
            [args.lang, args.tab],
        )
        page.reload(wait_until="domcontentloaded")

        # Log in through the real form so the screenshot is of a session an operator
        # would actually have. The app boots asynchronously, so the login overlay may
        # appear a moment after load: wait for either state before deciding, and retry
        # once if the first attempt lands before the form is ready.
        def logged_in() -> bool:
            return not page.locator("#login").is_visible()

        for attempt in range(3):
            page.wait_for_timeout(700)
            if logged_in():
                break
            try:
                page.fill("#l_user", args.user, timeout=3000)
                page.fill("#l_pass", args.password, timeout=3000)
                page.select_option("#l_mode", args.mode, timeout=2000)
            except Exception:
                pass
            try:
                page.click("#login button[type=submit]", timeout=3000)
            except Exception:
                pass
            page.wait_for_timeout(1500)

        if not logged_in():
            err = page.evaluate("() => (document.getElementById('l_err')||{}).textContent || ''")
            print(f"login failed (user={args.user}): {err or 'login overlay still visible'}")
            browser.close()
            return 3

        page.wait_for_timeout(args.wait)

        # Make sure the requested tab is the visible one even if the app restored
        # another; the tab bar is the only thing that decides that.
        page.evaluate(
            """(tab) => {
                const b = [...document.querySelectorAll('#tabs button')].find(x => x.dataset.tab === tab);
                if (b) b.click();
            }""",
            args.tab,
        )
        page.wait_for_timeout(args.wait)

        # The process configuration is a dock pane, not a tab. Open it after the
        # tab is visible so the screenshot shows the files a process reads,
        # including the owning node for a remote process.
        if args.open_app:
            page.evaluate("(name) => window.appConfOpen(name)", args.open_app)
            page.wait_for_timeout(args.wait)

        # Some tabs only render a table after an operator presses a button (the
        # data-quality and clearing panels work that way). The tab body lives in
        # the embedded legacy page, so the click is dispatched there.
        for label in args.click:
            target = page
            for frame in page.frames:
                if "legacy.html" in frame.url:
                    target = frame
                    break
            target.evaluate(
                """(label) => {
                    const els = [...document.querySelectorAll('button')];
                    const b = els.find(x => x.textContent.trim() === label) ||
                              els.find(x => x.textContent.includes(label));
                    if (b) b.click();
                }""",
                label,
            )
            page.wait_for_timeout(1500)

        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        page.screenshot(path=args.out, type="jpeg", quality=88)
        print("wrote", args.out)
        browser.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
