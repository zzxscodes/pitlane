# pitlane-trading

Self-contained paper/live trading console on the pitlane kernel: MD → strategy → real IOC → TD accept, with local/gate/roundtrip T2T.

It is the runnable program of the pitlane tree and also an independent CMake project. It builds as a subdirectory of pitlane, or on its own against a pitlane source tree or the upstream repository.

## Console

Every panel reads the same rings, books, and strategy slots the C++ calls use; manual tickets and strategy orders share one `Rms` → `Oms` → `Pms` chain. The console uses a multi-system shell: there is no global system dropdown, header system pills only show status, the Systems tab is a unified operations wall, and every other tab shows one unified view: merged cross-system data, trading actions routed by account/counter/product, and globally synchronized reference/monitor/risk configuration; the ops page can hot-add/update gateway pairs or add/change role processes without restarting the host. Key frames from a single-host live run (systems overview, ops, trade, research):

| Systems overview | Ops |
| --- | --- |
| ![Systems overview](../doc/images/console-systems-en.jpg) | ![Ops tab](../doc/images/console-ops-en.jpg) |
| ![Trade tab](../doc/images/console-trade-20261226-en.jpg) | ![Research tab](../doc/images/console-research-20261226-en.jpg) |

## Unified strategy performance and charts

The top of the Strategies tab shows the live performance of every strategy in the current deployment mode, across all supported deployment styles:

- Sources: local strategies come from `StrategyRegistry` (`strategies.conf` or instances added in the UI); each separate `--role strat` strategy process publishes a row into the shared block `seat_perf` about every 250 ms; the console calls `/api/strategies` and `/api/strategy/series` for this system and every connected system and merges them with `<sys>:` keys. Single-leg realized/unrealized PnL comes from each instance's own fill ledger (average cost, marked at the latest mid), so shared accounts/instruments remain attributable per strategy; pair strategies keep the pair engine's round statistics and realized PnL.
- Charts: summary KPI cards (strategies, running, total P&L in CNY, filled quantity, rejects), a metric selector (P&L / position / factor / orders / filled quantity / rejects), and a comparison-scale selector (raw values or normalized: each series is rebased to its first point and scaled by its own max excursion, with a percentage axis, so one large strategy does not flatten small curves). The all-strategies multi-line chart has a clickable legend for selecting a strategy plus per-entry checkboxes to show/hide individual strategies; the selected-strategy card breaks down realized, unrealized, and total P&L. Both single-leg and pair tables carry deployment origin, P&L in CNY, filled quantity, and sparklines.
- P&L units: the API keeps fixed-point raw values; the console converts them to CNY with the contract multiplier (price difference × quantity × `mult` / 1e4) and shows return in ppm on cumulative turnover in the selected KPI and table P&L cell.
- Seat controls: seats launched by app-host from `run/apps.conf` (`params=PITLANE_APP_NAME=...`) or supervisor `stratN` roles carry the `app` field, so the action column can start/stop that strategy process directly; the Ops process list works too. A stop/start starts a fresh sampled segment keyed by `started_us`.
- API: `GET /api/strategy/series?id=&limit=` returns per-strategy `[ts_us,pnl,realized,unrealized,position,factor,orders,fill_qty,rejects]` points written by the trading thread about every 500 ms into fixed 512-point rings (session-local); `GET /api/strategies` adds `origin`, `seat`, `fills`, `fill_qty`, `turnover`, `fees`, `wins`, `rounds`, `pnl`, and `app`. See `doc/web-api.md` for every field.
- Multi-process usage: with `--mp` or manual `--role engine/md/td/strat`, set `strategy = remote` and `strategy_seats = N`. When `run/apps.conf` manages the seats, pass `--role strat --seat S --name N --acct A --qty Q` per row and put the shared factor in `work_dir/research.conf`. Single-process paper `strategies.conf` instances and multi-process seats can appear together on the same strategy page.

## Trade, algorithm, portfolio, and products (including credit) panels

The Trade tab carries the direct IOC ticket, clickable ten-level depth, a single-instrument quote lookup (last, previous close, change, and quote lag), the current position working set, a fill-progress blotter with per-order cancel, cancel-all, and a confirm dialog that flags a quote older than 3 seconds or a price near the daily limit. A ticket price above the upper limit or below the lower limit is refused on the console before it is sent. A per-name borrow book lives on the Risk and Credit product pages even when the counter has no such feed. The lookup search box queries the counter catalog (`GET /api/instruments/search`), so typing `au`, `ag 2612`, or a contract name lists candidate instruments with their exchange, product class, tick, and multiplier. Quotes are fetched with `GET /api/quotes?name=N` only after one instrument is selected. On CTP the catalog is fetched once by the trading gateway with `ReqQryInstrument` after its book reconcile and shared with the engine process; XTP Pro's `TraderApi` has no instrument-catalog query, so with `adapter = xtp` search stays on configured symbols. A candidate that is not subscribed yet stays selectable: picking it calls `POST /api/instruments/subscribe`, the market-data process assigns the next name, subscribes it, and publishes the seat; the console then shows its quote and depth. Subscription capacity is bounded by the feed's 1024-name table, and upstream decides how much of it to use. Paper mode has no counter, so the search falls back to the configured names. The Algorithm tab carries the target-position basket and one TWAP/VWAP ticket plus two execution tickets. The VWAP ticket takes a compact positive volume curve (up to `algo_curve` segments, default 32, max 64) and a sparse threshold; the server expands the cumulative schedule once at open, so each cut is a point lookup instead of a per-cut division. Parents whose per-minute quantity is below one fifth of the lot are folded into a few wider windows instead of many fragments. Manual execution capacities are startup soft caps in `run/ops.conf` (`basket_legs` default 32/max 64, `basket_slots` 8/16, `algo_slots` 16/32, `algo_curve` 32/64, `cond_slots` 64/128, `chase_slots` 32/64, `netting_rows` 64/128), clamped to fixed compile-time arrays with no hot-path allocation; `/api/system` reports the active `caps` and `manual` active counts. The Portfolio tab carries pair orders, packages, and file import:

- **Basket netting** folds the rows below it with `order/netting.hpp`. The scope is account and counter, one account across counters, or the name across accounts; the net is rounded down to the lot and the remainder stays in the report instead of reaching the venue. Preview shows gross, net, offset quantity, and lot residual; send posts one IOC per net leg.
- **Unlock position** takes the sellable long and coverable short on one name and uses `order/unlock.hpp` to pair them down to the smaller side. One click sends one sell and one buy-back at the same quantity; repeat with the remaining quantities to finish the release. A clip caps each leg, and a lot remainder is reported.
- **Paired order** sends leg A then leg B in one action. `fx_ppm` converts leg B into leg A's currency for the spread preview only; CTP futures settle in one currency, so no conversion is applied to the wire price.
- **File orders** reads a CSV, TSV, or JSON file or pasted text and previews the parse before sending. A row is name, side, quantity, and price; the price is in yuan and scaled to `px` on the wire, `px_1e6` is taken as is in JSON, and a header line is skipped. Send posts one direct IOC per row through `POST /api/order`, counting the rows that the gate accepted.
- **Products workspace** is one tab with a class selector (futures, stocks, HK, options, ETF, bonds, US, credit). Search picks one instrument in that class, then the page fetches that name's quote, positions, and orders, reuses the direct ticket and risk gate, and draws a depth chart beside the book.
- **Margin/credit** is a product class inside the Products workspace (no standalone tab); it reads per-account credit terms and submits the securities-credit business axis (biz 1–6) through `POST /api/order`.

