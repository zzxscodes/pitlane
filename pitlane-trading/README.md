# pitlane-trading

Self-contained paper/live trading console on the pitlane kernel: MD → strategy → real IOC → TD accept, with local/gate/roundtrip T2T.

It is the runnable program of the pitlane tree and also an independent CMake project. It builds as a subdirectory of pitlane, or on its own against a pitlane source tree or the upstream repository.

## Console

Every panel reads the same rings, books, and strategy slots the C++ calls use; manual tickets and strategy orders share one `Rms` → `Oms` → `Pms` chain. Frames from a paper run with a pair-spread instance, three factor instances, a finished research grid, a finished backtest, and a loaded block tape:

| Strategies | Research |
| --- | --- |
| ![Strategies tab](../doc/images/console-strategies-en.jpg) | ![Research tab](../doc/images/console-research-en.jpg) |
| ![Backtest tab](../doc/images/console-backtest-en.jpg) | ![Data tab](../doc/images/console-data-en.jpg) |
| ![Ops tab](../doc/images/console-ops-en.jpg) | ![Trade tab](../doc/images/console-trade-en.jpg) |
| ![Products tab](../doc/images/console-product-en.jpg) | ![Credit tab](../doc/images/console-credit-en.jpg) |

## Trade, algorithm, portfolio, and credit panels

The Trade tab carries the direct IOC ticket, depth, quote board, fill-progress blotter, and cancel-all. The ticket's search box queries the counter catalog (`GET /api/instruments/search`), so typing `au`, `ag 2612`, or a contract name lists candidate instruments with their exchange, product class, tick, and multiplier. The catalog is fetched once by the trading gateway with `ReqQryInstrument` after its book reconcile and shared with the engine process. A candidate that is not subscribed yet stays selectable: picking it calls `POST /api/instruments/subscribe`, the market-data process assigns the next name, subscribes it, and publishes the seat; the console then shows its quote and depth. Subscription capacity is bounded by the feed's 1024-name table, and upstream decides how much of it to use. Paper mode has no counter, so the search falls back to the configured names. The Algorithm tab carries the target-position basket and one TWAP/VWAP ticket plus two execution tickets. The VWAP ticket takes a compact positive volume curve (up to 16 segments) and a sparse threshold; the server expands the cumulative schedule once at open, so each cut is a point lookup instead of a per-cut division. Parents whose per-minute quantity is below one fifth of the lot are folded into a few wider windows instead of many fragments. The Portfolio tab carries pair orders, packages, and file import:

- **Basket netting** folds the rows below it with `order/netting.hpp`. The scope is account and counter, one account across counters, or the name across accounts; the net is rounded down to the lot and the remainder stays in the report instead of reaching the venue. Preview shows gross, net, offset quantity, and lot residual; send posts one IOC per net leg.
- **Unlock position** takes the sellable long and coverable short on one name and uses `order/unlock.hpp` to pair them down to the smaller side. One click sends one sell and one buy-back at the same quantity; repeat with the remaining quantities to finish the release. A clip caps each leg, and a lot remainder is reported.
- **Paired order** sends leg A then leg B in one action. `fx_ppm` converts leg B into leg A's currency for the spread preview only; CTP futures settle in one currency, so no conversion is applied to the wire price.
- **File orders** reads a CSV, TSV, or JSON file or pasted text and previews the parse before sending. A row is name, side, quantity, and price; the price is in yuan and scaled to `px` on the wire, `px_1e6` is taken as is in JSON, and a header line is skipped. Send posts one direct IOC per row through `POST /api/order`, counting the rows that the gate accepted.
- **Products workspace** is one tab with a class selector (futures, stocks, HK, options, ETF, bonds, US). It filters quotes, positions, and orders by instrument class, reuses the direct ticket and risk gate, and draws a depth chart beside the book.
- **Credit** reads per-account credit terms and submits the securities-credit business axis (biz 1–6) through `POST /api/order`.

The endpoints are `POST /api/netting`, `POST /api/unlock`, `POST /api/pair/order`, and `POST /api/order` for file rows; each takes the session account unless a row names its own. Environment switching is already the login mode (`paper` or `live`). Target baskets re-emit the unfilled gap every cycle, so no separate replenish counter is needed. Short-securities quota enquiry is a broker equity API with no CTP counterpart; the credit tab shows `credit.conf` terms instead.

## Layout

