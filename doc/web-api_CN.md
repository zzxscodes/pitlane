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
| `GET /api/symbols` | 行情 | 当前有行情的品种；已退订或无代码的残留席位不会返回 |
| `GET /api/instruments` | 行情 | `{instruments:[{name,code,class,ccy,tick,mult,margin_ppm,fee_ppm,min_fee,stamp_ppm,short,session,tif,gw}]}`；`tif` 是柜台支持的有效期位掩码（1 IOC、2 FOK、4 当日），`gw` 是该品种绑定的交易网关 id，只接受当日单的股票柜台不会收到会被静默转成当日单的 FAK |
| `GET /api/instruments/search?q=au%202612&limit=20` | 行情 | 柜台合约目录模糊查询：`{code,query,catalog,ready,matches:[{name,subscribed,code,label,product,exchange,class,tick,mult}]}`；`name>0` 表示本进程已订阅，可直接下单；`name=0` 表示尚未订阅的候选合约，客户端选中后会调用订阅接口，待行情到达即可交易。目录由交易网关登录对账后通过 `ReqQryInstrument` 抓取并写入共享块；纸面模式下 `ready=0`，客户端回退为按配置品种过滤 |
| `POST /api/instruments/subscribe` | 行情 | 由上游决定订阅：`{"code":"rb2612"}`。请求进入有界队列后，行情进程分配下一个品种号，向柜台调用 `SubscribeMarketData`，随后把席位写入共享块；客户端轮询搜索接口直到 `name>0`，再通过 `/api/quotes?name=N` 与 `/api/depth?name=N` 获取行情。订阅总量受行情进程的 1024 个定长席位限制，超出后拒绝 |
| `POST /api/instruments/unsubscribe` | 行情 | 按 `{"name":N}` 或 `{"code":"rb2612"}` 释放席位。行情进程调用 `UnSubscribeMarketData`，立即从席位板移除该代码，并在 2 秒宽限期后回收该席位，避免迟到的行情落到下一个品种。策略端可通过 `PL_CMD_UNSUBSCRIBE_CODE` 完成同样的操作 |
| `GET /api/quotes?name=N` | 行情 | 最新盘口：`{quotes:[{name,code,label,class,ccy,has,ts,bid,ask,last,bid_qty,ask_qty,open,high,low,ticks,change_ppm,prev_close,lag_us}]}`；`has=0` 表示该品种尚无行情。`label` 是柜台目录名称（没有则为空）。`prev_close` 是柜台昨收（行情未给出则为 0）。`lag_us` 是最新一笔行情的延迟。带上 `name=N` 时只返回该品种，即使它不在 `instruments.conf` 中。不带 `name` 时仍一次返回所有已配置品种。已退订或代码为空的席位按 `has=0`、`code=""` 返回 |
| `GET /api/accounts` | 行情 | `{accounts:[{num,id,name,class,ccy,cash,env,gateways:[...],td_running}]}`，仅返回当前会话模式下的账号 |
| `GET /api/session?name=N` | market | `{ymd,sec,gate,auction_price,calendar,fresh,rows:[{id,profile,session,half,spans:[{b,e,kind,order,cancel}],prev_spans:[...]}],phase:{name,session,kind,order,cancel,known,modelled,next_begin_sec,span_end_sec}\|null}`。每个在用的交易时段档一行（含 `sessions.conf` 自定义档），外加指定标的在服务器 `sec` 所处的时段。`kind` 为 `pre_open`、`auction`、`auction_nocancel`、`auction_match`（撮合分钟不接新单）、`continuous`、`break`、`close_auction`、`after_hours` 或 `closed`；`order`、`cancel` 表示当前是否接受下单/撤单；`known` 为 0 表示该秒没有覆盖时段；`modelled` 为 0 表示本版本不为该品种设闸（控制台不会拦截）；`prev_spans` 是上一交易日的跨零点段（夜盘凌晨尾段）；`fresh` 为 0 表示交易线程尚未发布当日时段表。控制台每秒按当前可见标的轮询一次 |
| `GET /api/ah` | 行情 | 读取 `run/ah.conf` 中的 A/H 配对：`{pairs:[{a,h,a_px,h_px,fx_ppm,a_adj,premium_ppm,chg_ppm,has}],avg_ppm,chg_ppm,count,ts}`；溢价按分红调整后的 A 除以（H×汇率）计算 |
| `GET /api/series?name=1&tf_ms=60000&src=live&limit=240` | 行情 | `{bars:[{ts,open,high,low,close,volume}],last:{...}}`；`src=tape` 时读取磁盘上的 tape |
| `GET /api/ticks?name=1&limit=300` | 行情 | 实时环中最近的逐笔成交 |
| `GET /api/history?name=1&since_us=0&until_us=0&limit=300` | 行情 | 从 tape 文件回溯逐笔成交 |

`name` 为 `run/instruments.conf` 中的数字品种号。

交易页与品种交易页按当前选中的合约查询 `GET /api/quotes?name=N`，只取这一只标的的行情。`open`、`high`、`low` 取自该行情环内的首笔与极值。有昨收时 `change_ppm` 以昨收为基准，否则以该首笔为基准。`lag_us` 是最新一笔行情的延迟，`ticks` 表示环内样本数。带上 `name` 时会固定该席位，因此从柜台目录临时订阅的合约也能立即显示报价。点击盘口价格会填入委托价。确认框使用同一份行情：`lag_us` 超过 3 秒时提示行情过期；委托价落在盘口涨停价 99% 或跌停价 101% 以内时提示价格接近涨跌停。这两条只出现在确认框，不会拦截下单。委托价高于盘口涨停价或低于跌停价时，控制台直接拦住，不会发出；等于涨跌停价的委托仍可提交。

## 柜台深度、逐笔与性能

