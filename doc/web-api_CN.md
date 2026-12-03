# pitlane 网页 API

`pitlane-trading/client/index.html` 中的控制台以及其它任何客户端，均通过 HTTP/1.1 JSON 访问 hub。端口由 `--web` 指定（默认 `8080`；只有设置 `--web-bind` 后才对外监听），没有单独的管理端口。

所有路径均位于 `/api/` 下。除 `/api/health`（纯文本）和 `/api/login`（也支持表单）外，请求与响应均为 `application/json`。

## 会话与模式

`POST /api/login` 的请求体为 `{"user":"admin","password":"...","mode":"test"}`，也可指定为
`mode:"live"`；返回 `{"code":0,"token":"...","role":"...","perms":N,
"mode":"test","user":"..."}`。其余调用都必须携带
`Authorization: Bearer <token>`，网页端还会同时将其写入 cookie。
`POST /api/logout` 用于注销。

会话与登录时选择的模式绑定。网关、账号、告警、持仓与清算列表均按该模式过滤；若请求中出现另一模式的账号或网关，将返回 `409`，而不会静默回退。`GET /api/me` 返回 `user`、`role`、`perms`、`mode`。

调用能否成功由权限位决定，缺少权限时返回 `403`：`viewer` 可查看行情、风控与运维视图；`trader` 额外可下单；`risk` 额外可执行控制、告警与清算；`ops` 额外可控制网关；`admin` 额外可管理用户。

错误统一表示为 `{"code":N,"msg":"..."}`，HTTP 状态码为 `400`、`401`、`403`、`404` 或 `409`。单据与控制类接口在请求格式正确时返回 HTTP `200`，业务结果需查看 `code` 与 `msg`。`POST` 允许空正文，对于参数仅位于查询串中的动作即可这样调用；查询串中的百分号编码会被解码。