```
pitlane-trading/
  CMakeLists.txt           # standalone project, also included by the pitlane tree
  main.cpp                 # entry point: flags, live loop, multi-process supervisor
  app/cli.hpp/.cpp         # command-line options and usage text
  app/pipeline.hpp/.cpp    # paper/backtest/research/export commands, shared helpers
  ops.hpp                  # ops console public interface (pimpl)
  ops/ops_impl.hpp         # console implementation: commands, status, risk, HTTP
  ops/sim_ops.cpp          # compiled pimpl wrapper
  mp_share.hpp             # shared market/heartbeat/cursor block + desk open
  mp_roles.hpp             # umbrella include for the role headers
  roles/                   # common / md / collector / td / strat / engine role loops
  mp_supervisor.hpp        # fork+exec, restart policy, clean shutdown
  adapters/adapter.hpp     # adapter selection + conf location
  adapters/ctp/            # CTP gateway on MdEngine and TdClient
  adapters/ctp/config.hpp  # CTP-only settings (account, fronts, auth)
  adapters/market_view.hpp # venue-neutral market board for the console
  third_party/ctp/         # vendored official CTP API (_se headers + Linux libs)
  conf/paper.conf          # center loop, no broker
  conf/live.conf.example   # venue-neutral live conf (adapter = ctp)
  conf/live.conf           # local live conf (gitignored)
  conf/adapters/ctp.conf.example
  conf/adapters/ctp.conf   # local CTP secrets (gitignored)
  run/                     # flow_*, desk.bin, mp_share.bin, wire*.log (gitignored)
  client/                  # web console: index.html, assets/app.css, assets/js/main.js
  README.md
```

The console page lives at `client/index.html` beside the program, with its
stylesheet at `client/assets/app.css` and its ES-module script at
`client/assets/js/main.js`. The build records the `client` path and the program
also probes `client`, `../pitlane-trading/client`, `../client`, and `web` at
runtime, so `--web-root` is only needed for a relocated page. The built-in HTTP
server serves `/assets/...` from that directory alongside the in-memory
`index.html`.

Account, engines, and `WireLog` are pitlane framework types. `Account` is
venue-neutral: instruments and runtime paths only. `adapters/` holds the venue
gateways; each subdirectory subclasses the library, talks to one counter, and
owns its configuration. `adapters/ctp/` is the built-in one: the system conf
writes `adapter = ctp`, and the CTP keys (broker, investor, password, app id,
auth code, fronts) load from `conf/adapters/ctp.conf` next to it. Another venue
is a sibling directory with its own `config.hpp`, a name in `kAdapterNames`, and
`adapter = <name>` in the conf; `adapter_conf = FILE` overrides the default
`<conf dir>/adapters/<name>.conf`. The host only reads `adapter` and
`adapter_conf` and never parses adapter-private keys. `mode = paper` runs the
trading center (`Center` + `TapeMd` + `PaperVenue`) with no broker.
`mode = live` uses the same desk with the selected gateway. Progress is written
to `run/wire.log`.

```bash
../build/pitlane_trading conf/paper.conf
```

`pitlane_trading_bench` times that paper center without a broker library. It also checks the scale, lap, and histogram helpers, and times one call inside the ring, the order gate, and the paper venue. `ctest` runs it as `trading_bench` when the tests are enabled.

```bash
cmake --build build -j --target pitlane_trading_bench
./build/pitlane_trading_bench
```

## Build

The CTP `_se` headers and Linux shared objects live under `third_party/ctp`
(package `v6.7.13_20260225`). Point `PITLANE_TRADING_CTP_API_ROOT` at another
unpacked `_se` package to override.
From the pitlane root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j --target pitlane_trading
```

Build it as its own project instead. A sibling pitlane source tree is used
automatically when `../include/pitlane/pitlane.hpp` exists; otherwise pass
`-DPITLANE_SOURCE_DIR=/path/to/pitlane`, or let CMake fetch
`https://github.com/zzxscodes/pitlane` (`-DPITLANE_FETCH_TAG=<branch|tag>`):

```bash
cmake -S pitlane-trading -B build-trading
cmake --build build-trading -j
```

A standalone configure builds the library only: its tests, shared library, and
C ABI are off. Turn the console's own checks on with
`-DPITLANE_TRADING_BUILD_TESTS=ON` and run `ctest --test-dir build-trading`.

## Run

```bash
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # edit password
../build/pitlane_trading --full conf/live.conf
```

Optional: `PITLANE_CTP_PASSWORD` / `PITLANE_CTP_INVESTOR` (or the `SIMNOW_*`
aliases) override the adapter conf, and `PITLANE_WORK_DIR` overrides `work_dir`.

Runtime files only under `./run` (or `work_dir` in conf).

## Multi-process live host

`--mp` runs three processes over one desk instead of one process running every
role:

```
md     CTP market data -> desk quotes, shared market board
strat  desk quotes -> strategy -> desk intents          (optional, one per seat)
engine desk intents -> risk/OMS/PMS/RMS -> desk orders; web console
td     desk orders -> CTP trader -> desk reports and ledger
```

The strategy is a first-class process boundary. With `strategy = remote` in the
account conf, the engine stops opening parents on its own signals and drains the
per-seat `seat_intents` lanes instead; every intent, whether from the C++ `strat`
role or a Python process through the C ABI, still runs through the same pre-trade
risk and OMS as a manual ticket before it reaches `orders`. `strategy_seats = N`
(set 1..8) runs N strategy processes on the engine host: each seat writes only
its own intent lane, so seats never contend, while quotes and execution reports
are published once on the broadcast `quote_lites` / `strat_reports` mirrors and
every seat reads them with its own cursor. A slow or dead seat therefore cannot
stall the engine or another seat. With the default `strategy = local` the engine
keeps its historical in-process factor strategy.

