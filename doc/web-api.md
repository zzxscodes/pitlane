# pitlane web API

The console in `pitlane-trading/client/index.html` and any other client talk to the hub over
HTTP/1.1 JSON on the port given by `--web` (default `8080`, loopback only unless
`--web-bind` is set). There is no separate admin socket.

Everything sits under `/api/`. Requests and replies are `application/json`
except `/api/health` (plain text) and `/api/login`, which may also be sent as a
form.

## Sessions and modes

`POST /api/login` takes `{"user":"admin","password":"...","mode":"test"}` or
`mode:"live"` and returns `{"code":0,"token":"...","role":"...","perms":N,
"mode":"test","user":"..."}`. Send the token as `Authorization: Bearer <token>`
on every other call; the console also stores it in a cookie. `POST /api/logout`
drops it.

A session is bound to the mode it logged in with. Gateway, account, alarm,
position, and clearing lists are filtered by that mode, and a request that
names an account or gateway of the other mode fails with `409` instead of
falling back. `GET /api/me` reports `user`, `role`, `perms`, and `mode`.

Permission bits decide which calls succeed: a call without the needed bit
answers `403`. `viewer` may read market, risk, and ops views; `trader` adds
tickets; `risk` adds control, alarms, and clearing; `ops` adds gateway control;
`admin` adds user management.

Errors are JSON `{"code":N,"msg":"..."}` with an HTTP status of `400`, `401`,
`403`, `404`, or `409`. Ticket and control replies also carry `code` and `msg`
with HTTP `200` when the request itself was well formed — check both. A `POST`
may carry no body; actions that only need the query string work that way, and
query values are percent-decoded.

## Market

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/symbols` | market | Products that currently have a series |
| `GET /api/instruments` | market | `{instruments:[{name,code,class,ccy,tick,mult,margin_ppm,fee_ppm,min_fee,stamp_ppm,short,session,tif}]}`; `tif` is a bit mask of the time-in-force values the counter honours (1 IOC, 2 FOK, 4 day), so a cash counter that only takes day orders does not get a FAK it would silently turn into a day order |
| `GET /api/instruments/search?q=au%202612&limit=20` | market | Fuzzy search over the counter catalog: `{code,query,catalog,ready,matches:[{name,subscribed,code,label,product,exchange,class,tick,mult}]}`. `name>0` means this process subscribed it and can trade it directly; `0` is a candidate that the client subscribes on selection. The gateway fills the catalog once with `ReqQryInstrument` after its book reconcile and publishes it to the shared block; paper mode reports `ready=0` and the client falls back to the configured names |
| `POST /api/instruments/subscribe` | market | Upstream decides what the feed subscribes: `{"code":"rb2612"}`. The request enters a bounded queue; the market-data process assigns the next name, calls `SubscribeMarketData`, and publishes the seat to the shared block. The client polls the search until `name>0`, then reads `/api/quotes?name=N` and `/api/depth?name=N`. The total is capped by the feed's 1024 fixed seats; later requests are refused |
| `POST /api/instruments/unsubscribe` | market | Releases one seat by `{"name":N}` or `{"code":"rb2612"}`. The feed calls `UnSubscribeMarketData`, removes the code from the seat board immediately, and recycles the row after a 2-second grace so late frames cannot land on the next instrument. A strategy can do the same through `PL_CMD_UNSUBSCRIBE_CODE` |
| `GET /api/quotes?name=N` | market | Latest book for every configured product in one call: `{quotes:[{name,code,class,ccy,has,ts,bid,ask,last,bid_qty,ask_qty,open,high,low,ticks,change_ppm}]}`; `has=0` means no quote yet. The optional `name` pins that instrument in the quote table and appends a row even when it is not in `instruments.conf` |
| `GET /api/session?name=N` | market | `{ymd,sec,gate,auction_price,calendar,fresh,rows:[{id,profile,session,half,spans:[{b,e,kind,order,cancel}]}],phase:{name,session,kind,order,cancel,known,modelled,next_begin_sec,span_end_sec}\|null}`. One ladder row per session profile in use, plus the phase the given instrument is in at the server's `sec` of the day. `kind` is `pre_open`, `auction`, `auction_nocancel`, `continuous`, `break`, `close_auction`, `after_hours`, or `closed`; `order` and `cancel` say whether the venue takes each right now; `known` is 0 when no span covers the second; `modelled` is 0 for a product the build does not gate, so the console never blocks it; `fresh` is 0 until the trading thread has published today's frames. The console polls this once a second for the visible instrument |
| `GET /api/ah` | market | A/H pairs from `run/ah.conf`: `{pairs:[{a,h,a_px,h_px,fx_ppm,a_adj,premium_ppm,chg_ppm,has}],avg_ppm,chg_ppm,count,ts}`; the premium is dividend-adjusted A over H times FX |
| `GET /api/accounts` | market | `{accounts:[{num,id,name,class,ccy,cash,env,gateways:[...],td_running}]}`; only accounts of the current session mode |
| `GET /api/series?name=1&tf_ms=60000&src=live&limit=240` | market | `{bars:[{ts,open,high,low,close,volume}],last:{...}}`; `src=tape` reads the recorded tape |
| `GET /api/ticks?name=1&limit=300` | market | Recent ticks from the live ring |
| `GET /api/history?name=1&since_us=0&until_us=0&limit=300` | market | Ticks read back from the tape file |

`name` is the numeric product id from `run/instruments.conf`.

`GET /api/quotes` is the single source for the watchlist and the trade quote
strip: each request walks the fixed quote rings once instead of polling one
product at a time. `open`, `high`, and `low` come from the first tick and the
extremes currently in each ring, `change_ppm` is measured from that first tick,
and `ticks` is the ring sample count. The optional `name` pins that instrument in
the table and appends a row, so a contract subscribed from the counter catalog
shows a quote immediately.

## CTP depth, prints and latency

The CTP market-data adapter decodes each depth frame, maintains the book
incrementally, rebuilds prints and fans them out; the console reads the same live
view. Without CTP (paper mode) `available` is 0 and the counters stay at 0.

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/market/book` | market | `{available,decoded,decode_err,prints,books,stale,crossed,rebuilds,fan_sinks,book:[{name,status,event,levels,exch_us,last,upper,lower,imbalance_ppm,snaps,updates,rebuilds,stale,crossed,bid:[[px,qty]x5],ask:[[px,qty]x5]}],ticks:[{name,aggressor,exch_us,px,qty,volume}]}`; slot 0 is the selected instrument and the rest are the most recently updated books (four total), plus the last twelve prints |
| `GET /api/market/prints` | market | Same payload, named for print consumers |
| `GET /api/perf/hops` | market | `{scale_on,md:{stages:[{stage,n,min_ns,p50_ns,p99_ns,max_ns,over}],total},ops:{...}}`; `md` is the market-data thread (wire in → decode → book → fanout), `ops` is the console beat loop |
| `GET /api/perf/baseline?tolerance_ppm=200000` | market | Per-line comparison `{rev,base_rows,cur_rows,regressed,diffs:[{name,base_p99,cur_p99,delta_ppm,regressed,missing}],current}` |
| `POST /api/perf/baseline` | gateway | Writes the current profile to `<conf dir>/perf-baseline.txt`, returns `{code,rows,path}` |
| `GET /api/perf/procs` | market | `{procs:[{name,stamp_us,stages:[{stage,n,min_ns,p50_ns,p99_ns,max_ns,over}],total}]}`. One row per process, same histograms as `/api/perf/hops`. `engine` is the console beat. With a shared block, the market-data gateway id, each trading gateway id, and `stratN` are the ledgers those processes publish about once a second. `stamp_us` is 0 for a ledger read in this process |