## 行情

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/symbols` | 行情 | 当前有行情的品种 |
| `GET /api/instruments` | 行情 | `{instruments:[{name,klass,ccy,tick,mult,margin_ppm,fee_ppm,min_fee,stamp_ppm,short,gw}]}` |
| `GET /api/instruments/search?q=au%202612&limit=20` | 行情 | 柜台合约目录模糊查询：`{code,query,catalog,ready,matches:[{name,subscribed,code,label,product,exchange,class,tick,mult}]}`；`name>0` 表示本进程已订阅，可直接下单；`name=0` 表示尚未订阅的候选合约，客户端选中后会调用订阅接口，待行情到达即可交易。目录由交易网关登录对账后通过 `ReqQryInstrument` 抓取并写入共享块；纸面模式下 `ready=0`，客户端回退为按配置品种过滤 |
| `POST /api/instruments/subscribe` | 行情 | 由上游决定订阅：`{"code":"rb2612"}`。请求进入有界队列后，行情进程分配下一个品种号，向柜台调用 `SubscribeMarketData`，随后把席位写入共享块；客户端轮询搜索接口直到 `name>0`，再通过 `/api/quotes?name=N` 与 `/api/depth?name=N` 获取行情。订阅总量受行情进程的 1024 个定长席位限制，超出后拒绝 |
| `POST /api/instruments/unsubscribe` | 行情 | 按 `{"name":N}` 或 `{"code":"rb2612"}` 释放席位。行情进程调用 `UnSubscribeMarketData`，立即从席位板移除该代码，并在 2 秒宽限期后回收该席位，避免迟到的行情落到下一个品种。策略端可通过 `PL_CMD_UNSUBSCRIBE_CODE` 完成同样的操作 |
| `GET /api/quotes?name=N` | 行情 | 一次返回所有已配置品种的最新盘口：`{quotes:[{name,code,class,ccy,has,ts,bid,ask,last,bid_qty,ask_qty,open,high,low,ticks,change_ppm}]}`；`has=0` 表示该品种尚无行情。`name` 为可选参数，带上后会把该品种纳入行情环并追加一行，即使它不在 `instruments.conf` 中 |
| `GET /api/accounts` | 行情 | `{accounts:[{num,id,name,class,ccy,cash,env,gateways:[...],td_running}]}`，仅返回当前会话模式下的账号 |
| `GET /api/ah` | 行情 | 读取 `run/ah.conf` 中的 A/H 配对：`{pairs:[{a,h,a_px,h_px,fx_ppm,a_adj,premium_ppm,chg_ppm,has}],avg_ppm,chg_ppm,count,ts}`；溢价按分红调整后的 A 除以（H×汇率）计算 |
| `GET /api/series?name=1&tf_ms=60000&src=live&limit=240` | 行情 | `{bars:[{ts,open,high,low,close,volume}],last:{...}}`；`src=tape` 时读取磁盘上的 tape |
| `GET /api/ticks?name=1&limit=300` | 行情 | 实时环中最近的逐笔成交 |
| `GET /api/history?name=1&since_us=0&until_us=0&limit=300` | 行情 | 从 tape 文件回溯逐笔成交 |

`name` 为 `run/instruments.conf` 中的数字品种号。

`GET /api/quotes` 是行情看板与交易页报价条的唯一数据源：每次请求只遍历一遍定长行情环，不按品种逐个轮询。`open`、`high`、`low` 取自当前行情环内的首笔与极值，`change_ppm` 以该首笔为基准；`ticks` 表示环内样本数。带上 `name` 时，该品种会被固定加入行情环并追加到结果末尾，因此从柜台目录临时订阅的合约也能立即显示报价。

## CTP 五档、逐笔与性能

CTP 行情适配器对每一帧深度数据依次进行解码、增量维护订单簿、重建逐笔和分发，控制台读取的是同一个实时视图。未接入 CTP（例如纸面模式）时 `available` 为 0，其余字段也为 0。

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/market/book` | 行情 | `{available,decoded,decode_err,prints,books,stale,crossed,rebuilds,fan_sinks,book:[{name,status,event,levels,exch_us,last,upper,lower,imbalance_ppm,snaps,updates,rebuilds,stale,crossed,bid:[[px,qty]×5],ask:[[px,qty]×5]}],ticks:[{name,aggressor,exch_us,px,qty,volume}]}`；`book` 的槽位 0 为当前选中品种，其余为最近更新的品种（共四个），`ticks` 为最近 12 笔 |
| `GET /api/market/prints` | 行情 | 与 `/api/market/book` 同源，便于按语义获取逐笔成交 |
| `GET /api/perf/hops` | 行情 | `{scale_on,md:{stages:[{stage,n,min_ns,p50_ns,p99_ns,max_ns,over}],total},ops:{...}}`；`md` 为行情线程（收包→解码→建簿→分发），`ops` 为控制台的 beat 循环 |
| `GET /api/perf/baseline?tolerance_ppm=200000` | 行情 | 与基线逐项比较：`{rev,base_rows,cur_rows,regressed,diffs:[{name,base_p99,cur_p99,delta_ppm,regressed,missing}],current}` |
| `POST /api/perf/baseline` | 网关 | 将当前性能画像写入 `<conf 目录>/perf-baseline.txt`，返回 `{code,rows,path}` |
| `GET /api/perf/flame` | 行情 | `{nodes,depth,folded}`；folded stack 可直接传给 `flamegraph.pl` |
| `POST /api/perf/flame` | 运维视图 | 清空火焰图累计数据 |

`p50_ns`/`p99_ns` 由幅值直方图得出，桶下界即为返回值。`over` 表示该跳超过预算的次数；预算在行情端的 `set_up()` 中设定（解码 4us、建簿 4us、分发 4us、端到端 16us）。