行情适配器把每一帧深度数据解码成与柜台无关的 `RawFrame`/`DepthSnap`，增量维护十档订单簿、重建逐笔并分发，控制台读取的是同一个实时视图。内置 CTP 与 XTP Pro 股票适配器都实现了这条链路（XTP 十档全部进入 `DepthSnap`，原始采集帧保留前五档），任何能提供原始行情的适配器都会发布同一份中性订单簿。未接入网关（例如纸面模式）时 `available` 为 0，其余字段也为 0。

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/market/book` | 行情 | `{available,decoded,decode_err,prints,books,stale,crossed,rebuilds,fan_sinks,book:[{name,status,event,levels,exch_us,last,upper,lower,imbalance_ppm,snaps,updates,rebuilds,stale,crossed,bid:[[px,qty]×10],ask:[[px,qty]×10]}],ticks:[{name,aggressor,exch_us,px,qty,volume}]}`；`book` 的槽位 0 为当前选中品种，其余为最近更新的品种（共四个），`ticks` 为最近 12 笔 |
| `GET /api/market/prints` | 行情 | 与 `/api/market/book` 同源，便于按语义获取逐笔成交 |
| `GET /api/perf/hops` | 行情 | `{scale_on,md:{stages:[{stage,n,min_ns,p50_ns,p99_ns,max_ns,over}],total},ops:{...}}`；`md` 为行情线程（收包→解码→建簿→分发），`ops` 为控制台的 beat 循环 |
| `GET /api/perf/baseline?tolerance_ppm=200000` | 行情 | 与基线逐项比较：`{rev,base_rows,cur_rows,regressed,diffs:[{name,base_p99,cur_p99,delta_ppm,regressed,missing}],current}` |
| `POST /api/perf/baseline` | 网关 | 将当前性能画像写入 `<conf 目录>/perf-baseline.txt`，返回 `{code,rows,path}` |
| `GET /api/perf/procs` | 行情 | `{procs:[{name,stamp_us,stages:[{stage,n,min_ns,p50_ns,p99_ns,max_ns,over}],total}]}`。每个进程一行，统计与 `/api/perf/hops` 相同。`engine` 是控制台 beat。有共享区时，行情网关 id、各交易网关 id 和 `stratN` 是这些进程大约每秒发布的账本。`stamp_us` 为 0 表示这份账本就在本进程里 |

`p50_ns`/`p99_ns` 由幅值直方图得出，桶下界即为返回值。`over` 表示该跳超过预算的次数；预算在行情端的 `set_up()` 中设定（解码 4us、建簿 4us、分发 4us、端到端 16us）。

## 席位、日志、灰度与回放

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/ops/seats` | 行情 | `{n,seats:[{id,name,broker,exchange,channel,state,enabled,orders,rejects,reconnects,window,last_us}],channels:[{name,seats}]}`；无真实网关时给出一个 `paper` 席位 |
| `POST /api/ops/seats?action=start\|stop\|fault&id=1` | 网关 | 启动、停止或模拟故障，返回 `{code}` |
| `GET /api/risk/history?since=US` | 风控视图 | `{points:[{ts,place,cancel,place_amt,cancel_amt,count_ppm,amount_ppm,tripped,worst}]}`，按时间升序，每个上报周期一行（固定环形缓冲）。控制台把委托与撤单画成柱、撤单率画成线，突发与缓慢漂移因此可以区分 |
| `GET /api/apps` | 运维视图 | 读取 `run/apps.conf` 并合并本机 supervisor 发布的角色进程、网关进程（md/td/collector，`control=gateway`）与单进程内嵌宿主（`control=builtin`：`console` 行以及单进程下代表内嵌引擎的 `engine` 行共享同一 PID，其 `config` 为系统 conf、`managed=0`，只能查看/保存配置不能单独重启控制台进程）：`{loaded,running,not_running,missing,apps:[{name,role,order,depends,path,config,python,enabled,begin_min,end_min,health,site,managed,pid,params,drift,control,node,local_node,builtin}]}`，`running`/`not_running`/`missing` 汇总所有上述进程；按启动顺序排序，并与网关实际状态、`app-host` 代理状态对照。`health` 为 `running`/`stopped`/`failed`/`missing`/`disabled`/`unknown`。`managed=1` 表示该行可启停：`control=exec` 由本机 `app-host` 拉起，`control=role` 是 supervisor 持有的 md/engine/td/strat/collector-host/app-host 角色进程；`pid` 为进程号，`config` 是该进程实际读取的主配置（系统 conf，或两个宿主角色的 `apps.conf` / `gateways.conf`）。`drift=1` 表示进程仍在跑但文件里的 `params=` 已与启动时不同。`not_running` 只统计已启用但停着或起失败的，`missing` 单独计数：apps.conf 里写了而宿主上从未起过，是配置错误 |
| `GET /api/app/config?name=...` | 网关 | 读取进程当前生效的配置文件：`{name,role,pid,state,managed,node,local_node,files:[{key,path,exists,truncated,text}]}`。`key=main` 为该进程的主配置：一般是系统 conf，`app-host` 为 `apps.conf`，`collector-host` 为 `gateways.conf`；`key=extra` 为 md/td/collector 的柜台配置：`gateways.conf` 中该网关的 `conf=` 优先，否则由系统 conf 的 `adapter=` / `adapter_conf=` 解析；返回体含 `gateway`/`builtin`。跨机进程由控制台经集群报文向该进程所在主机的守护进程请求，并返回 `remote:1`；路径始终是该进程上报的实际路径，不会落到本机同名文件。本机单进程宿主中正在运行的进程按实际状态返回 `running`，不会回退成 `stopped` |
| `POST /api/app/config` | 网关 | `{"name","main":"...","extra":"...","restart":0\|1}` 写回该进程的配置文件；只接受上面解析出的两个路径，`restart=1` 会同时下发重启命令；网关进程可经本机命令板重启（跨机由所在主机守护进程重启）。跨机进程由所在主机的守护进程写自己的路径、在该主机解析柜台配置并在本机命令板排队重启。返回 `{code,msg,saved,restarted,main}` |
| `GET /api/roles` | 运维视图 | 从共享块读取：`{live,stalled,stale_us,roles:[{name,state,age_us}]}`，每行的 `state` 为 `live`/`stale`/`unknown`；md/td 心跳会合并各网关分片心跳，单进程一网关的部署不会误报 unknown。进程还活着但卡住时 pid 依然有效，宿主 supervisor 的 `waitpid` 看不到，只有心跳年龄能区分「卡住」和「慢」。从未写过心跳的角色是 `unknown`（未运行，不是故障），不计入统计；单进程 paper 运行没有共享块，返回空列表 |
| `GET /api/ops/attention` | 运维视图 | 返回当前模式下按严重度排序的待处理事项：`{code,stamp_us,env,count,critical,warn,info,truncated,items:[{sev,kind,code,target,detail,ref}]}`。把引擎状态与 MD/TD 通道（`system`）、未确认的严重/预警告警（`alarm`）、失败或自动启动但未启动的网关（`gateway`，手动停止的网关不算）、已启用进程的停止/失败/缺失/参数漂移（`process`，飘移只在进程运行时报告）、停滞的角色心跳（`role`，`unknown` 不算）和主机阈值（`host`，按 `bits` 给出 cpu/mem/disk/fds/heartbeat/iowait）收敛成一份可执行列表。`sev` 为 `critical`/`warn`/`info`，`ref` 为告警序号或角色心跳年龄（微秒），`count` 为收敛后的总数，`items` 最多 32 条并用 `truncated` 标记截断。规则集中在 `ops/ops_attention.hpp` 的纯函数中，由 `trading_ops_attention` 穷举/随机模型检查覆盖；控制台页头与系统页只消费这份列表，各页签不再重复渲染笼统的状态数字条 |
| `GET /api/monitor` | 运维视图 | `{level,rows,tripped,gen,indicators:[{name,key,group,axis,mode,current,warn,critical,level}]}`。每个信号一行，自带预警与严重区间并推导出 `level`（0 正常、1 预警、2 严重），临近阈值的指标在告警前就能看到。`group` 为 `host`、`flow`、`risk`、`counter` 或 `app`；风险行还给出聚合 `axis`（`product`、`account`、`strategy`、`product&strategy`、`account&strategy`、`account&market`）与该桶的 `key`。`mode` 为 `below` 表示上限、`above` 表示下限。指标板由交易线程每秒重建一次 |
| `GET /api/sites` | 运维视图 | 每个 `monitor.conf` 站点一行：`{weekday,minute,stale_us,alerting,configured,sites:[{id,name,machine,begin_min,end_min,week_begin,week_end,enabled,state,apps,expected,running,down,missing,report_age_us,members:[...]}]}`。`state` 为 `up`/`warn`/`stale`/`starting`/`off-hours`/`off-week`/`disabled`；`off-week` 与 `off-hours` 不计入 `alerting`，因为部署在非运行时段缺席不是故障。`expected` 只统计各自 `window=` 已开启的进程，`down` 为其中未运行的数量，因此只做日盘的策略不会让站点在夜里显示异常。`site=` 指向不存在的站点时，这些进程会被单独列为一个以其原始 id 命名的分组而不是被丢弃；`report_age_us` 不会为负，运行中的本地站点最小为 0 |
| `GET /api/groups` | 运维视图 | `{configured,groups:[{name,accounts,gross,net,largest,max_gross,max_net,max_acct,gross_headroom,net_headroom,breach,halted,members:[acct]}]}`，按 `monitor.conf` 的 `group` 行折叠当前持仓与标记价；`breach` 为 `ok`/`gross`/`net`/`account`/`halted`/`multiple`，没有持仓的分组仍给出上限 |
| `GET /api/monitor/bands?axis=...&bucket=...` | 风控查看 | `{axis,bucket,limits,bands:[{name,warn,critical,source}]}`，每个风险指标的两档阈值以及来源（`conf` 来自 `monitor.conf`，`compiled` 为编译期缺省）。指标名的 `_ppm` 后缀不影响匹配 |
| `GET /api/monitor/history?axis=...&bucket=...&name=...&since=N&limit=N` | 风控查看 | `{axis,bucket,name,source,points:[{ts,current,warn,critical,level}]}`，同一分桶同一指标在本次进程内的采样，最旧在前；`source` 为 `ring` 或 `file`。只给 `from`/`to`/`path` 且不带分桶时，返回已发布的槽位索引 |
| `GET /api/monitor/conf` | 运维视图 | `{path,apps_path,history_path,sites:[...],limits:[...],groups:[...]}`，即控制台所见的整份监控配置，供页面直接编辑 |
| `POST /api/monitor/conf` | 网关 | `{"action":"reload"\|"site"\|"site_remove"\|"group"\|"group_remove"\|"limit"\|"limit_remove",...}`，写回 `run/monitor.conf` 并立即生效；`site` 与 `group` 按 id/名称就地替换而不是追加 |
| `POST /api/monitor/export` | 风控查看 | 把分桶采样写到 `run/monitor-history.csv`（或请求体里的 `path`），返回写入行数 |
| `POST /api/app` | 网关 | `{"action":"add"\|"update"\|"remove"\|"reload","name",...,"exec","args","params","node","gw_id","seat","launch"}`：单机/out-of-cluster 编辑 `run/apps.conf` 并写回；`depends` 指向未列出的进程会被拒绝。cluster 模式下带 `exec=`（或 `launch=app`）的行经 `@host` 配置 RPC 写入目标节点 `apps.conf`，无 `exec=` 的原生角色（`launch=role`，可带 `node`/`gw_id`/`seat`）写入目标节点 `<work_dir>/cluster_roles.conf`，由该节点守护进程 fork；`remove` 先查角色清单再查 `apps.conf`。亦可 `{"action":"start"\|"stop"\|"restart","name","node"}`：经共享命令板/集群网格交给所属 `app-host` 代理或 supervisor；带 `exec=` 的行由代理拉起，角色行（md/engine/td/strat/collector-host/app-host）由 supervisor 执行启停与重启；两者都不是时返回 `app has no exec=, not managed by this host`；无共享板时返回明确拒绝 |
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
| `GET /api/tape/meta?path=run/tape.plt` | 行情 | `{code:0,path,kind:"block|mbo|csv|parquet",versions,blocks,symbol,rows,bytes,first_ts,last_ts,last_version}`；Parquet 另带 `parquet_kind:"quote|event"`、`schema_version`、`instrument`；CSV 的 `rows`/`bytes`/`first_ts`/`last_ts` 按有效行统计，`versions`/`blocks`/`last_version` 为 0 |
| `GET /api/tape/rows?path=run/tape.plt&version=0&since=0&until=0&offset=0&limit=100&cols=255` | 行情 | 块存储/Parquet quote：`{code:0,version,rows,total,ticks:[{ts,bid,ask,last,bid_qty,ask_qty}]}`；MBO/Parquet event：`ticks:[{ts,exch,local,name,kind,seq,id,px,qty,side,act,last}]`；Parquet 的 `limit` 同样封顶 300 |
| `GET /api/tape/describe?path=run/tape.plt&version=0` | 行情 | `{code:0,version,rows,cols:[{name,min,max,last,mean}]}`；块存储共八列，MBO/Parquet event 返回事件字段统计与各事件计数，Parquet quote 返回八列（含 local_us/last_qty） |

