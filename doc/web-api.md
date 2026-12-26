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
| `GET /api/symbols` | market | Products that currently have a series; unsubscribed rows with an empty code are omitted |
| `GET /api/instruments` | market | `{instruments:[{name,code,class,ccy,tick,mult,margin_ppm,fee_ppm,min_fee,stamp_ppm,short,session,tif,gw}]}`; `tif` is a bit mask of the time-in-force values the counter honours, and `gw` is the trading gateway id bound to the product (1 IOC, 2 FOK, 4 day), so a cash counter that only takes day orders does not get a FAK it would silently turn into a day order |
| `GET /api/instruments/search?q=au%202612&limit=20` | market | Fuzzy search over the counter catalog: `{code,query,catalog,ready,matches:[{name,subscribed,code,label,product,exchange,class,tick,mult}]}`. `name>0` means this process subscribed it and can trade it directly; `0` is a candidate that the client subscribes on selection. The gateway fills the catalog once with `ReqQryInstrument` after its book reconcile and publishes it to the shared block; paper mode reports `ready=0` and the client falls back to the configured names |
| `POST /api/instruments/subscribe` | market | Upstream decides what the feed subscribes: `{"code":"rb2612"}`. The request enters a bounded queue; the market-data process assigns the next name, calls `SubscribeMarketData`, and publishes the seat to the shared block. The client polls the search until `name>0`, then reads `/api/quotes?name=N` and `/api/depth?name=N`. The total is capped by the feed's 1024 fixed seats; later requests are refused |
| `POST /api/instruments/unsubscribe` | market | Releases one seat by `{"name":N}` or `{"code":"rb2612"}`. The feed calls `UnSubscribeMarketData`, removes the code from the seat board immediately, and recycles the row after a 2-second grace so late frames cannot land on the next instrument. A strategy can do the same through `PL_CMD_UNSUBSCRIBE_CODE` |
| `GET /api/quotes?name=N` | market | Latest book: `{quotes:[{name,code,label,class,ccy,has,ts,bid,ask,last,bid_qty,ask_qty,open,high,low,ticks,change_ppm,prev_close,lag_us}]}`; `has=0` means no quote yet. `label` is the catalog name when present. `prev_close` is the venue previous close (0 if the feed has none). `lag_us` is the age of the last tick. With `name=N` the response contains only that instrument, including a catalog seat that is not in `instruments.conf`. Without `name` every configured product is listed in one call. An unsubscribed seat with an empty code is reported with `has=0` and `code=""` |
| `GET /api/session?name=N` | market | `{ymd,sec,gate,auction_price,calendar,fresh,rows:[{id,profile,session,half,spans:[{b,e,kind,order,cancel}],prev_spans:[...]}],phase:{name,session,kind,order,cancel,known,modelled,next_begin_sec,span_end_sec}\|null}`. One ladder row per session profile in use (including custom `sessions.conf` profiles), plus the phase the given instrument is in at the server's `sec` of the day. `kind` is `pre_open`, `auction`, `auction_nocancel`, `auction_match` (the matching minute takes no new order), `continuous`, `break`, `close_auction`, `after_hours`, or `closed`; `order` and `cancel` say whether the venue takes each right now; `known` is 0 when no span covers the second; `modelled` is 0 for a product the build does not gate, so the console never blocks it; `prev_spans` carries the previous day's wrapping spans for the overnight tail; `fresh` is 0 until the trading thread has published today's frames. The console polls this once a second for the visible instrument |
| `GET /api/ah` | market | A/H pairs from `run/ah.conf`: `{pairs:[{a,h,a_px,h_px,fx_ppm,a_adj,premium_ppm,chg_ppm,has}],avg_ppm,chg_ppm,count,ts}`; the premium is dividend-adjusted A over H times FX |
| `GET /api/accounts` | market | `{accounts:[{num,id,name,class,ccy,cash,env,gateways:[...],td_running}]}`; only accounts of the current session mode |
| `GET /api/series?name=1&tf_ms=60000&src=live&limit=240` | market | `{bars:[{ts,open,high,low,close,volume}],last:{...}}`; `src=tape` reads the recorded tape |
| `GET /api/ticks?name=1&limit=300` | market | Recent ticks from the live ring |
| `GET /api/history?name=1&since_us=0&until_us=0&limit=300` | market | Ticks read back from the tape file |

`name` is the numeric product id from `run/instruments.conf`.

The trade and product tickets query `GET /api/quotes?name=N` for the selected
instrument only. `open`, `high`, and `low` come from the first tick and the
extremes currently in that ring. `change_ppm` is measured from `prev_close`
when the venue published one, otherwise from the first tick in the ring.
`lag_us` is the age of the latest tick. `ticks` is the ring sample count.
Passing `name` also pins a catalog seat so a contract subscribed from search
shows a quote immediately. Clicking a depth price fills the ticket.
The confirm dialog uses the same quote: if `lag_us` is above 3 seconds it
notes that the quote is stale, and if the ticket price is within 1% of the
book upper or lower limit it notes that the price is near the daily limit.
These notes stay on the confirm dialog and do not block the order.
A ticket price above the book upper limit, or below the lower limit, is
refused on the console and is not sent. A price equal to the limit is allowed.

## Gateway depth, prints and latency