## 席位、日志、灰度与回放

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/ops/seats` | 行情 | `{n,seats:[{id,name,broker,exchange,channel,state,enabled,orders,rejects,reconnects,window,last_us}],channels:[{name,seats}]}`；无真实网关时给出一个 `paper` 席位 |
| `POST /api/ops/seats?action=start\|stop\|fault&id=1` | 网关 | 启动、停止或模拟故障，返回 `{code}` |
| `GET /api/logs/search?q=...&level=info\|warn\|error&kind=order\|risk\|ops\|market\|perf&since=N&limit=100` | 运维视图 | `{n,lines:[{seq,ts_us,level,kind,text}]}`，`q` 为大小写不敏感的子串，结果按从新到旧排序，`limit` 上限为 200 |
| `GET /api/canary` | 行情 | `{state,gate_ok,routed,ok,rejects,reject_ppm,avg_slip,plan:{id,version,pct_ppm,min_samples,max_reject_ppm,max_slip}}` |
| `POST /api/canary?action=plan\|promote\|rollback&pct_ppm=&min_samples=&max_reject_ppm=&max_slip=` | 网关 | 下发计划、全量切换或回滚；按请求序号做稳定哈希分流 |
| `GET /api/replay?at_us=0&limit=20` | 行情 | `{state,from_us,to_us,cursor_us,speed_ppm,progress_ppm,frames,ticks:[{ts_us,bid,ask,px}]}`；省略 `at_us` 时使用当前游标 |
| `POST /api/replay?action=load\|play\|pause\|stop\|seek\|step\|speed&from_us=&to_us=&at_us=&speed_ppm=&delta_us=` | 运维视图 | 回放游标仅由 HTTP 线程改写和推进，交易线程不参与 |

`load` 未带 `from_us`/`to_us` 时，取该模式第一路行情的起止时间。`step` 的 `delta_us` 是向前推进的磁带时间，而非行情笔数。

## Tape

控制台的 Data 页签通过以下三个接口查看磁盘上的块存储 tape；任何具有行情权限的客户端均可调用。

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/tape/meta?path=run/tape.plt` | 行情 | `{code:0,path,kind:"block|csv",versions,blocks,symbol,rows,bytes,first_ts,last_ts,last_version}` |
| `GET /api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100&cols=255` | 行情 | `{code:0,version,rows,total,ticks:[{ts,bid,ask,last,bid_qty,ask_qty}]}` |
| `GET /api/tape/describe?path=run/tape.plt&version=0` | 行情 | `{code:0,version,rows,cols:[{name,min,max,last,mean}]}`，共八列 |

`path` 相对于 hub 的工作目录解析。使用 `..` 越出该目录，或文件不是块存储 tape 时，返回 `400`；文件不存在时返回 `404`。`kind` 为 `block`（块存储）或 `csv`（CSV 转储）。`versions`、`blocks`、`last_version` 描述提交链，`rows`、`bytes`、`first_ts`、`last_ts` 描述最新版本。

`version` 默认为 0，表示最新提交的版本；其它取值必须落在 `1..versions` 内。`since` 与 `until` 构成 `exch_us` 的闭区间，0 表示不限。`offset` 与 `limit` 在时间过滤之后生效，`limit` 上限为 500。`cols` 为 tape 的列位掩码；0 或省略表示全部列，响应只输出所请求的列。响应中的 `ts` 即交易所时间戳 `exch_us`（微秒），`total` 为该版本在 `limit` 之前的行总数。