`path` 相对于 hub 的工作目录解析。使用 `..` 越出该目录，或文件不是受支持的块存储 / MBO / CSV / Parquet tape 时，返回 `400`；文件不存在时返回 `404`。`kind` 为 `block`（块存储）、`mbo`（逐单深度事件）、`parquet`（Parquet quote/event，由 `parquet_kind` 区分）或 `csv`（CSV 转储）。Parquet 的 `versions`/`blocks`/`last_version` 为 0，`rows`/`bytes`/`first_ts`/`last_ts` 来自 footer 与文件元数据。`versions`、`blocks`、`last_version` 描述提交链，`rows`、`bytes`、`first_ts`、`last_ts` 描述最新版本。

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

## 数据质量、分钟线与文件检查

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/data/quality?path=run/data/quotes.csv&jump_ppm=&spread_ppm=&gap_us=&zero_vol=&kind=quote\|trade\|order&session=` | 行情 | 行情/成交/委托质量检查：`{code,kind,path,rows,kept,dropped,gaps,first_ts,last_ts,last_min,last_max,volume,cfg:{...},reasons:{...},rejected:[...]}`。行情支持 CSV、块式 `.plt` 与 Parquet quote；成交/委托支持 CSV 与 Parquet event `kind=Print`。CSV 行情列为 `ts_us,bid,ask,last,bid_qty,ask_qty,volume`；逐笔以最新价填买卖价。`session` 去掉 `astock`/`etf`/`future-day`/`future-night-2300`/`future-night-0100`/`future-night-0230` 时段外的逐笔 |
| `POST /api/data/clean` | 清算 | 请求体 `{path,kind,jump_ppm,spread_ppm,gap_us,zero_vol,out}`，按同一配置过滤行情或逐笔并写出 CSV（默认写到配置目录 `clean-YYYYMMDD-HHMMSS.csv`；`out` 相对工作目录且不能越界），返回 `{code,path,out,rows,kept,dropped,gaps,reasons}` |
| `GET /api/data/minbar?path=run/data/ticks.csv&prev_close=&up_limit=&down_limit=&start_min=&end_min=&close_px=&head=&tail=&limit=&eps=&session=` | 行情 | 由 tick CSV（`ts,px,qty`，也接受 `ts_us`）生成分钟线。可选 `session` 在聚合前去掉会场时段外的逐笔 |
| `GET /api/data/complete?path=run/data/ticks.csv&start_min=&end_min=&session=` | 行情 | 分钟完整度：`{code,path,ticks,bars,expect,missing,start_min,end_min,miss:[minute,...]}`，列出窗口内缺失的分钟（最多展示 64 个） |
| `GET /api/data/score?path=run/data/daybar.csv&ref=run/data/daybar_ref.csv&thresh_ppm=10000` | 行情 | 日频相对参照打分：`{code,path,ref,rows,finite,low,low_ppm,low_quality,mean_ppm,thresh_ppm,score:[{name,err_ppm,missing_ref,low}]}`。`err_ppm` 为字段相对误差均方根；不少于 5% 的有效品种超过 `thresh_ppm` 时 `low_quality=1` |
| `GET /api/data/fuse?paths=run/data/daybar.csv,run/data/daybar_b.csv&ref=run/data/daybar_ref.csv&kind=quote\|trade\|order` | 行情 | 多源融合：`{code,kind,sources,rows,pick:[{name,source,err_ppm}]}`。行情/成交按相对 `ref` 的最低分选取；`kind=order` 按行数排序且不需要 `ref` |
| `GET /api/data/checks?path=run/data_checks.conf` | 行情 | 读取检查清单并逐项验证：`{code,path,loaded,now_us,trading_day,rows:[...]}`。不传 `path` 时读取配置目录的 `data_checks.conf` |
| `GET /api/data/catalog?dir=run/data&max_age_sec=86400` | 行情 | 本地数据目录与血缘：`{code,dir,max_age_sec,count,items:[{path,kind,bytes,mtime_us,age_sec,fresh,rows,schema_ok,columns,note}]}`。按文件头/扩展名识别 `csv`、`tape-csv`、`tape-block`、`tape-mbo`、`parquet`、`conf` 等，检查行情/逐笔/日频 CSV 的字段结构，统计小文件行数、Parquet 行数与存活年龄；只读目录且条数有界 |

质量检查与清洗对单次 CSV 只解析一遍；分钟线按分钟整型聚合，滚动窗口直接按窗口求和以保持确定性；文件行数按 64 KB 块流式统计。越出工作目录的 `path` 或 `out` 返回 `400`，文件不可读返回 `400`。

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/data/quality?path=run/data/quotes.csv'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/data/clean \
  -d '{"path":"run/data/quotes.csv","out":"run/clean.csv"}'
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/data/minbar?path=run/data/ticks.csv&prev_close=99000'
curl -s -H "Authorization: Bearer $TOKEN" 'localhost:8080/api/data/checks'
```