The endpoints are `POST /api/netting`, `POST /api/unlock`, `POST /api/pair/order`, and `POST /api/order` for file rows; each takes the session account unless a row names its own. Environment switching is already the login mode (`paper` or `live`). Target baskets re-emit the unfilled gap every cycle, so no separate replenish counter is needed. Short-securities quota enquiry is a broker equity API with no CTP counterpart; the credit product class shows `credit.conf` terms instead. The Risk page's manual credit-terms card writes `credit.conf` for display and pre-order quota hints on the credit product page; the local RMS still enforces generic risk limits and leaves actual credit eligibility/quota to the counter.

## Data governance, clearing tasks, and strategy-following panels

The top of the Data tab adds quote, trade, and order quality checks (`GET /api/data/quality?kind=quote|trade|order`, optional `session=` to drop ticks outside venue hours), cleaned CSV export (`POST /api/data/clean`), minute bars (`GET /api/data/minbar`, with the same session filter), post-close minute completeness (`GET /api/data/complete`), daily-bar scoring against a reference file (`GET /api/data/score`; the RMS of relative field errors, threshold 10000 ppm, low-quality when at least 5% of names exceed it), multi-source fusion (`GET /api/data/fuse`; quote/trade pick the lowest score versus the reference, order files rank by row count), and file checks (`GET /api/data/checks`) that read `run/data_checks.conf`, plus the data catalog/lineage panel (`GET /api/data/catalog?dir=run/data&max_age_sec=86400`) that classifies CSV/quote-tape/block/MBO/Parquet files, checks CSV schemas, bounded row counts, size, age and freshness; `--data-catalog DIR` prints the same listing. Sample files live under `run/data/`. The cores are `ops/data_quality.hpp`, `ops/data_fuse.hpp` and `ops/data_catalog.hpp`.

The Clearing tab adds clearing tasks, the final report, settlement-detail/custody reconciliation, ETF creation/redemption expansion, and account-day fee split: `GET/POST /api/clearing/task` manages daily/realsub boards (the five-step `import/clear/eval/verify/report` state machine, step masks, date/trader/product/strategy/account/symbol filters, failure mask, cancel, and a fixed 16-slot history); `GET /api/clearing/report` builds the final report from settled days (NAV change, YTD, settle/close PnL, cumulative PnL, cumulative NAV, current/historical max drawdown, product scale, warning/stop distance, CSV export); `POST /api/clearing/statement` parses multi-broker settlement details and custody valuation, including A/B class shares and unit NAV; `POST /api/clearing/etf` expands a basket (`cash_sub` 0 forbid / 1 allow / 2 must / 3 refund, estimate cash on T, next-day cash difference, same-market shortfall as T cash-sub plus T+2 cover, cross-market cash at the component mark with premium/discount, transfer fee 250 ppm of delivered quantity); `POST /api/clearing/fee-split` allocates an account-day fee total across symbols by amount, then quantity. The cores are `clear/task.hpp`, `clear/report_pack.hpp`, `clear/statement_detail.hpp`, `clear/etf_pr.hpp`, and `clear/fee_split.hpp`.

The Following tab reads `run/following.conf` (`mode` is `quantity/weight/assigned/trade_record`, `scale` is `fixed/long_mv/gross_mv/fund_share`, `mark_mode` is `close/open/preclose/twap/vwap`, `source` is `conf` or `book`, with positions, targets, fills, marks, minute bars, and model/live NAV points) and uses `GET/POST /api/following` to show trade-record PnL (weighted average cost, buy/sell/holding/cost/floating legs, local and base currency, return ppm) plus merged model-versus-live NAV reports (daily alignment, daily/cumulative gaps, monthly returns, tracking error, current/real-time drawdowns, win days, CSV export). TWAP is the mean of the last `nmin` closes; VWAP is turnover over volume. Live-book source overlays clearing positions and sizes the scale from long or gross market value. The core lives in `clear/follow_report.hpp`.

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
  cluster/                 # consensus daemon, mesh/state, cluster config, conf RPC
  cluster/conf_rpc.hpp     # per-process config read/write request records
  collector/               # raw market-data export helpers
  roles/                   # common / md / app-host / collector / td / strat / engine loops
  mp_supervisor.hpp        # fork+exec, restart policy, clean shutdown
  tests/                   # cluster, neutral adapter/market-data, CTP/XTP, recovery, tape and restart checks
  adapters/adapter.hpp     # adapter selection, virtual adapters + conf location
  adapters/gateway.hpp     # LiveMd / LiveTd contract shared by every venue
  adapters/md_types.hpp    # venue-neutral raw frame, depth snapshot, prints, decoder
  adapters/book_view.hpp   # venue-neutral ten-rung depth book + BookSet
  adapters/md_fanout.hpp   # venue-neutral snapshot/print fanout
  adapters/registry.*      # name -> factory dispatch, availability and adapter list
  adapters/ctp/            # CTP futures gateway on MdEngine and TdClient
  adapters/ctp/config.hpp  # CTP-only settings (account, fronts, auth)
  adapters/xtp/            # XTP Pro A-share stock gateway on MdEngine and TdClient
  adapters/xtp/config.hpp  # XTP-only settings (account, password, auth key, gateways, cards)
  adapters/market_view.hpp # venue-neutral market board for the console
  third_party/ctp/         # vendored official CTP API (_se headers + Linux libs)
  third_party/xtp/         # vendored XTP Pro 1.3.x headers + Linux libs
  conf/paper.conf          # center loop, no broker
  conf/cluster.conf.example # one daemon per host; peers and replicated edges
  conf/live.conf.example   # venue-neutral live conf (adapter = ctp or xtp)
  conf/live.conf           # local live conf (gitignored)
  conf/adapters/ctp.conf.example
  conf/adapters/ctp.conf   # local CTP secrets (gitignored)
  conf/adapters/xtp.conf.example
  conf/adapters/xtp.conf   # local XTP secrets (gitignored)
  conf/adapters/xtp_quote.ini  # quote config template for QuoteApi::SetConfigFile
  run/                     # flow_*, desk.bin, mp_share.bin, wire*.log (gitignored)
  client/                  # web console: index.html, assets/app.css, assets/js/{main,dock}.js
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
owns its configuration. `adapters/md_types.hpp`, `adapters/book_view.hpp`, and
`adapters/md_fanout.hpp` define the venue-neutral `RawFrame`, `DepthSnap`,
`PrintEvent`, ten-rung `DepthBook`/`BookSet`, and `Fanout`; `adapters/gateway.hpp`
declares the `LiveMd`/`LiveTd` contract, including optional collector tap hooks
(`collector_capable`, `set_collector`, `set_raw_fn`). There are two built-in
gateways: `adapters/ctp/` (system conf `adapter = ctp`, with broker, investor,
password, app id, auth code, and fronts loaded from `conf/adapters/ctp.conf`
next to it) and `adapters/xtp/` (system conf `adapter = xtp`, with
fund_account, password, auth_key, td_ip/td_port, md_ip/md_port,
sh_account/sz_account, and client_id loaded from `conf/adapters/xtp.conf`;
the quote config defaults to `xtp_quote.ini` beside it). The XTP adapter
covers A-share cash equities: `6xxxxx` maps to `XTP_MKT_SH_A`, `0xxxxx`/`3xxxxx`
to `XTP_MKT_SZ_A`, `business_type = XTP_BUSINESS_TYPE_CASH`,
`position_effect = XTP_POSITION_EFFECT_INIT`, prices in yuan, quantities in
shares; `OnDepthMarketData` feeds ten levels into the neutral ten-rung
`DepthSnap` while the raw collector frame keeps five; `QueryAsset`/`QueryPosition`
map to `LedgerAsset`/`LedgerPosition`, and `QueryOrders`/`QueryTrades` drive
restart reconciliation. `paper` and `tape` are host-side virtual adapters
(`adapter_virtual`) that need no broker session or adapter conf.