夜盘跨越 00:00 时，CTP 的 `exch_us` 会回退一天。块式 tape 在写入时按连续会话时钟接续：00:00 之后的行加一天，00:30 记为 24:30 对应的微秒值，因此块内、块间以及 `first_ts`/`last_ts`、`since`/`until` 均保持单调。块式 tape 另有带日期的 `local_us` 列，可与 `exch_us` 对照。CSV 转储在读入研究、回测和历史时按同一规则接续，`--record` 生成的跨午夜文件不会再丢失 00:00 之后的行。

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/meta?path=run/tape.plt'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/tape/describe?path=run/tape.plt&version=0'
```

## 交易

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/status` | 行情 | 快照：`state`、`md_up`、`td_up`、`halted`、`note`、计数器（含 `ack_timeouts`、`life_timeouts`、`pull_timeouts`）、风控指标（`net_qty`、`unrealized`、`equity`、`drawdown`、`rejects`）、`rms`（同 `GET /api/risk/limits`）、主机信息，以及按模式过滤的 `pos` 与 `orders`；每条订单带 `src`（0 手工，1 自动策略） |
| `POST /api/order` | 交易 | `{"name":1,"side":1,"qty":2,"px":0,"acct":"sim-test","off":0,"biz":0}`；`side` 为 1 买、2 卖；`px` 为 0 时取该品种对手价；`off` 取 0–3 分别表示开仓、平仓、平今、平昨，4–6 为对应的强平变体；`biz` 取 0–15 表示业务轴（0 普通买卖，1–6 为融资买入/融券卖出/买券还券/卖券还款/申购/赎回，7–15 为本地记账类；控制台直通单只接受 0–6） |
| `POST /api/basket` | 交易 | `{"legs":[{"name":1,"target":5},{"name":2,"target":-3}],"acct":"sim-test"}`；`target` 为目标净仓；单次最多 8 条腿 |
| `POST /api/algo` | 交易 | 建单：`{"action":"create","name":1,"side":2,"qty":4,"horizon_ms":2000,"slice_ms":500,"t0":0,"style":"twap\|vwap","curve":"1,2,4,3","min_slice":0}`；`style` 缺省为 TWAP，VWAP 以 `curve` 的正数权重描述成交量分布（最多 16 段，为空则均匀分布），`min_slice` 为稀疏阈值（低于该手数的切片会合并到更少的窗口中）。`t0:1` 表示先建仓、再收回起始净仓。控制：`{"action":"pause\|resume\|cancel","id":7}`，或 `{"action":"update","id":7,"qty":6,"horizon_ms":3000,"slice_ms":500}`（缺省字段保持原值）。响应包含 `id` |
| `GET /api/cond` | 行情 | 两张自动单簿的一致性快照：`{"cond":[...],"chase":[...]}`；每行带 `id`、`name`、`code`、`side`、`qty`、`state`（`armed`、`working`、`done`、`rejected`、`cancelled`）、触发价或步长字段，以及子单标签 |
| `POST /api/cond` | 交易 | 挂单：`{"name":1,"side":1,"qty":1,"trig":0,"trig_px":7800000000,"px":0,"tif":2}`；`trig` 取 0–1 表示最新价 ≥/≤，取 2–3 表示卖一 ≥/≤，取 4–5 表示买一 ≥/≤；`px` 为 0 时，触发后取对手价，并走与手工单相同的直通链路和完整风控。撤销：`{"action":"cancel","id":3}` |
| `POST /api/chase` | 交易 | 启动：`{"name":1,"side":1,"qty":2,"step_px":0,"interval_ms":500,"take":0,"tif":2}`；始终保留一张对手价子单，盘口偏移达到 `step_px` 后撤旧补新（`0` 表示一跳），`take:1` 时只按剩余量成交一次、不再追价。停止：`{"action":"stop","id":4}` 撤销在场子单。响应包含 `id` |
| `POST /api/netting` | 交易 | `{"scope":1,"lot":1,"apply":0,"rows":[{"name":1,"side":1,"qty":2}]}`；`scope` 1 为账户+柜台、2 为账户、3 为标的；`apply=1` 时按净额逐腿发送 IOC |
| `POST /api/unlock` | 交易 | `{"name":1,"long_qty":600,"short_qty":400,"lot":1,"clip":0,"px":0,"apply":0}`；按较小一侧配对，`clip` 限制单腿数量 |
| `POST /api/pair/order` | 交易 | `{"a_name":1,"a_side":1,"a_qty":1,"a_px":3500000000,"b_name":3,"b_side":2,"b_qty":1,"b_px":3400000000,"fx_ppm":1000000,"apply":1}`；先 A 后 B；`fx_ppm` 仅用于价差预览 |

`acct` 来自 `run/accounts.conf`，必须属于当前登录模式。被风控拒绝的单据返回 `code:1`，原因位于 `msg` 中，例如 `rejected: short not allowed on 2 (0 available)` 或 `rejected: no quote for name 3`。

