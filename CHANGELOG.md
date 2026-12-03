# Changelog

## 1.0.0

Current release state. This release combines the single-host console and desk
feature set with cross-host deployment, multiple trading gateways, and multiple
funding accounts behind one counter.

### Cross-host deployment

One host can now run only the roles it needs, and a dedicated consensus daemon
replicates the order path between machines.

### Consensus and relay

- `pitlane_consensus` is a new executable: one daemon per host, with its own
  fixed-capacity Raft log (`include/pitlane/cluster/raft.hpp`), a CRC-checked
  unit datagram mesh (`transport.hpp`), and a durable term/vote/entry store
  (`wal.hpp`). Election uses a randomized timeout, commit needs a majority of
  the configured nodes, and a follower that falls outside the quorum stops
  advancing its commit index.
- The daemon bridges the desk edges named in `conf/cluster.conf`: engine hosts
  read intents and write reports, gateway hosts read reports and write intents,
  feed hosts write quotes and subscriptions. A record stays in its ring until
  the log accepts it, and a retried Submit is deduplicated by request id, so a
  leader change cannot place the same intent twice.
- Market data bypasses the log: quotes travel as their own datagram type, so a
  quote burst never waits for a quorum. The market board is sent as sequence-
  tagged chunks and reassembled on the engine host; seats are republished once a
  second as idempotent rows, so the console sees the feed's market view.
- The mesh has two transports: plain UDP and an optional Aeron client compiled
  with `PITLANE_AERON` and `PITLANE_AERON_ROOT`. Both carry the same frames; the
  Aeron path needs the C media driver running. The integration test exercises
  the UDP path, and the Aeron wrapper is checked against the C driver.
- `pitlane_trading --role engine|td|md` takes `--cluster FILE` and publishes to
  the relay reader only for edges whose peer is remote. Without `--cluster` the
  co-located `--mp` desk keeps the previous reader masks and behaviour.
- One trading host may run one `--role td` process that owns several counters:
  `gateways = <id>[,<id>...]` creates a client or paper venue per counter, and
  every intent is routed by `acct`. A counter may carry several funding
  accounts; the legs share one intent cursor and report per account.
- Gateway liveness and operator start/stop travel beside the log as small
  idempotent frames (`GwState`/`GwCmd`). The engine console overlays the rows on
  `gateways.conf`, so a counter on another machine shows `running` or `stopped`,
  and the start/stop button reaches the process that owns it. The account trade
  gate reads the same rows, so stopping one counter rejects only its accounts.
- Two feed hosts may each own part of the board; the engine merges snapshots by
  instrument name instead of letting the second feed erase the first one.
- `paper` and `tape` are available as host-side adapters, so the same
  cross-host topology can be exercised offline without a broker session.
- `engine_hosts` selects the engine policy. With one engine its daemon forwards
  intents through any leader; with several, an engine trades only while its own
  node leads, and the local daemon stops reading the intent ring on a follower.
  A distributed engine books every account in `accounts.conf`; `account` in the
  cluster conf only names the console default. Its local book follows the
  committed report stream, and it skips the local gateway order-index adoption.

### Tests and configuration

- `tests/cluster/check.cpp` covers election, replication, leader loss, catch-up,
  no-quorum refusal, snapshot compaction, wire framing, UDP source filtering,
  and WAL replay/conflict rewind.
- `pitlane_trading_test_cluster` runs three daemons in one process over loopback
  UDP with three separate desks and proves an intent reaches the gateway host
  and a report returns to the engine host exactly once.
- `conf/cluster.conf.example` and `run/cluster-{engine,gw,md}.conf` describe a
  three-node example layout; the configuration accepts up to five nodes so the
  engine, several trading gateways, and several feed gateways can each have
  their own machine. It can be exercised on a single machine with distinct
  `PITLANE_WORK_DIR` values.

### Single-host console and desk

#### Web console

- The Market tab pairs a sortable, filterable watchlist with the chart. It is
  backed by one `GET /api/quotes` read of the fixed quote rings, shows session
  open/high/low/change and tick count, and keeps the chart, ticket, and depth on
  the same selected product.
- The Cross-market tab reads `GET /api/ah` and shows each configured A/H pair
  with both prices, the FX quote, the dividend-adjusted A price, the premium,
  and the change since the previous sample, above the equal-weight average.
  Pairs come from `run/ah.conf`; H-side cash and bonus shares adjust the A leg
  before the premium is taken.
- The Clearing tab shows the day-end pipeline above the cash and corporate
  action forms. Five step pills carry import, clear, evaluate, verify, and
  report state plus an application code; the position check compares clearing
  net quantity with the trading book and lists every difference. The read form
  never writes, while the run button writes the snapshot and closes the report
  step; a settle clears the cached report state.