The supervisor formats the desk and the shared block once, forks one process per
role with `--role md|engine|td|strat`, and stops them together on `SIGINT`/`SIGTERM`.
When the strategy is remote it forks `strategy_seats` strat children, each as
`--role strat --seat <i>`. The desk layout version changed for the seat lanes, so
an existing `desk.bin` needs one `--reset-desk` start after upgrading.
A role can also be run by an external supervisor:

```bash
cd pitlane-trading

# Whole host. --restart relaunches a role that exits; without it one exit stops all.
../build/pitlane_trading --mp --restart --web 8080 conf/live.conf

# One role (normally started by the supervisor above).
../build/pitlane_trading --role md conf/live.conf
../build/pitlane_trading --role strat conf/live.conf
../build/pitlane_trading --role engine --web 8080 conf/live.conf
../build/pitlane_trading --role td conf/live.conf
```

`strat` runs a small built-in momentum demo over the first configured
instrument; set `strategy_src = manual` when an operator drives that process by
hand. A Python strategy attaches the same desk and uses `pitlane.Desk` /
`pitlane.desk_run` instead of `--role strat`:

```python
import pitlane

class Dip(pitlane.DeskStrategy):
    def on_quote(self, q):
        if q.bid_px and q.ask_px:
            self.ctx.insert(1, 1, (q.bid_px + q.ask_px) // 2, 1)

with pitlane.Desk.open("run/desk.bin") as desk:
    pitlane.desk_run(Dip(desk), desk)
```

### Paper multi-process and multiple strategy seats

A paper account can drive the same role split with no broker. Set `mode = paper`
and `adapter = paper` (or `tape` for the market-data role), `strategy = remote`,
and `strategy_seats = N`. Every strategy seat is one process with its own intent
lane; `--seat i` picks the seat and the engine drains all N lanes. Run one host
with:

```bash
../build/pitlane_trading --role engine --reset-desk --web 8080 conf/paper_role.conf
../build/pitlane_trading --role md conf/paper_role.conf
../build/pitlane_trading --role td conf/paper_role.conf
../build/pitlane_trading --role strat --seat 0 conf/paper_role.conf
../build/pitlane_trading --role strat --seat 1 conf/paper_role.conf
```

A Python client can take another seat instead of a `strat` process:

```python
with pitlane.Desk.open("run/desk.bin", seat=2) as desk:
    desk.insert(1, 1, ask_px + 8, 1, acct=1, style=pitlane.STYLE_IMMEDIATE)
```

Across machines, run `pitlane_consensus` on every host with the same peers and
one account conf per host's work dir. The engine host also runs the strategies
(`local_roles = engine strat`, `order_in`, `report_out`, `quote_in`), the trading
host runs `td` (`order_out`, `report_in`, `quote_in`), and the feed host runs `md`
(`quote_out`). Quotes bypass the log and reach both the engine and a paper
gateway directly; orders and reports cross the replicated log. A co-located paper
gateway uses its own quote reader bit, so it and the engine both see every tick.

Logs are per seat (`wire-strat0.log`, `wire-strat1.log`, ...), and the desk layout
version changed for the seat lanes, so an existing `desk.bin` needs one
`--reset-desk` start after upgrading.

The desk is never unlinked at startup. An existing desk is reused; `--reset-desk`
blanks it and is the only operation that should run while no role is attached.
The shared block (`run/mp_share.bin`) carries the market board, the md latency
ledger, role heartbeats, and the gateway cursor. The trading gateway persists its
approved-order cursor there, so a restart neither resends a sent order nor leaves
the engine blocked on an unacked slot. Each engine start reserves a fresh
tag-serial block, so restart tags cannot collide with the ones the previous
process minted.

The web console stays in the engine process because it inspects the same
OMS/PMS/RMS book; the HTTP server runs on its own thread, so a slow client never
touches the trading loop. In the multi-process host `/api/depth` and the market
panel read the shared board, and the ledger arrives from the trading gateway over
the desk rings. Logs are per role (`run/wire-md.log`, `wire-engine.log`,
`wire-td.log`, `wire-strat<i>.log`) because processes must not interleave one file.