## 研究、回测与策略实例

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/system` | 行情 | 总览：`state`、`halted`、`mode`、`md_up`、`td_up`、`quotes`、`equity`、`drawdown`、`uptime_us`、`snapshot`、`gateways{total,running,failed}`、`strategies{total,running}`、`research{state,id,rows}`、`backtest{state,id}`、`alarms{critical,warn}`、`pre{rules,active,accts}`、`web{port}` |
| `GET /api/research` | 行情 | 最近一次研究的返回：`{code,id,state,started_us,done_us,rows_n,note,best,rows}` |
| `POST /api/research` | 运维视图 | `{"tape":"...","name":1}`；省略 `tape` 时使用控制台的 tape；返回 `202 {code:0,msg:"queued",id:N,state:"queued"}` |
| `POST /api/research/apply` | 网关 | 将 best 行写入 `<ops.conf 同目录>/research.conf`：`{code:0,msg:"applied",path,kind,window,sign,threshold_ppm,horizon}` |
| `GET /api/backtest` | 行情 | 最近一次回测的指标，另含 `curve_n` 与 `curve:[{t,eq,dd}]`，最多 512 点 |
| `POST /api/backtest` | 运维视图 | `{"tape","name","kind","window","sign","threshold_ppm","qty","fee_ppm","cash"}`；返回 `202 {code:0,msg:"queued",id:N,state:"queued"}` |
| `POST /api/md-export` | 运维视图 | `{"src":".plmd 文件/目录","out":"CSV 文件/目录"}`；按合约导出引用 CSV 和 `<code>.prints.csv`；`200 {code:0,msg:"ok",files,instruments,rows,prints,skipped,out}` |
| `GET /api/strategies` | 行情 | 当前模式的 `{code:0,strategies:[...]}` |
| `GET /api/pair` | 行情 | 当前模式的配对表 `{code:0,pairs:[...],n:N,packages:[{id,state,state_name,name_a,name_b,ratio_ppm,qty_a,qty_b,filled_a,filled_b,remain_a,remain_b,fx_ppm,note}],pkg_n:N}`；`pairs` 来自价差策略引擎，`packages` 为人工配对包 |
| `POST /api/pair` | 交易 | 人工配对包：`{"action":"create","name_a":1,"name_b":3,"qty_a":10,"ratio_ppm":1500000,"fx_ppm":1000000,"note":"..."}`；`update` 需要 `id` 以及可选的新 `qty_a`/`ratio_ppm`/`fx_ppm`/`note`；`cancel`、`close`、`fill` 需要 `id`，其中 `fill` 另需 `leg`（1=A，2=B）与 `qty`。返回 `{code,msg,id,state}` |
| `POST /api/strategy` | 交易 | `{"action":"add\|remove\|start\|stop\|pause\|resume","id":"s1"}`；`add` 还需 `acct`、`instrument`、`kind`、`window`、`sign`、`threshold_ppm`、`qty`、`cooldown_ms`，kind 9 另需 `instrument_b`、`ratio_ppm`；返回 `202 {code:0,msg:"queued"}` |

研究与回测任务交给唯一的后台 worker 线程，客户端轮询对应的 `GET`，直到 `state` 变为 `done` 或 `failed`。worker 读取定长请求环，环满时返回 `503`（`{code:5,msg:"job queue busy"}`）。缺少字段返回 `400`（`code:1`，`missing <field>`）；无令牌返回 `401`；权限位不足返回 `403`。网格仅在前 70% 的 tape 上评分，阈值和符号也在这一段确定。tape 文件不存在时，改用内置的确定性合成 tape，并在 `note` 中标注 `synthetic`。

`kind` 取 1..9：Return、Momentum、Volatility、ZScore、Ema、Rsi、Ofi、Imbalance、Pair。`sign` 为 1 或 -1，`window` 为 2..256，`threshold_ppm`、`qty`、`fee_ppm`、`cash` 均取正数。研究行字段为 `kind`、`window`、`horizon`、`n`、`ic`、`rank_ic`、`hit`、`turnover`、`icir`、`score`；`best` 另含 `sign` 与 `threshold_ppm`。

策略行与计数按会话模式过滤；命令指向另一模式的实例时，会被注册表拒绝。`start`、`stop`、`pause`、`resume` 修改一个槽，`remove` 清空槽，`add` 会拒绝重复的 id 或第 9 个实例。行字段包括 `id`、`state`、`state_name`、`kind`、`window`、`sign`、`acct`、`instrument`、`threshold_ppm`、`qty`、`factor`、`position`、`signals`、`orders`、`rejects`、`realized`、`unrealized`、`shared`、`last_sig_us`、`started_us`、`note`。`shared` 表示同一账户与合约被多个实例共用，此时盈亏按账户口径计算。实例依据因子符号与阈值定价，两次信号之间至少间隔 `cooldown_ms`；订单通过 `submit_manual` 提交，因此 `Rms`、`Oms`、`Pms` 与手工单看到的是同一条链路。配对行沿用单腿字段，并按 A 腿填写 `position`，另加 `instrument_b`、`ratio_ppm`、`position_b`、`spread`、`mean`、`sd`、`pair_ready`、`rounds`、`wins`、`losses`、`timeouts`、`stop_hits`；`factor` 为配对 z 值（ppm）。`GET /api/pair` 以独立表格展示同一批实例。

`strategies.conf` 与 `ops.conf` 同目录：

```
strategy = <id> <acct_id> <instrument> <kind> <window> <sign> <threshold_ppm> <qty> <cooldown_ms> [test|live] [b=<instrument_b> ratio=<ppm>] [auto]
```

`b=` 与 `ratio=` 仅在 kind 9 时生效；`auto` 使实例在第一个交易节拍自动启动，并随控制台的 tape 回放一同完成。

该文件在启动时读取；`add` 与 `remove` 只修改当前进程，不回写文件。`/api/research/apply` 将 `factor_kind`、`factor_window`、`factor_sign`、`signal_ppm`、`horizon_bars`、`samples`、`ic_ppm`、`rank_ic_ppm`、`hit_rate_ppm`、`turnover_ppm`、`score_ppm` 写入 `research.conf`；在下次启动或重开 flow 时生效。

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

## 风控与运维

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/alarms?since=N` | 风控视图 | 返回该模式下游标 `N` 之后的告警，并给出下一个游标 |
| `GET /api/risk/precheck` | 风控视图 | 盘前规则上限、黑名单数量、活动单数量、熔断标记，以及各账户 1 秒/10 秒的下单、撤单、名义金额与撤单率计数 |
| `GET /api/events?since=N` | 运维视图 | 返回 `N` 之后的审计记录，并给出下一个游标 |
| `GET /api/gateways` | 运维视图 | 该模式的网关：`state`、`note`、`acct`、`auto`、`available` |
| `POST /api/gateway` | 网关 | `{"action":"start\|stop","id":"sim-td"}`，仅限同一模式 |
| `POST /api/control` | 风控控制，reload 走网关 | `{"action":"pause|resume|halt|resume_risk|reload|cancel_all|stop"}`；`stop` 仅在实盘可用 |
| `GET /api/credit` | 行情 | 该模式每个账号的信用额度：`{code:0,accounts:[{acct,id,class,ccy,source,asset_balance,total_debt,fund_debt,stock_debt,assure_ratio_ppm,finance_quota,finance_left,shortsell_quota,shortsell_left,long_qty,short_qty,special_short}]}`；`source` 0 未接入、1 柜台、2 手工 |
| `POST /api/credit` | 风控控制 | `{"action":"set","acct":1,"asset_balance":...,"total_debt":...,"fund_debt":...,"stock_debt":...,"finance_quota":...,"shortsell_quota":...,"assure_ratio_ppm":...}`，或 `{"action":"clear","acct":1}`；写入 `<ops.conf 同目录>/credit.conf` |
| `GET /api/risk/limits` | 风控视图 | 进程内 Rms 的实时限额与分层标记：`{code:0,rms:{max_order_qty,max_order_notional,max_pos_long,max_pos_short,max_daily_notional,price_band_ppm,tick_size,lot_size,max_orders_per_sec,max_live_orders,halted,precheck}}` |
| `POST /api/risk/limits` | 风控控制 | 仅覆盖请求中出现的字段，缺失字段沿用当前值，负数会被拒绝：`{"max_order_qty":...,"max_order_notional":...,"max_pos_long":...,"max_pos_short":...,"max_daily_notional":...,"max_orders_per_sec":...,"max_live_orders":...,"price_band_ppm":...,"tick_size":...,"lot_size":...}`；经 `OpsKind::RiskLimits` 下发至交易线程的 Rms，并写入 `<ops.conf 同目录>/risk.limits`，在启动时、首单之前加载 |
| `GET /api/users` | 用户管理 | 账号、角色与启用状态 |
| `POST /api/user` | 用户管理 | `{"action":"add|remove|role|password|enable|disable","user":"...","password":"...","role":"viewer|trader|risk|ops|admin"}` |

