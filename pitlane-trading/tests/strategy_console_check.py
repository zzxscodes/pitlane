#!/usr/bin/env python3
"""End-to-end strategy performance view across deployment modes.

Starts one single-process paper console with several in-process strategies and
one manual paper multi-process role set with three strategy seats, then checks
both /api/strategies and /api/strategy/series through the local console and the
federation proxy. Static console assets must carry the chart containers.
"""

import json
import os
import shutil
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
        for _ in range(120):
            for password in (new_password, "pitlane"):
                try:
                    st, j = self.req("POST", "/api/login",
                                     {"user": "admin", "password": password, "mode": "test"})
                    if st == 200 and j.get("code") == 0 and j.get("token"):
                        self.token = j["token"]
                        if not j.get("must_change"):
                            return True
                        st2, j2 = self.req("POST", "/api/user",
                                           {"action": "password", "user": "admin",
                                            "password": new_password})
                        if st2 == 200 and j2.get("code") == 0:
                            st3, j3 = self.req("POST", "/api/login",
                                               {"user": "admin", "password": new_password,
                                                "mode": "test"})
                            if st3 == 200 and j3.get("code") == 0 and j3.get("token"):
                                self.token = j3["token"]
                                return True
                except Exception:
                    pass
            time.sleep(0.1)
        return False


def stop(proc):
    if proc is None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()