The gateway writes `run/orders.idx` before every send: a fixed table that maps a
local tag to the counter handle (front, session, order ref, exchange system id)
and records the quantity already booked. After login and settlement confirm it
streams the trading day's order and trade queries: every row is matched against
the index as it arrives, so a day with thousands of orders or fills needs no
fixed staging buffer and cannot drop a working row that falls past a page. It
adopts the rows that still work, finishes local rows the counter already closed,
and prices any fill the previous gateway never delivered. Working orders that
carry no local tag are reported and, only when `recover_cancel_orphans` is set
for an account this process alone trades, withdrawn. New orders stay blocked
until the reconcile finishes; a gateway that cannot open the index refuses them
instead of trading blind. `recover_timeout_ms` bounds each attempt; a failed attempt backs off and retries
on its own, escalating loudly after several failures while new orders stay
blocked. Orphans left in place are escalated to a critical alarm; setting
`recover_orphan_grace_ms` withdraws them once that window passes instead.

A restarted engine releases its backlog, waits for the gateway's reconcile stamp
and a position snapshot, then adopts the working rows into OMS/EMS and books the
fill gap the counter reported. The position snapshot is the authority and adopted
orders carry their counter filled quantity without a second PMS apply, so a full
restart cannot double count. A gateway-only restart bumps a shared epoch; an
engine that keeps running sees it, re-holds new parents, and reconciles against
the durable rows instead of trading on a stale book. That pass also closes a
child the counter ended while the gateway was away. The hold lifts only after
adoption and, when a console drives the same process, after the ledger position
snapshot is seeded. A failed reconcile leaves the strategy held and is visible in
the log and the shared recovery counters, and orphan working orders raise a
console alarm. `acct` in `conf/adapters/ctp.conf` names the local account the
gateway, the engine, and the console book against when a deployment runs one
counter account per process.

Per-order T2T and the tail histogram stay on the single-process paths
(`--full`, `--serve`, `--bench-hot`): the roles do not share TSC samples, so the
gateway reports carry counters and fills but not a cross-process latency stamp.

## Full-flow validation

`--full`, `--serve`, and `--backtest` run one instance of every core pitlane path
in a single process:

```
tape quotes -> FactorPipeline (Momentum / OFI / ZScore) -> signal
  -> RMS pre-trade check -> EMS parent slice -> SOR venue choice
  -> OMS state machine -> PaperVenue (paper), MatchingKernel (backtest), or real CTP IOC (live)
  -> PMS position/PnL -> WAL append + recover -> snapshot publish -> tail latency
```

Only the first subscribed instrument is used as the factor series; other
instruments still connect and receive quotes.

Three stages of the same code path:

```bash
cd pitlane-trading

# 1. Strategy development / backtest: replay a recorded tape, no broker.
#    The tape is replayed to the end so every parent gets a chance to complete.
../build/pitlane_trading --backtest --tape tape.csv conf/paper.conf
```

`--backtest` drives `MatchingKernel` through `KernelLane`: each quote seeds the
top of book as synthetic Day orders, and kernel fills are published as desk
reports. `--full` paper mode keeps using `PaperVenue`.

```bash

# 2. Paper trading: same desk, synthetic tape, stops as soon as the flow passes.
../build/pitlane_trading --full conf/paper.conf

# 3. Live: real SimNow market data and orders.
../build/pitlane_trading --full conf/live.conf

# 4. Live console: stay resident for manual and algo orders (until stopped).
../build/pitlane_trading --serve --web 8080 conf/live.conf
```

A live conf must be run with `--full` or `--serve`; plain `--live` is refused so
that production orders cannot fall through to the unfiltered measurement path.
`--bench-hot` is the latency harness: it inserts directly on the MD thread,
never starts the web console, and is not a trading mode.

The `cash` field in the account conf is the pre-trade cash gate, in the same
`px*qty` units as the RMS notional. Once the counter ledger has replied, the
gate uses the counter's `Available` instead, converted through the contract
multiplier and the initial-margin rate from `instruments.conf`; the configured
value is only the fallback before that first reply. A snapshot older than 30
seconds fails closed. Instruments without a margin rate fall back to full
notional. Closing orders skip the gross long/short caps, so a hedged account can
always reduce risk; opening orders still face them. The `accounts.conf` cash
figure is the console ledger's currency balance and is not used by this gate.
Buy orders reserve their notional while live; the reservation is released when
the order reaches a terminal report, and the filled part is charged to cash. The
strategy also trips a 30-second cooldown after 20 consecutive rejections; manual
tickets keep working and the trip raises a `reject` / `critical` alarm. Each
console strategy instance carries the same breaker independently.

### Counter catalog and subscriptions

The trading gateway queries `ReqQryInstrument` once after its book reconcile and
publishes the catalog to the shared block, so the console and strategies can
search the whole counter universe (about 17k rows on SimNow) without a static
file. Selecting a search hit posts `/api/instruments/subscribe`; the feed
assigns the next seat, calls `SubscribeMarketData`, and publishes the name, so
the selected instrument has a quote before the ticket is sent. Unsubscribing
releases the seat, and the feed recycles the row after a two-second grace.
Subscriptions are capped by the feed's 1024 fixed seats.