## 交易

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/status` | 行情 | 快照：`state`、`md_up`、`td_up`、`halted`、`note`、计数器（含 `ack_timeouts`、`life_timeouts`、`pull_timeouts`）、风控指标（`net_qty`、`realized`、`unrealized`、`equity`、`peak`、`drawdown`、`turnover`、`fees`、`rejects`，金额统一为整数货币单位，已实现/未实现/成交额取清算账本并与持仓表一致）、`rms`（同 `GET /api/risk/limits`）、主机信息，以及按模式过滤的 `pos`（来自清算持仓，同日/昨仓拆分）与 `orders`；每条订单带 `src`（0 手工，1 自动策略）与 `acct`（归属账户号） |
| `POST /api/order` | 交易 | 新委托：`{"name":1,"side":1,"qty":2,"px":0,"acct":"sim-test","off":0,"biz":0}`；`side` 为 1 买、2 卖；`px` 为 0 时取该品种对手价；`off` 取 0–3 分别表示开仓、平仓、平今、平昨，4–6 为对应的强平变体；`biz` 取 0–15 表示业务轴（0 普通买卖，1–6 为融资买入/融券卖出/买券还券/卖券还款/申购/赎回，7–15 为本地记账类；控制台直通单只接受 0–6）。撤销单笔在途单：`{"action":"cancel","tag":N}`，`tag` 取自 `GET /api/status` 的订单标签。全部撤单仍走 `POST /api/control`。柜台本来会拒绝的委托返回 `409` 与 `{"code":N,"msg":"session ...","phase":"...","session":"...","next_begin_sec":S,"sec":T}`，`code` 1 休市、2 休市间隙、3 撮合后冻结、4 不可撤、5 该时段只接受限价单（市价/对手价/己方价被拒）、6 集合竞价撮合分钟不接新单、7 未知；`run/ops.conf` 的 `session_gate = 0` 关闭时段拒绝，`session_auction_price = 0` 取消竞价与盘后限价要求；竞价阶段的手工/篮子/算法/条件单即使请求了 IOC/FOK 也会按限价当日单发出 |
| `POST /api/basket` | 交易 | `{"legs":[{"name":1,"target":5},{"name":2,"target":-3}],"acct":"sim-test"}`；`target` 为目标净仓；单次最多 `basket_legs` 条腿（`run/ops.conf` 启动期软容量，默认 32、上限 64；超出返回 400 `too many legs`） |
| `POST /api/algo` | 交易 | 建单：`{"action":"create","name":1,"side":2,"qty":4,"horizon_ms":2000,"slice_ms":500,"t0":0,"style":"twap\|vwap","curve":"1,2,4,3","min_slice":0}`；`style` 缺省为 TWAP，VWAP 以 `curve` 的正数权重描述成交量分布（最多 `algo_curve` 段，默认 32、上限 64，为空则均匀分布），`min_slice` 为稀疏阈值（低于该手数的切片会合并到更少的窗口中）。`t0:1` 表示先建仓、再收回起始净仓。控制：`{"action":"pause\|resume\|cancel","id":7}`，或 `{"action":"update","id":7,"qty":6,"horizon_ms":3000,"slice_ms":500}`（缺省字段保持原值）。响应包含 `id` |
| `GET /api/cond` | 行情 | 两张自动单簿的一致性快照：`{"cond":[...],"chase":[...]}`；每行带 `id`、`name`、`code`、`side`、`qty`、`state`（`armed`、`working`、`done`、`rejected`、`cancelled`）、触发价或步长字段，以及子单标签 |
| `POST /api/cond` | 交易 | 挂单：`{"name":1,"side":1,"qty":1,"trig":0,"trig_px":7800000000,"px":0,"tif":2}`；`trig` 取 0–1 表示最新价 ≥/≤，取 2–3 表示卖一 ≥/≤，取 4–5 表示买一 ≥/≤；`px` 为 0 时，触发后取对手价，并走与手工单相同的直通链路和完整风控。撤销：`{"action":"cancel","id":3}` |
| `POST /api/chase` | 交易 | 启动：`{"name":1,"side":1,"qty":2,"step_px":0,"interval_ms":500,"take":0,"tif":2}`；始终保留一张对手价子单，盘口偏移达到 `step_px` 后撤旧补新（`0` 表示一跳），`take:1` 时只按剩余量成交一次、不再追价。停止：`{"action":"stop","id":4}` 撤销在场子单。响应包含 `id` |
| `POST /api/basket-netting` | 交易 | `{"rows_a":[{acct,counter,name,side,qty}],"rows_b":[...]}`，按账户+柜台+合约把两份篮子中的相反方向配对；返回 `{matched_qty,match_rows,remain_a,remain_b,...}`，只预览/导出余量，不发往柜台 |
| `GET /api/file-order` | 运维视图 | `run/file-order.conf` 投放目录扫单状态：`{enabled,auto_send,watch_dir,backup_dir,last_file,last_rows,last_sent,last_err,files_ok,files_bad}` |
| `POST /api/file-order` | 交易 | `{"action":"reload"}` 重读 `run/file-order.conf`，无需重启 |
| `POST /api/netting` | 交易 | `{"scope":1,"lot":1,"apply":0,"rows":[{"name":1,"side":1,"qty":2}]}`；`scope` 1 为账户+柜台、2 为账户、3 为标的；`apply=1` 时按净额逐腿发送 IOC |
| `POST /api/unlock` | 交易 | `{"name":1,"long_qty":600,"short_qty":400,"lot":1,"clip":0,"px":0,"apply":0}`；按较小一侧配对，`clip` 限制单腿数量 |
| `POST /api/pair/order` | 交易 | `{"a_name":1,"a_side":1,"a_qty":1,"a_px":3500000000,"b_name":3,"b_side":2,"b_qty":1,"b_px":3400000000,"fx_ppm":1000000,"apply":1}`；先 A 后 B；`fx_ppm` 仅用于价差预览 |

`acct` 来自 `run/accounts.conf`，必须属于当前登录模式。被风控拒绝的单据返回 `code:1`，原因位于 `msg` 中，例如 `rejected: short not allowed on 2 (0 available)` 或 `rejected: no quote for name 3`。

## 研究、回测与策略实例

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/system` | 行情 | 总览：`state`、`halted`、`mode`、`md_up`、`td_up`、`quotes`、`equity`、`drawdown`、`uptime_us`、`snapshot`、`gateways{total,running,failed}`、`strategies{total,running}`（与 `/api/strategies` 同口径，含进程内与多进程策略席位）、`research{state,id,rows}`、`backtest{state,id}`、`alarms{critical,warn}`、`pre{rules,active,accts}`、`web{port}`；`caps{basket_legs,basket_slots,algo_slots,algo_curve,cond_slots,chase_slots,netting_rows}` 为钳制后的启动容量，`manual{baskets_active,algos_active}` 为当前手工父单活动数 |
| `GET /api/research` | 行情 | 最近一次研究的返回：`{code,id,param_hash,state,started_us,done_us,rows_n,note,same_fills,best,rows}`。`same_fills` 是选出的因子在与策略席位相同的 FactorStrategy 上重放得到的成交数，未完成时为 -1；`best` 另含样本外验证 `oos_n`、`oos_rank_ic`、`oos_turnover`、`oos_score`（最后 30% 数据）。网格覆盖 12 类因子（kind 1..8 与 10..13：收益率、动量、波动率、ZScore、EMA、RSI、OFI、盘口不平衡、收益自相关、区间位置、非流动性、订单流压力；9 保留给配对策略） |
| `POST /api/research` | 运维视图 | `{"tape":"...","name":1}`；省略 `tape` 时使用控制台的 tape；返回 `202 {code:0,msg:"queued",id:N,param_hash,state:"queued"}` |
| `GET /api/research/factors` | 行情 | 因子元数据：`{code,count,items:[{kind,name,min_window,desc}]}`，供脚本、回测与界面共用同一份类型定义 |
| `GET /api/jobs/history` | 行情 | 最近任务历史（最多 16 条，研究/因子回测/做市/可实现组合）：`{code,count,items:[{id,param_hash,kind,state,mode,factor_kind,window,sign,threshold_ppm,fee_ppm,cash,exec_mode,exec_bars,rebalance_bars,buckets,rebalance_threshold_ppm,max_spread_ppm,min_top_qty,slippage_ppm,allow_short,skip_locked,started_us,done_us,return_ppm,excess_ppm,trades,fees,rows_n,blocked,tape,note}]}`；`param_hash` 由全部请求参数确定性计算，用于复现和去重 |
| `POST /api/research/apply` | 网关 | 将 best 行写入 `work_dir/research.conf`（没有 work_dir 时写到 ops.conf 同目录）：`{code:0,msg:"applied",path,kind,window,sign,threshold_ppm,horizon}` |
| `GET /api/backtest` | 行情 | 最近一次回测的指标，含 `param_hash`、`mode`、`sharpe_ppm`、`max_dd_ppm`、`sortino_ppm`、`calmar_ppm`、`benchmark_return_ppm`（买入持有基准）、`excess_ppm`、`info_ratio_milli`、`win_ppm`、`exposure_ppm`、`rebalances`、`blocked`、`threshold_skips` 等；报告另含 `dd:[{peak,trough,recover,depth,length,to_trough,recovery,peak_us,trough_us,recover_us}]`（最多 8 个最大回撤区间）、`years:[{y,ret}]`、`months:[{y,m,ret}]`，以及 `curve_n` 与 `curve:[{t,eq,dd}]`（最多 512 点） |
| `POST /api/backtest` | 运维视图 | `{"tape","name","kind","window","sign","threshold_ppm","qty","fee_ppm","cash"}`；`mode:1` 切到被动做市（`maker_join`、`maker_min_edge`、`maker_adverse`、`maker_max_ahead_ppm`、`maker_max_net`、`maker_cooldown_us`）；`mode:2` 切到可实现组合回测，可带 `exec_mode`（0 同 bar 对手价、1 次 bar 对手价、2 TWAP、3 VWAP）、`exec_bars`、`rebalance_bars`、`buckets`（1..10 错峰分仓，不超过 `rebalance_bars`）、`rebalance_threshold_ppm`、`max_spread_ppm`、`min_top_qty`、`slippage_ppm`、`allow_short`、`skip_locked`。显式 tape 不存在返回 `400 tape not found`；仅在 `tape` 与默认 tape 都为空时才使用 synthetic tape。返回 `202 {code:0,msg:"queued",id:N,param_hash,state:"queued"}` |
| `POST /api/md-export` | 运维视图 | `{"src":".plmd 文件/目录","out":"CSV/Parquet 文件/目录","format":"csv|parquet|auto"}`；默认按 `.parquet` 目标文件后缀或显式 `format=parquet` 导出 Parquet quote 与 `<code>.prints.parquet`，否则导出 CSV 与 `<code>.prints.csv`；`200 {code:0,msg:"ok",files,instruments,rows,prints,skipped,out}` |
| `GET /api/strategies` | 行情 | 当前模式的统一策略表 `{code:0,strategies:[...]}`：合并本进程内策略注册表与多进程策略席位（`mp_share` 的 `seat_perf`）；每行含 `id`、`origin`（`inline`/`seat`）、`seat`、`state`、`state_name`、`kind`、`window`、`sign`、`threshold_ppm`、`qty`、`factor`、`position`、`signals`、`orders`、`rejects`、`fills`、`fill_qty`、`turnover`、`fees`、`wins`、`rounds`、`realized`、`unrealized`、`pnl`、`shared`、`last_sig_us`、`started_us`、`app`、`note` |
| `GET /api/strategy/series?id=&limit=120` | 行情 | 逐策略表现历史 `{code:0,series:[{id,origin,seat,n,points:[[ts_us,pnl,realized,unrealized,position,factor,orders,fill_qty,rejects],...]}]}`；`id` 可选过滤单个策略，`limit` 默认 160、上限 512；采样由交易线程约每 500ms 写入固定 512 点环（本次进程内有效），同时覆盖进程内单腿/配对策略与多进程策略席位。统一外壳对每套系统调用该接口并给 `id` 加 `<sys>:` 前缀，与 `/api/strategies` 的合并键一致 |
| `GET /api/pair` | 行情 | 当前模式的配对表 `{code:0,pairs:[...],n:N,packages:[{id,state,state_name,name_a,name_b,ratio_ppm,qty_a,qty_b,filled_a,filled_b,remain_a,remain_b,fx_ppm,note}],pkg_n:N}`；`pairs` 来自价差策略引擎，`packages` 为人工配对包 |
| `POST /api/pair` | 交易 | 人工配对包：`{"action":"create","name_a":1,"name_b":3,"qty_a":10,"ratio_ppm":1500000,"fx_ppm":1000000,"note":"..."}`；`update` 需要 `id` 以及可选的新 `qty_a`/`ratio_ppm`/`fx_ppm`/`note`；`cancel`、`close`、`fill` 需要 `id`，其中 `fill` 另需 `leg`（1=A，2=B）与 `qty`。返回 `{code,msg,id,state}` |
| `POST /api/strategy` | 交易 | `{"action":"add\|remove\|start\|stop\|pause\|resume","id":"s1"}`；`add` 还需 `acct`、`instrument`、`kind`、`window`、`sign`、`threshold_ppm`、`qty`、`cooldown_ms`，kind 9 另需 `instrument_b`、`ratio_ppm`；返回 `202 {code:0,msg:"queued"}` |