To add another venue or instrument class, implement `LiveMd`/`LiveTd` under
`adapters/<name>/`, parse its private keys in its own `config.hpp`, and register
the name and factories in `adapters/registry.cpp` (`adapter_registered`,
`adapter_names`); the host reads only `adapter` and `adapter_conf` and never
parses adapter-private keys. An unbuilt adapter is rejected at startup with the
available list; there is no silent fallback to CTP, and a live conf must name an
adapter (only `mode = paper` defaults to the host-side `paper` adapter).
`adapter_conf = FILE` overrides the default `<conf dir>/adapters/<name>.conf`.
`mode = paper` runs the trading center (`Center` + `TapeMd` + `PaperVenue`)
with no broker. `mode = live` uses the same desk with the selected gateway.
Progress is written to `run/wire.log`.

```bash
../build/pitlane_trading conf/paper.conf
```

`pitlane_trading_bench` times that paper center without a broker library. It also checks the scale, lap, and histogram helpers, and times one call inside the ring, the order gate, and the paper venue. It is built and run as `trading_bench` only when tests and `-DPITLANE_ENABLE_PERF=ON` are enabled; default builds compile no latency probes and omit the performance targets.

```bash
cmake --build build -j --target pitlane_trading_bench
./build/pitlane_trading_bench
```

## Build

The CTP `_se` headers and Linux shared objects live under `third_party/ctp`
(package `v6.7.13_20260225`). Point `PITLANE_TRADING_CTP_API_ROOT` at another
unpacked `_se` package to override, or set `PITLANE_TRADING_CTP=OFF` to turn
off the CTP gateway. The XTP Pro headers and CentOS shared objects live under
`third_party/xtp` (quote `1.3.2-r.1`, trader `1.3.0-r.1`), toggled by
`PITLANE_TRADING_XTP` (default ON) and overridable with
`PITLANE_TRADING_XTP_API_ROOT`; a missing SDK warns and builds without the XTP
gateway. Both gateways build by default; the vendor `.so` files are copied next
to `pitlane_trading` and resolved through an `$ORIGIN` runpath.
From the pitlane root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j --target pitlane_trading
```

Historical Parquet support uses the optional Apache Arrow C++ backend (`PITLANE_PARQUET`, default ON with auto-detection; a stub is built when Arrow is absent, leaving everything else unaffected). Build it as its own project instead. A sibling pitlane source tree is used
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
Hot-path latency probes and the performance tests are off by default; add
`-DPITLANE_ENABLE_PERF=ON` to compile `PITLANE_LATENCY_PROBES`, enable
`perf`/`perf_shared`/`trading_bench`, and register `trading_t2t_mp` (the
multi-process topology T2T test in `tests/t2t_mp_check.cpp`).

## Run

```bash
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # edit password
cp -n conf/adapters/xtp.conf.example conf/adapters/xtp.conf   # stock venue: password, auth key, cards
# in conf/live.conf set adapter = xtp and e.g. instruments = 600000,000001
# quote config template conf/adapters/xtp_quote.ini ships with the repo and defaults beside the adapter conf

../build/pitlane_trading --full conf/live.conf
```

Optional: `PITLANE_CTP_PASSWORD` / `PITLANE_CTP_INVESTOR` (or the `SIMNOW_*`
aliases) override the CTP conf; `PITLANE_XTP_PASSWORD`,
`PITLANE_XTP_FUND_ACCOUNT`, and `PITLANE_XTP_AUTH_KEY` override the XTP conf;
`PITLANE_WORK_DIR` overrides `work_dir`.

Runtime files only under `./run` (or `work_dir` in conf).

## Multi-process live host

`--mp` runs the direct single-host multi-gateway host (the conf must set
`gateway_processes = 1`); the historical single-pair md/engine/td `--mp` layout
has been removed. Role separation and cross-host deployment use the cluster
mode below. The role split over one desk is also available as independent
`--role` processes:

```
md          selected live adapter (CTP/XTP) market data -> desk quotes, shared market board
signal      desk quotes -> factor bars -> desk signals      (optional)
strat       desk quotes/signals -> strategy -> desk intents  (optional, one per seat)
engine      desk intents -> risk/OMS/PMS/RMS -> desk orders; web console
td          desk orders -> selected live adapter (CTP/XTP) trader -> desk reports and ledger
app-host    run/apps.conf exec= rows; start/stop/restart for managed apps
collector-host  gateways.conf collector rows -> collector children (optional)
```

The strategy is a first-class process boundary. With `strategy = remote` in the
account conf, the engine stops opening parents on its own signals and drains the
per-seat `seat_intents` lanes instead; every intent, whether from the C++ `strat`
role or a Python process through the C ABI, still runs through the same pre-trade
risk and OMS as a manual ticket before it reaches `orders`. `strategy_seats = N`
(set 1..64, bounded by `[desk] strategy_seats`) runs N strategy processes on the engine host: each seat writes only
its own intent lane, so seats never contend, while quotes and execution reports
are published once on the broadcast `quote_lites` / `strat_reports` mirrors and
every seat reads them with its own cursor. A slow or dead seat therefore cannot
stall the engine or another seat. With the default `strategy = local` the engine
keeps its historical in-process factor strategy.

The supervisor formats the desk and the shared block once, forks one process per
role with `--role md|engine|td|signal|app-host|strat` (plus `collector-host` when
`gateways.conf` declares collector rows), and stops them together on
`SIGINT`/`SIGTERM`. `app-host` owns the local `exec=` rows, while
`collector-host` owns the collector children on that host.
When the strategy is remote it forks `strategy_seats` strat children by default,
each as `--role strat --seat <i>`; `strategy_spawn = N` forks only N built-in
C++ strategy processes so the remaining seats are free for independently started
C++/Python strategy processes. The desk layout version changed for the seat lanes,
so an existing `desk.bin` needs one `--reset-desk` start after upgrading.
The console ops panel can hot-add/update/remove a gateway row or gateway pair
(optionally onboarding a new account and product, writing
`gateways.conf`/`accounts.conf`/`instruments.conf` and the system conf, and
restarting only the affected gateway process while the engine hot-reloads its
registries); the process inventory can hot-add/update/remove role processes.

**Single-host multi-gateway process mode (no cluster)**: with
`gateway_processes = 1`, the host process creates and exclusively owns the core
desk and shared block, and starts one independent gateway process per local live
`md`/`td` row in `gateways.conf` (`--role md|td --gw-id <id>`). Each gateway
reads and writes only its own single-writer shared-memory shard lanes (quotes,
ladders, orders, reports, ledger, recovery counters). **The engine reads and
writes those shard rings directly on the hot path**: it consumes quotes from the
MD shards, consumes reports and ledger notes from the TD shards, and publishes
approved orders and cancels straight into the matching TD shard's order ring by
`acct`, so the host process never relays market or order traffic. The host keeps
only the control plane: merged market board, seat board, dynamic subscription
routing, ledger refresh, recovery aggregation, and independent supervision of
each gateway process. Every gateway process can therefore be stopped, started,
restarted, or debugged without touching the others: the `--mp` supervisor owns
child lifecycle, while a gateway started by hand with `--role md|td --gw-id <id>`
follows the console command board in its own loop. Console Start/Stop/Restart
sends one shared-board command to that process or supervisor; no
`pitlane_consensus` is started. The `paper`/`tape` virtual adapters also support
this direct shard topology (the synthetic MD shard publishes quotes; the paper TD
shard matches the book and returns a single-report fill). `instruments.conf`
binds each instrument to a trading gateway through `gw=<gateway>`; a market-data
row with the same adapter receives the matching instrument slice, while the
system-conf order keeps the desk-wide numeric names.

Active role loops poll with `SpinWait`: tight spinning while work is present and
`PAUSE` backoff once sustained idle, without fixed 20–500 µs nanosleeps; idle
loops with no market data still yield. The engine role drains at most 64
quotes/reports per lap, publishes `QuoteLite` and forwards signals before local
bookkeeping, throttles the console `ops` callback to 1000 µs, and throttles
shared clock/heartbeat writes to 50 µs/100 ms. `Box` keeps a locked producer but
its single-consumer reads are lock-free with acquire/release head/tail ordering.
CTP/XTP order/cancel/exercise builders copy fields into bounded buffers and reuse
the captured timestamp instead of calling `snprintf` on the hot path. Role loops
reuse timestamps or refresh the wall clock every 64 laps, direct-shard loops
prefetch the next slot and use release-store `ack_single`, the engine moves
`hot_config_tick` filesystem stats to 100 ms and `reap_ack_timeouts` to 100 µs,
and MD snapshot publishing is throttled to 10 ms. Latency probes and hop timing
compile only with `-DPITLANE_ENABLE_PERF=ON`, so default builds pay no probe
cost. With this polling model an active role occupies its core while
quotes/orders keep flowing; pair it with the isolated-core and governor guidance
in [doc/HOST_TUNING.md](../doc/HOST_TUNING.md).

```ini
# live.conf
gateway_processes = 1
strategy = remote
strategy_seats = 4
strategy_spawn = 1
instruments = 600000,000001,au2702,ag2702

