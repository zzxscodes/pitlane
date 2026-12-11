#!/usr/bin/env python3
"""End-to-end session/console check across A-share, futures, and a custom
sessions.conf profile through the real HTTP API, static console assets, and
CLI tape modes."""

import datetime
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

FAILS = 0


def check(cond, what):
    global FAILS
    if cond:
        return
    FAILS += 1
    sys.stderr.write("fail: %s\n" % what)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


class Client:
    def __init__(self, port):
        self.port = port
        self.token = ""

    def req(self, method, path, body=None, raw=False):
        data = None
        headers = {"Accept": "application/json"}
        if body is not None:
            data = json.dumps(body).encode()
            headers["Content-Type"] = "application/json"
        if self.token:
            headers["Authorization"] = "Bearer " + self.token
        r = urllib.request.Request("http://127.0.0.1:%d%s" % (self.port, path),
                                   data=data, headers=headers, method=method)
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        try:
            with opener.open(r, timeout=10) as resp:
                txt = resp.read().decode()
                status = resp.status
        except urllib.error.HTTPError as e:
            txt = e.read().decode()
            status = e.code
        if raw:
            return status, txt
        try:
            j = json.loads(txt)
        except Exception:
            j = {"raw": txt}
        return status, j

    def login(self, new_password="pitlane-new"):
        for _ in range(80):
            for password in (new_password, "pitlane"):
                try:
                    j = self._login(password)
                    if j and not j.get("must_change"):
                        return True
                    if j and j.get("must_change"):
                        st2, j2 = self.req("POST", "/api/user",
                                           {"action": "password", "user": "admin",
                                            "password": new_password})
                        if st2 == 200 and j2.get("code") == 0:
                            j = self._login(new_password)
                            if j and not j.get("must_change"):
                                return True
                except Exception:
                    pass
            time.sleep(0.1)
        return False

    def _login(self, password):
        st, j = self.req("POST", "/api/login",
                         {"user": "admin", "password": password, "mode": "test"})
        if st == 200 and j.get("code") == 0 and j.get("token"):
            self.token = j["token"]
            return j
        return None


