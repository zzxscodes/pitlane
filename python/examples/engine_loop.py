"""Engine-side adapter for the Python strategy bridge.

A C++ engine normally owns the rings: its market-data thread posts quotes,
its trading loop drains commands, and the strategy thread only touches Python.
This file shows the same contract in one process so the integration can be run
and tested without a counter: post a quote, pump the strategy, drain the
resulting order, then acknowledge it.

    python3 python/examples/engine_loop.py
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import pitlane  # noqa: E402


class Dip(pitlane.Strategy):
    name = "dip"
    name_id = 7

    def on_quote(self, q):
        # px is the last trade, a the best ask, b the best bid, all in 1e-4.
        if q.px and q.a and q.px < q.a:
            self.ctx.insert(self.name_id, 1, q.a, 1, id=1001)


def main():
    with pitlane.Bridge(event_cap=64, cmd_cap=16) as bridge:
        strategy = Dip(bridge)
        strategy.on_start()

        # Engine side: a market-data thread would post every depth tick here.
        bridge.post(pitlane.QUOTE, name=7, px=10000, a=10001, b=9999, qty=5, stamp_us=pitlane.now_us())
        pitlane.pump(strategy, bridge)

        # Engine side: the trading loop drains commands and forwards them to
        # the OMS. The strategy never waits on this side.
        cmd = bridge.take_cmd()
        while cmd is not None:
            print("engine got kind=%d id=%d name=%d side=%d px=%d qty=%d"
                  % (cmd.kind, cmd.id, cmd.name, cmd.side, cmd.px, cmd.qty))
            bridge.post(pitlane.ORDER, id=cmd.id, name=cmd.name, px=cmd.px, qty=cmd.qty,
                        side=cmd.side, status=1, stamp_us=pitlane.now_us())
            cmd = bridge.take_cmd()

        pitlane.pump(strategy, bridge)
        strategy.on_stop()
        print("events_lost=%d cmds_lost=%d" % (bridge.events_lost, bridge.cmds_lost))


if __name__ == "__main__":
    main()