研究与回测任务交给唯一的后台 worker 线程，客户端轮询对应的 `GET`，直到 `state` 变为 `done` 或 `failed`。worker 读取定长请求环，环满时返回 `503`（`{code:5,msg:"job queue busy"}`）。缺少字段返回 `400`（`code:1`，`missing <field>`）；无令牌返回 `401`；权限位不足返回 `403`。网格仅在前 70% 的 tape 上评分，阈值和符号也在这一段确定。tape 文件不存在时，改用内置的确定性合成 tape，并在 `note` 中标注 `synthetic`。

`kind` 取 1..9：Return、Momentum、Volatility、ZScore、Ema、Rsi、Ofi、Imbalance、Pair。`sign` 为 1 或 -1，`window` 为 2..256，`threshold_ppm`、`qty`、`fee_ppm`、`cash` 均取正数。研究行字段为 `kind`、`window`、`horizon`、`n`、`ic`、`rank_ic`、`hit`、`turnover`、`icir`、`score`；`best` 另含 `sign` 与 `threshold_ppm`。

策略行与计数按会话模式过滤；命令指向另一模式的实例时，会被注册表拒绝。`start`、`stop`、`pause`、`resume` 修改一个槽，`remove` 清空槽，`add` 会拒绝重复的 id 或第 9 个实例。行字段包括 `id`、`origin`、`seat`、`state`、`state_name`、`kind`、`window`、`sign`、`acct`、`instrument`、`threshold_ppm`、`qty`、`factor`、`position`、`signals`、`orders`、`rejects`、`fills`、`fill_qty`、`turnover`、`fees`、`wins`、`rounds`、`realized`、`unrealized`、`pnl`、`shared`、`last_sig_us`、`started_us`、`app`、`note`。单腿实例的 `realized`/`unrealized` 来自该实例自己的成交账本（平均成本、用最新中间价盯市），即使多个实例共用同一账户与合约也按实例归属；`shared` 仍标记共用账户与合约，`fees` 来自账户该合约的 PMS，共用时是账户口径。接口中的盈亏与成交额保持 1e-4 价格定点原始单位；控制台按合约 `mult` 折算为元（原始值 × `mult` / 1e4），并按 `pnl / turnover × 1e6` 显示累计成交额口径的收益率 ppm。配对行沿用单腿字段，并按 A 腿填写 `position`，另加 `instrument_b`、`ratio_ppm`、`position_b`、`spread`、`mean`、`sd`、`pair_ready`、`rounds`、`wins`、`losses`、`timeouts`、`stop_hits`；`factor` 为配对 z 值（ppm）。`GET /api/pair` 以独立表格展示同一批实例。多进程策略席位通过共享块发布 `origin="seat"` 行：`seat` 为席位号，`app` 为 `run/apps.conf` 受管进程名（或 supervisor 的 `stratN`），前端据此把启停按钮经 `POST /api/app` 路由到对应进程；`PITLANE_APP_NAME` 环境变量可为 app-host 拉起的席位指定名称。实例依据因子符号与阈值定价，两次信号之间至少间隔 `cooldown_ms`；订单通过 `submit_manual` 提交，因此 `Rms`、`Oms`、`Pms` 与手工单看到的是同一条链路。

`strategies.conf` 与 `ops.conf` 同目录：

```
strategy = <id> <acct_id> <instrument> <kind> <window> <sign> <threshold_ppm> <qty> <cooldown_ms> [test|live] [b=<instrument_b> ratio=<ppm>] [auto]
```

`b=` 与 `ratio=` 仅在 kind 9 时生效；`auto` 使实例在第一个交易节拍自动启动，并随控制台的 tape 回放一同完成。