# gateways.conf
gateway = xtp-md md xtp xtp-live 1 live conf=conf/adapters/xtp.conf
gateway = xtp-td td xtp xtp-live 1 live conf=conf/adapters/xtp.conf
gateway = ctp-md md ctp ctp-live 1 live conf=conf/adapters/ctp.conf
gateway = ctp-td td ctp ctp-live 1 live conf=conf/adapters/ctp.conf
```

A C++ strategy process uses
`--role strat --seat 2 --name 3 --acct 2 --qty 1 conf/live.conf`; a Python
strategy process uses `pitlane.Desk.open(desk_path, seat=N)` or the tracked
example `python/examples/desk_strategy.py --desk run/multi_test/work/desk.bin --seat 1 --name 1 --acct 1 --order`.
Each writes only its own `seat_intents[seat]` lane and reads the `strat_reports`
mirror, and still passes the same RMS/OMS/risk gates as a manual ticket.
A role can also be run by an external supervisor:

```bash
cd pitlane-trading

# Whole host (the conf must set gateway_processes = 1). --restart relaunches a
# role that exits; without it one exit stops all.
../build/pitlane_trading --mp --restart --web 8080 conf/live.conf

# One role (normally started by the supervisor above).
../build/pitlane_trading --role md conf/live.conf
../build/pitlane_trading --role signal conf/live.conf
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

### Multi-system console federation

One console front end can monitor, operate, and maintain several complete
trading systems running on different machines. Each system remains a full
independent deployment with its own `desk.bin`/`mp_share.bin`, engine console,
market-data and trading gateway processes, accounts, risk, and strategies.
There is no central heavy backend and no cross-machine replication of quotes or
orders; any console backend can act as the operator's entry point and proxy
actions to the others.

The console backend reads an optional `systems.conf` beside `ops.conf` (template
in `conf/systems.conf.example`):

```ini
system = <id> <name> <http-base-url> <live|test> [user=... password=...] [token=...]
```

Example:

```ini
system = sz-test Shenzhen-Test http://10.0.0.12:8080 test token=replace-with-token
system = sh-main Shanghai-Main http://10.0.0.11:8080 live user=admin password=change-me
```

The browser talks only to the console backend it loaded; the local system is
named `local`. Backend endpoints:

- `GET /api/federation/systems` returns the local system and configured remote
  systems without credentials or tokens;
- `POST /api/federation/reload` reloads `systems.conf` (gateway permission);
- `/api/remote/<id>/api/...` forwards a request to the target engine's HTTP
  console. When `user`/`password` is configured and no static `token` is set,
  the backend logs in to the remote `/api/login` with the configured `live|test`
  mode and caches the token; on a remote 401 it drops the cache and logs in once
  more. Connect timeout is 400 ms and the total read deadline is 2 s, so one
  offline remote cannot stall the console for long. Local permission checks
  mirror the local route permissions, so a remote service account never widens
  the local operator's role.

The front end has no global dropdown and shows every system at once: remote systems are filtered by the current live/test login mode so different modes never mix in one view. Navigation keeps the Systems tab and 14 business tabs (15 total; margin/credit is now a product class under Products). The Systems tab is a unified operations wall that polls `/api/status`, `/api/gateways`, `/api/alarms?since=0`, and `/api/apps` for the local system and every remote every 2 s, plus `/api/roles`, `/api/ops/seats`, `/api/host/health`, and `/api/strategies` while the wall is open. Each system card shows online state, MD/TD, gateway/process/strategy/quote/order/fill/reject/critical rollups, host CPU/memory/disk/uptime, role heartbeats, seats, alarm confirm, and system controls (pause/resume/cancel-all/halt/resume-risk/reload/stop, disabling actions that cannot apply in the current state). The Processes & gateways table merges `apps.conf`, supervisor roles, venue gateway processes, and the built-in single-process host; every row shows role/adapter/account, health, PID, effective config files (joined with `+` and full tooltip paths), and start/stop/restart/config actions. The Config action opens an effective-config editor for the main and adapter files with Save and Save & restart; remote processes are written over the config RPC and restarted by their owning host. Cards also keep jump buttons to the trade/risk/ops tabs. Every other tab embeds one unified view (`/assets/legacy.html?embed=1&unified=1&tab=<tab>`): the page fetches and merges quotes, accounts, orders, positions, clearing, processes, and alarms across systems, remaps entity ids globally, routes trading/algorithm/portfolio/credit/clearing actions by selected account/counter/product, synchronizes reference/monitor/risk-limit/user writes to every system, and offers an inline data-source selector on research/backtest/data. The ops gateway panel can hot-add a gateway or gateway pair (optionally onboarding a new account and product, writing `gateways.conf`/`accounts.conf`/`instruments.conf` and the system conf and hot-reloading supervisor/engine/host bridge), update gateway parameters (restarting only the affected process), or remove the trailing gateway; the process inventory hot-adds/updates/removes role processes (`exec=` rows through app-host apps.conf, native roles through the cluster host manifest). In cluster mode `GET /api/cluster` returns the node id and node count; gateway/process forms expose target/MD/TD node selectors, and the console routes host config writes and role-manifest edits to the owning node's daemon over the `@host` config RPC, so gateways and role processes on different machines support the same runtime hot onboarding as a single host. The upstream `systems.conf` rule is the same across deployment modes: every system must run a build with `/api/cluster` (older builds return 405 for that probe). The browser therefore needs only one console address; across untrusted networks use an SSH tunnel, VPN, or HTTPS reverse proxy. `systems.conf` under `run/` is local deployment state and is not committed.

### Signal process

With `strategy_signal = 1` the `strat` seat consumes broadcast bars instead of
computing factors itself, and `--mp` also forks one `--role signal` process. The
signal process reads the shared quote ring, derives the same integer factors
from `research.conf` (`factor_kind`, `factor_window`, plus the OFI confirmation
reading), and publishes `SigNote` bars on the desk broadcast lane and the signal
shelf. `signal_role = 1` runs the producer even without a built-in seat (for
example a Python strategy that reads the desk directly); `signal_gap_us`
throttles bars per instrument while every quote still feeds the factor. The
signal process only writes the signal lane, never an order, and the engine stops
publishing duplicates while it is configured, so research, backtest, paper, and
live consume one set of factor values. The desk layout is version 22; an
existing `desk.bin` needs one `--reset-desk` start after upgrading.