The market-data adapter decodes each depth frame into the venue-neutral
`RawFrame`/`DepthSnap` types, maintains the ten-rung book incrementally,
rebuilds prints and fans them out; the console reads the same live view. The
built-in CTP and XTP Pro stock adapters implement this path (XTP ten-level
quotes fill `DepthSnap`, while the raw collector frame keeps the first five
levels), and any adapter exposing a raw feed publishes the same neutral book. Without a gateway (paper mode) `available` is
0 and the counters stay at 0.

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/market/book` | market | `{available,decoded,decode_err,prints,books,stale,crossed,rebuilds,fan_sinks,book:[{name,status,event,levels,exch_us,last,upper,lower,imbalance_ppm,snaps,updates,rebuilds,stale,crossed,bid:[[px,qty]x10],ask:[[px,qty]x10]}],ticks:[{name,aggressor,exch_us,px,qty,volume}]}`; slot 0 is the selected instrument and the rest are the most recently updated books (four total), plus the last twelve prints |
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
| `GET /api/apps` | ops view | `{loaded,running,not_running,missing,apps:[{name,role,order,depends,path,config,python,enabled,begin_min,end_min,health,site,managed,pid,params,drift,control,node,local_node}]}` from `run/apps.conf` merged with supervisor-published role processes, venue gateway processes (`control=gateway`), and the built-in single-process host (`control=builtin`: the `console` row and, on a single-process run, the `engine` row share the same PID; their `config` is the system conf and `managed=0`, so config is viewable/savable but the console process itself cannot restart itself), joined with live gateway state and the `app-host` agent; `running`/`not_running`/`missing` cover all of them. Each row also carries `builtin`. `health` is one of `running`/`stopped`/`failed`/`missing`/`disabled`/`unknown`. `managed=1` means the row is controllable: `control=exec` is spawned by the local `app-host`, `control=role` is a supervisor-owned md/engine/td/strat/collector-host/app-host process; `pid` is the process and `config` is the main config it actually reads (the system conf, or `apps.conf` / `gateways.conf` for the two host roles). `drift=1` means the process is still up but the file's `params=` no longer matches what it was started with. `not_running` counts enabled rows that are stopped or failed, and `missing` is counted apart |
| `GET /api/app/config?name=...` | Gateway | The files the process actually reads: `{name,role,pid,state,managed,node,local_node,files:[{key,path,exists,truncated,text}]}`. `key=main` is the process's main config: its system conf, or `apps.conf` for `app-host` and `gateways.conf` for `collector-host`; `key=extra` is the counter conf for md/td/collector: a gateway-specific `conf=` in `gateways.conf` wins, otherwise it is resolved from the system conf `adapter=` / `adapter_conf=`; the response also carries `gateway` and `builtin`. For a process on another host the console asks that host's daemon over the cluster mesh and reports `remote:1`; the paths are the ones published by the owning process, never a local path with the same name. In a single-process local host a running process is reported as `running`, not as `stopped` |
| `POST /api/app/config` | Gateway | `{"name","main":"...","extra":"...","restart":0\|1}` writes those two resolved files; `restart=1` also queues a restart for the process (gateway rows restart through the local command board; remote processes restart on their owning host). A remote process is written by the daemon on its own host, which resolves the adapter conf there and queues the restart on that host's command board. Returns `{code,msg,saved,restarted,main}` |
| `GET /api/roles` | ops view | `{live,stalled,stale_us,roles:[{name,state,age_us}]}` read from the shared block: each role's heartbeat age, `state` one of `live`/`stale`/`unknown`. A role that is alive but wedged keeps a valid pid, so the host supervisor's `waitpid` never sees it; the age is the only signal that separates a stall from a slow role. A role that never stamped is `unknown` (absent, not broken) and is not counted; md/td heartbeats fold the per-gateway shard beats so one-process-per-gateway deployments do not show unknown, and no shared block (a single-process paper run) returns an empty list |
| `GET /api/ops/attention` | ops view | Returns the ranked open-attention list for the current mode: `{code,stamp_us,env,count,critical,warn,info,truncated,items:[{sev,kind,code,target,detail,ref}]}`. It folds engine state and MD/TD channels (`system`), unconfirmed critical/warn alarms (`alarm`), failed gateways or auto-start gateways that are not running (`gateway`; a stopped manual gateway is an operator choice, not an issue), enabled process rows that are stopped/failed/missing or whose running parameters drifted (`process`; drift is only reported while the process runs), stalled role heartbeats (`role`; `unknown` is absent, not broken) and host thresholds (`host`, one item per tripped cpu/mem/disk/fds/heartbeat/iowait bit) into one actionable list. `sev` is `critical`/`warn`/`info`, `ref` is the alarm sequence or role heartbeat age in microseconds, `count` is the total after folding and `items` keeps at most 32 entries with `truncated` marking the cut. The rules live in the pure function of `ops/ops_attention.hpp` and are covered by the exhaustive/randomized `trading_ops_attention` model check; the console header and systems page render this list instead of repeating aggregate status counters on every tab |
| `GET /api/monitor` | ops view | `{level,rows,tripped,gen,indicators:[{name,key,group,axis,mode,current,warn,critical,level}]}`. One row per signal with its own warn and critical band and a derived `level` (0 ok, 1 warn, 2 critical), so a metric that is close to a limit is visible before it alarms. `group` is `host`, `flow`, `risk`, `counter`, or `app`; risk rows also name the aggregation `axis` (`product`, `account`, `strategy`, `product&strategy`, `account&strategy`, `account&market`) and the `key` of the bucket. `mode` is `below` for a ceiling and `above` for a floor. The board is rebuilt once a second on the trading thread |
| `GET /api/sites` | Ops view | One row per `monitor.conf` site: `{weekday,minute,stale_us,alerting,configured,sites:[{id,name,machine,begin_min,end_min,week_begin,week_end,enabled,state,apps,expected,running,down,missing,report_age_us,members:[...]}]}`. `state` is `up`/`warn`/`stale`/`starting`/`off-hours`/`off-week`/`disabled`; neither `off-week` nor `off-hours` counts toward `alerting`, because a deployment absent outside its hours is not a fault. `expected` counts only the apps whose own `window=` is open and `down` is how many of those are not up, so a day-session strategy does not make its site look broken at night. A `site=` that names nothing in the file is reported as its own group under that raw id rather than dropped; `report_age_us` is never negative and is at least 0 for a running local site |
| `GET /api/groups` | Ops view | `{configured,groups:[{name,accounts,gross,net,largest,max_gross,max_net,max_acct,gross_headroom,net_headroom,breach,halted,members:[acct]}]}`, each `group` row folded from the current positions and marks; `breach` is `ok`/`gross`/`net`/`account`/`halted`/`multiple`, and a group holding nothing still reports its ceilings |
| `GET /api/monitor/bands?axis=...&bucket=...` | Risk view | `{axis,bucket,limits,bands:[{name,warn,critical,source}]}`, both bands per risk indicator plus where they came from: `conf` from `monitor.conf`, `compiled` for the built-in default. A `_ppm` suffix on the indicator name does not affect the match |
| `GET /api/monitor/history?axis=...&bucket=...&name=...&since=N&limit=N` | Risk view | `{axis,bucket,name,source,points:[{ts,current,warn,critical,level}]}`, the samples of one indicator in one bucket taken by this process, oldest first; `source` is `ring` or `file`. Asking without a bucket returns the published slot index instead |
| `GET /api/monitor/conf` | Ops view | `{path,apps_path,history_path,sites:[...],limits:[...],groups:[...]}`, the whole monitoring configuration exactly as the page edits it |
| `POST /api/monitor/conf` | Gateway | `{"action":"reload"\|"site"\|"site_remove"\|"group"\|"group_remove"\|"limit"\|"limit_remove",...}`, written back to `run/monitor.conf` and taking effect at once; `site` and `group` replace by id or name instead of appending |
| `POST /api/monitor/export` | Risk view | Writes the per-bucket samples to `run/monitor-history.csv` (or the `path` in the body) and returns the row count |
| `POST /api/app` | Gateway | `{"action":"add"\|"update"\|"remove"\|"reload","name",...,"exec","args","params","node","gw_id","seat","launch"}` edits `run/apps.conf` and writes it back outside a cluster; a `depends` naming a process that is not listed is refused. In cluster mode an `exec=` row (or `launch=app`) is written to the target node's `apps.conf` through the `@host` config RPC, while a native role without `exec=` (`launch=role`, optional `node`/`gw_id`/`seat`) is written to that node's `<work_dir>/cluster_roles.conf` and forked by its daemon; `remove` checks the role manifest first and falls back to `apps.conf`. Also `{"action":"start"\|"stop"\|"restart","name","node"}`: queued on the shared command board/cluster mesh for the owning `app-host` agent or supervisor. A row with `exec=` is run by the agent; a supervisor-published role row (md/engine/td/strat/collector-host/app-host) is started, stopped or restarted by the supervisor. Anything else is refused with `app has no exec=, not managed by this host`; without a shared board the call is refused with an explicit reason |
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
| `GET /api/tape/meta?path=run/tape.plt` | market | `{code:0,path,kind:"block|mbo|csv|parquet",versions,blocks,symbol,rows,bytes,first_ts,last_ts,last_version}`; Parquet also reports `parquet_kind:"quote|event"`, `schema_version`, `instrument`; for `csv`, `rows`/`bytes`/`first_ts`/`last_ts` count valid rows and `versions`/`blocks`/`last_version` are 0 |
| `GET /api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100&cols=255` | market | block/Parquet quote: `{code:0,version,rows,total,ticks:[{ts,bid,ask,last,bid_qty,ask_qty}]}`; MBO/Parquet event: `ticks:[{ts,exch,local,name,kind,seq,id,px,qty,side,act,last}]`; Parquet `limit` is capped at 300 as well |
| `GET /api/tape/describe?path=run/tape.plt&version=0` | market | `{code:0,version,rows,cols:[{name,min,max,last,mean}]}`; eight columns for a block tape, event-field stats and per-kind counts for MBO/Parquet event, eight columns (including `local_us`/`last_qty`) for Parquet quote |

`path` is resolved against the hub's working directory. A path that escapes it
with `..`, or a file that is not a supported block/MBO/CSV/Parquet tape, answers `400`;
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

## Data quality, minute bars, and file checks

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/data/quality?path=run/data/quotes.csv&jump_ppm=&spread_ppm=&gap_us=&zero_vol=&kind=quote\|trade\|order&session=` | market | Quote/trade/order quality check: `{code,kind,path,rows,kept,dropped,gaps,first_ts,last_ts,last_min,last_max,volume,cfg:{jump_ppm,spread_ppm,gap_us,zero_vol},reasons:{...},rejected:[...]}`. Quotes accept CSV, block `.plt` and Parquet quote files; trades/orders accept CSV and Parquet event `kind=Print` files. CSV quote columns are `ts_us,bid,ask,last,bid_qty,ask_qty,volume`; ticks fill bid=ask=last. `session` drops ticks outside `astock`/`etf`/`future-day`/`future-night-2300`/`future-night-0100`/`future-night-0230` |
| `POST /api/data/clean` | clearing | Body `{path,kind,jump_ppm,spread_ppm,gap_us,zero_vol,out}`; filters quotes or ticks with the same config and writes CSV (default `<conf dir>/clean-YYYYMMDD-HHMMSS.csv`; `out` is resolved against the work dir and may not escape it), returning `{code,path,out,rows,kept,dropped,gaps,reasons}` |
| `GET /api/data/minbar?path=run/data/ticks.csv&prev_close=&up_limit=&down_limit=&start_min=&end_min=&close_px=&head=&tail=&limit=&eps=&session=` | market | Builds minute bars from a tick CSV (`ts,px,qty` or `ts_us`): `{code,path,ticks,bars,start_min,end_min,head_added,tail_added,windows:[5,10,30,60],bar:[...]}`. Optional `session` drops ticks outside the venue window before aggregation |
| `GET /api/data/complete?path=run/data/ticks.csv&start_min=&end_min=&session=` | market | Minute-bar completeness: `{code,path,ticks,bars,expect,missing,start_min,end_min,miss:[minute,...]}` listing minutes the window expected but the bar file did not produce (up to 64 shown) |
| `GET /api/data/score?path=run/data/daybar.csv&ref=run/data/daybar_ref.csv&thresh_ppm=10000` | market | Daily-bar quality versus a reference file: `{code,path,ref,rows,finite,low,low_ppm,low_quality,mean_ppm,thresh_ppm,score:[{name,err_ppm,missing_ref,low}]}`. `err_ppm` is the RMS of relative field errors; `low_quality` is set when at least 5% of finite names exceed `thresh_ppm` |
| `GET /api/data/fuse?paths=run/data/daybar.csv,run/data/daybar_b.csv&ref=run/data/daybar_ref.csv&kind=quote\|trade\|order` | market | Multi-source fuse: `{code,kind,sources,rows,pick:[{name,source,err_ppm}]}`. Quote/trade pick the lowest score versus `ref`; `kind=order` ranks sources by row count and does not require `ref` |
| `GET /api/data/checks?path=run/data_checks.conf` | market | Loads and evaluates the check list: `{code,path,loaded,now_us,trading_day,rows:[{id,name,path,enabled,ok,reasons,why:[...],age_us,rows,mtime_us,max_age_us,min_rows,same_day,trading_day}]}`. Without `path` it reads `data_checks.conf` in the conf directory; lines are `check = <id> <name> <path> [max_age_sec=][same_day=][min_rows=][trading_day=][enabled=]` with paths relative to the work dir |
| `GET /api/data/catalog?dir=run/data&max_age_sec=86400` | market | Local dataset catalog and lineage: `{code,dir,max_age_sec,count,items:[{path,kind,bytes,mtime_us,age_sec,fresh,rows,schema_ok,columns,note}]}`. Classifies `csv`, `tape-csv`, `tape-block`, `tape-mbo`, `parquet`, `conf`, ... from extension/header, checks quote/tick/bar CSV schemas, counts rows for bounded CSV files and Parquet footers, and reports freshness; read-only and bounded entry count |