`cancel_all` 撤销该模式所有网关上的全部在途单。`halt` 停止策略但保留网关；`stop` 停止交易网关。撤单是请求而非本地删除：集合竞价、柜台会话未响应或委托已进入撮合时，本地状态会保持 Working，直到柜台确认。应轮询 `GET /api/orders` 或再次调用 `cancel_all`；被拒绝的撤单会进入告警环。

RMS 的现金阀在柜台账本回报后以柜台的 `Available` 为准，并使用 `instruments.conf` 中的合约乘数和初始保证金率进行换算；配置中的 `cash` 仅作为首次回报前的回退值，超过 30 秒未刷新的快照按失败关闭处理。未配置保证金率的品种回退为全额名义。平仓单跳过多空总持仓上限，开仓单仍受限制。`POST /api/risk/limits` 会写入 `ops.conf` 同目录下的 `risk.limits`；删除该文件即恢复编译时的默认值。每个控制台策略实例在连续 20 次拒单后会独立冷却 30 秒，不影响内建策略与人工单。

`POST /api/credit` 是柜台额度接口未接入时的人工/后台录入通道；接入信用适配器后，适配器会以 `source=1` 写入同一张表，控制台无需改动。`assure_ratio_ppm` 为 0 时按 `总资产/总负债` 推导，柜台回报的值原样返回。人工配对包写入 `<ops.conf 同目录>/packages.conf`，重启后恢复。