The counter only pushes codes the feed subscribed. Whole-market screening needs
an external market-data source or a recorded tape; the catalog alone gives codes
and contract facts, not prices. `ctp.acct` in `conf/adapters/ctp.conf` must equal
the numeric id (file order + 1) of the live row in `accounts.conf`; startup
refuses to trade when the console is enabled and the id is not a funding
account.

### Research loop

`--record` taps the quote stream from either the CTP callback thread (live) or
the paper center, pushes it into a bounded ring (full = drop and count, never
block), and lets a writer thread flush CSV; `close()` fsyncs and renames
`FILE.tmp` onto `FILE`. All four stages share the tape format above:

```bash
cd pitlane-trading

# 1. Collect quotes only, no orders. Ctrl-C when done (live needs market hours).
../build/pitlane_trading --record run/tape.csv conf/live.conf

# 2. Research: clean the tape, sweep factor kind x window x horizon, write run/research.conf.
../build/pitlane_trading --research --tape run/tape.csv conf/paper.conf

# 3. Backtest the product: whole tape, many parents, PnL/cost/drawdown/Sharpe.
../build/pitlane_trading --backtest --tape run/tape.csv conf/paper.conf

# 4. Live: the same product drives the real IOC strategy.
../build/pitlane_trading --full conf/live.conf
```

`--record` also works with `--backtest` or `--full` to capture a paper session.
`--record-block FILE` writes a block tape (`.plt`) instead of the CSV quote
tape, one file per subscribed instrument, so the web Data tab can load a live
session with `GET /api/tape/meta` and `/rows`; with more than one instrument the
code is inserted before the extension (`run/live.plt` becomes
`run/live-au2612.plt` and `run/live-ag2612.plt`).
`--study FILE` overrides the default `<work_dir>/research.conf`, and `--out FILE`
overrides the research output path. Without a product the strategy keeps the
built-in Momentum(16) / 10 ppm default.

### Raw market-data collector

`--role collector` is an independent sampling process: it opens its own counter
session, subscribes the configured instruments, and writes every decoded depth
frame plus every reconstructed print to a binary tape. It does not open a desk
and publishes no quotes to the trading roles, so it can run beside a live host
or entirely on another machine. It attaches only the shared gateway block, and
only to publish its row and consume the console's start/stop command.

One process covers one counter. Run several on one host with different
`work_dir`/`collector_name`, or put each on its own host; they never contend.
Futures depth is the only feed decoded today.

```ini
# collect.conf (same account conf the live roles read)
adapter = ctp
adapter_conf = conf/adapters/ctp.conf
instruments = au2612,ag2612
work_dir = run/collector
collector_dir = data/md_raw   # optional, default <work_dir>/md_raw
collector_name = simnow       # optional, default the adapter name
collector_gateway = simnow    # optional row id in gateways.conf, default name
collector_flush_ms = 1000     # fdatasync interval, 10..60000
```

```bash
# Ctrl-C when done; live needs market hours.
../build/pitlane_trading --role collector conf/collect.conf

# A second counter on the same host.
../build/pitlane_trading --role collector conf/collect_shfe.conf
```

Files land under `<collector_dir>/<collector_name>/<trading_day>/` and rotate
automatically when the exchange trading day changes, so a night session that
crosses midnight produces two files. A file is written as `.plmd.tmp` with a
`PLMD` version header and a fixed 415-byte record; `close()` flushes,
`fdatasync`s and renames it to `.plmd`, so a reader never sees a partial file.
Each record is an `event` (raw prices, 5 levels, volume/turnover/open interest,
limits, exchange time), a `print` (reconstructed price/qty/aggressor), or an
`inst` mapping that is repeated per file. Records carry both wall-clock and
monotonic receive times, so replay does not depend on a later clock change. A
full ring drops frames and counts them (`dropped` in the exit summary) instead
of blocking the callback.

The collector is a first-class console gateway. Add a row to `gateways.conf`
with kind `collector`; its id must match `collector_gateway` (or
`collector_name`):

```ini
gateway = simnow collector ctp sim-live 0 live
```

The gateway table shows `kind=collector` and a live note such as
`ev=12345 pr=678 drop=0 210KB`. **Stop** terminates the collector process;
**Start** launches a new one, which rejoins the feed and continues the tape in
a new file. `--role collector-host` is the local agent that owns those
processes: it reads every `collector` row, spawns one child per row (with
`--gw-id` naming its gateway row and tape subdirectory), forwards `Start` to a
running child as a capture resume, and sends `SIGTERM` on `Stop`. It is itself
a supervised role, so a deployment can run it under systemd or start it with
`--mp`; when `gateways.conf` declares a collector row, `--mp` forks it
automatically. Several collectors on one host therefore need no extra setup:

```ini
# gateways.conf: two counters on this machine, the first boots with the host.
gateway = simnow collector ctp sim-live 1 live
gateway = shfe   collector ctp shfe-live 0 live
```

Run the host yourself for a standalone sampler:

```bash
../build/pitlane_trading --role collector-host --ops-conf run/ops.conf conf/live.conf
```