Quality checks and cleaning parse each CSV once; minute bars aggregate with integer minutes, and rolling windows sum each window directly for determinism; row counts stream through 64 KB chunks. A `path` or `out` escaping the work dir returns `400`, as does an unreadable input file.

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/data/quality?path=run/data/quotes.csv'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/data/clean \
  -d '{"path":"run/data/quotes.csv","out":"run/clean.csv"}'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/data/minbar?path=run/data/ticks.csv&prev_close=99000'
curl -s -H "Authorization: Bearer $TOKEN" 'localhost:8080/api/data/checks'
```

## Trading

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/status` | market | Sealed snapshot: `state`, `md_up`, `td_up`, `halted`, `note`, counters, risk (`net_qty`, `realized`, `unrealized`, `equity`, `peak`, `drawdown`, `turnover`, `fees`, `rejects`, all money in whole currency; realized/unrealized/turnover come from the clearing book so cards and positions agree), `rms` (same as `GET /api/risk/limits`), host, mode-filtered `pos` (from clearing positions with today/yesterday split) and `orders`; each order row carries `src` (0 manual, 1 auto strategy) and `acct` (booking account number) |
| `POST /api/order` | trade | New ticket: `{"name":1,"side":1,"qty":2,"px":0,"acct":"sim-test","off":0,"biz":0}`; `side` 1 buys, 2 sells; `px` 0 takes the opposite touch of that product; `off` follows the order axis: 0 open, 1 close, 2 force-close, 3 close-today, 4 close-yesterday, 5 force-off, 6 local-force-close (use 3 to close today's SHFE-style position); `biz` 0–15 is the business axis (0 plain trade, 1–6 margin buy, short sell, buy-to-cover, sell-to-repay, subscribe, redeem, 7–15 local postings that the direct console order refuses). Cancel one working order: `{"action":"cancel","tag":N}` where `tag` is the order tag from `GET /api/status`. Cancel-all stays on `POST /api/control`. A ticket the venue would refuse is answered `409` with `{"code":N,"msg":"session ...","phase":"...","session":"...","next_begin_sec":S,"sec":T}`, where `code` 1 closed, 2 break, 3 pre-open, 4 no-cancel, 5 this phase accepts only a priced limit order (market/opponent-best/own-best refused), 6 the auction matching minute accepts no new order, 7 unknown; `session_gate = 0` in `run/ops.conf` disables the refusal and `session_auction_price = 0` drops the auction/after-hours limit-price rule; manual, basket, algo and conditional orders placed in a call auction are sent as day limit orders even if the request asked for IOC/FOK |
| `POST /api/basket` | trade | `{"legs":[{"name":1,"target":5},{"name":2,"target":-3}],"acct":"sim-test"}`; `target` is the desired net quantity; at most `basket_legs` legs per request (startup soft cap in `run/ops.conf`, default 32, max 64; excess returns 400 `too many legs`) |
| `POST /api/algo` | trade | Create: `{"action":"create","name":1,"side":2,"qty":4,"horizon_ms":2000,"slice_ms":500,"t0":0,"style":"twap\|vwap","curve":"1,2,4,3","min_slice":0}`. `style` defaults to TWAP; VWAP takes positive volume weights in `curve` (up to `algo_curve` segments, default 32, max 64, empty means flat), and `min_slice` merges sparse slices into fewer windows. `t0:1` opens then unwinds to the entry net. Control: `{"action":"pause\|resume\|cancel","id":7}`, or `{"action":"update","id":7,"qty":6,"horizon_ms":3000,"slice_ms":500}` (omitted fields keep their value). The response carries `id` |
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
| `GET /api/system` | market | Overview: `state`, `halted`, `mode`, `md_up`, `td_up`, `quotes`, `equity`, `drawdown`, `uptime_us`, `snapshot`, `gateways{total,running,failed}`, `strategies{total,running}` (same set as `/api/strategies`, including in-process and multi-process strategy seats), `research{state,id,rows}`, `backtest{state,id}`, `alarms{critical,warn}`, `pre{rules,active,accts}`, `web{port}`; `caps{basket_legs,basket_slots,algo_slots,algo_curve,cond_slots,chase_slots,netting_rows}` reports the clamped startup limits and `manual{baskets_active,algos_active}` the current manual parent counts |
| `GET /api/research` | market | Latest research job: `{code,id,param_hash,state,started_us,done_us,rows_n,note,same_fills,best,rows}`. `same_fills` is the fill count from replaying the chosen factor on the same FactorStrategy as the strategy seat; -1 when that replay did not finish; `best` includes out-of-sample validation `oos_n`, `oos_rank_ic`, `oos_turnover`, `oos_score` on the last 30%. The grid covers 12 factor kinds (1..8 and 10..13: return, momentum, volatility, z-score, EMA, RSI, OFI, imbalance, autocorr, range position, illiquidity, flow pressure; 9 is reserved for pair strategies) |
| `POST /api/research` | ops view | `{"tape":"...","name":1}`; `tape` defaults to the console tape; `202 {code:0,msg:"queued",id:N,param_hash,state:"queued"}` |
| `GET /api/research/factors` | market | Factor metadata: `{code,count,items:[{kind,name,min_window,desc}]}` shared by scripts, backtests and the console |
| `GET /api/jobs/history` | market | Recent job history (up to 16 research/factor/maker/portfolio entries): `{code,count,items:[{id,param_hash,kind,state,mode,factor_kind,window,sign,threshold_ppm,fee_ppm,cash,exec_mode,exec_bars,rebalance_bars,buckets,rebalance_threshold_ppm,max_spread_ppm,min_top_qty,slippage_ppm,allow_short,skip_locked,started_us,done_us,return_ppm,excess_ppm,trades,fees,rows_n,blocked,tape,note}]}`. `param_hash` is a deterministic hash of every request parameter for reproduction and de-duplication |
| `POST /api/research/apply` | gateway | Writes `work_dir/research.conf` from the best row (the ops.conf directory when work_dir is unset): `{code:0,msg:"applied",path,kind,window,sign,threshold_ppm,horizon}` |
| `GET /api/backtest` | market | Latest backtest metrics including `param_hash`, `mode`, `sharpe_ppm`, `max_dd_ppm`, `sortino_ppm`, `calmar_ppm`, `benchmark_return_ppm` (buy-and-hold), `excess_ppm`, `info_ratio_milli`, `win_ppm`, `exposure_ppm`, `rebalances`, `blocked`, `threshold_skips`, plus `dd:[{peak,trough,recover,depth,length,to_trough,recovery,peak_us,trough_us,recover_us}]` (top 8 episodes), `years:[{y,ret}]`, `months:[{y,m,ret}]`, `curve_n` and `curve:[{t,eq,dd}]` (at most 512 points) |
| `POST /api/backtest` | ops view | `{"tape","name","kind","window","sign","threshold_ppm","qty","fee_ppm","cash"}`; `mode:1` selects the passive maker (`maker_join`, `maker_min_edge`, `maker_adverse`, `maker_max_ahead_ppm`, `maker_max_net`, `maker_cooldown_us`); `mode:2` selects the realizable portfolio backtest with `exec_mode` (0 same-bar touch, 1 next-bar touch, 2 TWAP, 3 VWAP), `exec_bars`, `rebalance_bars`, `buckets` (1..10 staggered buckets, at most `rebalance_bars`), `rebalance_threshold_ppm`, `max_spread_ppm`, `min_top_qty`, `slippage_ppm`, `allow_short`, `skip_locked`. An explicit missing tape returns `400 tape not found`; only an empty tape and empty default tape use the synthetic demo. `202 {code:0,msg:"queued",id:N,param_hash,state:"queued"}` |
| `POST /api/md-export` | ops view | `{"src":".plmd file/dir","out":"CSV/Parquet file/dir","format":"csv|parquet|auto"}`; defaults to Parquet quote + `<code>.prints.parquet` for a `.parquet` single-file destination or explicit `format=parquet`, otherwise CSV + `<code>.prints.csv`; `200 {code:0,msg:"ok",files,instruments,rows,prints,skipped,out}` |
| `GET /api/strategies` | market | Unified strategy table `{code:0,strategies:[...]}` for this mode, merging the in-process registry and out-of-process seats from `mp_share` `seat_perf`; each row carries `id`, `origin` (`inline`/`seat`), `seat`, `state`, `state_name`, `kind`, `window`, `sign`, `threshold_ppm`, `qty`, `factor`, `position`, `signals`, `orders`, `rejects`, `fills`, `fill_qty`, `turnover`, `fees`, `wins`, `rounds`, `realized`, `unrealized`, `pnl`, `shared`, `last_sig_us`, `started_us`, `app`, `note` |
| `GET /api/strategy/series?id=&limit=120` | market | Per-strategy performance history `{code:0,series:[{id,origin,seat,n,points:[[ts_us,pnl,realized,unrealized,position,factor,orders,fill_qty,rejects],...]}]}`; optional `id` filters one strategy; `limit` defaults to 160 (max 512). The trading thread samples every ~500 ms into fixed 512-point rings (session-local) for both in-process single-leg/pair strategies and multi-process strategy seats. The unified shell calls it per system and prefixes ids with `<sys>:`, matching the merged keys of `/api/strategies` |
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
duplicate id or a ninth instance. A row carries `id`, `origin`, `seat`,
`state`, `state_name`, `kind`, `window`, `sign`, `acct`, `instrument`,
`threshold_ppm`, `qty`, `factor`, `position`, `signals`, `orders`, `rejects`,
`fills`, `fill_qty`, `turnover`, `fees`, `wins`, `rounds`, `realized`,
`unrealized`, `pnl`, `shared`, `last_sig_us`, `started_us`, `app`, and `note`.
A single-leg row's `realized`/`unrealized` comes from its own fill ledger
(average cost, marked at the latest mid), so it stays attributable even when
several instances share an account and instrument; `shared` still marks that
sharing, and `fees` comes from the account/instrument PMS and is account-level
in that case. PnL and turnover stay in 1e-4 price fixed-point units on the API;
the console converts them to CNY with the instrument `mult` (raw × `mult` /
1e4) and shows return in ppm as `pnl / turnover × 1e6`. A pair row keeps the single-leg fields but fills them from the A
leg and adds `instrument_b`, `ratio_ppm`, `position_b`, `spread`, `mean`, `sd`,
`pair_ready`, `rounds`, `wins`, `losses`, `timeouts`, and `stop_hits`; `factor`
carries the pair z-score in ppm. `GET /api/pair` renders the same instances as
a dedicated table. Out-of-process strategy seats publish `origin="seat"` rows
through the shared block: `seat` is the seat index and `app` is the managed
`run/apps.conf` process name (or supervisor `stratN`), which the console uses
to route stop/start buttons through `POST /api/app`; `PITLANE_APP_NAME` names
app-host-owned seats. An instance prices orders from its factor sign and
threshold with `cooldown_ms` between signals and sends them through
`submit_manual`, so `Rms`, `Oms`, and `Pms` see them like any manual ticket.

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
| `GET /api/gateways` | ops view | Gateways of this mode: `state`, `note`, `acct`, `auto`, `available`. In cluster mode rows reported by every node over the shared board are merged and `note` names the owning node. |
| `GET /api/cluster` | ops view | `{code:0,clustered,node,nodes,local_node,roles_conf}` with the local node, configured node count, and role manifest filename; a non-cluster deployment returns `clustered:0,nodes:1`. The front end uses this to show/hide the target/MD/TD node selectors in gateway and process forms |
| `POST /api/gateway` | gateway | `{"action":"start\|stop\|restart","id":"sim-td"}`, same mode only. `restart` stops and starts, which is how an adapter picks up its own conf again. Runtime configuration editing is also supported: `{"action":"add","id":"x-md","kind":"md","adapter":"paper","acct":"..."}`, `{"action":"add_pair","md_id":"x-md","td_id":"x-td","adapter":"...","acct":"...","new_acct":"...","new_inst_code":"SYN2"}`, `{"action":"update","id":"x-td",...}`, `{"action":"remove","id":"x-td"}`, `{"action":"reload"}`. The single-host multiprocess mode edits local files and triggers supervisor/engine/host-bridge hot reload; cluster mode additionally accepts `node`/`md_node`/`td_node`, writes the configuration to the target host over the `@host` RPC, and updates that node's `cluster_roles.conf` (only the trailing gateway row can be removed) |
| `GET /api/table/<name>` | ops view | A reference table, where `<name>` is `blacklist`, `products`, `traders`, `rates`, `indicators`, `roles`, or `appversions`: `{path,rows,items:[...]}`. Each of these lived in a database and is a file here (`run/blacklist.conf` and so on); `path` says where |
| `POST /api/table/<name>` | gateway | `{"table":<name>,"action":"set\|remove",...}` edits one row and writes the file back. `blacklist` reaches the pre-trade guard before the request returns, so the next order is gated by the new list; `rates` is identified by both `from` and `to`; `appversions` is idempotent on `sn`, so replaying a serial updates rather than appends |
| `GET /api/risk/acct` | risk view | `{path,rows,global:{...},accounts:[{acct,id,counter,counter_id,...}]}`: one **complete** pre-trade rule set per account (optionally per counter) with the same meaning as the global rules in `ops.conf` (an omitted key is that rule off, not inherited). `counter` is the 1-based venue index and `counter_id` its gateway id; resolution order is counter row → account row → global |
| `POST /api/risk/acct` | risk control | `{"acct":1,"counter":"ctp-td","max_notional":"500000,700000",...}` writes `run/risk-acct.conf` and pushes at once; `counter` may be a gateway id or a numeric index, and omitting it applies to every counter of that account. `{"action":"remove","acct":1,"counter":"..."}` drops that override |
| `POST /api/site` | gateway | `{"action":"start\|stop\|restart","id":"<site>"}` cycles every process bound to that subsystem in `apps.conf`, in `order` for start and restart and in reverse for stop; returns `{code,action,site,apps:[{name,role,status}],ok,failed,unmanaged}`, where `unmanaged` means this host's gateway table does not own that process and is not a failure |
| `POST /api/control` | risk control, reload/stop gateway, cancel-one trade | `{"action":"pause|resume|halt|resume_risk|reload|cancel_all|stop"}`; `stop` is live-only. Per-order cancel is `{"action":"cancel","tag":N}` and needs the trade permission |
| `GET /api/credit` | market | Credit terms per account of the mode: `{code:0,accounts:[{acct,id,class,ccy,source,asset_balance,total_debt,fund_debt,stock_debt,assure_ratio_ppm,finance_quota,finance_left,shortsell_quota,shortsell_left,long_qty,short_qty,special_short}]}`; `source` is 0 none, 1 counter, 2 manual |
| `POST /api/credit` | risk control | `{"action":"set","acct":1,"asset_balance":...,"total_debt":...,"fund_debt":...,"stock_debt":...,"finance_quota":...,"shortsell_quota":...,"assure_ratio_ppm":...}` or `{"action":"clear","acct":1}`; writes `<ops.conf dir>/credit.conf` |
| `GET /api/borrow` | market | Per-account, per-name short inventory: `{code:0,rows:[{acct,name,code,qty,source}]}`; `source` 1 counter, 2 manual |
| `POST /api/borrow` | risk control | `{"action":"set","acct":1,"name":1,"qty":500}` or `{"action":"clear","acct":1,"name":1}`; writes `<ops.conf dir>/borrow.conf`. Used when the counter has no borrow API |
| `GET /api/risk/limits` | risk view | Live in-process Rms limits and layer flags: `{code:0,rms:{max_order_qty,max_order_notional,max_pos_long,max_pos_short,max_daily_notional,price_band_ppm,tick_size,lot_size,max_orders_per_sec,max_live_orders,halted,precheck}}` |
| `POST /api/risk/limits` | risk control | Overrides only the fields present in the body, keeps the rest, refuses negatives: `{"max_order_qty":...,"max_order_notional":...,"max_pos_long":...,"max_pos_short":...,"max_daily_notional":...,"max_orders_per_sec":...,"max_live_orders":...,"price_band_ppm":...,"tick_size":...,"lot_size":...}`; posted to the trading thread as `OpsKind::RiskLimits` and persisted to `<ops.conf dir>/risk.limits`, which startup loads before the first order |
| `GET /api/risk/breaker` | risk view | Effective automatic risk-guard and strategy-breaker policy: `{code:0,path,risk_guard,max_daily_loss,max_drawdown_ppm,max_reject_ppm,stale_tick_us,strategy_breaker,strategy_reject_limit,strategy_pause_us}`, where `path` is the `ops.conf` file |
| `POST /api/risk/breaker` | risk control | Overrides only the breaker fields present in the body, validates their ranges, rewrites only those keys in `ops.conf` (preserving comments and unrelated settings), triggers `OpsKind::Reload`, and returns the new effective values; `risk_guard`/`strategy_breaker` are 0/1, thresholds are non-negative, `max_drawdown_ppm`/`max_reject_ppm` are 0..1000000, `strategy_reject_limit` is 1..1000000, and `strategy_pause_us` is 0..86400000000 |
| `GET /api/users` | users | Accounts with role and enabled flag |
| `POST /api/user` | users | `{"action":"add|remove|role|password|enable|disable","user":"...","password":"...","role":"viewer|trader|risk|ops|admin"}`; user names are 1–31 chars of letters/digits/`_`/`-`/`.`, passwords 6–64 chars, and failures return a specific `msg` such as `invalid user name`, `password must be 6-64 characters`, or `user already exists` |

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
while a counter value is returned verbatim. `POST /api/borrow` follows the
same local-book pattern for per-name short inventory. Manual pair packages
persist in `<ops.conf dir>/packages.conf` and are restored on restart.

`/api/risk/limits` manages the Rms inside the trading thread: manual orders and
strategy children both pass through it per order, and `halt` stops there too.
Orders published straight onto the desk ring are treated as trusted producers
and skip Rms; that boundary is deliberate. The console can inspect and push
limits but does not move it.

## Multi-system federation

The console backend that serves the browser reads an optional `systems.conf` beside `ops.conf` (template: `conf/systems.conf.example`); each line describes one independent trading system:

```ini
system = <id> <name> <http-base-url> <live|test> [user=... password=...] [token=...]
```

The browser talks only to the console backend it loaded; the local system is named `local`. For forwarding, the backend uses a configured static token, or calls the remote `/api/login` with the configured `user`/`password` and the row's `live|test` mode and caches the returned token; on a remote 401 it drops the cache and logs in once more. Connect timeout is 400 ms and the total read deadline is 2 s, so one offline remote cannot stall the console for long. Before forwarding, local permissions are checked with the same permission bits as the corresponding local route, so the remote service account never widens the local role.

| Endpoint | Permission | Description |
| --- | --- | --- |
| `GET /api/federation/systems` | market | `{code:0,local:{id:"local",name:"local",env},systems:[{id,name,url,env}]}`; never returns passwords or tokens |
| `POST /api/federation/reload` | gateway | Reload `systems.conf` and return `{code:0,msg:"ok",systems:N}` without restarting the console |
| `ANY /api/remote/<id>/api/...` | mirrored local route permission | Forward method, path, query string, and JSON body to the remote system; unknown id returns `404`, unreachable/timeout returns `502`; the remote status code and body are returned as-is. Permissions mirror local routes (for example `GET /api/gateways` needs ops view, `POST /api/gateway` needs gateway, `POST /api/order` needs trade, `POST /api/control` needs gateway for reload/stop, trade for `action=cancel`, and risk control for other actions) |

The front end has no global dropdown and shows every system at once: header system pills show status and focus a panel; the Systems tab is a unified operations wall with per-system status, row-level gateway start/stop/restart, alarm confirm, and control actions (pause/resume/cancel-all/halt/resume-risk/reload/stop) whose buttons carry the target system and route through the proxy; every other tab embeds one unified view (`/assets/legacy.html?embed=1&unified=1&tab=<tab>`) that merges cross-system data, routes actions by account/counter/product, and synchronizes reference/monitor/risk-limit configuration. Across untrusted networks use an SSH tunnel, VPN, or HTTPS reverse proxy.

## Clearing

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/clearing` | clearing | `{accounts:[report]}` with one entry per account of the mode; on the first live book sync, once every seeded position has a live mark, clearing re-bases its opening capital to the broker equity once so clearing, risk, and ledger equity agree |
| `GET /api/clearing?acct=1` | clearing | One account; an unknown `?acct=` returns 400, an account outside the session mode returns 409, and a same-mode account filters the report |
| `GET /api/clearing?acct=1&run=1` | clearing | Writes `run/clear-YYYYMMDD-<mode>.csv` and returns `{code,msg,path}` |
| `GET /api/clearing?acct=1&settle=1` | clearing | Writes the snapshot, marks open lots to the settlement price, rolls the day, returns `{code,msg,path,settle_us}` |
| `GET /api/clearing/pipeline` | clearing | Day-end pipeline: `{run,path,accounts:[{acct,id,have,ok,failed,skipped,pending,blocked,steps:[{i,state,code}],checked,bad,missing,worst,diffs:[{name,dir,clr,pms,diff,has_pms}],report}]}` |
| `GET /api/clearing/pipeline?run=1` | clearing | Runs import, clear, evaluate, verify, and report; writes the snapshot and closes the report step |
| `GET /api/clearing/task` | clearing | Task list: `{code,msg,count,tasks:[{id,state,mode,steps,date_from,date_to,acct,trader_id,product_id,strategy_id,account,symbols,created_us,started_us,ended_us,ok,failed,skipped,blocked,pending,failed_mask,rows,breaks,note,step_states:[{step,name,requested,state,code,runs}]}]}`; `state` is `pending/running/done/failed/cancelled`, `mode` is `daily/realsub`, step names are `import/clear/eval/verify/report`, and step states `0..6` are idle/pending/running/ok/failed/skipped/blocked |
| `POST /api/clearing/task` | clearing | Start or cancel a task. `action:"start"` (default): `{mode:"daily"\|"realsub",steps:mask,step_list:"import,verify,report",date_from,date_to,trader_id,product_id,strategy_id,account,symbols,statement,run:0\|1}`; `steps` defaults to all, `step_list` accepts comma/space/semicolon-separated names, and `run` defaults to 1 to execute immediately (0 registers pending only). `action:"run"`: `{id,statement}` runs a pending task. `action:"cancel"`: `{id}` cancels a pending or running task. Empty filter fields are wildcards; the board holds 16 slots and evicts the oldest finished task when full. Returns `{code,msg,task}` |
| `GET /api/clearing/report?acct=&warning=&stop=&initial=&export=1` | clearing | Builds the final report from settled days: `{code,acct,id,path,warning_nav_ppm,stop_nav_ppm,initial_nav_ppm,total_fees,total_turnover,total_trades,last_unit_nav_ppm,last_cum_nav_ppm,last_cum_pnl,last_drawdown_ppm,last_max_drawdown_ppm,last_warning_gap_ppm,last_stop_gap_ppm,rows:[{date,day_seq,settle_us,equity,unit_nav_ppm,cum_nav_ppm,accu_nav_ppm,nav_change_ppm,ytd_ppm,pnl_settle,pnl_close,cum_pnl,scale,drawdown_ppm,max_drawdown_ppm,warning_gap_ppm,stop_gap_ppm,fees,turnover,trades}]}`. `warning`/`stop`/`initial` are ppm and default to 1,000,000; `export=1` writes `<conf dir>/final-YYYYMMDD-HHMMSS-<mode>.csv` and fills `path`; no settled days returns `400` |
| `POST /api/clearing/statement` | clearing | Body `{path,custody,qty_tol,fee_tol,amount_tol,acct,csv}`: parses multi-broker settlement details and optional custody valuation (`class_a_shares`/`class_b_shares`/`class_a_nav`/`class_b_nav` included). Returns `{...,custody:{...,product,class_a_shares,class_b_shares,class_a_nav_ppm,class_b_nav_ppm,lines:[...]}}` |
| `POST /api/clearing/etf` | clearing | Body `{path,side:"purchase"\|"redeem",units,acct,apply}`: expands `run/data/etf_basket.csv` (`name=`/`min_units=`/`estimate_cash=`/`cash_dif=`/`next_cash_dif=` plus component rows). Returns `{code,path,side,units,baskets,estimate_cash,cash_dif_used,cash_sub,transfer_fee,net_cash,applied,seq,leg:[{name,side,qty,px,cash,fee,cash_sub,t2_cover}]}`. `apply=1` books `net_cash` as a deposit or withdrawal |
| `POST /api/clearing/fee-split` | clearing | Body `{path,total_fee}`: reads a settlement-detail CSV and splits `total_fee` across symbols by amount, else quantity. Returns `{code,path,total_fee,rows,split:[{name,symbol,amount,qty,fee}]}` |
| `GET /api/clearing/trades?acct=1&since=0` | clearing | `{trades:[{seq,ts,acct,id,name,side,qty,px,fee,realized}]}` newer than `seq`; a cross-mode `acct` returns 409 |
| `GET /api/ledger` | risk | `{version,stamp_us,assets:[...],positions:[...]}` latest full counter snapshot; `?tier=`, `?acct=`, `?name=`, and `?direction=` narrow it, and a non-zero `direction` returns positions only. An unknown `acct` returns 400, a cross-mode `acct` returns 409, and the response contains only accounts of the session mode. Amounts are whole units and prices use the 1e-4 scale |
| `POST /api/clearing/cash` | clearing | Body `{acct,action:"deposit"\|"withdraw",amount,ccy}`; returns `{code,msg,seq,acct}` |
| `GET /api/clearing/history?acct=1&days=8` | clearing | `{accounts:[{acct,id,days:[{day,settle_us,equity,unit_nav,cum_nav,pnl,realized,settled,fees,income,expense,trades,turnover,deposits,withdrawals}]}]}`, newest last, up to 32; a cross-mode `acct` returns 409 |
| `GET /api/clearing/period` | clearing | `{accounts:[{acct,id,today,d7,d30,ytd}]}`; a cross-mode `acct` returns 409 |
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

## Strategy following

| Call | Permission | Description |
| --- | --- | --- |
| `GET /api/following?path=run/following.conf&back_path=&live_path=&out=&export=1&mark_mode=&bar_path=&source=&scale=&nmin=` | market | Loads and evaluates the following config. `cfg` also reports `mark_mode`, `nmin`, and `source`. `mark_mode` is `close`/`open`/`preclose`/`twap`/`vwap` from `bar_path` (TWAP is the mean of the last `nmin` closes; VWAP is turnover over volume). `source=book` overlays live clearing positions and sizes `long_mv`/`gross_mv` from that book. `scale` overrides `fixed`/`long_mv`/`gross_mv`/`fund_share`. Without `path` it reads `following.conf` in the conf directory; `export=1` writes `following-YYYYMMDD-HHMMSS.csv` |
| `POST /api/following` | ops view | Body `{action:"evaluate"\|"export"\|"reload",path,back_path,live_path,out,export,mark_mode,bar_path,source,scale,nmin}`; `evaluate`/`reload` match GET, while `export` or `export=1` writes the report CSV. Response fields match GET |

`following.conf` is line-oriented: `name = ...`, `mode = quantity|weight|assigned|trade_record`, `scale = fixed|long_mv|gross_mv|fund_share`, `fixed_scale = <int>`, `fund_shares = <shares>`, `unit_nav_ppm = <ppm>`, `trade_cost_ppm`/`stamp_ppm`, `mark_mode = close|open|preclose|twap|vwap`, `nmin = <minutes>`, `bar_path = <csv>`, `source = conf|book`, `position = <name> <pre_qty> <pre_cost> <mult>`, `target = <name> <qty> [mode=] [weight_ppm=] [px=] [mult=]`, `fill = <name> <buy|sell> <qty> <px> [fee=]`, `mark = <name> <px>`, `back = <day> <day_nav> <cum_nav>`, and `live = <day> <pnl> <scale> [sum=<cum_nav>] [ts=<us>]`. A trade row with no fill still reports `floating`; amounts are whole base-currency units, `rate_ppm` is return in ppm, and `has_back`/`has_live` mark missing sources.

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/following?path=run/following.conf'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/following \
  -d '{"action":"export","path":"run/following.conf","out":"run/follow.csv"}'
```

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