`/api/risk/limits` 管理的是交易线程中的 Rms：手工单与策略子单都经它逐笔检查，`halt` 也在此处生效。直接写入 desk 环的委托被视为可信生产者，不经过 Rms，这是有意保留的分层；控制台可统一查看和下发限额，但不会改变这条边界。

## 清算

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/clearing` | 清算 | `{accounts:[report]}`，该模式的每个账号一条 |
| `GET /api/clearing?acct=1` | 清算 | 单个账号 |
| `GET /api/clearing?acct=1&run=1` | 清算 | 写出 `run/clear-YYYYMMDD-<mode>.csv`，返回 `{code,msg,path}` |
| `GET /api/clearing/pipeline` | 清算 | 日终流水线：`{run,path,accounts:[{acct,id,have,ok,failed,skipped,pending,blocked,steps:[{i,state,code}],checked,bad,missing,worst,diffs:[{name,dir,clr,pms,diff,has_pms}],report}]}` |
| `GET /api/clearing/pipeline?run=1` | 清算 | 依次执行导入、清算、估值、核对与报表，写入快照并关闭报表步骤 |
| `GET /api/clearing?acct=1&settle=1` | 清算 | 先写入磁盘，再按结算价盯市并进行日终结算，返回 `{code,msg,path,settle_us}` |
| `GET /api/clearing/trades?acct=1&since=0` | 清算 | `{trades:[{seq,ts,acct,id,name,side,qty,px,fee,realized}]}`，仅返回 `seq` 之后的记录 |
| `GET /api/ledger` | 风控 | `{version,stamp_us,assets:[...],positions:[...]}` 最新的柜台完整快照；`?tier=`、`?acct=`、`?name=`、`?direction=` 用于过滤，`direction` 非 0 时仅返回持仓。金额为整元，价格按 1e-4 定标 |
| `POST /api/clearing/cash` | 清算 | 请求体为 `{acct,action:"deposit"\|"withdraw",amount,ccy}`，返回 `{code,msg,seq,acct}` |
| `GET /api/clearing/history?acct=1&days=8` | 清算 | `{accounts:[{acct,id,days:[{day,settle_us,equity,unit_nav,cum_nav,pnl,realized,settled,fees,income,expense,trades,turnover,deposits,withdrawals}]}]}`，按时间正序排列，最多 32 条 |
| `GET /api/clearing/period` | 清算 | `{accounts:[{acct,id,today,d7,d30,ytd}]}` |
| `POST /api/clearing/corp` | 清算 | 请求体为 `{acct,name,event_id,kind,per10_cash,per10_stock,num,den,tax_ppm}`；`kind` 1 为现金分红、2 为送股、3 为拆并股；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/expense` | 清算 | 请求体为 `{acct,action:"mgmt"\|"custody"\|"sales"\|"other"\|"interest",amount}`；负数表示冲回；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/shares` | 清算 | 请求体为 `{acct,action:"subscribe"\|"redeem",shares}`，按变动前的单位净值成交；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/reconcile` | 清算 | 请求体为 `{acct,statement_a,statement_b,qty_tol,money_tol}`；读取 CSV 后返回 `{code,path,count,qty_breaks,money_breaks,rows:[{name,present,qty:[i,a,b],equity:[i,a,b],dqty:[i-a,i-b,a-b],deq:[i-a,i-b,a-b],qty_bad,money_bad}]}`，并将差异表写入磁盘 |
| `GET /api/host/health` | 风控查看 | `{code,stamp_us,level,bits,cpu_ppm,mem_ppm,load_ppm,threads,fds,disk_used_ppm,rx_bps,tx_bps,uptime_s,heartbeat_us,limits}`；心跳年龄在读取时计算 |