The algorithm form also accepts a `signal` style. The time/volume schedule still
decides when a slice is due; the latest shelf factor decides how it meets the
market. A positive forecast of 1.5 ticks or more crosses the spread, a strong
opposing forecast rests one or two ticks away from the own touch, a resting
child is repriced after the 10-30 second passive wait, and fill/cancel reports
release it before the next slice. A parent more than 5% behind its schedule
crosses even with a quiet forecast, and returns to posting once the gap falls
below 3%. Without a signal producer the parent falls back to the ordinary touch
price, so plain TWAP/VWAP is unchanged.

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
The consensus daemon also supervises the roles on its host: it reads
`<work_dir>/cluster_roles.conf` (`role = engine|md|td|strat|signal|collector|collector-host|app-host [gw=<id>] [seat=N] [name=..] [auto=0|1] [args="..."] [params="k=v;..."]`)
and forks each role with `--cluster <cluster.conf> --ops-conf <ops.conf> <live.conf>`
(daemon flags `--ops-conf` and `--trading-bin` select the host config directory
and executable). Editing the manifest or a gateway row hot-adds/restarts/stops
the owning process; rows are published into the shared board and forwarded over
the mesh. The console reaches another host's config files and role manifest over
the `@host` config RPC (`kHostSys/Gateways/Accounts/Instruments/Apps/Roles`),
so runtime gateway-pair and role-process onboarding works across hosts too.

Logs are per seat (`wire-strat0.log`, `wire-strat1.log`, ...), and the desk layout
version changed for the seat lanes, so an existing `desk.bin` needs one
`--reset-desk` start after upgrading.

Soft capacities from the main conf's `[desk]` and `[capacity]` sections (ring depths, strategy seats, signal-shelf slots, paper/matching/venue-book/signal/MBO/router/lane component caps, and so on) are applied only when the desk is first formatted or after `--reset-desk`, and before a component handles its first order. Physical arrays keep their compile-time maxima; the startup value selects the usable part, so the hot path never allocates or resizes. Change them only with roles stopped and `--reset-desk`. Adapter and ops tables stay compile-time. The desk is never unlinked at startup. An existing desk is reused; `--reset-desk`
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
panel read the host-merged shared board, while the engine consumes reports and
ledger directly from the gateway shared-memory shards; in the single-host
`gateway_processes=1` direct mode the host never touches the shard hot rings at
all. Logs are per role (`run/wire-md.log`, `wire-engine.log`, `wire-td.log`,
`wire-strat<i>.log`) because processes must not interleave one file.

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
(`--full`, `--serve`, `--bench-hot`): the roles do not put TSC samples in
gateway reports. For the multi-process topology, the opt-in
`PITLANE_ENABLE_PERF=ON` build provides `trading_t2t_mp`, which records MD
shard-publish and TD gateway-receipt cycles through a file-backed probe
(`t2t_probe.hpp`, selected by `PITLANE_T2T_PROBE_FILE`,
`PITLANE_T2T_ORDER_ON_QUOTE`, and `PITLANE_T2T_QUOTE_GAP_US`) without adding
probe work to default production builds.

## Full-flow validation

`pitlane-trading` is the pitlane application: a web console host and a smaller
CLI. Factor research, historical backtest, the console strategy tab (single-leg),
and the multi-process strategy seat share one `FactorStrategy`. `FullFlow` is the
OMS / risk / console order host (and headless `--full` EMS integration), not the
standard research path.

CLI `--backtest` / `--research` and the multi-process strategy seat share one
`FactorStrategy` on the pitlane same-path host:

```
tape quotes -> FactorStrategy (SameSession / SameEngine) -> Intent
  -> seat ring (mp) or instant fills (CLI / console backtest)
```

`--backtest --maker` (and the console backtest mode “passive maker”) runs a
queue-aware resting strategy on `order/queue_policy.hpp`: one passive order at
the touch, hold / reprice / cancel from queue position, flip side after a fill.
Depth `.mbo` tapes use the order-book queue matcher; quote tapes synthesize
prints from `last_px`. `--maker-cooldown-us` (default 0; 1000 is a sensible live
value) bounds cancel/replace churn for one maker order; the console backtest
page exposes the same knob in its passive-maker mode.

`--backtest --portfolio` (console backtest `mode:2`, “realizable portfolio”)
runs the cold-path target-weight engine in `study/portfolio_backtest.hpp`:
intraday marks from quotes, tradability filters (invalid/crossed/locked book,
`min_top_qty`, `max_spread_ppm`), a minimum `rebalance_threshold_ppm`,
`rebalance_bars` with 1..10 staggered `buckets`, and `exec_mode` 0 same-bar
touch, 1 next-bar touch, 2 TWAP, 3 VWAP (historical depth shape), plus
`exec_bars`, `slippage_ppm`, `fee_ppm`, and `allow_short`. Blocked slices retry
on the next tradable bar. The engine allocates no memory per bar and uses no
floating point; the live trading thread never calls it. The report model in
`study/backtest_report.hpp` emits integer benchmark/excess return, monthly
information ratio, yearly/monthly return tables and up to eight drawdown
episodes (peak/trough/recovery indices, depth, length, to-trough and recovery
bars). CLI flags: `--portfolio --exec-mode N --exec-bars N --rebalance-bars N
--buckets N --rebalance-threshold-ppm N --max-spread-ppm N --min-top-qty N
--slippage-ppm N --allow-short 0|1 --skip-locked 0|1`.

The research grid covers 12 factor kinds: the original 8 plus `kind=10`
Autocorr, `kind=11` RangePos, `kind=12` Illiquidity and `kind=13`
FlowPressure; `kind=9` stays reserved for pair strategies. `GET
/api/research/factors` returns the kind metadata, `GET /api/jobs/history`
returns the latest 16 research/factor/maker/portfolio jobs with their
deterministic `param_hash`, and every async result carries `param_hash`; the
Research and Backtest tabs show the recent job tables. The Data tab adds a
catalog/lineage panel (`GET /api/data/catalog?dir=run/data`) and the CLI
`--data-catalog DIR` prints the same classified, schema-checked and
freshness-annotated listing. All of this stays on the cold path and leaves the
order/matching hot path untouched.

An explicit `--tape` that cannot be opened now fails the run instead of falling
back to the demo tape; only a missing `--tape` uses the built-in synthetic tape.
Console tape endpoints resolve the path under the process directory first and
then the work dir, and return `missing tape` / `tape not found` instead of
silently substituting a demo file.

`--full` / `--serve` still use the EMS/OMS chain. Their SOR no longer builds a
hand-made `VenueTop` array: `VenueHub` owns a `VenueBooks` instance and turns
each venue BBO into a synthetic two-order book (or applies real MBO notes when
a multi-venue feed arrives):

```
tape quotes -> FactorPipeline (Momentum / OFI / ZScore) -> signal
  -> RMS pre-trade check -> EMS parent slice -> VenueHub tops -> SOR
  -> OMS state machine -> PaperVenue (paper) or real CTP IOC (live)
  -> PMS position/PnL -> WAL append + recover -> snapshot publish -> tail latency
```

### Market-by-order access layer

`--mbo-feed FILE_OR_URL` feeds market-by-order depth into
`pitlane::feed::MboFeed`. With a `.mbo` tape it replays on the trading thread;
`udp://GROUP:PORT` receives one `SameEvent` per datagram and joins the group
when it is multicast; otherwise it connects to a UNIX stream socket that carries
one frame per event: a `uint32` little-endian length followed by a `SameEvent`
(88 bytes). Frames with any other length are dropped and counted. An adapter
only decodes the vendor frame into `SameEvent` (or `MboNote`) and pushes it into
the lock-free SPSC inbox; the trading thread drains it with `pump(32)`, so the
decoder thread never races the strategy or `VenueHub`. `--mbo-feed-alt` attaches
a second, independent socket or UDP source as the A/B backup line; both may
deliver duplicates, short reordering, or the same sequence at different times.