Cross-host control uses the same path: the consensus daemon relays the
collector row and the operator command, so the console on the engine host
shows the remote tape counters and its Start/Stop reaches the collector host on
the other machine. A direct `--role collector` still works without a host; in
that mode Stop only pauses capture. The shared-block layout is version 10;
upgrade all roles together, because the first v10 process reformats the block.

### From raw tape to research, backtest, and live

`--md-export` is the offline bridge from `.plmd` to the v2 CSV tape that
`--research` and `--backtest` already read. It walks a collector directory,
splits one CSV per instrument, sorts by the monotonic receive clock so night
sessions keep their real order, and derives `last_qty` from the volume delta.
Rows without a valid top-of-book are skipped.

```bash
# 1. collect (console or standalone), then export one CSV per instrument.
../build/pitlane_trading --md-export data/md_raw --out data/csv

# 2. research on one instrument, then backtest the same product.
../build/pitlane_trading --research --tape data/csv/au2612.csv --out run/research.conf conf/live.conf
../build/pitlane_trading --backtest --tape data/csv/au2612.csv --study run/research.conf conf/live.conf

# 3. live uses the identical research.conf and strategy path.
../build/pitlane_trading --full --study run/research.conf conf/live.conf
```

`--md-export` accepts a single `.plmd` file as well as the collector tree. When
the input has one instrument, `--out` may be a file path; with several, it must
be a directory. Alongside each `<code>.csv` it writes `<code>.prints.csv`
(`exch_us,px,qty,aggressor,volume,turnover,seq`) with every reconstructed
print, sorted on the same receive clock, so microstructure work sees each
trade while research and backtest keep reading the snapshot tape. The console
API exposes the same step as `POST /api/md-export` with
`{"src":"...","out":"..."}` and returns `rows`, `prints`, `files`, and
`instruments`; the existing `/api/research` and `/api/backtest` accept the
resulting CSV through `"tape":"..."`, so the whole chain can be driven from the
console (Data tab) without the shell. The console web UI and all other roles
keep running while the export is done in a separate process.

Futures night sessions need no restart. Live bars, strategies, and the console
use the wall-clock `local_us`, so they cross 00:00 unchanged. A block tape
joins `exch_us` across midnight on a continuous session clock, and the CSV
readers do the same, so research and backtests keep the rows after 00:00. When
the CTP front stays connected across the trading-day switch, the trader
confirms the settlement notice again in the 20:00 and 08:00 pre-open windows,
and also after a settlement-not-confirmed rejection (`90`).

The grid prints IC, rank IC, hit rate, and top/bottom quintile means.
`research.conf` stores `factor_kind`, `factor_window`, `factor_sign` (the side
with positive rank IC; `-1` trades the inverse), `signal_ppm` (75th percentile
of |factor|), `horizon_bars`, and the evaluation numbers. Backtest and live log
`study kind=.. window=.. sign=.. signal_ppm=..` so runs are identifiable, and
the summary adds:

- `perf` — equity start/end/peak/min, max drawdown in ticks and ppm, per-sample Sharpe.
- `cost` — turnover, fees, lost parents, zero fills, failed sends, RMS rejects.
- `study` — the resolved factor and threshold.

For `--backtest`, 64 extra seconds run after the last row so the final parent
finishes its slices and fills.

`--backtest` without `--tape` falls back to the built-in synthetic tape. The
CSV tape has one quote per row, header optional, no spaces required:

```
exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase
1710000000000000,1,999950,1000050,1000000,5,5,0,0
```

Prices are integer ticks as used by `pitlane::Quote` (`px_x10000`). `exch_us`
and `local_us` are both set to the timestamp column. The first seven columns
are the v1 tape; `last_qty` and `phase` are optional v2 columns. `phase` is
`0` continuous, `1` call auction, `2` halted, `3` closed; omitting it keeps
the historical continuous behaviour. When a product goes from `1` to `0`,
`KernelLane` calls `MatchingKernel::uncross` and publishes the auction fills.
Lines that do not parse as at least seven integers are skipped; `#` starts a
comment. `--name N` keeps only the rows of product `N` while loading a CSV
tape.

Paper matching timing comes from the `[venue]` section of the conf
(`go_us0`, `pull_us0`, `tape_first`); `conf_load` fills `VenueCfg` and both
`run_paper` and `run_sim_flow` use it.

### Level-2 data

`pitlane::DepthSnapshot` carries up to five levels per side plus `MarketPhase`.
A source adapter fills it and pushes it into `pitlane::DepthFeed` (a fixed-size
SPSC queue); `Center` drains the queue into `KernelLane` for backtests or into
`PaperVenue::set_levels` for paper mode. `KernelLane` turns each level into a
synthetic Day order, so matching, queue position and auction `uncross` all see
the depth. When no depth source is configured the one-level quote path is used
unchanged.

