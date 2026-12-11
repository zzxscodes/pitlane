#!/usr/bin/env python3
"""Independent Python strategy process attached to the shared pitlane desk.

The host process owns the desk and the gateway children. This process owns one
strategy seat: it reads the broadcast quote/report mirrors through the C ABI and
writes intents into that seat's lane, so it never shares a ring with another
strategy process. The engine applies the same RMS/OMS path to its intents as to
manual tickets.

Example (observe one instrument; use --order to send one IOC buy on its first quote)::

    PITLANE_CAPI_LIB=../build/libpitlane_c.so \
        python3 python/examples/desk_strategy.py \
        --desk pitlane-trading/run/multi/work/desk.bin --seat 1 --name 1 --order
"""

from __future__ import annotations

import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

import pitlane  # noqa: E402


class DeskProcess(pitlane.DeskStrategy):
    def __init__(self, desk, args):
        super().__init__(desk, acct=args.acct, src=args.src)
        self.args = args
        self.sent = False
        self.quotes = 0
        self.reports = 0

    def on_quote(self, quote):
        if quote.name != self.args.name:
            return
        self.quotes += 1
        if self.quotes == 1 or self.quotes % max(1, self.args.every) == 0:
            print(
                "quote name=%d bid=%d ask=%d last=%d qty=%d/%d"
                % (quote.name, quote.bid_px, quote.ask_px, quote.last_px, quote.bid_qty, quote.ask_qty),
                flush=True,
            )
        if not self.args.order or self.sent:
            return
        if self.args.side == 1 and quote.ask_px > 0:
            px = quote.ask_px
        elif self.args.side == 2 and quote.bid_px > 0:
            px = quote.bid_px
        else:
            return
        ok = self.ctx.insert(
            self.args.name,
            self.args.side,
            px,
            self.args.qty,
            style=self.args.style,
            off=self.args.off,
        )
        self.sent = ok
        print(
            "insert name=%d side=%d px=%d qty=%d seat=%d accepted=%s"
            % (self.args.name, self.args.side, px, self.args.qty, self.args.seat, ok),
            flush=True,
        )

    def on_report(self, report):
        self.reports += 1
        print(
            "report tag=%d name=%d phase=%d px=%d qty=%d left=%d"
            % (report.tag, report.name, report.phase, report.px, report.qty, report.left),
            flush=True,
        )
        if self.args.exit_on_report and self.sent:
            # One terminal report proves the full path through the engine's RMS/OMS.
            if report.phase in (5, 6, 7):
                self.stop()


def main():
    ap = argparse.ArgumentParser(description="independent Python strategy on the shared desk")
    ap.add_argument("--desk", required=True, help="path to desk.bin")
    ap.add_argument("--seat", type=int, default=1, help="strategy seat lane (0..63)")
    ap.add_argument("--acct", type=int, default=1, help="numeric funding account id")
    ap.add_argument("--name", type=int, default=1, help="numeric instrument name")
    ap.add_argument("--qty", type=int, default=100)
    ap.add_argument("--side", type=int, default=1, choices=(1, 2))
    ap.add_argument("--style", type=int, default=3, help="1 day, 2 passive, 3 immediate, 4 all, 5 best-five")
    ap.add_argument("--off", type=int, default=0)
    ap.add_argument("--src", type=int, default=1, help="0 manual, 1 auto strategy")
    ap.add_argument("--order", action="store_true", help="send one IOC order on the first quote")
    ap.add_argument("--exit-on-report", action="store_true")
    ap.add_argument("--every", type=int, default=20, help="print every N quotes")
    ap.add_argument("--seconds", type=float, default=0.0, help="stop after N seconds; 0 runs forever")
    args = ap.parse_args()

    deadline = time.time() + args.seconds if args.seconds > 0 else 0.0
    with pitlane.Desk.open(args.desk, seat=args.seat) as desk:
        strat = DeskProcess(desk, args)
        if deadline:
            # A small timer wrapper keeps the example's stdlib-only interface.
            class Timed(DeskProcess):
                pass

            orig = strat.on_quote

            def timed_quote(q):
                orig(q)
                if time.time() >= deadline:
                    strat.stop()

            strat.on_quote = timed_quote  # type: ignore[method-assign]
        n = pitlane.desk_run(strat, desk)
        print("done handled=%d quotes=%d sent=%s" % (n, strat.quotes, strat.sent), flush=True)


if __name__ == "__main__":
    main()