该文件在启动时读取；`add` 与 `remove` 只修改当前进程，不回写文件。`/api/research/apply` 将 `factor_kind`、`factor_window`、`factor_sign`、`signal_ppm`、`horizon_bars`、`samples`、`ic_ppm`、`rank_ic_ppm`、`hit_rate_ppm`、`turnover_ppm`、`score_ppm` 写入 `research.conf`。策略席位下次启动时从 `work_dir/research.conf` 读取同一份因子；回测页用「用该结果回测」带上同一组参数，走同一条 FactorStrategy。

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
| `POST /api/alarms/confirm` | 风控控制 | 确认告警即解除告警。`{seq:N}` 确认单条；空请求体清除当前已产生的全部告警。清除水位不是静音：之后新产生的告警仍正常上报。未知 seq 返回 `400`。响应为 `{code,msg,cleared_upto,cursor}` |
| `GET /api/risk/precheck` | 风控视图 | 盘前规则上限、黑名单数量、活动单数量、熔断标记，以及各账户 1 秒/10 秒的下单、撤单、名义金额与撤单率计数；另有 `exempt`（跳过逐笔闸门的策略 id）与 `bypassed`（已跳过闸门的委托数） |
| `GET /api/events?since=N` | 运维视图 | 返回 `N` 之后的审计记录与下一个游标：`{events:[{seq,kind,code,msg,ts,user,req,rsp}],cursor}`。`user` 是发起命令的操作员，`req` 是简短的请求摘要（`direct name=1 buy qty=2 px=...`），由 HTTP 线程按序号关联；`rsp` 是回执文字，因此拒单能看到原因而不只是错误码 |
| `GET /api/gateways` | 运维视图 | 该模式的网关：`state`、`note`、`acct`、`auto`、`available`。cluster 模式下本机与各节点共享板上报的网关/角色行合并显示，`note` 标注节点归属 |
| `GET /api/cluster` | 运维视图 | `{code:0,clustered,node,nodes,local_node,roles_conf}`，返回本控制台所在节点、集群节点数以及角色清单文件名；非 cluster 部署返回 `clustered:0,nodes:1`。前端据此在网关/进程表单显示目标/MD/TD 节点选择器 |
| `POST /api/gateway` | 网关 | `{"action":"start\|stop\|restart","id":"sim-td"}`，仅限同一模式。`restart` 为停再起，用于让适配器重读自己的 conf。另支持运行中配置编辑：`{"action":"add","id":"x-md","kind":"md","adapter":"paper","acct":"..."}`、`{"action":"add_pair","md_id":"x-md","td_id":"x-td","adapter":"...","acct":"...","new_acct":"...","new_inst_code":"SYN2"}`、`{"action":"update","id":"x-td",...}`、`{"action":"remove","id":"x-td"}`、`{"action":"reload"}`；单机多进程模式直接改写本机配置文件并触发 supervisor/engine/host bridge 热更新，cluster 模式额外接受 `node`/`md_node`/`td_node`，经 `@host` RPC 把配置写到目标主机并更新该节点 `cluster_roles.conf`（仅允许移除末尾网关行） |
| `GET /api/table/<name>` | 运维视图 | 参考数据表，`<name>` 为 `blacklist`、`products`、`traders`、`rates`、`indicators`、`roles` 或 `appversions`：`{path,rows,items:[...]}`。每张表原先都在数据库里，现在各是一个文件（`run/blacklist.conf` 等），`path` 就是它的位置 |
| `POST /api/table/<name>` | 网关 | `{"table":<name>,"action":"set\|remove",...}`，编辑一行并写回文件。`blacklist` 改完立即下发到盘前闸门，因此下一次下单就按新名单拦截；`rates` 由 `from`+`to` 两列共同定位；`appversions` 按 `sn` 幂等，重放同一个序号只更新不追加 |
| `GET /api/risk/acct` | 风控查看 | `{path,rows,global:{...},accounts:[{acct,id,counter,counter_id,...}]}`，每账户（可选按柜台）一套**完整的**盘前规则（与 `ops.conf` 的全局规则同义，未写的键即关闭，不继承）。`counter` 为 1-based 柜台序号，`counter_id` 为对应网关 id；解析顺序为柜台行 → 账户行 → 全局 |
| `POST /api/risk/acct` | 风控控制 | `{"acct":1,"counter":"ctp-td","max_notional":"500000,700000",...}` 写入 `run/risk-acct.conf` 并立即下发；`counter` 可为网关 id 或数字序号，省略则作用于该账户全部柜台。`{"action":"remove","acct":1,"counter":"..."}` 删除对应覆盖 |
| `POST /api/site` | 网关 | `{"action":"start\|stop\|restart","id":"<site>"}`，对该子系统在 `apps.conf` 里绑定的全部进程整体执行，按 `order` 正序启动/重启、反序停止；返回 `{code,action,site,apps:[{name,role,status}],ok,failed,unmanaged}`，`unmanaged` 表示该进程不由本机网关托管，不算失败 |
| `POST /api/control` | 风控控制，reload/stop 走网关，单笔撤单走交易 | `{"action":"pause|resume|halt|resume_risk|reload|cancel_all|stop"}`；`stop` 仅在实盘可用。单笔撤单为 `{"action":"cancel","tag":N}`，需要交易权限 |
| `GET /api/credit` | 行情 | 该模式每个账号的信用额度：`{code:0,accounts:[{acct,id,class,ccy,source,asset_balance,total_debt,fund_debt,stock_debt,assure_ratio_ppm,finance_quota,finance_left,shortsell_quota,shortsell_left,long_qty,short_qty,special_short}]}`；`source` 0 未接入、1 柜台、2 手工 |
| `POST /api/credit` | 风控控制 | `{"action":"set","acct":1,"asset_balance":...,"total_debt":...,"fund_debt":...,"stock_debt":...,"finance_quota":...,"shortsell_quota":...,"assure_ratio_ppm":...}`，或 `{"action":"clear","acct":1}`；写入 `<ops.conf 同目录>/credit.conf` |
| `GET /api/borrow` | 行情 | 按账号+标的的融券台账：`{code:0,rows:[{acct,name,code,qty,source}]}`；`source` 1 柜台、2 手工 |
| `POST /api/borrow` | 风控控制 | `{"action":"set","acct":1,"name":1,"qty":500}`，或 `{"action":"clear","acct":1,"name":1}`；写入 `<ops.conf 同目录>/borrow.conf`。柜台没有约券接口时使用 |
| `GET /api/risk/limits` | 风控视图 | 进程内 Rms 的实时限额与分层标记：`{code:0,rms:{max_order_qty,max_order_notional,max_pos_long,max_pos_short,max_daily_notional,price_band_ppm,tick_size,lot_size,max_orders_per_sec,max_live_orders,halted,precheck}}` |
| `POST /api/risk/limits` | 风控控制 | 仅覆盖请求中出现的字段，缺失字段沿用当前值，负数会被拒绝：`{"max_order_qty":...,"max_order_notional":...,"max_pos_long":...,"max_pos_short":...,"max_daily_notional":...,"max_orders_per_sec":...,"max_live_orders":...,"price_band_ppm":...,"tick_size":...,"lot_size":...}`；经 `OpsKind::RiskLimits` 下发至交易线程的 Rms，并写入 `<ops.conf 同目录>/risk.limits`，在启动时、首单之前加载 |
| `GET /api/risk/breaker` | 风控查看 | 实时生效的自动风控与策略熔断配置：`{code:0,path,risk_guard,max_daily_loss,max_drawdown_ppm,max_reject_ppm,stale_tick_us,strategy_breaker,strategy_reject_limit,strategy_pause_us}`；`path` 为 `ops.conf` 路径 |
| `POST /api/risk/breaker` | 风控控制 | 仅覆盖请求中出现的熔断字段，校验范围后只改写 `ops.conf` 中的这些键（保留注释与其他配置），再通过 `OpsKind::Reload` 热重载并返回最新生效值；`risk_guard`/`strategy_breaker` 取 0/1，阈值非负，`max_drawdown_ppm`/`max_reject_ppm` 取 0..1000000，`strategy_reject_limit` 取 1..1000000，`strategy_pause_us` 取 0..86400000000 |
| `GET /api/users` | 用户管理 | 账号、角色与启用状态 |
| `POST /api/user` | 用户管理 | `{"action":"add|remove|role|password|enable|disable","user":"...","password":"...","role":"viewer|trader|risk|ops|admin"}`；用户名限 1–31 位字母/数字/`_`/`-`/`.`，密码限 6–64 位，失败时 `msg` 返回具体原因（如 `invalid user name`、`password must be 6-64 characters`、`user already exists`） |

`cancel_all` 撤销该模式所有网关上的全部在途单。`halt` 停止策略但保留网关；`stop` 停止交易网关。撤单是请求而非本地删除：集合竞价、柜台会话未响应或委托已进入撮合时，本地状态会保持 Working，直到柜台确认。应轮询 `GET /api/orders` 或再次调用 `cancel_all`；被拒绝的撤单会进入告警环。