The web console already calls `/api/depth` and renders multi-level books; a
Level-2 source only needs to feed the depth view behind that endpoint. The CSV
tape remains one-level; add depth rows only when a source actually provides
them.

### Web console

`--web PORT` starts the hub console for the `--full`, `--serve`, and `--backtest`
stages. Unlike `--full`, `--serve` never places a strategy order and never exits
on its own: it keeps the live session, the ledger, and the web console up until
`SIGINT`, `SIGTERM`, or the halt control.
It loads `run/ops.conf` (port, bind address, document root, policy limits),
`run/users.conf` (accounts created on first start as `admin` / `pitlane`),
`run/gateways.conf` (the market-data and trading gateways the console may start
and stop), `run/accounts.conf` (funding accounts and their mode), and
`run/instruments.conf` (product class, multiplier, margin, fees, and gateway).
The first `--web PORT` wins over `port` in the conf file.

```bash
cd pitlane-trading
../build/pitlane_trading --full --web 8080 --ops-conf run/ops.conf conf/paper.conf
```

Open `http://127.0.0.1:8080/` and log in. The login form also picks the mode:

| Market | Trade |
| --- | --- |
| ![Market tab](../doc/images/console-market-en.jpg) | ![Trade tab](../doc/images/console-trade-en.jpg) |
| ![Risk tab](../doc/images/console-risk-en.jpg) | ![Clearing tab](../doc/images/console-clear-en.jpg) |

- `test` — the `tape`/`paper` gateways and the accounts tagged `test`. This is
  what `pitlane-trading` runs.
- `live` — the `ctp` gateways and the accounts tagged `live`. A `ctp` gateway
  only becomes startable when the broker hooks are linked in.

The mode is fixed for the session. The header shows a 测试/实盘 badge, and
`/api/gateways`, `/api/accounts`, `/api/status`, `/api/alarms`, and
`/api/clearing` return only that mode. Naming a gateway or funding account from
the other mode answers `409`, so one console cannot move live money from a test
login.

Tabs appear by role: viewer sees market, risk, and ops; trader adds tickets;
risk adds controls, alarms, and clearing; ops adds gateway start/stop; admin
adds accounts. Every `/api/*` call except `login` and `health` needs a bearer
token, so remote readers use `--web-bind 0.0.0.0` only on a trusted network.
A ticket price of `0` takes the opposite side of that product's latest tick; a
product the hub has no tape for answers `rejected: no quote for name N` instead
of pretending to fill.

`run/accounts.conf` is `account = <id> <display> <class> <ccy> <cash> <test|live>`
where cash is in 1e-6 currency units, and `run/gateways.conf` is
`gateway = <id> <md|td> <adapter> <acct> <auto> [test|live] [conf=<adapter.conf>]`.
A trading row may carry its own `conf=` so one host can run several counters
with different broker sessions; one counter may serve several funding accounts,
and a ticket routes by the selected account. The same console and routing apply
when the roles run on separate machines with `--cluster`; the console overlays
the gateway state each host reports.
`run/instruments.conf` is
`instrument = <name> <class> <ccy> <tick> <mult> <margin_ppm> <fee_ppm> [min_fee=N] [stamp_ppm=N] [short=1] [gw=<id>] [close_fee_ppm=N] [close_today_fee_ppm=N] [fx_ppm=N]`,
with `min_fee` in whole currency units. `close_fee_ppm` overrides the commission
on a close (close-yesterday), `close_today_fee_ppm` overrides it further on a
same-day close (`-1` falls back), and `fx_ppm` is the rate from the product
currency into the account's base currency (`0` uses 1:1 and flags `fx_missing`).
The example ships 8 products across
A-share, HK, futures, options, US, ETF, and bond so the market tab can be
grouped by class. Product 1 is a future (`short=1`) because the paper strategy
sells it; a product without `short=1` cannot sell past its net long, and `Rms`
says so in the ticket ack.

Two thresholds act rather than just notify:

- A rejected ticket is refused before it reaches the venue. The reason comes
  back in `msg` (`rejected: qty 11 > max 10`) and the page toasts it; the same
  reason lands in `/api/alarms` with kind `reject`.
- `max_jump_ppm` in `run/ops.conf` drives the market safety ladder. A move of
  two thirds of the threshold warns. At the threshold the hub cancels every
  order of that product on every gateway, stops that product's trading gateway,
  writes an audit record, and raises a `jump` / `critical` alarm. A stale quote
  past `stale_tick_us` follows the same ladder. Paper replays are exempt.

The risk tab also exposes the live `Rms`: `GET /api/risk/limits` reads the
current `max_order_qty`, `max_order_notional`, position, daily notional,
orders/s, live orders, price band, tick, and lot limits with the `halted` and
`precheck` flags, and `POST /api/risk/limits` overrides the fields it is given.
An accepted update is written to `run/risk.limits` and loaded at startup, so a
restart cannot silently restore the compiled defaults; delete that file to do
so deliberately. Manual tickets and strategy children share these limits. Orders
published straight onto the desk ring are treated as trusted producers and skip
`Rms`, which is the deliberate layering boundary.

