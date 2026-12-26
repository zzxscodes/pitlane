#!/usr/bin/env python3
"""End-to-end check for the console data-quality, clearing-task,
settlement-detail, and strategy-following endpoints.

Starts the real paper console on loopback, logs in as the seeded admin, feeds
it small deterministic CSV/conf fixtures, and asserts the API contracts.
"""

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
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

    def req(self, method, path, body=None):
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
                raw = resp.read().decode()
                status = resp.status
        except urllib.error.HTTPError as e:
            raw = e.read().decode()
            status = e.code
        try:
            j = json.loads(raw)
        except Exception:
            j = {"raw": raw}
        return status, j

    def login(self):
        for _ in range(80):
            try:
                st, j = self.req("POST", "/api/login",
                                 {"user": "admin", "password": "pitlane", "mode": "test"})
                if st == 200 and j.get("code") == 0 and j.get("token"):
                    self.token = j["token"]
                    if not j.get("must_change"):
                        return True
                    # The seeded admin must replace its password on first login.
                    st2, j2 = self.req("POST", "/api/user",
                                       {"action": "password", "user": "admin", "password": "pitlane-new"})
                    if st2 == 200 and j2.get("code") == 0:
                        st3, j3 = self.req("POST", "/api/login",
                                           {"user": "admin", "password": "pitlane-new", "mode": "test"})
                        if st3 == 200 and j3.get("code") == 0 and j3.get("token"):
                            self.token = j3["token"]
                            return True
            except Exception:
                pass
            time.sleep(0.1)
        return False


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: console_ext_check.py <pitlane_trading> <source_dir>\n")
        return 2
    binary = os.path.abspath(sys.argv[1])
    src = os.path.abspath(sys.argv[2])
    tmp = tempfile.mkdtemp(prefix="pitlane_console_ext_")
    try:
        os.makedirs(os.path.join(tmp, "run", "data"), exist_ok=True)
        write(os.path.join(tmp, "run", "ops.conf"), "web_root = %s\n" % os.path.join(src, "client"))
        write(os.path.join(tmp, "paper.conf"),
              "mode = paper\ninstruments = au2602\nwork_dir = %s\ncapital = 1000000\ncash = 1000000000\n"
              % os.path.join(tmp, "run"))
        quotes = ("ts_us,bid,ask,last,bid_qty,ask_qty,volume\n"
                  "1000000,100000,100100,100050,10,20,5\n"
                  "2000000,100100,100200,100150,11,21,6\n"
                  "2000000,100200,100100,100100,11,21,6\n"   # crossed
                  "3000000,100000,100100,160000,11,21,6\n"   # jump
                  "10000000,100100,100200,100150,11,21,6\n")  # gap
        write(os.path.join(tmp, "run", "data", "quotes.csv"), quotes)
        # minute 2000..2002, one missing minute
        ticks = ("ts,px,qty\n"
                 "120000000000,100000,100\n"
                 "120030000000,102000,100\n"
                 "120120000000,104000,50\n")
        write(os.path.join(tmp, "run", "data", "ticks.csv"), ticks)
        write(os.path.join(tmp, "run", "data_checks.conf"),
              "check = 1 quotes run/data/quotes.csv max_age_sec=86400 same_day=1 min_rows=3 enabled=1\n")
        write(os.path.join(tmp, "run", "statement.csv"),
              "acct,trader,product,strategy,symbol,side,qty,price,amount,commission,stamp,transfer,other_fee,fee\n"
              "A1,t1,p1,s1,1,buy,1000,10.5000,10500.00,3.15,0,0.10,0,0\n"
              "A1,t1,p1,s1,1,sell,400,11.0000,4400.00,1.32,0.44,0.04,0,0\n"
              "A1,t1,p1,s1,2,buy,200,20.0000,4000.00,1.20,0,0.04,0,0\n")
        write(os.path.join(tmp, "run", "custody.csv"),
              "date=20260102\nproduct=test\nnet_asset=1990000\nshares=1900000\nunit_nav=1.047368\n"
              "class_a_shares=1000000\nclass_b_shares=900000\nclass_a_nav=1.050000\nclass_b_nav=1.040000\n"
              "symbol,qty,price,mv\n1,650,10.5000,6825\n2,200,20.0000,4000\n")
        write(os.path.join(tmp, "run", "data", "daybar.csv"),
              "name,open,high,low,close,volume,turnover\n"
              "1,100000,101000,99000,100500,1000,100500000\n"
              "2,200000,201000,199000,210000,800,168000000\n")
        write(os.path.join(tmp, "run", "data", "daybar_ref.csv"),
              "name,open,high,low,close,volume,turnover\n"
              "1,100000,101000,99000,100500,1000,100500000\n"
              "2,200000,201000,199000,200000,800,160000000\n")
        write(os.path.join(tmp, "run", "data", "daybar_b.csv"),
              "name,open,high,low,close,volume,turnover\n"
              "1,100000,101000,99000,100500,1000,100500000\n"
              "2,200000,201000,199000,200000,800,160000000\n")
        write(os.path.join(tmp, "run", "data", "minbars.csv"),
              "name,minute,open,high,low,close,volume,turnover,prev_close\n"
              "1,100,100000,101000,99000,100000,10,1000000,99000\n"
              "1,101,100000,102000,100000,102000,30,3060000,99000\n")
        write(os.path.join(tmp, "run", "data", "etf_basket.csv"),
              "name=510050\nmin_units=900000\nestimate_cash=120000\n"
              "name,qty,cash_sub,premium_ppm,discount_ppm,purchase_sub,redemption_sub,px,delivered,cross_market\n"
              "1,1000,1,10000,10000,0,0,105000,800,0\n"
              "2,200,2,0,0,400000,380000,200000,0,0\n")
        # Long deterministic quote tape for research grid and portfolio backtest.
        tape_lines = ["# pitlane tape v2 exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase"]
        import math
        for i in range(180):
            mid = 1000000 + i * 300 + int(1500 * math.sin(i / 5.0))
            t = 1767578400000000 + i * 1000000
            tape_lines.append("%d,1,%d,%d,%d,10,20,5,0" % (t, mid - 10, mid + 10, mid))
        write(os.path.join(tmp, "run", "data", "research_tape.csv"), "\n".join(tape_lines) + "\n")
        shutil.copyfile(os.path.join(src, "run", "following.conf"),
                        os.path.join(tmp, "run", "following.conf"))
        write(os.path.join(tmp, "run", "back.csv"),
              "day,day_netvalue,back_sum_netvalue\n20260105,1.0000,1.0000\n20260106,1.0100,1.0100\n")
        write(os.path.join(tmp, "run", "live.csv"),
              "day,pnl,scale\n20260105,0,1000000\n20260106,5000,1000000\n")

        port = free_port()
        proc = subprocess.Popen(
            [binary, "--full", "--web", str(port), "--web-bind", "127.0.0.1",
             "--ops-conf", os.path.join(tmp, "run", "ops.conf"),
             os.path.join(tmp, "paper.conf")],
            cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            cl = Client(port)
            check(cl.login(), "console login")
            if not cl.token:
                out = proc.stdout.read() if proc.stdout else ""
                sys.stderr.write(out[-2000:] + "\n")
                return 1

            st, j = cl.req("GET", "/api/quotes?name=1")
            check(st == 200 and isinstance(j.get("quotes"), list) and j["quotes"], "quotes by name")
            q0 = (j.get("quotes") or [{}])[0]
            check("prev_close" in q0 and "lag_us" in q0 and "label" in q0, "quote prev close fields: %s" % q0)

            st, j = cl.req("GET", "/api/borrow")
            check(st == 200 and j.get("code") == 0, "borrow get")
            st, j = cl.req("POST", "/api/borrow", {"action": "set", "acct": 1, "name": 1, "qty": 500})
            check(st == 200 and j.get("code") == 0, "borrow set")
            st, j = cl.req("GET", "/api/borrow")
            rows = j.get("rows") or []
            check(any(r.get("name") == 1 and r.get("qty") == 500 for r in rows), "borrow row: %s" % rows)
            st, j = cl.req("POST", "/api/order", {"action": "cancel", "tag": 1})
            check(st in (200, 400, 409) and j.get("code") != 7, "cancel one reachable: %s %s" % (st, j))

            st, j = cl.req("GET", "/api/data/quality?path=run/data/quotes.csv&jump_ppm=200000&spread_ppm=200000")
            check(st == 200 and j.get("code") == 0, "quality status")
            check(j.get("rows") == 5 and j.get("kept") == 3 and j.get("dropped") == 2,
                  "quality counts: %s" % j)
            check(j.get("gaps") == 1, "quality gap")
            reasons = {r["name"]: r["count"] for r in j.get("reasons", [])}
            check(reasons.get("crossed") == 1 and reasons.get("jump") == 1, "quality reasons: %s" % reasons)
            check(len(j.get("rejected", [])) == 2, "quality rejected sample")

            st, j = cl.req("POST", "/api/data/clean",
                           {"path": "run/data/quotes.csv", "jump_ppm": 200000, "spread_ppm": 200000})
            check(st == 200 and j.get("code") == 0 and j.get("kept") == 3, "clean status")
            out = j.get("out", "")
            check(bool(out) and os.path.exists(out), "clean output exists: %s" % out)
            if out and os.path.exists(out):
                with open(out) as f:
                    check(len(f.readlines()) == 4, "clean output rows")

            # start_min = 1999 fills one head bar; end_min = 2004 fills two tail bars.
            st, j = cl.req("GET",
                           "/api/data/minbar?path=run/data/ticks.csv&prev_close=99000&start_min=1999"
                           "&end_min=2004&up_limit=104000&down_limit=90000")
            check(st == 200 and j.get("code") == 0, "minbar status")
            check(j.get("bars") == 6 and j.get("head_added") == 1 and j.get("tail_added") == 2,
                  "minbar fill counts: %s" % j.get("bars"))
            bars = j.get("bar", [])
            check(len(bars) == 6 and bars[0]["filled"] == 1 and bars[0]["close"] == 99000, "minbar head")
            check(bars[2]["filled"] == 4 and bars[2]["close"] == 102000, "minbar interior fill")
            check(bars[1]["vwap"] == 101000 and bars[1]["roll_volume"][0] == 200, "minbar vwap/roll")
            check(bars[5]["filled"] == 2 and bars[5]["close"] == 104000, "minbar tail")
            check(bars[5]["buy_ok"] == 0 and bars[5]["sell_ok"] == 1, "minbar limit flags")

            st, j = cl.req("GET", "/api/data/quality?path=run/data/ticks.csv&kind=trade")
            check(st == 200 and j.get("code") == 0 and j.get("rows") == 3, "trade quality: %s" % j)

            st, j = cl.req("GET",
                           "/api/data/complete?path=run/data/ticks.csv&start_min=2000&end_min=2002")
            check(st == 200 and j.get("code") == 0 and j.get("missing") == 1, "complete missing: %s" % j)

            st, j = cl.req("GET",
                           "/api/data/score?path=run/data/daybar.csv&ref=run/data/daybar_ref.csv")
            check(st == 200 and j.get("code") == 0 and j.get("low") == 1, "score low: %s" % j)

            st, j = cl.req("GET",
                           "/api/data/fuse?paths=run/data/daybar.csv,run/data/daybar_b.csv"
                           "&ref=run/data/daybar_ref.csv")
            check(st == 200 and j.get("code") == 0 and j.get("rows") == 2, "fuse rows: %s" % j)
            picks = {p["name"]: p for p in j.get("pick", [])}
            check(picks.get(2, {}).get("source") == 2, "fuse picks closer source: %s" % picks)

            st, j = cl.req("GET", "/api/data/checks")
            check(st == 200 and j.get("code") == 0 and j.get("loaded") == 1, "checks loaded")
            rows = j.get("rows", [])
            check(len(rows) == 1 and rows[0]["ok"] == 1 and rows[0]["rows"] >= 3, "checks result: %s" % rows)

            st, j = cl.req("GET", "/api/clearing/task")
            check(st == 200 and j.get("code") == 0 and j.get("count") == 0, "task list initial")

            st, j = cl.req("POST", "/api/clearing/task",
                           {"action": "start", "mode": "daily",
                            "step_list": "import,clear,eval,verify,report",
                            "symbols": "1,2", "run": 0})
            check(st == 200 and j.get("code") == 0 and j["task"]["state"] == "pending", "task create pending")
            tid = j["task"]["id"]
            st, j = cl.req("POST", "/api/clearing/task", {"action": "run", "id": tid})
            check(st == 200 and j.get("code") == 0, "task run")
            check(j["task"]["state"] in ("failed", "done"), "task run terminal: %s" % j["task"]["state"])
            st, j = cl.req("POST", "/api/clearing/task",
                           {"action": "start", "mode": "realsub", "steps": 31, "run": 0})
            tid2 = j["task"]["id"]
            st, j = cl.req("POST", "/api/clearing/task", {"action": "cancel", "id": tid2})
            check(st == 200 and j["task"]["state"] == "cancelled", "task cancel")
            st, j = cl.req("GET", "/api/clearing/task")
            check(j.get("count") == 2, "task list after actions")

            st, j = cl.req("POST", "/api/clearing/statement",
                           {"path": "run/statement.csv", "custody": "run/custody.csv",
                            "qty_tol": 0, "fee_tol": 0, "amount_tol": 0, "csv": 1})
            check(st == 200 and j.get("code") == 0, "statement status")
            sm = j.get("summary", {})
            check(sm.get("rows") == 3 and sm.get("net_qty") == 800 and sm.get("total_fee") == 629,
                  "statement summary: %s" % sm)
            syms = {s["name"]: s for s in j.get("symbols", [])}
            check(syms.get(1, {}).get("net_qty") == 600 and syms.get(1, {}).get("total_fee") == 505,
                  "statement symbol 1")
            co = j.get("custody", {})
            check(co.get("have") == 1 and co.get("loaded") == 1 and co.get("product") == "test",
                  "custody parsed: %s" % co)
            check(co.get("class_a_shares") == 1000000 and co.get("class_b_shares") == 900000,
                  "custody class shares: %s" % co)
            check(len(j.get("rows", [])) == 3 and j["rows"][0]["price"] == 105000, "statement rows")

            st, j = cl.req("POST", "/api/clearing/etf",
                           {"path": "run/data/etf_basket.csv", "side": "purchase", "units": 900000})
            check(st == 200 and j.get("code") == 0 and j.get("baskets") == 1, "etf expand: %s" % j)
            check(any(l.get("t2_cover") == 1 for l in j.get("leg", [])), "etf t+2: %s" % j.get("leg"))

            st, j = cl.req("POST", "/api/clearing/fee-split",
                           {"path": "run/statement.csv", "total_fee": 629})
            check(st == 200 and j.get("code") == 0 and j.get("rows") == 2, "fee split: %s" % j)
            fees = sum(r.get("fee", 0) for r in j.get("split", []))
            check(fees == 629, "fee split residual: %s" % j)

            st, j = cl.req("GET", "/api/following?mark_mode=vwap&bar_path=run/data/minbars.csv")
            check(st == 200 and j.get("code") == 0 and j.get("loaded") == 1, "following loaded")
            marks = {m["name"]: m["px"] for m in j.get("marks", [])}
            check(marks.get(1) == 101500, "following vwap mark: %s" % marks)
            check(j.get("name") == "pitlane-follow-demo" and len(j.get("trades", [])) == 1, "following config")
            tr = j["trades"][0] if j.get("trades") else {}
            check(tr.get("avg_buy") == 105000 and tr.get("avg_sell") == 110000 and tr.get("qty") == 1300,
                  "following trade row: %s" % tr)
            rep = j.get("report", {})
            check(rep.get("have") == 1 and rep.get("rows") == 4 and rep.get("months") == 1,
                  "following report: %s" % rep)
            check(rep.get("diff_ppm") != 0 and len(rep.get("row", [])) == 4, "following report rows")

            st, j = cl.req("POST", "/api/following",
                           {"action": "export", "path": "", "back_path": "run/back.csv",
                            "live_path": "run/live.csv"})
            check(st == 200 and j.get("code") == 0, "following export status")
            rep2 = j.get("report", {})
            check(rep2.get("rows") == 2 and rep2.get("back_return_ppm") == 10000
                  and rep2.get("live_return_ppm") == 5000, "following CSV report: %s" % rep2)
            path = rep2.get("path", "")
            check(bool(path) and os.path.exists(path), "following export exists: %s" % path)
            if path and os.path.exists(path):
                with open(path) as f:
                    check(len(f.readlines()) == 3, "following export rows")

            # Data catalog: classification, schema check, freshness and row count.
            st, j = cl.req("GET", "/api/data/catalog?dir=run/data&max_age_sec=86400")
            check(st == 200 and j.get("code") == 0 and j.get("dir") == "run/data", "catalog status: %s" % j)
            cat = {x.get("path"): x for x in j.get("items", [])}
            qrow = cat.get("run/data/quotes.csv", {})
            trow = cat.get("run/data/research_tape.csv", {})
            check(qrow.get("kind") == "csv" and qrow.get("schema_ok") == 1 and qrow.get("rows") == 5,
                  "catalog quote entry: %s" % qrow)
            check(trow.get("kind") == "tape-csv" and trow.get("schema_ok") == 1 and trow.get("rows") == 180,
                  "catalog tape entry: %s" % trow)
            check(isinstance(qrow.get("fresh"), int) and "age_sec" in qrow,
                  "catalog freshness fields")

            # Factor metadata covers the 12 supported factor kinds.
            st, j = cl.req("GET", "/api/research/factors")
            kinds_meta = {x.get("kind"): x for x in j.get("items", [])}
            check(st == 200 and j.get("code") == 0 and int(j.get("count", 0)) >= 12,
                  "factor metadata: %s" % j)
            check(all(k in kinds_meta for k in (1, 2, 8, 10, 11, 12, 13)),
                  "factor metadata kinds: %s" % sorted(kinds_meta))
            check(all(bool(x.get("name")) and int(x.get("min_window", 0)) >= 1 for x in j.get("items", [])),
                  "factor metadata shape")

            # Research grid with the new factor kinds and job history.
            st, j = cl.req("POST", "/api/research",
                           {"tape": "run/data/research_tape.csv", "name": 1})
            check(st == 202 and j.get("code") == 0 and int(j.get("param_hash", 0)) != 0,
                  "research queued: %s %s" % (st, j))
            res = {}
            for _ in range(200):
                st, res = cl.req("GET", "/api/research")
                if res.get("state") in ("done", "failed"):
                    break
                time.sleep(0.05)
            check(res.get("state") == "done" and int(res.get("rows_n", 0)) > 0,
                  "research done: %s" % res)
            check(int(res.get("param_hash", 0)) != 0 and isinstance(res.get("rows"), list),
                  "research hash and rows")
            best = res.get("best", {})
            check(int(best.get("n", 0)) > 0 and int(best.get("kind", 0)) in
                  (1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13), "research best combo: %s" % best)

            # Invalid factor kind 9 (pair strategy code) is rejected.
            st, j = cl.req("POST", "/api/backtest",
                           {"tape": "run/data/research_tape.csv", "kind": 9, "window": 8,
                            "cash": 100000000})
            check(st == 400 and j.get("code") == 1, "backtest rejects pair kind: %s %s" % (st, j))

            # Realizable portfolio backtest: TWAP, staggered buckets, threshold,
            # cost filters and the expanded report.
            st, j = cl.req("POST", "/api/backtest",
                           {"tape": "run/data/research_tape.csv", "mode": 2, "name": 1, "kind": 2,
                            "window": 8, "sign": 1, "threshold_ppm": 10, "qty": 1, "fee_ppm": 5,
                            "cash": 100000000, "exec_mode": 2, "exec_bars": 3, "rebalance_bars": 5,
                            "buckets": 5, "rebalance_threshold_ppm": 100, "max_spread_ppm": 1000000,
                            "min_top_qty": 1, "slippage_ppm": 10, "allow_short": 1, "skip_locked": 0})
            check(st == 202 and j.get("code") == 0 and int(j.get("param_hash", 0)) != 0,
                  "portfolio queued: %s %s" % (st, j))
            bt = {}
            for _ in range(200):
                st, bt = cl.req("GET", "/api/backtest")
                if bt.get("state") in ("done", "failed"):
                    break
                time.sleep(0.05)
            check(bt.get("state") == "done" and bt.get("mode") == 2, "portfolio done: %s" % bt)
            check(bt.get("buckets") == 5 and bt.get("exec_mode") == 2 and bt.get("exec_bars") == 3,
                  "portfolio params echoed: %s" % {k: bt.get(k) for k in ("buckets", "exec_mode", "exec_bars")})
            check(int(bt.get("rebalances", 0)) > 0 and int(bt.get("trades", 0)) > 0,
                  "portfolio traded: rebalances=%s trades=%s" % (bt.get("rebalances"), bt.get("trades")))
            check(len(bt.get("curve", [])) > 0 and ("excess_ppm" in bt) and ("info_ratio_milli" in bt),
                  "portfolio report fields")
            check(isinstance(bt.get("years", []), list) and len(bt.get("years", [])) >= 1,
                  "portfolio yearly report: %s" % bt.get("years"))
            check(isinstance(bt.get("months", []), list) and len(bt.get("months", [])) >= 1,
                  "portfolio monthly report: %s" % bt.get("months"))
            check(isinstance(bt.get("dd", []), list), "portfolio drawdown report")

            # Invalid portfolio bucket count is rejected.
            st, j = cl.req("POST", "/api/backtest",
                           {"tape": "run/data/research_tape.csv", "mode": 2, "kind": 2,
                            "window": 8, "cash": 100000000, "buckets": 11})
            check(st == 400 and j.get("code") == 1, "portfolio rejects buckets > 10: %s %s" % (st, j))

            # Job history holds the completed research and backtest runs.
            st, j = cl.req("GET", "/api/jobs/history")
            hist = j.get("items", [])
            check(st == 200 and j.get("code") == 0 and len(hist) >= 2, "job history: %s" % j)
            check(any(h.get("kind") == 1 and h.get("state") == "done" for h in hist),
                  "history research entry: %s" % hist)
            check(any(h.get("kind") == 4 and h.get("state") == "done" and h.get("buckets") == 5 for h in hist),
                  "history portfolio entry: %s" % hist)
            check(all(int(h.get("param_hash", 0)) != 0 for h in hist if h.get("state") == "done"),
                  "history param hashes")

            # New UI markup and JS hooks are present.
            st, rj = cl.req("GET", "/assets/legacy.html")
            lhtml = rj.get("raw", "") if isinstance(rj, dict) else ""
            check(st == 200 and 'value="2" data-t="btModePortfolio"' in lhtml
                  and 'id="bt_exec_mode"' in lhtml and 'id="bt_dd_rows"' in lhtml
                  and 'id="dq_cat_rows"' in lhtml and 'id="bt_hist"' in lhtml,
                  "console portfolio/catalog markup")
            check('value="13"' in lhtml and 'data-t="kindFlowPressure"' in lhtml, "console new factors markup")
            st, rj = cl.req("GET", "/assets/js/main.js")
            mjs2 = rj.get("raw", "") if isinstance(rj, dict) else ""
            check(st == 200 and "function dqCatalog" in mjs2 and "function loadJobHistory" in mjs2
                  and "btModePortfolio" in mjs2 and "kindFlowPressure" in mjs2,
                  "console new feature code")

            # Operator attention: one ranked list shared by every console layout.
            st, j = cl.req("GET", "/api/ops/attention")
            check(st == 200 and j.get("code") == 0 and j.get("env") in ("test", "live"),
                  "attention status: %s" % j)
            items = j.get("items", [])
            check(isinstance(items, list) and int(j.get("count", -1)) >= len(items),
                  "attention items: %s" % j)
            # When not truncated, list length equals count and severity totals add up.
            if not j.get("truncated"):
                check(len(items) == int(j.get("count", -1)), "attention count matches items")
                check(int(j.get("critical", 0)) == sum(1 for x in items if x.get("sev") == "critical"),
                      "attention critical total")
                check(int(j.get("warn", 0)) == sum(1 for x in items if x.get("sev") == "warn"),
                      "attention warn total")
            rank = {"critical": 0, "warn": 1, "info": 2}
            check(all(rank.get(a.get("sev"), 9) <= rank.get(b.get("sev"), 9) for a, b in zip(items, items[1:])),
                  "attention ranked order")
            for it in items:
                check(it.get("sev") in rank and bool(it.get("kind")) and bool(it.get("code"))
                      and "target" in it and "detail" in it and isinstance(it.get("ref"), int),
                      "attention item shape: %s" % it)

            # The shell renders attention instead of repeated status strips.
            st, rj = cl.req("GET", "/")
            idx = rj.get("raw", "") if isinstance(rj, dict) else ""
            check(st == 200 and 'id="sys_attention"' in idx and 'id="sys_stats"' not in idx
                  and 'id="ms_attn"' in idx and 'id="muteBtn"' in idx, "console shell attention markup")
            st, rj = cl.req("GET", "/assets/js/multisys.js")
            mjs = rj.get("raw", "") if isinstance(rj, dict) else ""
            check(st == 200 and "/api/ops/attention" in mjs and "renderAttentionPanel" in mjs,
                  "console shell attention code")
            st, rj = cl.req("GET", "/assets/js/main.js")
            ljs = rj.get("raw", "") if isinstance(rj, dict) else ""
            check(st == 200 and "sys_strip" not in ljs and "sys_fed_stats" not in ljs,
                  "console legacy strips removed")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except Exception:
                proc.kill()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if FAILS:
        sys.stderr.write("%d console extension check(s) failed\n" % FAILS)
        return 1
    print("console extension checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