- The console adds one products workspace with a class selector (futures,
  stocks, HK, options, ETF, bonds, US). It filters quotes, positions, and orders
  by instrument class, shows class parameters and a depth chart beside the book,
  and sends through the same direct ticket and risk gate. The market watchlist
  gains a trend sparkline and the risk tab an equity curve; a one-level book
  falls back to bid/ask size bars instead of an almost empty curve.
- The Trade tab adds an account KPI strip, a quote board, quick price buttons
  (opponent, bid, ask, last, upper/lower limit where a depth book exists), a
  quantity stepper with flat shortcuts, a notional and margin estimate, an
  optional order confirmation, and a fill-progress order blotter with cancel-all.
- The Algorithm tab carries the TWAP/VWAP, conditional, chase, basket-netting,
  and unlock tickets. A searched instrument that is not subscribed yet can be
  selected directly; the feed subscribes it on demand and the quote and depth
  appear without editing a static list. The Portfolio tab carries pair orders,
  packages, and file import. The Margin/credit tab reads broker credit limits
  and submits the securities-credit business axis (margin buy, short sell,
  cover, repay, subscribe, redeem) through the same order endpoint.
- Positions gain per-row close and reverse actions that submit through the same
  manual order path and risk gate.
- The header shows the local clock and trading-session badge; tab, instrument,
  timeframe, and funding account are persisted; keyboard shortcuts cover tab
  switching (`Alt+1`..`9`/`0`), buy/sell (`b`/`s`), instrument search (`f`),
  refresh (`r`), and help (`?`, `Esc`).
- `GET /api/quotes` is documented in both web API guides. The watchlist, the
  quote board, and the products workspace read it once per refresh instead of
  polling one product at a time.

#### Kernel and desk

- C++17 kernel built around one `PITLANE1` memory-mapped desk: fixed-size
  quotes, intents, reports, execs, cash, and hold rows, with one writer per ring
  and fail-closed publishing.
- `Intent` carries `biz` and `px_mode` inside the 56-byte frame; `Report` is 64
  bytes and echoes the force-close reason and business kind.
- `Off` follows the seven CTP codes exactly: `Open 0`, `Close 1`, `ForceClose 2`,
  `CloseToday 3`, `CloseYday 4`, `ForceOff 5`, `LocalForceClose 6`.
- `Biz` covers ordinary trade, margin buy, short sell, buy-to-cover,
  sell-to-repay, subscribe, redeem, cash repay, return stock, odd-lot transfer,
  collateral in/out, lock, unlock, split, and merge.
- `Style::BestFive`, `PxMode::OppBest`, `PxMode::OwnBest`, and `Hedge::Covered`;
  option exercise and abandon travel on `desk/execs`.
- Backtests run on `MatchingKernel` through `KernelLane`; paper mode stays on
  `PaperVenue`. Quotes seed the top of book as synthetic Day orders, v1/v2 tape
  phases drive call auctions, and a call-to-continuous transition calls
  `uncross` before publishing the auction fills.
- V2 CSV tapes add optional `last_qty` and `phase` columns; v1 seven-column
  tapes remain valid and default to continuous trading.
- `DepthSnapshot` and `DepthFeed` provide a venue-neutral five-level L2 seam;
  `Center` forwards it to `KernelLane` or `PaperVenue::set_levels`.
- `Rms` runs between the strategy and the trading path: factor signal -> EMS
  parent and slices -> `Rms` and `PreTradeGuard` -> `Oms` -> venue. Manual,
  basket, algo, and strategy orders share the same gate.
- The clearing layer adds `clear/fx.hpp` (three-tier ladder, mark-to-market,
  largest-first unsettled-PnL settlement), `clear/eval.hpp` (fixed valuation-row
  merge by seven dimensions plus dual-basis mark), `clear/follow.hpp` (target
  quantity, weight, assigned, and replay modes; fixed, long-value, gross-value,
  and fund-share scale; theoretical PnL routes; custody fill; attribution;
  model/live NAV track), `clear/fund.hpp` (unit and class NAV, A/B subscription
  correction, custody alignment and backfill, high-water drawdown, custody fee
  deltas, margin interest, year carry), `clear/pipeline.hpp` (import, clear,
  evaluate, verify, report with prerequisite closure, failure blocking, and
  downstream invalidation), and `clear/verify.hpp` (position, trade-cost, and
  unit-NAV reconciliation against broker and custody). `study/ah.hpp` adds
  dividend-adjusted A/H premium with a dual-market session gate and carry.
  Every table is fixed-capacity, every step saturates, and no call allocates.

#### Execution and operations

- `Oms`, `Ems`, `Sor`, `Pms`, `Rms`, `PreTradeGuard`, `IdMint`, WAL, snapshots,
  and tail telemetry cover the full order lifecycle.