The clearing tab reads `/api/clearing`: cash in, deposits and withdrawals, income
and expense, subscriptions and redemptions, cash balance, realised and
realised-at-settle, unrealised on both bases, commission and stamp duty, margin,
market value, equity, settle equity, available, today and total PnL, shares, unit
NAV / cumulative NAV / peak / drawdown, trade count, turnover, and a per-product
reconciliation against `Pms`, all in whole currency units. Each row splits
long/short into today and yesterday. The page also shows the last four settled
days, the last eight cash movements, and the fee split (management, custody,
sales, financing interest). `GET /api/clearing/history?days=N` returns up to 32
day records and `GET /api/clearing/period` folds the ring into today, seven-day,
thirty-day, and year-to-date PnL. The blotter table comes from
`/api/clearing/trades?acct=1`, and the snapshot button writes
`run/clear-YYYYMMDD-<mode>.csv` (TOTAL plus per-product rows, 29 columns, the
last four being cumulative NAV, income, expense, and net flow). The 日终结算
button hits `/api/clearing?settle=1`, which marks open lots to the settlement
price, writes the same file, and rolls the day counters; cumulative fields stay.
The cash form posts `{acct,action,amount,ccy}` to `/api/clearing/cash`, which the
trading thread applies on its next beat.

Corporate actions, fee accruals, share movements, and statement reconciliation
use their own forms and endpoints: `POST /api/clearing/corp` (cash dividend with
withholding tax, stock dividend, split/merge, idempotent by `event_id`),
`/api/clearing/expense` (`mgmt`, `custody`, `sales`, `other`, `interest`; a
negative amount reverses), `/api/clearing/shares` (`subscribe` or `redeem` at
the pre-movement unit NAV), and `/api/clearing/reconcile` (`statement_a`,
optional `statement_b`, `qty_tol`, `money_tol`; writes
`recon-YYYYMMDD-HHMMSS-<mode>.csv`). All four need clearing permission and queue
onto the trading thread where needed. The Ops tab reads `/api/host/health` for the
host sample, limits, level, trip bits, and heartbeat age; CPU, memory, disk, and
fds warn at 80% of their limits and escalate to critical at 100%, and a heartbeat
older than two seconds trips its own bit. In the paper replay reconciliation is
zero because `Rms` and clearing use the same short rule as the strategy.

```bash
TOKEN=$(curl -s -X POST -d '{"user":"admin","password":"pitlane","mode":"test"}' \
  http://127.0.0.1:8080/api/login | sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p')
curl -s -H "Authorization: Bearer $TOKEN" http://127.0.0.1:8080/api/accounts
curl -s -H "Authorization: Bearer $TOKEN" -X POST -d '{"name":1,"side":1,"qty":999}' \
  http://127.0.0.1:8080/api/order          # -> code 3 with the policy reason
curl -s -H "Authorization: Bearer $TOKEN" 'http://127.0.0.1:8080/api/alarms?since=0'
curl -s -H "Authorization: Bearer $TOKEN" 'http://127.0.0.1:8080/api/clearing?run=1'
curl -s -H "Authorization: Bearer $TOKEN" 'http://127.0.0.1:8080/api/clearing/trades?acct=1&since=0'
curl -s -H "Authorization: Bearer $TOKEN" -X POST \
  -d '{"acct":1,"action":"deposit","amount":10000,"ccy":"CNY"}' \
  http://127.0.0.1:8080/api/clearing/cash
curl -s -H "Authorization: Bearer $TOKEN" 'http://127.0.0.1:8080/api/clearing?settle=1'
```

A run is `PASS` when at least one parent completes, at least one child fills,
the WAL replay count matches what was appended, the snapshot latest sequence
matches the published sequence, and both OMS and PMS hold rows. The summary
prints OMS/EMS/PMS counters, factor values and evaluation, WAL/snapshot state,
and quote/report tail percentiles.

Files created under `run/`:

- `flow.wal` — framed append log of parent marks, intents, acks, and fills.
- `flow.snap` — cross-process read-only snapshot ring of flow state.
- `wire.log` — same progress log as the T2T mode.

Live failures are reported with the CTP error id in `run/wire.log`. Common
cases: expired password (`141`), wrong password (`3`), missing authentication,
contract not trading in this session, or settlement not confirmed (`90`).

SimNow expires passwords periodically. When the trader front returns `141`,
set `new_password` in `conf/adapters/ctp.conf` (at least 10 characters and 3
character types). The gateway answers with `ReqUserPasswordUpdate`, then logs
in again with the new password. Once that succeeds, replace `password` with the
new value and remove `new_password`; the account password really changes, so
update any other tool that uses the same account.

The instrument list must contain contracts that are still listed on the
trading day reported by the front (e.g. `au2612,ag2612` in late 2026); expired
contracts subscribe successfully but never tick.