```bash
# Replay a depth tape and write a book snapshot every second.
../build/pitlane_trading --full --mbo-feed run/demo.mbo --mbo-snapshot run/feed.snap conf/paper.conf

# Feed from co-located adapters over A/B UNIX sockets (length + SameEvent).
../build/pitlane_trading --full --mbo-feed /tmp/pitlane.a.sock --mbo-feed-alt /tmp/pitlane.b.sock conf/paper.conf

# Multicast source: one SameEvent per UDP datagram, the group is joined automatically.
../build/pitlane_trading --full --mbo-feed udp://239.1.2.3:9000 conf/paper.conf
```

- Every `(venue, name)` owns an L3 `OrderBook`. A contiguous `seq` is applied in
  order; a duplicate below the expected sequence is counted in `dups`, a skip on
  the same line is a real venue gap and reloads from `--mbo-snapshot`, and a
  lead from the other A/B line is held for up to 16 events until the hole
  arrives. A failed reload freezes that instrument and counts the drop.
- `--mbo-slots N` sets the number of `(venue, name)` books (default 8, max 64)
  for multi-instrument or full-market feeds.
- The trading thread writes the snapshot once per second and again on `close()`.
  The file is `PLMBSNP` v1 (header, then per-instrument tick/seq plus
  `BookSnapRow` rows); `seq` is the last venue sequence applied, so it is the
  baseline for the next start or a gap resync.
- `MboNote.venue` carries the counter, and `VenueHub::on_note` routes the event
  to that counter's book; `venue=0` means the primary counter.
- `--mbo-venue` / `--mbo-tick` set the default route and tick size when the feed
  does not carry them.
- `summary` prints `feed events= quotes= gaps= resyncs= dropped= dups=
  reordered= snapshots= p50_ns= p99_ns= max_ns=`. Latency is measured from the
  feed's monotonic nanosecond receive stamp to publish; tape replay stamps the
  current clock too, so event time never turns into a multi-second "latency".
- `pitlane_trading_bench` adds a `feed_apply` burst rate (200k events) and
  `feed_apply_lat_ns` p50/p99. `trading_mbo_feed` covers a 1M-event stress run,
  A/B dedup/reordering, snapshot sequence recovery, bad frames, and a half frame
  followed by a disconnect.
- `sor_aggressive_buy/sell` now rank by `taker_fee_bps + latency_bps`; set the
  latency penalty through `VenueBooks::attach` so a one-tick-better slow venue
  does not jump ahead of a fast one.
- `pitlane_trading_bench` adds a `feed_apply` burst rate (200k events) and
  `feed_apply_lat_ns` p50/p99 as a wire-to-wire baseline.

Only the first subscribed instrument is used as the factor series; other
instruments still connect and receive quotes.

Three stages of the same code path:

```bash
cd pitlane-trading

# 1. Strategy development / backtest: replay a recorded tape, no broker.
#    The tape is replayed to the end so every parent gets a chance to complete.
../build/pitlane_trading --backtest --tape tape.csv conf/paper.conf
```

`--backtest` runs the same `FactorStrategy` path as the console backtest job and
the multi-process strategy seat (instant fills on a `SameSession` tape). With
`--web`, the ops console still opens after that result so the page can run the
same jobs. `--full` paper mode keeps using `PaperVenue`.

```bash
# Passive maker on a depth tape (queue position + reprice):
../build/pitlane_trading --backtest --maker --tape depth.mbo conf/paper.conf
```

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

On CTP the trading gateway queries `ReqQryInstrument` once after its book
reconcile and publishes the catalog to the shared block, so the console and
strategies can search the whole counter universe (about 17k rows on SimNow)
without a static file; XTP Pro's `TraderApi` exposes no catalog query, so with
`adapter = xtp` search lists configured symbols only. Selecting a search hit posts `/api/instruments/subscribe`; the feed
assigns the next seat, calls `SubscribeMarketData`, and publishes the name, so
the selected instrument has a quote before the ticket is sent. Unsubscribing
releases the seat, and the feed recycles the row after a two-second grace.
Subscriptions are capped by the feed's 1024 fixed seats.

The counter only pushes codes the feed subscribed. Whole-market screening needs
an external market-data source or a recorded tape; the catalog alone gives codes
and contract facts, not prices. The selected adapter's `acct` (for CTP, `acct` in
`conf/adapters/ctp.conf`; for XTP, `acct` in `conf/adapters/xtp.conf`) must
equal the numeric id (file order + 1) of the live row in `accounts.conf`; startup refuses to trade when the console
is enabled and the id is not a funding account.

### Research loop

`--record` taps the quote stream from either the CTP callback thread (live) or
the paper center, pushes it into a bounded ring (full = drop and count, never
block), and lets a writer thread flush CSV; `close()` fsyncs and renames
`FILE.tmp` onto `FILE`. When `--record` targets a `.parquet` name, the hot path still writes the lock-free CSV and converts atomically to canonical Parquet on close (falling back to keeping the `.csv` on failure). All four stages share the tape format above:

```bash
cd pitlane-trading

# 1. Collect quotes only, no orders. Ctrl-C when done (live needs market hours).
../build/pitlane_trading --record run/tape.csv conf/live.conf

# 2. Research: sweep the factor grid, write run/research.conf, then replay the
#    chosen factor on FactorStrategy (prints same_fills).
../build/pitlane_trading --research --tape run/tape.csv conf/paper.conf

# 3. Backtest that product on the same FactorStrategy path.
../build/pitlane_trading --backtest --tape run/tape.csv conf/paper.conf

# 4. Multi-process strategy seat reads the same research.conf.
../build/pitlane_trading --mp conf/live.conf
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

`--record-mbo FILE` records the depth notes the feed publishes to the desk
(snapshots, adds, modifies, cancels and trades) with both exchange and local
times into a `.mbo` tape. The
file feeds `--research --tape FILE`, `--backtest --tape FILE` and the web Data
tab directly: research and backtest both replay it through `FactorStrategy` and
`SameSession`, and the backtest fills on the order-book queue matcher
(`FullMatcher`) instead of instant quote fills, so it is the same path the
multi-process strategy seat sees. In a multi-process deployment use
`--role md --record-mbo FILE`, which records the same format from the feed
process. For an MBO tape the web Data tab shows event rows (kind, instrument,
side/action, price, quantity, sequence) and event statistics through
`GET /api/tape/meta|rows|describe`.

### Raw market-data collector

`--role collector` is an independent sampling process: it opens its own counter
session, subscribes the configured instruments, and writes every decoded depth
frame plus every reconstructed print to a binary tape. It does not open a desk
and publishes no quotes to the trading roles, so it can run beside a live host
or entirely on another machine. It attaches only the shared gateway block, and
only to publish its row and consume the console's start/stop command.

One process covers one counter. Run several on one host with different
`work_dir`/`collector_name`, or put each on its own host; they never contend.
The role is adapter-agnostic: any built-in adapter whose `LiveMd` reports
`collector_capable()` and accepts the raw tap (`set_collector`/`set_raw_fn`)
can drive a collector; both the CTP and XTP adapters implement it, and
host-side `paper`/`tape` are rejected with a clear error instead of silently
producing an empty tape. The tape format itself is venue-neutral (`RawFrame`/`DepthSnap`/`PrintEvent`).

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

`--md-export` is the offline bridge from `.plmd` to v2 CSV (or canonical Parquet with `--format parquet`) that `--research` and `--backtest` auto-detect. Default `--format auto` preserves the CSV behaviour; `--format parquet` writes `<code>.parquet` and `<code>.prints.parquet`. It walks a collector directory, splits one file per instrument, sorts by the monotonic receive clock so night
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
the input has one instrument, `--out` may be a file path with a `.csv`/`.parquet`
extension; an extensionless path is treated as a directory and created on demand
(required for multiple instruments). Alongside each snapshot file `<code>.csv`/`<code>.parquet` it writes the
matching sidecar `<code>.prints.csv` or `<code>.prints.parquet` (CSV columns
`exch_us,px,qty,aggressor,volume,turnover,seq`), with every reconstructed print
sorted on the same receive clock, so microstructure work sees each trade while
research and backtest keep reading the snapshot tape. The console
API exposes the same step as `POST /api/md-export` with
`{"src":"...","out":"..."}` (optional `"format":"csv|parquet|auto"`) and returns `rows`, `prints`, `files`, and `instruments`; the existing `/api/research` and `/api/backtest` accept the resulting CSV or Parquet through `"tape":"..."`, so the whole chain can be driven from the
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

CLI `--backtest` prints the FactorStrategy summary and exits. With `--web`, the
ops console opens afterwards; that hub may still warm a FullFlow tape pass so
manual tickets work, but the CLI result is the same-path block above it.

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

### Historical data formats and Parquet

Historical data now coexists in three layers: `.plt` (internal block tape for low-latency column-projected replay), `.mbo` (market-by-order `SameEvent` stream for queue-aware matching and exact depth replay), and `.parquet` (recommended standard interchange format with pitlane footer metadata, directly readable by pyarrow, DuckDB, Polars or DataFusion); `.csv` v1/v2 remains for import, export and diagnostics rather than being the only durable format. Quote/event columns, metadata keys, aliases, nanosecond normalization and float-price scaling are documented in the root `README.md` and `doc/API.md`.

The optional Apache Arrow C++ backend is controlled by `PITLANE_PARQUET` (default ON with auto-detection). When Arrow headers/libraries are absent a stub is built and `parquet_available()` returns false, so non-Parquet builds and CI remain usable. The backend lives in the cold-path `pitlane_parquet` static library only and never adds exceptions, RTTI or Arrow headers to the hot path.

Recording, conversion and export cover all formats:

```bash
cd pitlane-trading
# Record Parquet directly (the hot path keeps the lock-free CSV writer and
# converts/atomically renames at close)
../build/pitlane_trading --record run/tape.parquet conf/live.conf
# Internal/CSV/Parquet conversion (input detected by magic, output by extension)
../build/pitlane_trading --convert run/tape.csv --out run/tape.parquet
../build/pitlane_trading --convert run/tape.parquet --out run/tape.plt
../build/pitlane_trading --convert run/tape.plt --out run/tape.parquet
../build/pitlane_trading --convert run/tape.parquet --out run/tape.csv
../build/pitlane_trading --convert data/raw.mbo --out data/raw.parquet
../build/pitlane_trading --convert data/raw.parquet --out data/raw.mbo
# .plmd collector tree -> Parquet (also --format csv|parquet)
../build/pitlane_trading --md-export data/md_raw --format parquet --out data/parquet
# Research/backtests auto-detect .parquet/.plt/.mbo/.csv
../build/pitlane_trading --research --tape run/tape.parquet --out run/research.conf conf/live.conf
../build/pitlane_trading --backtest --tape run/tape.parquet --study run/research.conf conf/live.conf
```

Parquet `.plmd` export writes `<code>.parquet` per instrument and `<code>.prints.parquet` for reconstructed prints (event schema, `kind=Print`, `qty` as trade size, `aux`/`aux2` carrying original volume/turnover). The console `/api/tape/meta|rows|describe`, `/api/research`, `/api/backtest`, `/api/md-export` (accepts `"format":"parquet"`) and data quality/minute-bar endpoints accept Parquet, block and event tapes; the Data tab can inspect Parquet metadata, rows and statistics. Conversion writes through a temporary file and atomic rename, and damaged/truncated Parquet files are rejected with explicit errors.

Research/backtest review improvements: research jobs now compute and display out-of-sample (last 30%) `oos_n/oos_rank_ic/oos_turnover/oos_score`, with an OOS card on the Research tab; backtests add `sortino_ppm`, `calmar_ppm` and buy-and-hold `benchmark_return_ppm` shown on the Backtest tab, and the CLI gains `--fee-ppm` parity with web jobs; data quality, minute completeness and clean endpoints now accept Parquet quotes, block tapes and Parquet event prints. Existing CSV import and research/backtest/console behavior are preserved.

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

- `test` — the `tape`/`paper` gateways and the accounts tagged `test`. This is
  what `pitlane-trading` runs.
- `live` — the compiled live gateways (`ctp` or `xtp`, selected by `adapter`)
  and the accounts tagged `live`. The selected gateway only becomes startable
  when its hooks are linked in.

The mode is fixed for the session. The header shows a 测试/实盘 badge, and
`/api/gateways`, `/api/accounts`, `/api/status`, `/api/alarms`, and
`/api/clearing` return only that mode. Naming a gateway or funding account from
the other mode answers `409`, so one console cannot move live money from a test
login.

Tabs appear by role: viewer can read the systems, cross-market, strategies,
research, data, risk, and ops views; trader adds trade, products (including margin/credit),
algorithm, and portfolio; risk adds controls, alarms, and clearing; ops adds
gateway start/stop; admin adds accounts. Every `/api/*` call except `login` and `health` needs a bearer
token, so remote readers use `--web-bind 0.0.0.0` only on a trusted network.
A ticket price of `0` takes the opposite side of that product's latest tick; a
product the hub has no tape for answers `rejected: no quote for name N` instead
of pretending to fill.

#### Operator indicator board

The ops tab lists every health signal as its own row with a current value, a
warn band, a critical band, and a state, so a metric that is close to a limit is
visible before it alarms. Host rows come from the sampler; risk rows name the
aggregation axis (`product`, `account`, `strategy`, `product&strategy`,
`account&strategy`, `account&market`) and the bucket they cover. Clicking a
header sorts, and a tripped row is tinted. `GET /api/monitor` serves the same
data for a script or an external watcher.

A band left at zero never trips: a signal the deployment does not care about
reports ok rather than a false breach, and the warn band defaults to 80% of the
critical limit so the board agrees with the alarm ring.

#### Strategy risk exemption

A strategy that prices its own risk can skip the per-order gate: add its id to
`risk_exempt` in `run/ops.conf`. That covers the quantity and notional limits,
self-trade, the open/close blacklists, the board lot, and the T+1 settlement
rule. A market maker or a spread engine is the intended caller.

```
risk_exempt = mm-strat, arb-1
```

The venue-state gates still run. A halt, a pause, a dropped link, or a counter
book that is still recovering refuses an exempt strategy exactly as it refuses a
manual ticket, because those describe the venue rather than the order. Nothing is
silent either: `/api/status` and `/api/risk/precheck` report `bypassed`, and the
risk card lists the exempt ids with that count, so an unguarded strategy is
visible instead of merely missing from the reject totals. A manual ticket is
never exempt.

#### Trading hours

The console does not guess venue hours from the browser clock. `GET /api/session`
publishes one intraday ladder per session profile and the phase the visible
instrument is in: before the opening auction, the auction declaration (cancels
allowed or refused), the auction matching minute, the frozen window between the
auction print and the bell, continuous trading, the lunch break, the closing
auction, the after-hours fixed-price tail, or closed. The ladder comes from
`run/calendar.conf`, `session=` in `run/instruments.conf`, and the product
class: A-shares and ETFs carry the July 2026 closing auction and 15:00-15:30
after-hours tail; commodity futures open both the night and day sessions with a
20:55/8:55 declaration and a 20:59/8:59 matching minute, close the night per
product (02:30/01:00/23:00, container freight EC has no night), and cancel the
evening session before a statutory holiday; CFFEX index futures add a
14:57-15:00 closing auction while treasury futures trade to 15:15; HKEX half
days, listed options, and each CFFEX ladder stay separate. Built-in mainland
China and Hong Kong ladders are authored in venue-local UTC+08:00; the server
day builder checks weekends and holidays on each venue-local date, then clips
the overlapping venue spans into the server calendar day, so even a server west
of the venue (for example a New York server seeing the A-share Monday morning on
Sunday evening) keeps the correct schedule; custom profiles set their venue
timezone with `tz=`.

The header pill names the phase, the ticket banner repeats it with the next open
time and disables `下单` while the venue is shut, and `/api/order`, `/api/basket`,
`/api/algo`, and the netting apply answer `409` with the reason instead of
sending a ticket the venue would reject. A call auction and the after-hours tail
accept only a priced limit order: market, opponent-best and own-best modes are
refused, the ticket offers only day GFD there, manual/basket/algo/conditional
orders are rewritten to a day limit by `ManualBook`, and strategy intents that
bypass the console are rewritten at the counter with the same phase rule (XTP
`XTP_PRICE_LIMIT`, CTP `LimitPrice` + `GFD`). The matching minute takes no new
order, and the overnight tail of Friday's night session stays tradable through
the previous day's wrapping span until 02:30 on Saturday. Cancels are never
blocked, and a product this build does not model is never gated. `session_gate`
and `session_auction_price` in `run/ops.conf` switch the two rules off.

```
# run/calendar.conf
holiday = 20261001, 20261002
halfday = 20261224, 20261231
```

`run/accounts.conf` is `account = <id> <display> <class> <ccy> <cash> <test|live>`
where cash is in 1e-6 currency units, and `run/gateways.conf` is
`gateway = <id> <md|td> <adapter> <acct> <auto> [test|live] [conf=<adapter.conf>]`.
A trading row may carry its own `conf=` so one host can run several counters
with different broker sessions; one counter may serve several funding accounts,
and a ticket routes by the selected account. The same console and routing apply
when the roles run on separate machines with `--cluster`; the console overlays
the gateway state each host reports.
`run/instruments.conf` is
`instrument = <name> <class> <ccy> <tick> <mult> <margin_ppm> <fee_ppm> [min_fee=N] [stamp_ppm=N] [short=1] [gw=<id>] [close_fee_ppm=N] [close_today_fee_ppm=N] [fx_ppm=N] [session=<profile>]`,
with `min_fee` in whole currency units. `session=` pins the ladder (`astock`,
`astock-ah`, `hkstock`, `future-night-2300`, `index-future`, `bond-future`, ...)
or a custom profile from `run/sessions.conf`; without it the class and the code
decide. A new counter or an overseas venue does not need a core change: define a
named ladder in `run/sessions.conf` as
`profile = <id> [tz=+09:00|-05:00|local] [weekend=sat,sun|none] [calendar=shared|none] HH:MM-HH:MM:<kind> ...`
where `kind` is `a` auction, `n` auction_nocancel, `m` auction_match, `c`
continuous, `b` break, `x` close_auction, `h` after_hours, or `p` pre_open; an
end before its begin wraps midnight. `tz` shifts venue-local times to the
server clock, `weekend` lists the weekdays treated as weekends, and only
`calendar=shared` inherits `run/calendar.conf` holidays (custom profiles default
to `none`). The console rebuilds and publishes the frames at startup, reload,
hot config, and new instruments; the XTP/CTP gateways also read `session=` pins
from `run/instruments.conf` plus `run/sessions.conf` (override paths with
`PITLANE_SESSIONS_CONF` / `PITLANE_INSTRUMENTS_CONF`), so manual and strategy
orders share one venue phase without reimplementing scheduling per adapter; a
new adapter can also call `VenuePhaseCache::bind_profile`. See
`conf/sessions.conf.example`. `close_fee_ppm` overrides the commission
on a close (close-yesterday), `close_today_fee_ppm` overrides it further on a
same-day close (`-1` falls back), and `fx_ppm` is the rate from the product
currency into the account's base currency (`0` uses 1:1 and flags `fx_missing`).
The example ships 8 products across
A-share, HK, futures, options, US, ETF, and bond so the products tab can be
grouped by class. Product 1 is a future (`short=1`) because the paper strategy
sells it; a product without `short=1` cannot sell past its net long, and `Rms`
says so in the ticket ack.

Automatic risk control and the strategy breaker both have configurable switches and thresholds, and a reload of `run/ops.conf` applies them live. The console risk page's breaker-policy card uses `GET/POST /api/risk/breaker` to show the effective values, edit them, write only those keys back to `run/ops.conf`, and hot-reload immediately without a process restart:

- The 1 Hz post-trade risk guard is controlled by the `risk_guard` master switch; setting it to 0 disables automatic blocks and halts while manual halt/resume stays independent. `max_daily_loss`, `max_drawdown_ppm`, and `max_reject_ppm` each disable their rule when zero (the reject-ratio rule requires at least 20 counter orders and maps the threshold to `BlockNew`, with a warning at half). A `max_daily_loss`/`max_drawdown_ppm` `Halt` cancels everything and latches; `resume_risk` in `/api/control` clears both the `RiskGuard` latch and the RMS halt. `stale_tick_us = 0` disables the stale/market-data check. `max_jump_ppm` belongs to the per-product market safety ladder and is off at zero.
- The strategy consecutive-reject breaker uses `strategy_breaker` (switch), `strategy_reject_limit` (consecutive rejects, default 20), and `strategy_pause_us` (cooldown microseconds, default 30,000,000). It covers the built-in `--full` strategy and every console `strategies.conf` instance (both pair and single-leg strategies count rejects) with independent state; manual tickets are never affected, and `stop` then `start` resets that instance. Setting `strategy_breaker = 0` or reloading it off drops the pause gate immediately.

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
older than two seconds trips its own bit. The CPU share is reported as user,
system, idle, and iowait, with iowait read out of idle rather than summed into it:
a box whose order path shares a device with the WAL or the tape can read "95%
idle" while it stalls. `mon_iowait_ppm` in `run/ops.conf` sets that limit and
defaults to 0, which leaves it unmonitored.

`GET /api/roles` reports each role's heartbeat age from the shared block, shown
as a table under the process inventory. It exists because a supervisor watches
`waitpid`: a role that exits is noticed at once, but a role that is alive and
wedged keeps a valid pid and looks healthy while it stops producing fills. A role
that never stamped reads `unknown` — absent, not broken — so a single-process
desk shows an empty table rather than a permanent fault, and `role_stale_us` in
`run/ops.conf` sets how long silence has to last before a role counts as stalled
(five seconds by default, against a heartbeat written at least once a second). In the paper replay reconciliation is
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

Live failures are reported with the counter error id in `run/wire.log`. For
CTP the common cases are expired password (`141`), wrong password (`3`),
missing authentication, contract not trading in this session, or settlement not
confirmed (`90`). For XTP Pro they are trader login auth-server failure
(`12100010`), quote login auth-server failure (`12110001`), client-id conflict
or invalid id, and shareholder-card/market mismatch; a failed login logs
`[td] login fail` / `[md] login fail` with the SDK `error_id` and `error_msg`.

SimNow expires passwords periodically. When the trader front returns `141`,
set `new_password` in `conf/adapters/ctp.conf` (at least 10 characters and 3
character types). The gateway answers with `ReqUserPasswordUpdate`, then logs
in again with the new password. Once that succeeds, replace `password` with the
new value and remove `new_password`; the account password really changes, so
update any other tool that uses the same account.

The instrument list must contain contracts that are still listed on the
trading day reported by the front (e.g. `au2612,ag2612` in late 2026); expired
contracts subscribe successfully but never tick.