Percentiles come from magnitude histograms and return the bucket lower edge. `over`
counts samples above that stage budget; the market-data budgets are 4us decode,
4us book, 4us fanout and 16us end to end.

## Seats, logs, canary and replay

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/ops/seats` | market | `{n,seats:[{id,name,broker,exchange,channel,state,enabled,orders,rejects,reconnects,window,last_us}],channels:[{name,seats}]}`; a single `paper` seat is reported when no gateway exists |
| `POST /api/ops/seats?action=start\|stop\|fault&id=1` | gateway | Start, stop or simulate a fault; returns `{code}` |
| `GET /api/risk/history?since=US` | risk view | `{points:[{ts,place,cancel,place_amt,cancel_amt,count_ppm,amount_ppm,tripped,worst}]}`, oldest first, one row per reporting beat (a bounded ring). The console draws orders and cancels as bars and the count cancel ratio as a line, so a spike can be told from a slow drift |
| `GET /api/apps` | ops view | `{loaded,running,not_running,missing,apps:[{name,role,order,depends,path,config,python,enabled,begin_min,end_min,health,site,managed,pid,params,drift,control,node,local_node}]}` from `run/apps.conf` merged with the role processes the local supervisor publishes, joined with live gateway state and the `app-host` agent. `health` is one of `running`/`stopped`/`failed`/`missing`/`disabled`/`unknown`. `managed=1` means the row is controllable: `control=exec` is spawned by the local `app-host`, `control=role` is a supervisor-owned md/engine/td/strat/collector-host/app-host process; `pid` is the process and `config` is the main config it actually reads (the system conf, or `apps.conf` / `gateways.conf` for the two host roles). `drift=1` means the process is still up but the file's `params=` no longer matches what it was started with. `not_running` counts enabled rows that are stopped or failed, and `missing` is counted apart |
| `GET /api/app/config?name=...` | Gateway | The files the process actually reads: `{name,role,pid,state,managed,node,local_node,files:[{key,path,exists,truncated,text}]}`. `key=main` is the process's main config: its system conf, or `apps.conf` for `app-host` and `gateways.conf` for `collector-host`; `key=extra` is the counter conf resolved from `adapter=` / `adapter_conf=` for md/td/collector. For a process on another host the console asks that host's daemon over the cluster mesh and reports `remote:1`; the paths are the ones published by the owning process, never a local path with the same name |
| `POST /api/app/config` | Gateway | `{"name","main":"...","extra":"...","restart":0\|1}` writes those two resolved files; `restart=1` also queues a restart for the process. A remote process is written by the daemon on its own host, which resolves the adapter conf there and queues the restart on that host's command board. Returns `{code,msg,saved,restarted,main}` |
| `GET /api/roles` | ops view | `{live,stalled,stale_us,roles:[{name,state,age_us}]}` read from the shared block: each role's heartbeat age, `state` one of `live`/`stale`/`unknown`. A role that is alive but wedged keeps a valid pid, so the host supervisor's `waitpid` never sees it; the age is the only signal that separates a stall from a slow role. A role that never stamped is `unknown` (absent, not broken) and is not counted, and no shared block (a single-process paper run) returns an empty list |
| `GET /api/monitor` | ops view | `{level,rows,tripped,gen,indicators:[{name,key,group,axis,mode,current,warn,critical,level}]}`. One row per signal with its own warn and critical band and a derived `level` (0 ok, 1 warn, 2 critical), so a metric that is close to a limit is visible before it alarms. `group` is `host`, `flow`, `risk`, `counter`, or `app`; risk rows also name the aggregation `axis` (`product`, `account`, `strategy`, `product&strategy`, `account&strategy`, `account&market`) and the `key` of the bucket. `mode` is `below` for a ceiling and `above` for a floor. The board is rebuilt once a second on the trading thread |
| `GET /api/sites` | Ops view | One row per `monitor.conf` site: `{weekday,minute,stale_us,alerting,configured,sites:[{id,name,machine,begin_min,end_min,week_begin,week_end,enabled,state,apps,expected,running,down,missing,report_age_us,members:[...]}]}`. `state` is `up`/`warn`/`stale`/`starting`/`off-hours`/`off-week`/`disabled`; neither `off-week` nor `off-hours` counts toward `alerting`, because a deployment absent outside its hours is not a fault. `expected` counts only the apps whose own `window=` is open and `down` is how many of those are not up, so a day-session strategy does not make its site look broken at night. A `site=` that names nothing in the file is reported as its own group under that raw id rather than dropped |
| `GET /api/groups` | Ops view | `{configured,groups:[{name,accounts,gross,net,largest,max_gross,max_net,max_acct,gross_headroom,net_headroom,breach,halted,members:[acct]}]}`, each `group` row folded from the current positions and marks; `breach` is `ok`/`gross`/`net`/`account`/`halted`/`multiple`, and a group holding nothing still reports its ceilings |
| `GET /api/monitor/bands?axis=...&bucket=...` | Risk view | `{axis,bucket,limits,bands:[{name,warn,critical,source}]}`, both bands per risk indicator plus where they came from: `conf` from `monitor.conf`, `compiled` for the built-in default. A `_ppm` suffix on the indicator name does not affect the match |
| `GET /api/monitor/history?axis=...&bucket=...&name=...&since=N&limit=N` | Risk view | `{axis,bucket,name,source,points:[{ts,current,warn,critical,level}]}`, the samples of one indicator in one bucket taken by this process, oldest first; `source` is `ring` or `file`. Asking without a bucket returns the published slot index instead |
| `GET /api/monitor/conf` | Ops view | `{path,apps_path,history_path,sites:[...],limits:[...],groups:[...]}`, the whole monitoring configuration exactly as the page edits it |
| `POST /api/monitor/conf` | Gateway | `{"action":"reload"\|"site"\|"site_remove"\|"group"\|"group_remove"\|"limit"\|"limit_remove",...}`, written back to `run/monitor.conf` and taking effect at once; `site` and `group` replace by id or name instead of appending |
| `POST /api/monitor/export` | Risk view | Writes the per-bucket samples to `run/monitor-history.csv` (or the `path` in the body) and returns the row count |
| `POST /api/app` | Gateway | `{"action":"add"\|"update"\|"remove"\|"reload","name",...,"exec","args","params"}` edits `run/apps.conf` and writes it back; a `depends` naming a process that is not listed is refused. Also `{"action":"start"\|"stop"\|"restart","name"}`: queued on the shared command board for the local `app-host` agent or the supervisor. A row with `exec=` is run by the agent; a role row published by the supervisor (md/engine/td/strat/collector-host/app-host) is started, stopped or restarted by the supervisor. Anything else is refused with `app has no exec=, not managed by this host`; without a shared board the call is refused with an explicit reason |
| `GET /api/logs/search?q=...&level=info\|warn\|error&kind=order\|risk\|ops\|market\|perf&since=N&limit=100` | ops view | `{n,lines:[{seq,ts_us,level,kind,text}]}`; case-insensitive substring, newest first, `limit` capped at 200 |
| `GET /api/canary` | market | `{state,gate_ok,routed,ok,rejects,reject_ppm,avg_slip,plan:{id,version,pct_ppm,min_samples,max_reject_ppm,max_slip}}` |
| `POST /api/canary?action=plan\|promote\|rollback&pct_ppm=&min_samples=&max_reject_ppm=&max_slip=` | gateway | Plans, promotes or rolls back; bucketing is a stable hash of the request sequence |
| `GET /api/replay?at_us=0&limit=20` | market | `{state,from_us,to_us,cursor_us,speed_ppm,progress_ppm,frames,ticks:[{ts_us,bid,ask,px}]}`; `at_us` defaults to the cursor |
| `POST /api/replay?action=load\|play\|pause\|stop\|seek\|step\|speed&from_us=&to_us=&at_us=&speed_ppm=&delta_us=` | ops view | The cursor is only written and advanced on the HTTP thread; the trading thread never touches it |

`load` without `from_us`/`to_us` takes the first and last timestamps of the first
series. `step` advances tape time in microseconds, not tick counts.

## Tape

The console's Data tab uses these calls to inspect a block tape on disk; any
other client with market permission can do the same.

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/tape/meta?path=run/tape.plt` | market | `{code:0,path,kind:"block|mbo|csv",versions,blocks,symbol,rows,bytes,first_ts,last_ts,last_version}` |
| `GET /api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100&cols=255` | market | block: `{code:0,version,rows,total,ticks:[{ts,bid,ask,last,bid_qty,ask_qty}]}`; MBO: `ticks:[{ts,exch,local,name,kind,seq,id,px,qty,side,act,last}]` |
| `GET /api/tape/describe?path=run/tape.plt&version=0` | market | `{code:0,version,rows,cols:[{name,min,max,last,mean}]}`; eight columns for a block tape, event-field stats and per-kind counts for an MBO tape |