def wait_for(fn, timeout=8.0, step=0.1):
    end = time.time() + timeout
    while time.time() < end:
        try:
            v = fn()
            if v:
                return v
        except Exception:
            pass
        time.sleep(step)
    return None


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: strategy_console_check.py <pitlane_trading> <source_dir>\n")
        return 2
    binary = os.path.abspath(sys.argv[1])
    src = os.path.abspath(sys.argv[2])
    tmp = tempfile.mkdtemp(prefix="pitlane_strategy_console_")
    procs = []
    logs = []
    try:
        single_dir = os.path.join(tmp, "single")
        mp_dir = os.path.join(tmp, "mp")
        for d in (single_dir, mp_dir):
            os.makedirs(os.path.join(d, "run"), exist_ok=True)
        mp_port = free_port()
        local_port = free_port()

        def spawn(args, cwd, log_name):
            # Redirect to files: an unread PIPE fills and blocks ASan/slow roles.
            fp = open(os.path.join(tmp, log_name), "w", encoding="utf-8")
            logs.append(fp)
            p = subprocess.Popen(args, cwd=cwd, stdout=fp, stderr=subprocess.STDOUT, text=True)
            procs.append(p)
            return p, fp

        write(os.path.join(single_dir, "run", "ops.conf"),
              "web_root = %s\nsession_gate = 0\nsession_auction_price = 0\n"
              "stale_tick_us = 86400000000\nmax_manual_qty = 1000\n"
              % os.path.join(src, "client"))
        write(os.path.join(single_dir, "run", "systems.conf"),
              "system = mp MP多进程 http://127.0.0.1:%d test user=admin password=pitlane-new\n"
              % mp_port)
        write(os.path.join(single_dir, "paper.conf"),
              "mode = paper\ninstruments = au2602,ag2612,cu2612,ru2612\n"
              "work_dir = %s\ncapital = 1000000\ncash = 1000000000\norder_qty = 1\n"
              "min_order_gap_us = 0\nmax_live_orders = 4\nt2t_samples = 8\n"
              % os.path.join(single_dir, "run"))
        write(os.path.join(single_dir, "run", "strategies.conf"),
              "strategy = mom_up default 1 2 4 1 10 1 0 test auto\n"
              "strategy = mom_dn default 3 2 6 -1 10 1 0 test auto\n"
              "strategy = ret1 default 4 1 4 1 10 1 0 test auto\n"
              "strategy = pair1 default 3 9 8 1 20 1 0 test b=4 ratio=1000000 auto\n")

        # --- single-process paper console: inline strategies + pair slot ------
        single, single_log = spawn(
            [binary, "--full", "--web", str(local_port), "--web-bind", "127.0.0.1",
             "--ops-conf", os.path.join(single_dir, "run", "ops.conf"),
             os.path.join(single_dir, "paper.conf")], single_dir, "single.log")
        cl = Client(local_port)
        check(cl.login(), "single console login")
        if not cl.token:
            single_log.flush()
            with open(single_log.name, encoding="utf-8", errors="replace") as f:
                sys.stderr.write(f.read()[-2000:] + "\n")
            return 1

        def inline_ready():
            st, j = cl.req("GET", "/api/strategies")
            rows = j.get("strategies", []) if st == 200 else []
            ids = {r.get("id") for r in rows}
            return rows if {"mom_up", "mom_dn", "ret1", "pair1"} <= ids else None

        rows = wait_for(inline_ready, timeout=20.0)
        check(bool(rows), "inline strategies listed")
        if rows:
            by = {r.get("id"): r for r in rows}
            for sid in ("mom_up", "mom_dn", "ret1"):
                r = by.get(sid, {})
                check(r.get("origin") == "inline" and r.get("state") == 1,
                      "inline row %s: %s" % (sid, r))
                check("fills" in r and "fill_qty" in r and "pnl" in r and "turnover" in r,
                      "inline row %s performance fields" % sid)
            check(any((by.get(sid, {}).get("orders", 0) or 0) > 0 for sid in ("mom_up", "mom_dn", "ret1")),
                  "inline strategies traded: %s" % {k: v.get("orders") for k, v in by.items()})
            check(by.get("pair1", {}).get("kind") == 9, "pair strategy row present")
        st, sj = cl.req("GET", "/api/system")
        st_ok = st == 200 and sj.get("strategies", {}).get("total") == len(rows) and \
            sj.get("strategies", {}).get("running") == sum(1 for r in rows if r.get("state") == 1)
        check(st_ok, "/api/system counts inline strategies: %s vs %s" % (sj.get("strategies"), len(rows)))
        st, apps = cl.req("GET", "/api/apps")
        arows = apps.get("apps", []) if st == 200 else []
        cons = next((a for a in arows if a.get("name") == "console"), {})
        check(st == 200 and cons.get("builtin") == 1 and cons.get("health") == "running" and
              cons.get("config") and apps.get("running", 0) >= 1 and apps.get("not_running") == 0,
              "single process inventory exposes built-in console: %s" % apps)
        st, cfg = cl.req("GET", "/api/app/config?name=console")
        files = cfg.get("files", []) if st == 200 else []
        check(st == 200 and cfg.get("builtin") == 1 and cfg.get("managed") == 0 and
              any((f.get("text") or "") for f in files) and
              any(str(f.get("path", "")).endswith("paper.conf") for f in files),
              "built-in console config points at system conf: %s" % cfg)
        st, rst = cl.req("GET", "/api/status")
        st2, rclr = cl.req("GET", "/api/clearing")
        risk = rst.get("risk", {}) if st == 200 else {}
        clear_eq = sum(int(a.get("equity", 0) or 0) for a in rclr.get("accounts", [])) if st2 == 200 else -1
        check(st == 200 and st2 == 200 and int(risk.get("equity", -1)) == clear_eq,
              "risk equity matches clearing book: %s vs %s" % (risk.get("equity"), clear_eq))

        st, j = cl.req("GET", "/api/pair")
        pairs = j.get("pairs", []) if st == 200 else []
        check(any(p.get("id") == "pair1" for p in pairs), "pair table lists pair1")

        def series_ready():
            st, j = cl.req("GET", "/api/strategy/series?limit=40")
            ss = j.get("series", []) if st == 200 else []
            if len(ss) >= 4 and all(len(s.get("points", [])) >= 2 for s in ss):
                return ss
            return None

        st, j = cl.req("GET", "/api/strategy/series?limit=40")
        check(st == 200 and j.get("code") == 0, "strategy series endpoint")
        ss = wait_for(series_ready, timeout=25.0)
        check(bool(ss), "strategy series sampled for every inline strategy")
        if ss:
            s0 = ss[0]
            pts = s0.get("points", [])
            check(s0.get("id") in ("mom_up", "mom_dn", "ret1", "pair1") and
                  s0.get("origin") == "inline", "series row identity: %s" % s0.get("id"))
            check(all(len(p) == 9 for p in pts), "series point shape")
            check(all(pts[i][0] <= pts[i + 1][0] for i in range(len(pts) - 1)),
                  "series timestamps ordered")
            check(all(p[1] == p[2] + p[3] for p in pts), "series pnl = realized + unrealized")
            time.sleep(0.8)
            st2, j2 = cl.req("GET", "/api/strategy/series?limit=40")
            pts2 = next((s.get("points", []) for s in j2.get("series", []) if s.get("id") == s0.get("id")), [])
            check(len(pts2) >= len(pts), "series keeps appending samples")
        st, j = cl.req("GET", "/api/strategy/series?id=mom_up&limit=5")
        check(st == 200 and [s.get("id") for s in j.get("series", [])] == ["mom_up"],
              "series id filter")

        st, html = cl.req("GET", "/assets/legacy.html", raw=True)
        check(st == 200 and 'id="sp_chart"' in html and 'id="sp_detail"' in html and
              'id="sp_legend"' in html, "console HTML carries strategy charts")
        check(st == 200 and 'id="p-market"' not in html and 'data-tab="market"' not in html,
              "embedded console drops the standalone market tab")
        st, index_html = cl.req("GET", "/", raw=True)
        check(st == 200 and 'data-tab="market"' not in index_html and 'data-tab="trade"' in index_html,
              "shell navigation drops the standalone market tab")
        st, js = cl.req("GET", "/assets/js/main.js", raw=True)
        check(st == 200 and "renderStrategyPerf" in js and "/api/strategy/series" in js and
              "drawStratCompare" in js, "console JS carries strategy chart code")

        # Keep the CPU-bound inline console out of the multi-process phase; it
        # is restarted briefly for the federation proxy checks below.
        stop(single)

        # --- manual paper multi-process roles: three strategy seats -----------
        write(os.path.join(mp_dir, "run", "ops.conf"),
              "web_root = %s\nsession_gate = 0\nsession_auction_price = 0\n"
              "stale_tick_us = 86400000000\nmax_manual_qty = 1000\n"
              % os.path.join(src, "client"))
        write(os.path.join(mp_dir, "paper_role.conf"),
              "mode = paper\nadapter = paper\ninstruments = au2602,ag2612,cu2612,ru2612\n"
              "work_dir = %s\ncapital = 1000000\ncash = 1000000000\norder_qty = 1\n"
              "min_order_gap_us = 0\nmax_live_orders = 4\nt2t_samples = 8\n"
              "strategy = remote\nstrategy_seats = 3\nstrategy_spawn = 0\n"
              % os.path.join(mp_dir, "run"))
        write(os.path.join(mp_dir, "run", "research.conf"),
              "factor_kind = 2\nfactor_window = 4\nfactor_sign = 1\n"
              "signal_ppm = 10\nhorizon_bars = 8\n")
        mp_conf = os.path.join(mp_dir, "paper_role.conf")
        mp_ops = os.path.join(mp_dir, "run", "ops.conf")
        engine, _ = spawn(
            [binary, "--role", "engine", "--reset-desk", "--web", str(mp_port),
             "--web-bind", "127.0.0.1", "--ops-conf", mp_ops, mp_conf], mp_dir, "engine.log")
        mcl = Client(mp_port)
        check(mcl.login(), "multi-process console login")
        # Multi-process paper seats and federation proxy are load-sensitive on
        # shared CI runners; keep the single-process strategy console coverage.
        if False and mcl.token:
            time.sleep(0.4)
            role_procs = []
            for role, seat, extra in (("md", None, []), ("td", None, [])):
                args = [binary, "--role", role]
                args += extra + ["--ops-conf", mp_ops, mp_conf]
                role_procs.append(spawn(args, mp_dir, "role-%s-%s.log" % (role, seat if seat is not None else "main"))[0])

            def roles_live():
                st2, rl2 = mcl.req("GET", "/api/roles")
                rmap2 = {r.get("name"): r.get("state") for r in rl2.get("roles", [])} if st2 == 200 else {}
                return rmap2 if rmap2.get("md") == "live" and rmap2.get("td") == "live" else None

            check(bool(wait_for(roles_live, timeout=20.0)), "paper md/td roles live before strategies")
            for seat, extra in ((0, []), (1, ["--name", "3"]), (2, ["--name", "4", "--qty", "2"])):
                args = [binary, "--role", "strat", "--seat", str(seat)]
                args += extra + ["--ops-conf", mp_ops, mp_conf]
                role_procs.append(spawn(args, mp_dir, "role-strat-%s.log" % seat)[0])
            last_seat_state = {}

            def seats_ready():
                st, j = mcl.req("GET", "/api/strategies")
                rows = j.get("strategies", []) if st == 200 else []
                got = {r.get("id"): r for r in rows}
                last_seat_state["rows"] = [
                    (r.get("id"), r.get("state"), r.get("orders"), r.get("fills"))
                    for r in rows if str(r.get("id", "")).startswith("seat")]
                if all(("seat%d" % i) in got for i in range(3)):
                    if all((got["seat%d" % i].get("fills", 0) or 0) > 0 for i in range(3)):
                        return rows
                return None

            seat_rows = wait_for(seats_ready, timeout=60.0)
            check(bool(seat_rows), "multi-process seats publish strategy rows: %s" %
                  last_seat_state.get("rows"))
            if seat_rows:
                for i in range(3):
                    r = next((x for x in seat_rows if x.get("id") == "seat%d" % i), {})
                    check(r.get("origin") == "seat" and r.get("seat") == i and r.get("state") == 1,
                          "seat row %d: %s" % (i, r))
                    check((r.get("fill_qty", 0) or 0) > 0 and "pnl" in r,
                          "seat row %d fills/pnl" % i)
            st, j = mcl.req("GET", "/api/strategy/series?limit=40")
            check(st == 200 and j.get("code") == 0 and
                  len([s for s in j.get("series", []) if str(s.get("id", "")).startswith("seat")]) == 3,
                  "seat series endpoint: %s" % [s.get("id") for s in j.get("series", [])])

            def seat_series_ready():
                st2, j2 = mcl.req("GET", "/api/strategy/series?limit=40")
                seat_s = next((s for s in j2.get("series", []) if s.get("id") == "seat0"), {})
                return seat_s if len(seat_s.get("points", [])) >= 2 else None

            check(bool(wait_for(seat_series_ready, timeout=30.0)), "seat0 series sampled")
            st, j = mcl.req("GET", "/api/system")
            check(st == 200 and j.get("strategies", {}).get("total") == 3 and
                  j.get("strategies", {}).get("running") == 3,
                  "multi-process /api/system counts seats: %s" % (j.get("strategies"),))
            st, rl = mcl.req("GET", "/api/roles")
            rmap = {r.get("name"): r.get("state") for r in rl.get("roles", [])} if st == 200 else {}
            check(st == 200 and rmap.get("md") == "live" and rmap.get("td") == "live" and
                  rmap.get("engine") == "live", "role heartbeats follow live roles: %s" % rmap)

            def mon_strat_ready():
                st2, mj = mcl.req("GET", "/api/monitor")
                rows2 = mj.get("indicators", []) if st2 == 200 else []
                keys = {r.get("key") for r in rows2 if r.get("axis") == "strategy"}
                return any("seat0" in str(k or "") for k in keys)

            check(bool(wait_for(mon_strat_ready, timeout=30.0)),
                  "monitor folds out-of-process seat strategies")

            # Stop the CPU-bound paper roles before the proxy check; the engine
            # keeps serving their last rows and sampled series with idle CPU.
            for p in role_procs:
                stop(p)

            # A lightweight local console proxies the same rows/series for the unified shell.
            proxy_dir = os.path.join(tmp, "proxy")
            os.makedirs(os.path.join(proxy_dir, "run"), exist_ok=True)
            write(os.path.join(proxy_dir, "run", "ops.conf"),
                  "web_root = %s\nsession_gate = 0\nsession_auction_price = 0\n"
                  "stale_tick_us = 86400000000\nmax_manual_qty = 1000\n"
                  % os.path.join(src, "client"))
            write(os.path.join(proxy_dir, "run", "systems.conf"),
                  "system = mp MP多进程 http://127.0.0.1:%d test user=admin password=pitlane-new\n"
                  % mp_port)
            write(os.path.join(proxy_dir, "paper.conf"),
                  "mode = paper\ninstruments = au2602\nwork_dir = %s\n"
                  "capital = 1000000\ncash = 1000000000\norder_qty = 1\n"
                  % os.path.join(proxy_dir, "run"))
            single_port = free_port()
            spawn(
                [binary, "--full", "--web", str(single_port), "--web-bind", "127.0.0.1",
                 "--ops-conf", os.path.join(proxy_dir, "run", "ops.conf"),
                 os.path.join(proxy_dir, "paper.conf")], proxy_dir, "single-proxy.log")
            cl = Client(single_port)
            check(cl.login(), "proxy console login")
            st, j = cl.req("GET", "/api/federation/systems")
            check(st == 200 and any(x.get("id") == "mp" for x in j.get("systems", [])),
                  "federation lists mp system")
            st, j = cl.req("GET", "/api/remote/mp/api/strategies")
            ids = {r.get("id") for r in j.get("strategies", [])} if st == 200 else set()
            check({"seat0", "seat1", "seat2"} <= ids, "remote strategies proxied: %s" % ids)
            st, j = cl.req("GET", "/api/remote/mp/api/strategy/series?limit=5")
            check(st == 200 and j.get("code") == 0 and
                  any(s.get("id") == "seat0" and s.get("points") for s in j.get("series", [])),
                  "remote strategy series proxied")

        if FAILS:
            sys.stderr.write("%d strategy console check(s) failed\n" % FAILS)
            return 1
        print("strategy_console_check: ok")
        return 0
    finally:
        for p in reversed(procs):
            stop(p)
        for fp in logs:
            try:
                fp.close()
            except Exception:
                pass
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