出入金由交易线程在下一个节拍应用，读取新余额前需等待约一秒。`amount` 以整币为单位；超过当前现金余额的出金会被清算簿丢弃。

公司行为、计提与份额申赎共用同一条队列，并同样返回序号。`event_id` 在同一品种内必须唯一，重复提交同一组即视为重放。`per10_cash` 以 1e-4 币为单位，`tax_ppm` 为代扣税率（100000 表示 10%）；拆并股按 `new = old * num / den` 缩放。计提金额为负数表示冲回。对账单为 `name,qty,equity,realized,unrealized` 形式的 CSV（金额列可省略），`statement_b` 为可选。`/api/host/health` 的 `level` 0/1/2 分别表示正常、达到阈值 80% 的告警、达到阈值时的严重；`bits` 为 cpu 1、内存 2、磁盘 4、文件描述符 8、心跳 16 的按位或。

报告字段：`acct`、`id`、`cash_in`、`deposits`、`withdrawals`、`cash_balance`、`cash_flow`、`equity`、`equity_settle`、`available`、`realized`、`realized_settle`、`unrealized`、`unrealized_settle`、`today_pnl`、`total_pnl`、`pre_equity`、`commission`、`stamp`、`margin`、`market_value`、`trades`、`turnover`、`day_*`、`day_settled`、`settle_us`、`day_seq`、`shares`、`unit_nav`、`peak_nav`、`drawdown_ppm`、`cumulative_nav`、`distributions_ppm`、`income`、`expense`、`mgmt_fee`、`custody_fee`、`sales_fee`、`fin_interest`、`shares_in`、`shares_out`、`net_flow`、`fx_missing`、`days[]`、`cash[]`、`rows[]`、`recon[]`。金额均以整币为单位；`unit_nav`、`peak_nav` 与 `cumulative_nav` 为单位净值的 ppm。每行对应一个品种：`long`、`short`、`long_today`、`long_yday`、`short_today`、`short_yday`、`avg_long`、`avg_short`、`realized`、`realized_settle`、`unrealized`、`unrealized_settle`、`fees`、`margin`、`mv`、`commission`、`stamp`、`trades`、`turnover`、`ccy`、`fx_ppm`、`mark`、`settle_mark`。行内金额保持该品种的币种，合计则折算为账号的基准币种。本接口的 `days[]` 仅含最近四个已结算日（完整 32 条请用 `/api/clearing/history`），`cash[]` 最多包含八条最近资金流水，`recon[]` 为与 `Pms` 的逐品种数量差异，一致时为空。

CSV 每个品种一行，列依次为
`mode,acct,name,ccy,long,short,long_today,long_yday,short_today,short_yday,avg_long,avg_short,realized,realized_settle,unrealized,unrealized_settle,fees,margin,mv,mark,settle_mark,commission,stamp,trades,turnover,cum_nav,income,expense,net_flow`。

## 健康检查

`GET /api/health` 返回 `ok`，HTTP 状态码 `200`，无需会话，可用于负载均衡或进程守护。

`GET /api/host/health` 需要风控查看权限，返回主机采样结果。交易线程每秒采样一次，仅在等级上升时推送一条链路告警；接口在读取时会重新计算心跳年龄，因此即便交易线程卡住、不再产生新采样，依然能被发现。

## 示例

```
TOKEN=$(curl -s -X POST localhost:8080/api/login \
  -d '{"user":"admin","password":"pitlane","mode":"test"}' | jq -r .token)
curl -s -H "Authorization: Bearer $TOKEN" localhost:8080/api/instruments
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/order \
  -d '{"acct":"sim-test","name":1,"side":1,"qty":1,"px":0}'
curl -s -H "Authorization: Bearer $TOKEN" 'localhost:8080/api/clearing?acct=1'
```