RMS 的现金阀在柜台账本回报后以柜台的 `Available` 为准，并使用 `instruments.conf` 中的合约乘数和初始保证金率进行换算；配置中的 `cash` 仅作为首次回报前的回退值，超过 30 秒未刷新的快照按失败关闭处理。未配置保证金率的品种回退为全额名义。平仓单跳过多空总持仓上限，开仓单仍受限制。`POST /api/risk/limits` 会写入 `ops.conf` 同目录下的 `risk.limits`；删除该文件即恢复编译时的默认值。每个控制台策略实例在连续 20 次拒单后会独立冷却 30 秒，不影响内建策略与人工单。

`POST /api/credit` 是柜台额度接口未接入时的人工/后台录入通道；接入信用适配器后，适配器会以 `source=1` 写入同一张表，控制台无需改动。`assure_ratio_ppm` 为 0 时按 `总资产/总负债` 推导，柜台回报的值原样返回。`POST /api/borrow` 沿用同一套本地台账，记录按标的融券数量。人工配对包写入 `<ops.conf 同目录>/packages.conf`，重启后恢复。

`/api/risk/limits` 管理的是交易线程中的 Rms：手工单与策略子单都经它逐笔检查，`halt` 也在此处生效。直接写入 desk 环的委托被视为可信生产者，不经过 Rms，这是有意保留的分层；控制台可统一查看和下发限额，但不会改变这条边界。

## 多系统联邦

多系统控制台由打开的控制台后端读取 `ops.conf` 同目录下的可选 `systems.conf`（模板 `conf/systems.conf.example`），每行描述一套独立交易系统：

```ini
system = <id> <name> <http-base-url> <live|test> [user=... password=...] [token=...]
```

浏览器只连接当前控制台后端，本机系统以 `local` 标识。后端转发请求时自动使用配置的静态 token，或用 `user`/`password` 调用远端 `/api/login`（`mode` 取该行的 `live|test`）并缓存返回 token；远端返回 401 时清除缓存重登一次。连接超时 400 ms，响应读取使用 2 s 总截止时间，单台远端离线不会长时间阻塞控制台。转发前按本地路由的相同权限位检查本地会话，远端服务账号不会放大本地角色权限。

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/federation/systems` | 行情 | `{code:0,local:{id:"local",name:"本机",env},systems:[{id,name,url,env}]}`；不返回 password 或 token |
| `POST /api/federation/reload` | 网关 | 重新读取 `systems.conf`，返回 `{code:0,msg:"ok",systems:N}`；不重启控制台 |
| `ANY /api/remote/<id>/api/...` | 按目标本地路由映射 | 把方法、路径、查询串与 JSON 请求体转发到远端系统；未知 id 返回 `404`，远端不可达/超时返回 `502`；远端状态码与响应体原样返回。权限映射与本地接口一致（例如 `GET /api/gateways` 需运维视图、`POST /api/gateway` 需网关、`POST /api/order` 需交易、`POST /api/control` 的 reload/stop 需网关、`action=cancel` 需交易，其余动作需风控控制） |

前端不使用全局下拉选择器而同时展示所有系统：头部系统胶囊显示本机与各远端系统状态并可聚焦对应面板；“系统”页签是统一运维墙，对每套系统显示状态、网关逐行启停/重启、告警确认与控制动作（暂停/恢复/全撤/熔断/解除熔断/重载/停止），按钮携带目标系统并经上述代理转发。其余每个页签只挂载一份统一视图（`/assets/legacy.html?embed=1&unified=1&tab=<tab>`），前端跨系统合并数据、按账户/柜台/产品路由操作，并统一同步参考表/监控/风控限额配置。跨不可信网络时应在 SSH 隧道、VPN 或 HTTPS 反向代理后使用。

## 清算

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/clearing` | 清算 | `{accounts:[report]}`，该模式的每个账号一条；live 从柜台账本首次导入持仓时，待全部持仓取得行情标记后按柜台权益一次性重定清算期初资金，使清算权益与风控/账本一致 |
| `GET /api/clearing?acct=1` | 清算 | 单个账号；`?acct=` 未知账户返回 400、不属于当前会话模式返回 409，同模式按账户过滤 |
| `GET /api/clearing?acct=1&run=1` | 清算 | 写出 `run/clear-YYYYMMDD-<mode>.csv`，返回 `{code,msg,path}` |
| `GET /api/clearing/pipeline` | 清算 | 日终流水线：`{run,path,accounts:[{acct,id,have,ok,failed,skipped,pending,blocked,steps:[{i,state,code}],checked,bad,missing,worst,diffs:[{name,dir,clr,pms,diff,has_pms}],report}]}` |
| `GET /api/clearing/pipeline?run=1` | 清算 | 依次执行导入、清算、估值、核对与报表，写入快照并关闭报表步骤 |
| `GET /api/clearing/task` | 清算 | 任务列表：`{code,msg,count,tasks:[{id,state,mode,steps,date_from,date_to,acct,trader_id,product_id,strategy_id,account,symbols,created_us,started_us,ended_us,ok,failed,skipped,blocked,pending,failed_mask,rows,breaks,note,step_states:[{step,name,requested,state,code,runs}]}]}`；`state` 为 `pending/running/done/failed/cancelled`，`mode` 为 `daily/realsub`，步骤名依次为 `import/clear/eval/verify/report`，步骤状态 `0..6` 对应 idle/pending/running/ok/failed/skipped/blocked |
| `POST /api/clearing/task` | 清算 | 启动或取消任务。`action:"start"`（缺省）：`{mode:"daily"\|"realsub",steps:位掩码,step_list:"import,verify,report",date_from,date_to,trader_id,product_id,strategy_id,account,symbols,statement,run:0\|1}`，`steps` 缺省全选，`step_list` 可用逗号/空格/分号分隔步骤名，`run` 缺省为 1 立即执行（0 仅登记为 pending）；`action:"run"`：`{id,statement}` 执行已登记任务；`action:"cancel"`：`{id}` 取消运行中或待运行任务。任务过滤字段为空时通配，任务板固定 16 槽并在满槽时淘汰最旧已完成任务。返回 `{code,msg,task}` |
| `GET /api/clearing/report?acct=&warning=&stop=&initial=&export=1` | 清算 | 由已结算日生成终表：`{code,acct,id,path,warning_nav_ppm,stop_nav_ppm,initial_nav_ppm,total_fees,total_turnover,total_trades,last_unit_nav_ppm,last_cum_nav_ppm,last_cum_pnl,last_drawdown_ppm,last_max_drawdown_ppm,last_warning_gap_ppm,last_stop_gap_ppm,rows:[{date,day_seq,settle_us,equity,unit_nav_ppm,cum_nav_ppm,accu_nav_ppm,nav_change_ppm,ytd_ppm,pnl_settle,pnl_close,cum_pnl,scale,drawdown_ppm,max_drawdown_ppm,warning_gap_ppm,stop_gap_ppm,fees,turnover,trades}]}`。`warning`/`stop`/`initial` 为 ppm，默认 1,000,000；`export=1` 写出配置目录 `final-YYYYMMDD-HHMMSS-<mode>.csv` 并回填 `path`；无已结算日返回 `400` |
| `POST /api/clearing/statement` | 清算 | 请求体 `{path,custody,qty_tol,fee_tol,amount_tol,acct,csv}`：解析多券商结算明细与可选托管估值（含 `class_a_shares`/`class_b_shares`/`class_a_nav`/`class_b_nav`）。返回托管对象中带 `class_a_shares`、`class_b_shares`、`class_a_nav_ppm`、`class_b_nav_ppm` |
| `POST /api/clearing/etf` | 清算 | 请求体 `{path,side:"purchase"\|"redeem",units,acct,apply}`：展开 `run/data/etf_basket.csv`。返回 `{code,path,side,units,baskets,estimate_cash,cash_dif_used,cash_sub,transfer_fee,net_cash,applied,seq,leg:[...]}`。`apply=1` 时按 `net_cash` 入金或出金 |
| `POST /api/clearing/fee-split` | 清算 | 请求体 `{path,total_fee}`：读取结算明细，按成交额、否则按数量把账户日总费用拆到品种。返回 `{code,path,total_fee,rows,split:[{name,symbol,amount,qty,fee}]}` |
| `GET /api/clearing?acct=1&settle=1` | 清算 | 先写入磁盘，再按结算价盯市并进行日终结算，返回 `{code,msg,path,settle_us}` |
| `GET /api/clearing/trades?acct=1&since=0` | 清算 | `{trades:[{seq,ts,acct,id,name,side,qty,px,fee,realized}]}`，仅返回 `seq` 之后的记录；`acct` 跨模式返回 409 |
| `GET /api/ledger` | 风控 | `{version,stamp_us,assets:[...],positions:[...]}` 最新的柜台完整快照；`?tier=`、`?acct=`、`?name=`、`?direction=` 用于过滤，`direction` 非 0 时仅返回持仓。`acct` 未知返回 400、跨当前会话模式返回 409；响应只含本模式账号。金额为整元，价格按 1e-4 定标 |
| `POST /api/clearing/cash` | 清算 | 请求体为 `{acct,action:"deposit"\|"withdraw",amount,ccy}`，返回 `{code,msg,seq,acct}` |
| `GET /api/clearing/history?acct=1&days=8` | 清算 | `{accounts:[{acct,id,days:[{day,settle_us,equity,unit_nav,cum_nav,pnl,realized,settled,fees,income,expense,trades,turnover,deposits,withdrawals}]}]}`，按时间正序排列，最多 32 条；`acct` 跨模式返回 409 |
| `GET /api/clearing/period` | 清算 | `{accounts:[{acct,id,today,d7,d30,ytd}]}`；`acct` 跨模式返回 409 |
| `POST /api/clearing/corp` | 清算 | 请求体为 `{acct,name,event_id,kind,per10_cash,per10_stock,num,den,tax_ppm}`；`kind` 1 为现金分红、2 为送股、3 为拆并股；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/expense` | 清算 | 请求体为 `{acct,action:"mgmt"\|"custody"\|"sales"\|"other"\|"interest",amount}`；负数表示冲回；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/shares` | 清算 | 请求体为 `{acct,action:"subscribe"\|"redeem",shares}`，按变动前的单位净值成交；返回 `{code,msg,seq,acct}` |
| `POST /api/clearing/reconcile` | 清算 | 请求体为 `{acct,statement_a,statement_b,qty_tol,money_tol}`；读取 CSV 后返回 `{code,path,count,qty_breaks,money_breaks,rows:[{name,present,qty:[i,a,b],equity:[i,a,b],dqty:[i-a,i-b,a-b],deq:[i-a,i-b,a-b],qty_bad,money_bad}]}`，并将差异表写入磁盘 |
| `GET /api/host/health` | 风控查看 | `{code,stamp_us,level,bits,cpu_ppm,mem_ppm,load_ppm,threads,fds,disk_used_ppm,rx_bps,tx_bps,uptime_s,heartbeat_us,limits,detail}`；心跳年龄在读取时计算 |