`path` is resolved against the hub's working directory. A path that escapes it
with `..`, or a file that is neither a block tape nor an MBO tape, answers `400`;
a missing file answers `404`. `kind` is `block` for a block tape, `mbo` for a
recorded market-by-order event tape, and `csv` for a CSV dump.
`versions`, `blocks`, and `last_version` describe the commit chain, while
`rows`, `bytes`, `first_ts`, and `last_ts` describe the latest version.

`version` defaults to 0, which means the latest committed version; any other
value must be in `1..versions`. `since` and `until` are inclusive bounds on
`exch_us` and 0 means no bound. `offset` and `limit` apply after the time
filter, and `limit` is clamped to 500. `cols` is the tape column bitmask; 0 or
an omitted value selects every column, and only the requested columns are
emitted. In the reply, `ts` is the exchange timestamp `exch_us` in
microseconds, and `total` is the number of rows in that version before
`limit`.

A futures night session crosses 00:00, where CTP's `exch_us` drops back by a
day. A block tape is written on a continuous session clock: rows from 00:00 on
carry one extra day, so 00:30 reads as the microsecond value of 24:30.
Within a block, across blocks, and in `first_ts`/`last_ts` and
`since`/`until`, the axis stays monotonic. A block tape also stores a
date-qualified `local_us` column next to `exch_us`. CSV dumps are joined the
same way when read for research, backtests, and history, so a `--record` file
that crosses midnight keeps its rows after 00:00.

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/meta?path=run/tape.plt'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/describe?path=run/tape.plt&version=0'
```

## Trading

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/status` | market | Sealed snapshot: `state`, `md_up`, `td_up`, `halted`, `note`, counters, risk (`net_qty`, `unrealized`, `equity`, `drawdown`, `rejects`), `rms` (same as `GET /api/risk/limits`), host, mode-filtered `pos` and `orders`; each order row carries `src` (0 manual, 1 auto strategy) |
| `POST /api/order` | trade | `{"name":1,"side":1,"qty":2,"px":0,"acct":"sim-test","off":0,"biz":0}`; `side` 1 buys, 2 sells; `px` 0 takes the opposite touch of that product; `off` follows the order axis: 0 open, 1 close, 2 force-close, 3 close-today, 4 close-yesterday, 5 force-off, 6 local-force-close (use 3 to close today's SHFE-style position); `biz` 0–15 is the business axis (0 plain trade, 1–6 margin buy, short sell, buy-to-cover, sell-to-repay, subscribe, redeem, 7–15 local postings that the direct console order refuses). A ticket the venue would refuse is answered `409` with `{"code":N,"msg":"session ...","phase":"...","session":"...","next_begin_sec":S,"sec":T}`, where `code` 1 closed, 2 break, 3 pre-open, 4 no-cancel, 5 this phase refuses a market order, 6 unknown; `gate = 0` in `run/ops.conf` disables the refusal and `session_auction_price = 0` drops the limit-price rule |
| `POST /api/basket` | trade | `{"legs":[{"name":1,"target":5},{"name":2,"target":-3}],"acct":"sim-test"}`; `target` is the desired net quantity; at most 8 legs per request |
| `POST /api/algo` | trade | Create: `{"action":"create","name":1,"side":2,"qty":4,"horizon_ms":2000,"slice_ms":500,"t0":0,"style":"twap\|vwap","curve":"1,2,4,3","min_slice":0}`. `style` defaults to TWAP; VWAP takes positive volume weights in `curve` (up to 16 segments, empty means flat), and `min_slice` merges sparse slices into fewer windows. `t0:1` opens then unwinds to the entry net. Control: `{"action":"pause\|resume\|cancel","id":7}`, or `{"action":"update","id":7,"qty":6,"horizon_ms":3000,"slice_ms":500}` (omitted fields keep their value). The response carries `id` |
| `GET /api/cond` | market | Sealed snapshot of both auto books: `{"cond":[...],"chase":[...]}`; each row carries `id`, `name`, `code`, `side`, `qty`, `state` (`armed`, `working`, `done`, `rejected`, `cancelled`), the trigger or step fields, and the child tag |
| `POST /api/cond` | trade | Arm: `{"name":1,"side":1,"qty":1,"trig":0,"trig_px":7800000000,"px":0,"tif":2}`; `trig` 0–1 is last ≥ or ≤, 2–3 ask ≥ or ≤, 4–5 bid ≥ or ≤; `px` 0 takes the opposite touch when it fires, and the ticket then uses the direct-order path with every gate. Cancel: `{"action":"cancel","id":3}` |
| `POST /api/chase` | trade | Start: `{"name":1,"side":1,"qty":2,"step_px":0,"interval_ms":500,"take":0,"tif":2}`; keeps one child at the opposite touch, re-prices after a `step_px` move (`0` = one tick), and `take:1` sends once per remainder without re-pricing. Stop: `{"action":"stop","id":4}` cancels the working child. The response carries `id` |
| `POST /api/basket-netting` | trade | `{"rows_a":[{acct,counter,name,side,qty}],"rows_b":[...]}` pairs opposite sides across two baskets by account+counter+name; returns `{matched_qty,match_rows,remain_a,remain_b,...}` — preview/export only, never sends |
| `GET /api/file-order` | ops view | Status of the drop-folder scanner from `run/file-order.conf`: `{enabled,auto_send,watch_dir,backup_dir,last_file,last_rows,last_sent,last_err,files_ok,files_bad}` |
| `POST /api/file-order` | trade | `{"action":"reload"}` re-reads `run/file-order.conf` without a restart |
| `POST /api/netting` | trade | `{"scope":1,"lot":1,"apply":0,"rows":[{"name":1,"side":1,"qty":2}]}`; `scope` 1 is account and counter, 2 is the account, 3 is the name; `apply=1` sends one IOC per net leg |
| `POST /api/unlock` | trade | `{"name":1,"long_qty":600,"short_qty":400,"lot":1,"clip":0,"px":0,"apply":0}`; pairs the smaller side, `clip` caps each leg |
| `POST /api/pair/order` | trade | `{"a_name":1,"a_side":1,"a_qty":1,"a_px":3500000000,"b_name":3,"b_side":2,"b_qty":1,"b_px":3400000000,"fx_ppm":1000000,"apply":1}`; sends A then B, `fx_ppm` only scales the spread preview |

`acct` is the account id from `run/accounts.conf` and must belong to the login
mode. A ticket that the risk layer refuses answers `code:1` with the reason in
`msg`, for example `rejected: short not allowed on 2 (0 available)` or
`rejected: no quote for name 3`.

## Research, backtest, and strategies

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/system` | market | Overview: `state`, `halted`, `mode`, `md_up`, `td_up`, `quotes`, `equity`, `drawdown`, `uptime_us`, `snapshot`, `gateways{total,running,failed}`, `strategies{total,running}`, `research{state,id,rows}`, `backtest{state,id}`, `alarms{critical,warn}`, `pre{rules,active,accts}`, `web{port}` |
| `GET /api/research` | market | Latest research job: `{code,id,state,started_us,done_us,rows_n,note,same_fills,best,rows}`. `same_fills` is the fill count from replaying the chosen factor on the same FactorStrategy as the strategy seat; -1 when that replay did not finish |
| `POST /api/research` | ops view | `{"tape":"...","name":1}`; `tape` defaults to the console tape; `202 {code:0,msg:"queued",id:N,state:"queued"}` |
| `POST /api/research/apply` | gateway | Writes `work_dir/research.conf` from the best row (the ops.conf directory when work_dir is unset): `{code:0,msg:"applied",path,kind,window,sign,threshold_ppm,horizon}` |
| `GET /api/backtest` | market | Latest backtest metrics plus `curve_n` and `curve:[{t,eq,dd}]`, at most 512 points |
| `POST /api/backtest` | ops view | `{"tape","name","kind","window","sign","threshold_ppm","qty","fee_ppm","cash"}`; `mode:1` selects the passive maker and accepts `maker_join`, `maker_min_edge`, `maker_adverse`, `maker_max_ahead_ppm`, `maker_max_net`, `maker_cooldown_us`. An explicit missing tape returns `400 tape not found`; only an empty tape and empty default tape use the synthetic demo. `202 {code:0,msg:"queued",id:N,state:"queued"}` |
| `POST /api/md-export` | ops view | `{"src":".plmd file/dir","out":"csv file/dir"}`; exports one quote CSV per instrument plus `<code>.prints.csv`; `200 {code:0,msg:"ok",files,instruments,rows,prints,skipped,out}` |
| `GET /api/strategies` | market | `{code:0,strategies:[...]}` for this mode |
| `GET /api/pair` | market | `{code:0,pairs:[...],n:N,packages:[{id,state,state_name,name_a,name_b,ratio_ppm,qty_a,qty_b,filled_a,filled_b,remain_a,remain_b,fx_ppm,note}],pkg_n:N}` for this mode; `pairs` come from the spread engine, `packages` are manual pair packages |
| `POST /api/pair` | trade | Manual pair package: `{"action":"create","name_a":1,"name_b":3,"qty_a":10,"ratio_ppm":1500000,"fx_ppm":1000000,"note":"..."}`; `update` takes `id` plus any of `qty_a`, `ratio_ppm`, `fx_ppm`, `note`; `cancel`, `close`, `fill` take `id`, and `fill` also `leg` (1=A, 2=B) and `qty`. Answers `{code,msg,id,state}` |
| `POST /api/strategy` | trade | `{"action":"add\|remove\|start\|stop\|pause\|resume","id":"s1"}`; `add` also needs `acct`, `instrument`, `kind`, `window`, `sign`, `threshold_ppm`, `qty`, `cooldown_ms`, and for kind 9 `instrument_b` and `ratio_ppm`; `202 {code:0,msg:"queued"}` |

Research and backtest requests go to one job-worker thread. Poll the matching
`GET` until `state` is `done` or `failed`. The worker reads a fixed request ring;
a full queue answers `503 {code:5,msg:"job queue busy"}`. A missing field answers
`400` with `code:1` and `missing <field>`; no token answers `401`; a missing
permission bit answers `403`. The sweep scores the first 70% of the tape and
picks its threshold and sign there. When no tape file exists the worker runs a
deterministic synthetic tape and marks `note` `synthetic`.

`kind` is 1..9: Return, Momentum, Volatility, ZScore, Ema, Rsi, Ofi, Imbalance,
Pair. `sign` is 1 or -1, `window` is 2..256, and `threshold_ppm`, `qty`, `fee_ppm`, and
`cash` are positive. A research row carries `kind`, `window`, `horizon`, `n`,
`ic`, `rank_ic`, `hit`, `turnover`, `icir`, and `score`; `best` adds `sign` and
`threshold_ppm`.

Strategy rows and counts are filtered by the session's mode, and a command that
names another mode's instance is refused by the registry. `start`, `stop`,
`pause`, and `resume` change one slot; `remove` clears it; `add` refuses a
duplicate id or a ninth instance. A row carries `id`, `state`, `state_name`,
`kind`, `window`, `sign`, `acct`, `instrument`, `threshold_ppm`, `qty`, `factor`,
`position`, `signals`, `orders`, `rejects`, `realized`, `unrealized`, `shared`,
`last_sig_us`, `started_us`, and `note`. `shared` marks an account and instrument
used by more than one instance, where PnL stays at account level. An instance
prices orders from its factor sign and threshold with `cooldown_ms` between
signals and sends them through `submit_manual`, so `Rms`, `Oms`, and `Pms` see
them like any manual ticket. A pair row keeps the single-leg fields but fills
them from the A leg and adds `instrument_b`, `ratio_ppm`, `position_b`,
`spread`, `mean`, `sd`, `pair_ready`, `rounds`, `wins`, `losses`, `timeouts`, and
`stop_hits`; `factor` carries the pair z-score in ppm. `GET /api/pair` renders
the same instances as a dedicated table.

`strategies.conf` sits beside `ops.conf`:

```
strategy = <id> <acct_id> <instrument> <kind> <window> <sign> <threshold_ppm> <qty> <cooldown_ms> [test|live] [b=<instrument_b> ratio=<ppm>] [auto]
```

`b=` and `ratio=` apply to kind 9; `auto` starts the instance on the first
trading beat so a deployed strategy runs through the console's tape replay.

It is read at startup; `add` and `remove` change this process only and do not
rewrite it. `/api/research/apply` writes `factor_kind`, `factor_window`,
`factor_sign`, `signal_ppm`, `horizon_bars`, `samples`, `ic_ppm`, `rank_ic_ppm`,
`hit_rate_ppm`, `turnover_ppm`, and `score_ppm` into `research.conf`; the file is
read by the strategy seat from `work_dir/research.conf` on its next start. The console's backtest action carries the same factor into the page that runs that FactorStrategy.

```
curl -s -H "Authorization: Bearer $TOKEN" localhost:8080/api/system
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/research \
  -d '{"tape":"run/tape.csv","name":1}'
curl -s -H "Authorization: Bearer $TOKEN" localhost:8080/api/research
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/research/apply
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/backtest \
  -d '{"kind":2,"window":16,"sign":1,"threshold_ppm":10,"qty":1,"fee_ppm":20,"cash":1000000}'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/strategy \
  -d '{"action":"add","id":"s1","acct":"sim-test","instrument":1,"kind":2,"window":4,"sign":1,"threshold_ppm":10,"qty":1,"cooldown_ms":1000}'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/strategy \
  -d '{"action":"start","id":"s1"}'
```

## Risk and operations

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/alarms?since=N` | risk view | Alarms newer than cursor `N` for this mode, plus the next cursor |
| `POST /api/alarms/confirm` | risk control | Confirming an alarm clears it. `{seq:N}` acknowledges one entry; an empty body clears every alarm raised so far. A cleared watermark is not a mute: an alarm raised afterwards reports normally. An unknown seq is refused with `400`. Returns `{code,msg,cleared_upto,cursor}` |
| `GET /api/risk/precheck` | risk view | Pre-trade limits, blacklist sizes, active-order count, halt flag, per-account 1 s / 10 s order, cancel, notional, and ratio counters, plus `exempt` (the strategy ids that skip the per-order gate) and `bypassed` (how many orders have skipped it) |
| `GET /api/events?since=N` | ops view | Audit records newer than `N`, plus the next cursor: `{events:[{seq,kind,code,msg,ts,user,req,rsp}],cursor}`. `user` is the operator that sent the command and `req` a short request digest (`direct name=1 buy qty=2 px=...`), joined from the HTTP thread by sequence; `rsp` is the reply text, so a rejection shows the reason, not only its code |
| `GET /api/gateways` | ops view | Gateways of this mode: `state`, `note`, `acct`, `auto`, `available` |
| `POST /api/gateway` | gateway | `{"action":"start\|stop\|restart","id":"sim-td"}`, same mode only. `restart` stops and starts, which is how an adapter picks up its own conf again |
| `GET /api/table/<name>` | ops view | A reference table, where `<name>` is `blacklist`, `products`, `traders`, `rates`, `indicators`, `roles`, or `appversions`: `{path,rows,items:[...]}`. Each of these lived in a database and is a file here (`run/blacklist.conf` and so on); `path` says where |
| `POST /api/table/<name>` | gateway | `{"table":<name>,"action":"set\|remove",...}` edits one row and writes the file back. `blacklist` reaches the pre-trade guard before the request returns, so the next order is gated by the new list; `rates` is identified by both `from` and `to`; `appversions` is idempotent on `sn`, so replaying a serial updates rather than appends |
| `GET /api/risk/acct` | risk view | `{path,rows,global:{...},accounts:[{acct,id,counter,counter_id,...}]}`: one **complete** pre-trade rule set per account (optionally per counter) with the same meaning as the global rules in `ops.conf` (an omitted key is that rule off, not inherited). `counter` is the 1-based venue index and `counter_id` its gateway id; resolution order is counter row → account row → global |
| `POST /api/risk/acct` | risk control | `{"acct":1,"counter":"ctp-td","max_notional":"500000,700000",...}` writes `run/risk-acct.conf` and pushes at once; `counter` may be a gateway id or a numeric index, and omitting it applies to every counter of that account. `{"action":"remove","acct":1,"counter":"..."}` drops that override |
| `POST /api/site` | gateway | `{"action":"start\|stop\|restart","id":"<site>"}` cycles every process bound to that subsystem in `apps.conf`, in `order` for start and restart and in reverse for stop; returns `{code,action,site,apps:[{name,role,status}],ok,failed,unmanaged}`, where `unmanaged` means this host's gateway table does not own that process and is not a failure |
| `POST /api/control` | risk control, reload gateway | `{"action":"pause|resume|halt|resume_risk|reload|cancel_all|stop"}`; `stop` is live-only |
| `GET /api/credit` | market | Credit terms per account of the mode: `{code:0,accounts:[{acct,id,class,ccy,source,asset_balance,total_debt,fund_debt,stock_debt,assure_ratio_ppm,finance_quota,finance_left,shortsell_quota,shortsell_left,long_qty,short_qty,special_short}]}`; `source` is 0 none, 1 counter, 2 manual |
| `POST /api/credit` | risk control | `{"action":"set","acct":1,"asset_balance":...,"total_debt":...,"fund_debt":...,"stock_debt":...,"finance_quota":...,"shortsell_quota":...,"assure_ratio_ppm":...}` or `{"action":"clear","acct":1}`; writes `<ops.conf dir>/credit.conf` |
| `GET /api/risk/limits` | risk view | Live in-process Rms limits and layer flags: `{code:0,rms:{max_order_qty,max_order_notional,max_pos_long,max_pos_short,max_daily_notional,price_band_ppm,tick_size,lot_size,max_orders_per_sec,max_live_orders,halted,precheck}}` |
| `POST /api/risk/limits` | risk control | Overrides only the fields present in the body, keeps the rest, refuses negatives: `{"max_order_qty":...,"max_order_notional":...,"max_pos_long":...,"max_pos_short":...,"max_daily_notional":...,"max_orders_per_sec":...,"max_live_orders":...,"price_band_ppm":...,"tick_size":...,"lot_size":...}`; posted to the trading thread as `OpsKind::RiskLimits` and persisted to `<ops.conf dir>/risk.limits`, which startup loads before the first order |
| `GET /api/users` | users | Accounts with role and enabled flag |
| `POST /api/user` | users | `{"action":"add|remove|role|password|enable|disable","user":"...","password":"...","role":"viewer|trader|risk|ops|admin"}` |

`cancel_all` pulls every working order on every gateway of the mode. `halt`
stops the strategy but leaves the gateways up; `stop` takes the trading
gateway down. A withdraw is a request, not a local erase: during an exchange
auction, before the counter session responds, or while an order is already
matching, the local state may stay working until the counter acknowledges. Poll
`GET /api/status` (its `orders` array) or repeat `cancel_all`; a rejected withdraw is reported in the
alarm ring.

The RMS cash gate is the counter's `Available` once the ledger has replied,
converted through the contract multiplier and the initial-margin rate from
`instruments.conf`. The configured `cash` is only the fallback before that first
reply, and a snapshot older than 30 seconds fails closed. Instruments without a
margin rate use full notional. Closing orders skip the gross long/short caps;
opening orders still face them. `POST /api/risk/limits` writes `risk.limits`
next to `ops.conf`; delete that file to return to the compiled defaults. Each
console strategy instance also enters a 30-second cooldown after 20 consecutive
rejections, independent of the built-in strategy and manual tickets.

`POST /api/credit` is the manual/back-office channel while no credit adapter is
wired; once one exists it writes the same table with `source=1` and the console
needs no change. A zero `assure_ratio_ppm` is derived from assets over debt,
while a counter value is returned verbatim. Manual pair packages persist in
`<ops.conf dir>/packages.conf` and are restored on restart.

`/api/risk/limits` manages the Rms inside the trading thread: manual orders and
strategy children both pass through it per order, and `halt` stops there too.
Orders published straight onto the desk ring are treated as trusted producers
and skip Rms; that boundary is deliberate. The console can inspect and push
limits but does not move it.

## Clearing

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/clearing` | clearing | `{accounts:[report]}` with one entry per account of the mode |
| `GET /api/clearing?acct=1` | clearing | One account |
| `GET /api/clearing?acct=1&run=1` | clearing | Writes `run/clear-YYYYMMDD-<mode>.csv` and returns `{code,msg,path}` |
| `GET /api/clearing?acct=1&settle=1` | clearing | Writes the snapshot, marks open lots to the settlement price, rolls the day, returns `{code,msg,path,settle_us}` |
| `GET /api/clearing/pipeline` | clearing | Day-end pipeline: `{run,path,accounts:[{acct,id,have,ok,failed,skipped,pending,blocked,steps:[{i,state,code}],checked,bad,missing,worst,diffs:[{name,dir,clr,pms,diff,has_pms}],report}]}` |
| `GET /api/clearing/pipeline?run=1` | clearing | Runs import, clear, evaluate, verify, and report; writes the snapshot and closes the report step |
| `GET /api/clearing/trades?acct=1&since=0` | clearing | `{trades:[{seq,ts,acct,id,name,side,qty,px,fee,realized}]}` newer than `seq` |
| `GET /api/ledger` | risk | `{version,stamp_us,assets:[...],positions:[...]}` latest full counter snapshot; `?tier=`, `?acct=`, `?name=`, and `?direction=` narrow it, and a non-zero `direction` returns positions only. Amounts are whole units and prices use the 1e-4 scale |
| `POST /api/clearing/cash` | clearing | Body `{acct,action:"deposit"\|"withdraw",amount,ccy}`; returns `{code,msg,seq,acct}` |
| `GET /api/clearing/history?acct=1&days=8` | clearing | `{accounts:[{acct,id,days:[{day,settle_us,equity,unit_nav,cum_nav,pnl,realized,settled,fees,income,expense,trades,turnover,deposits,withdrawals}]}]}`, newest last, up to 32 |
| `GET /api/clearing/period` | clearing | `{accounts:[{acct,id,today,d7,d30,ytd}]}` |
| `POST /api/clearing/corp` | clearing | Body `{acct,name,event_id,kind,per10_cash,per10_stock,num,den,tax_ppm}`; `kind` 1 cash dividend, 2 stock dividend, 3 split/merge; returns `{code,msg,seq,acct}` |
| `POST /api/clearing/expense` | clearing | Body `{acct,action:"mgmt"\|"custody"\|"sales"\|"other"\|"interest",amount}`; a negative amount reverses; returns `{code,msg,seq,acct}` |
| `POST /api/clearing/shares` | clearing | Body `{acct,action:"subscribe"\|"redeem",shares}` at the pre-movement unit NAV; returns `{code,msg,seq,acct}` |
| `POST /api/clearing/reconcile` | clearing | Body `{acct,statement_a,statement_b,qty_tol,money_tol}`; reads the CSVs, returns `{code,path,count,qty_breaks,money_breaks,rows:[{name,present,qty:[i,a,b],equity:[i,a,b],dqty:[i-a,i-b,a-b],deq:[i-a,i-b,a-b],qty_bad,money_bad}]}` and writes the table |
| `GET /api/host/health` | risk view | `{code,stamp_us,level,bits,cpu_ppm,mem_ppm,load_ppm,threads,fds,disk_used_ppm,rx_bps,tx_bps,uptime_s,heartbeat_us,limits,detail}`; heartbeat age is computed on read |

A cash request is applied by the trading thread on its next beat, so allow about
a second before reading the new balance. `amount` is in whole currency units.
A withdrawal larger than the current cash balance is dropped by the book.

Corporate actions, accruals, and share movements travel through the same queue
and also return a sequence number. `event_id` must be unique per instrument:
replaying the pair is a no-op. `per10_cash` is in 1e-4 currency units and
`tax_ppm` is the withholding rate (100000 = 10%); a split or merge scales
`new = old * num / den`. A negative accrual reverses an earlier booking. A
statement is a CSV of `name,qty,equity,realized,unrealized` (money columns may
be omitted), and `statement_b` is optional. In `/api/host/health`, `level` 0/1/2
means ok, warn at 80% of a limit, and critical at the limit, and `bits` is the
OR of cpu 1, memory 2, disk 4, fds 8, heartbeat 16, and iowait 32. `detail`
splits the CPU share into `cpu_user_ppm`, `cpu_sys_ppm`, `cpu_idle_ppm`, and
`cpu_iowait_ppm`; iowait is read out of idle rather than summed into it, so a box
blocked on its disk does not report as idle. `cpu_ppm` keeps counting iowait as
not-busy, so an existing ceiling keeps its meaning, and `limits.iowait_ppm`
defaults to 0, which leaves that bit off.

A report carries `acct`, `id`, `cash_in`, `deposits`, `withdrawals`,
`cash_balance`, `cash_flow`, `equity`, `equity_settle`, `available`, `realized`,
`realized_settle`, `unrealized`, `unrealized_settle`, `today_pnl`, `total_pnl`,
`pre_equity`, `commission`, `stamp`, `margin`, `market_value`, `trades`,
`turnover`, `day_*` counters, `day_settled`, `settle_us`, `day_seq`, `shares`,
`unit_nav`, `peak_nav`, `drawdown_ppm`, `cumulative_nav`, `distributions_ppm`,
`income`, `expense`, `mgmt_fee`, `custody_fee`, `sales_fee`, `fin_interest`,
`shares_in`, `shares_out`, `net_flow`, `fx_missing`, `days[]`, `cash[]`,
`rows[]`, and `recon[]`. Amounts are whole currency units; `unit_nav`,
`peak_nav`, and `cumulative_nav` are ppm of one unit. Each row is one product
with `long`, `short`, `long_today`, `long_yday`, `short_today`, `short_yday`,
`avg_long`, `avg_short`, `realized`, `realized_settle`, `unrealized`,
`unrealized_settle`, `fees`, `margin`, `mv`, `commission`, `stamp`, `trades`,
`turnover`, `ccy`, `fx_ppm`, `mark`, and `settle_mark`. Row amounts stay in the
row's currency; the totals convert to the account's base currency. `days[]`
holds the four most recent settled days in this endpoint (use
`/api/clearing/history` for up to 32), `cash[]` up to eight recent cash
movements, and `recon[]` the per-product difference against `Pms`, which is
empty when the books agree.

The CSV has one row per product, with columns
`mode,acct,name,ccy,long,short,long_today,long_yday,short_today,short_yday,avg_long,avg_short,realized,realized_settle,unrealized,unrealized_settle,fees,margin,mv,mark,settle_mark,commission,stamp,trades,turnover,cum_nav,income,expense,net_flow`.

## Health

`GET /api/health` answers `ok` with HTTP `200` and needs no session. Use it for
a load balancer or a process supervisor.

`GET /api/host/health` needs the risk-view permission and returns the sampled
host state. The trading thread samples once per second and raises one link
alarm when the level moves up; the endpoint recomputes the heartbeat age against
the last beat, so a stalled loop shows up even though no new sample is being
produced.

## Example

```
TOKEN=$(curl -s -X POST localhost:8080/api/login \
  -d '{"user":"admin","password":"pitlane","mode":"test"}' | jq -r .token)
curl -s -H "Authorization: Bearer $TOKEN" localhost:8080/api/instruments
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/order \
  -d '{"acct":"sim-test","name":1,"side":1,"qty":1,"px":0}'
curl -s -H "Authorization: Bearer $TOKEN" 'localhost:8080/api/clearing?acct=1'
```