- `OpsKind::RiskLimits` with `GET`/`POST /api/risk/limits` lets the console read
  and override every live `RmsLimits` field, the halt flag, and the precheck
  flag; `StatusSnapshot::risk` publishes them and `/api/status` renders `rms`.
  An accepted override is persisted to `<ops.conf dir>/risk.limits` and loaded
  before the first order, so a restart cannot silently restore the defaults.
- The RMS cash gate follows the counter: once the ledger replies, `Available`
  converted through the `instruments.conf` multiplier and initial-margin rate
  replaces the configured value, and a snapshot older than 30 seconds fails
  closed. Instruments without a margin rate use full notional. Paper and
  backtest keep the configured fallback. Closing orders skip the gross
  long/short caps, so a hedged account can always reduce risk.
- A strategy that receives 20 consecutive order rejections enters a 30-second
  cooldown and raises a critical alarm; manual tickets keep working. Every
  console strategy instance carries the same breaker independently.
- Upstream subscriptions can be withdrawn. `POST /api/instruments/unsubscribe`
  and `PL_CMD_UNSUBSCRIBE_CODE` call `UnSubscribeMarketData`, remove the seat
  immediately, and recycle the row after a two-second grace. Expiry runs on the
  feed loop and removes the `InstMap` entry under its seqlock, so a quiet
  instrument does not pin a seat until the next tick.
- The clearing book is seeded from the counter position snapshot when the live
  book is adopted, split into yesterday/today lots, so a restart no longer
  shows a phantom recon difference against PMS. Its fixed capacity is 16 names
  and 256 lots, enough for a busy multi-product day without folding early.
- `ctp.acct` is checked against `accounts.conf` at startup when the console is
  enabled; an unknown account refuses to trade instead of booking the test row.
- `StatusSnapshot` and `/api/status` expose `ack_timeouts`, `life_timeouts`, and
  `pull_timeouts`.
- The console closes the loop from tape to running strategy: factor research,
  backtests with equity and drawdown curves, block tapes, strategy instances,
  manual and algo tickets, pair packages, credit, clearing, accounts, and risk.
  The market tab pairs a sortable watchlist with the chart, and the trade tab
  carries an account strip, quote board, and a fill-progress order blotter.
- Conditional orders: a fixed-size book on the trading thread arms on last,
  bid, or ask crossing a trigger price, then fires once through the same manual
  direct path (pause/stop gate, quantity and notional caps, rate limit, and RMS).
- Chase orders: a fixed-size book keeps one child at the opposite touch and
  re-prices it after a configurable step, or takes once per remainder without
  re-pricing; stopping cancels the working child.
- `GET /api/cond`, `POST /api/cond`, `GET /api/chase`, and `POST /api/chase`
  expose both books; the Trade tab adds cards to arm/cancel conditions and
  start/stop chases, with the existing i18n and polling.
- `--record-block FILE` writes a block tape per subscribed instrument so the
  Data tab can load a live session; `--record` still writes the CSV quote tape.
- Night sessions stay on one clock: a block tape adds a day when `exch_us`
  wraps at midnight, and the CSV readers keep the post-midnight rows for
  research, backtests, and history; the CTP trading adapter confirms the
  settlement notice before the night and morning opens and after a `90`
  rejection, so a resident process keeps trading across the trading-day switch.

#### Adapters and tooling

- CTP market-data and trading adapters forward offsets, price types, hedge
  flags, business kinds, and exercise requests without rewriting them; anything
  the counter cannot accept is refused locally with a denied report.
- `pitlane-trading` runs paper, backtest, research, full-flow, and resident live
  console stages; the block tape, C ABI, and `python/pitlane` wrappers share the
  same formats.
- Live orders have one writer: `--live` requires `--full` or `--serve`,
  `--bench-hot` is measurement-only, and `FullFlow` reserves and settles cash
  from the account `cash` field instead of a fixed notional ceiling.
- `ctest` covers the desk, books, order layers, ops, study, adapters, tape, C
  ABI, and the trading stages.
- The trading gateway keeps a fixed durable index of live orders
  (`run/orders.idx`), written before every send. After settlement it reconciles
  the day's counter orders and trades, adopts working rows, finishes closed
  ones, prices the fill gap the previous gateway never delivered, and blocks new
  orders until the reconcile completes. The engine adopts the same rows and
  applies the gap after seeding positions, so a restart neither loses a working
  order nor counts a fill twice. The queries are streamed and matched against the
  index row by row, so a busy day cannot overflow a staging buffer; a
  gateway-only restart bumps a shared epoch that re-holds and re-reconciles an
  engine that kept running; a failed reconcile backs off and retries on its own
  and escalates after several attempts; position snapshots are adopted only when
  every nonzero row has a price, with the settlement price as the fallback, and
  an engine and console in the same process release new orders only after that
  snapshot is seeded. Unmatched working orders are escalated and, with
  `recover_orphan_grace_ms`, withdrawn after the grace window.