出入金由交易线程在下一个节拍应用，读取新余额前需等待约一秒。`amount` 以整币为单位；超过当前现金余额的出金会被清算簿丢弃。

公司行为、计提与份额申赎共用同一条队列，并同样返回序号。`event_id` 在同一品种内必须唯一，重复提交同一组即视为重放。`per10_cash` 以 1e-4 币为单位，`tax_ppm` 为代扣税率（100000 表示 10%）；拆并股按 `new = old * num / den` 缩放。计提金额为负数表示冲回。对账单为 `name,qty,equity,realized,unrealized` 形式的 CSV（金额列可省略），`statement_b` 为可选。`/api/host/health` 的 `level` 0/1/2 分别表示正常、达到阈值 80% 的告警、达到阈值时的严重；`bits` 为 cpu 1、内存 2、磁盘 4、文件描述符 8、心跳 16、iowait 32 的按位或。`detail` 把 CPU 占比拆成 `cpu_user_ppm`、`cpu_sys_ppm`、`cpu_idle_ppm` 与 `cpu_iowait_ppm`；iowait 是从 idle 里单独取出来的，不再并入 idle，所以被磁盘卡住的机器不会显示成空闲。`cpu_ppm` 仍把 iowait 算作非忙，已有阈值因此含义不变，`limits.iowait_ppm` 默认 0，即该项默认不启用。

报告字段：`acct`、`id`、`cash_in`、`deposits`、`withdrawals`、`cash_balance`、`cash_flow`、`equity`、`equity_settle`、`available`、`realized`、`realized_settle`、`unrealized`、`unrealized_settle`、`today_pnl`、`total_pnl`、`pre_equity`、`commission`、`stamp`、`margin`、`market_value`、`trades`、`turnover`、`day_*`、`day_settled`、`settle_us`、`day_seq`、`shares`、`unit_nav`、`peak_nav`、`drawdown_ppm`、`cumulative_nav`、`distributions_ppm`、`income`、`expense`、`mgmt_fee`、`custody_fee`、`sales_fee`、`fin_interest`、`shares_in`、`shares_out`、`net_flow`、`fx_missing`、`days[]`、`cash[]`、`rows[]`、`recon[]`。金额均以整币为单位；`unit_nav`、`peak_nav` 与 `cumulative_nav` 为单位净值的 ppm。每行对应一个品种：`long`、`short`、`long_today`、`long_yday`、`short_today`、`short_yday`、`avg_long`、`avg_short`、`realized`、`realized_settle`、`unrealized`、`unrealized_settle`、`fees`、`margin`、`mv`、`commission`、`stamp`、`trades`、`turnover`、`ccy`、`fx_ppm`、`mark`、`settle_mark`。行内金额保持该品种的币种，合计则折算为账号的基准币种。本接口的 `days[]` 仅含最近四个已结算日（完整 32 条请用 `/api/clearing/history`），`cash[]` 最多包含八条最近资金流水，`recon[]` 为与 `Pms` 的逐品种数量差异，一致时为空。

CSV 每个品种一行，列依次为
`mode,acct,name,ccy,long,short,long_today,long_yday,short_today,short_yday,avg_long,avg_short,realized,realized_settle,unrealized,unrealized_settle,fees,margin,mv,mark,settle_mark,commission,stamp,trades,turnover,cum_nav,income,expense,net_flow`。

## 策略跟随

| 接口 | 权限 | 说明 |
| --- | --- | --- |
| `GET /api/following?path=run/following.conf&back_path=&live_path=&out=&export=1&mark_mode=&bar_path=&source=&scale=&nmin=` | 行情 | 读取跟随配置并评估。`cfg` 另含 `mark_mode`、`nmin`、`source`。`mark_mode` 为 `close`/`open`/`preclose`/`twap`/`vwap`，由 `bar_path` 分钟线计算（TWAP 为最近 `nmin` 根收盘均价，VWAP 为成交额除以成交量）。`source=book` 用清算持仓覆盖，并按该账的多头/总市值计算规模。`scale` 可覆盖 `fixed`/`long_mv`/`gross_mv`/`fund_share`。省略 `path` 时读取配置目录的 `following.conf`；`export=1` 写出报告 CSV |
| `POST /api/following` | 运维视图 | 请求体 `{action:"evaluate"\|"export"\|"reload",path,back_path,live_path,out,export,mark_mode,bar_path,source,scale,nmin}`；`evaluate`/`reload` 与 GET 相同。响应字段同 GET |

`following.conf` 为行式配置：`name = ...`，`mode = quantity|weight|assigned|trade_record`，`scale = fixed|long_mv|gross_mv|fund_share`，`fixed_scale = <整数>`，`fund_shares = <份额>`，`unit_nav_ppm = <ppm>`，`trade_cost_ppm`/`stamp_ppm`，`mark_mode = close|open|preclose|twap|vwap`，`nmin = <分钟>`，`bar_path = <csv>`，`source = conf|book`，`position = <name> <pre_qty> <pre_cost> <mult>`，`target = <name> <qty> [mode=] [weight_ppm=] [px=] [mult=]`，`fill = <name> <buy|sell> <qty> <px> [fee=]`，`mark = <name> <px>`，`back = <day> <day_nav> <cum_nav>`，`live = <day> <pnl> <scale> [sum=<cum_nav>] [ts=<us>]`。`trades` 中无成交的品种仍以 `floating` 给出浮动盈亏；金额以基准币种整币计，`rate_ppm` 为收益率 ppm，缺失源用 `has_back`/`has_live` 标识。

```
curl -s -H "Authorization: Bearer $TOKEN" \
  'localhost:8080/api/following?path=run/following.conf'
curl -s -H "Authorization: Bearer $TOKEN" -X POST localhost:8080/api/following \
  -d '{"action":"export","path":"run/following.conf","out":"run/follow.csv"}'
```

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