def start_console(binary, root, tmp, gate):
    write(os.path.join(tmp, "run", "ops.conf"),
          "web_root = %s\nsession_gate = %d\nsession_auction_price = %d\n"
          % (os.path.join(root, "client"), gate, gate))
    port = free_port()
    proc = subprocess.Popen(
        [binary, "--full", "--web", str(port), "--web-bind", "127.0.0.1",
         "--ops-conf", os.path.join(tmp, "run", "ops.conf"),
         os.path.join(tmp, "paper.conf")],
        cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    cl = Client(port)
    ok = cl.login()
    return proc, port, cl, ok


def stop(proc):
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: session_console_check.py <pitlane_trading> <source_dir>\n")
        return 2
    binary = os.path.abspath(sys.argv[1])
    src = os.path.abspath(sys.argv[2])
    tmp = tempfile.mkdtemp(prefix="pitlane_session_console_")
    today = datetime.date.today().strftime("%Y%m%d")
    procs = []
    try:
        write(os.path.join(tmp, "paper.conf"),
              "mode = paper\ninstruments = 600000,au2612,XYZ,CUSTOM\n"
              "work_dir = %s\ncapital = 1000000\ncash = 1000000000\n"
              % os.path.join(tmp, "run"))
        write(os.path.join(tmp, "run", "calendar.conf"),
              "holiday = %s\n" % today)
        write(os.path.join(tmp, "run", "accounts.conf"),
              "account = sim-test Paper future CNY 1000000000000 test\n")
        write(os.path.join(tmp, "run", "instruments.conf"),
              "instrument = 1 astock CNY 100 1 0 23 min_fee=5\n"
              "instrument = 2 future CNY 100 10 120000 23 short=1 session=future-night-0230\n"
              "instrument = 3 future CNY 1 1 0 0 session=test-24x7\n"
              "instrument = 4 future CNY 1 1 0 0 session=test-venue\n")
        write(os.path.join(tmp, "run", "sessions.conf"),
              "profile = test-24x7 tz=local weekend=none calendar=none 00:00-12:00:c 12:00-00:00:c\n"
              "profile = test-venue tz=+08:00 calendar=shared 09:30-11:30:c 13:00-15:00:c\n")

        # 1) Gate on: a holiday closes both built-in venues and the custom
        # shared-calendar venue, while the 24x7 custom profile stays open.
        proc, port, cl, ok = start_console(binary, src, tmp, 1)
        procs.append(proc)
        check(ok, "console login")
        if not ok:
            sys.stderr.write((proc.stdout.read() if proc.stdout else "")[-2000:] + "\n")
            return 1

        st, j = cl.req("GET", "/api/session")
        check(st == 200 and j.get("gate") == 1 and j.get("auction_price") == 1 and j.get("fresh") == 1,
              "session endpoint head: %s" % j)
        rows = {r.get("id"): r for r in j.get("rows", [])}
        check("astock" in rows and "future-night-0230" in rows, "built-in session rows")
        check("test-venue" in rows and "test-24x7" in rows, "custom session rows: %s" % list(rows))
        check(rows.get("test-venue", {}).get("session") == 0, "custom shared-calendar profile closes on holiday")
        check(rows.get("test-24x7", {}).get("session") == 1, "custom 24x7 profile stays open")

        st, j = cl.req("GET", "/api/instruments")
        inst = {r.get("name"): r for r in j.get("instruments", [])}
        check(st == 200 and len(inst) >= 4, "instruments list")
        check(inst.get(1, {}).get("session") == "astock", "astock instrument session id")
        check(inst.get(2, {}).get("session") == "future-night-0230", "future instrument session id")
        check(inst.get(3, {}).get("session") == "test-24x7", "custom 24x7 session pin")
        check(inst.get(4, {}).get("session") == "test-venue", "custom venue session pin")

        for nm, what in ((1, "astock"), (2, "future"), (4, "custom venue")):
            st, j = cl.req("GET", "/api/session?name=%d" % nm)
            check(st == 200 and j.get("phase") and j["phase"].get("kind") == "closed" and
                  j["phase"].get("known") == 0,
                  "%s phase closed on holiday: %s" % (what, j.get("phase")))

        for nm, what in ((1, "astock"), (2, "future"), (4, "custom venue")):
            st, j = cl.req("POST", "/api/order",
                           {"name": nm, "side": 1, "qty": 1, "px": 1000000, "acct": "sim-test",
                            "px_mode": 0})
            check(st == 409 and j.get("code") == 1 and "session" in j.get("msg", ""),
                  "%s order refused by session gate: %s %s" % (what, st, j))

        st, html = cl.req("GET", "/", raw=True)
        check(st == 200 and "multisys.js" in html and "PITLANE" in html, "index page serves console assets")
        st, js = cl.req("GET", "/assets/js/main.js", raw=True)
        check(st == 200 and "phAuctionMatch" in js and "auction_match" in js and
              "phaseAllowsOrder" in js,
              "console JS carries auction phases")
        check("applyTifChoices" in js and "1 << 2" in js, "console JS restricts auction TIF to day")
        stop(proc)
        procs.pop()

        # 2) Gate off: the same paper console accepts both instrument classes
        # through the manual API path (or reports a quote miss without a gate
        # refusal), proving the API order path reaches OMS for both.
        proc2, port2, cl2, ok2 = start_console(binary, src, tmp, 0)
        procs.append(proc2)
        check(ok2, "console2 login")
        if ok2:
            for nm, what in ((1, "astock"), (2, "future")):
                st, j = cl2.req("POST", "/api/order",
                                {"name": nm, "side": 1, "qty": 1, "px": 1000000,
                                 "acct": "sim-test", "px_mode": 0})
                check(st == 200 and j.get("code") in (0, 3) and j.get("code") != 1,
                      "%s accepted/quote path with gate off: %s %s" % (what, st, j))
            st, j = cl2.req("GET", "/api/session")
            check(st == 200 and j.get("gate") == 0, "gate disabled reported")
        stop(proc2)
        procs.pop()

        # 3) CLI v2 tape: Call phase then continuous for both instruments. The
        # tape loader keeps one product at a time, so run once per --name.
        tape = os.path.join(tmp, "two.csv")
        lines = ["exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase"]
        for i in range(24):
            ts = 1710000000000000 + i * 300000000
            phase = 1 if i < 3 else 0
            px = 1000000 + i * 5000
            for nm in (1, 2):
                lines.append("%d,%d,%d,%d,%d,10,10,1,%d" % (ts, nm, px - 100, px + 100, px, phase))
        write(tape, "\n".join(lines) + "\n")
        for nm in (1, 2):
            r = subprocess.run([binary, "--backtest", "--tape", tape, "--name", str(nm),
                                os.path.join(tmp, "paper.conf")],
                               cwd=tmp, capture_output=True, text=True, timeout=30)
            out = r.stdout + r.stderr
            check(r.returncode == 0 and "rows=24" in out and "study" in out,
                  "CLI backtest Call->Continuous tape name=%d: rc=%d out=%s"
                  % (nm, r.returncode, out[-400:]))

        if FAILS:
            sys.stderr.write("%d session console check(s) failed\n" % FAILS)
            return 1
        print("session_console_check: ok")
        return 0
    finally:
        for p in procs:
            stop(p)


if __name__ == "__main__":
    sys.exit(main())
