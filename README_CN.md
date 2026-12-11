# pitlane

pitlane 是一个 C++17 交易内核（以头文件为主，另有少量编译单元），并提供 `pitlane-trading` 多柜台实盘/模拟控制台，涵盖行情与订单簿、连续竞价与集合竞价撮合、风控、清算、回测、因子与配对价差策略以及网页运维界面。热路径行为确定。网关契约与柜台和品种无关：内置 `ctp` 适配器覆盖 CTP 期货，内置 `xtp` 适配器覆盖 XTP Pro A 股现货，其他柜台与品种通过同一工厂注册即可接入，无需改动角色层或控制台；`paper` 与 `tape` 适配器可在无柜台环境下运行同一控制台。

### pitlane 交易台

`pitlane-trading/` 是自包含项目，也是本仓库唯一可运行的程序。每个柜台放在独立的 `adapters/<name>/` 目录中，各自带有 `config.hpp`，通过系统配置里的 `adapter = <name>` 选择；其私有配置项从 `conf/adapters/<name>.conf` 加载，不写入核心配置。内置柜台为 `ctp`（CTP 期货，基于 `MdEngine`/`TdClient`，由 `PITLANE_TRADING_CTP` 控制）与 `xtp`（XTP Pro A 股现货，由 `PITLANE_TRADING_XTP` 控制），各自只有存在对应厂商 API 时才会编译；`paper` 与 `tape` 是宿主侧适配器，无需柜台会话。库本身不链接券商柜台 API，也不包含对应的适配头文件。详见 `pitlane-trading/README.md`。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j --target pitlane_trading
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # 填密码
# 股票柜台（adapter = xtp）：
cp -n conf/adapters/xtp.conf.example conf/adapters/xtp.conf   # 填密码、认证 Key、股东账户
# 正常盘中时段（或 SimNow 7×24 窗口）：
../build/pitlane_trading --full conf/live.conf
```

该项目也可以单独构建：默认优先复用同级的 pitlane 源码树；用 `-DPITLANE_SOURCE_DIR=<dir>` 指定其他位置；两者都不可用时，由 CMake 拉取上游仓库。

```bash
cmake -S pitlane-trading -B build-trading && cmake --build build-trading -j
```

### 网页控制台

一个控制台页面同时覆盖多套独立交易台：按需订阅与十档行情、跨市比价、策略/研究/回测、数据质量与分钟线、交易/算法/组合/两融/风控、清算任务与终表对账、策略跟随、运维与账号；多系统数据合并展示，交易与配置按账户/柜台/产品路由并同步，运维页可在运行中热添加/更新网关对与角色进程。页面外壳是 `pitlane-trading/client/index.html`，完整功能、配置与全部截图见 `pitlane-trading/README_CN.md`、`doc/API_CN.md` 与 `doc/site/zh/`。

| 交易 | 品种交易 |
| --- | --- |
| ![交易页](doc/images/console-trade-zh.jpg) | ![品种交易页](doc/images/console-product-zh.jpg) |
| ![运维页](doc/images/console-ops-zh.jpg) | ![多系统运维墙](doc/images/console-systems-zh.jpg) |

调用约定见 `doc/API_CN.md`，请求参考见 `doc/web-api_CN.md`。带侧栏的静态文档在 `doc/site/zh/`：可打开本地文件、安装后的 `share/doc/pitlane/site/zh/`，或仓库的 GitHub Pages（在 `github.com/.../blob/...` 里点开 HTML 只会看到源码）。改库后请更新文档并执行 `python3 doc/gen_site.py`；docs CI 会重新生成并对 `doc/site` 做 diff，站点或截图（`doc/images`）不同步就会失败。

```cmake
find_package(pitlane REQUIRED)
target_link_libraries(your_target PRIVATE pitlane::pitlane)
```

pitlane 是面向**同一台机器或同一组机器**上多个交易进程的 C++17 辅助库：它提供一块定容共享工作区，管理委托、持仓、交易日与纸面撮合。价格使用整数，时间使用微秒。它不连接交易所，也不接入券商柜台 API；可选的 UDP 链路只承载 pitlane 进程之间的消息。

名字取自赛道边的维修通道：委托和行情从这里进来，检查、排队、撮合后再交回柜台或策略。

## 架构

![pitlane 核心架构：进程围绕一块共享内存 desk 运行](doc/images/architecture-zh.svg)

行情、信号进程、策略席位、风控与撮合、清算通常分属不同进程。它们不互相调用，而是共享同一份 `PITLANE1` 映射：行情网关写 `quotes` 与深度通道，信号进程计算因子 bar 并写 `signals`，策略读取行情与信号并写 `intents`，风控与纸面撮合读取委托并写 `reports`，清算读取回报以及原地更新的 `Cash`/`Hold` 行。行情精简镜像、十档、逐单、信号与策略回报通道都是广播镜像：一次写入送达所有席位，慢席位或死席位不会阻塞写者。每条委托环只有一个写入者，每个读者各有自己的读取位置；环满时这次写入失败，不扩容，也不覆盖未确认的槽位。热路径不加锁、不分配堆内存，也不做文件 I/O。可选的跨机层用 `TermLog`、`UdpLink`、`ReplicaLog` 承载同样的帧。

## 它做什么

行情、策略、委托与控制进程通过同一份内存映射 desk 交换定长消息与查询：容量在编译期固定，环满时本次写入失败（不扩容、不覆盖未确认槽位），资金与持仓在定长行数组内原地修改。包含 `pitlane/pitlane.hpp` 并链接 `libpitlane.a`（或 `libpitlane.so`），所有类型位于命名空间 `pitlane`；进程通过共享 desk、C ABI（`libpitlane_c.so`，含策略桥）或 Python ctypes 接入。

发行版本为 **1.0.0**（`pitlane::kVersion`），soname 为 `libpitlane.so.1`，desk 布局为 `kDeskVersion` 22，标的与行情池 `Yard`（魔数 `PITYARD2`，`kYardVersion`）为 2。核心覆盖完整柜台语义：开平七码、信用业务轴、价格与套保类型、五档市价、行权通道、清算合并与三类超时计数；控制台覆盖行情、研究、回测、交易、算法、组合、两融、风控、清算、数据治理、策略跟随、运维与账号，详见 `pitlane-trading/README_CN.md`。

`study/` 提供因子网格研究、整数费用回测、块式行情 tape、逐单 tape、排队策略、多柜台 L3 簿与 A/H 折溢价；`clear/` 提供清算、终表、评估、基金净值、流水线与对账；`order/`、`book/` 与 `ops/` 提供委托生命周期、检查、OMS/EMS/SOR/PMS/RMS、执行节奏、撮合与运维控制面；`net/` 提供帧、TermLog、UDP 与复制。研究/回测只在后台 worker 运行，策略由固定环驱动，热路径不加锁、不分配堆内存、不做文件 I/O。

启动配置使用可选 INI 文件（键见 `desk/config.hpp` 中 `PitConf` 的成员初值，`pitlane-trading/conf/paper.conf` 是可用配置）。`conf_load` 在默认值之上叠加配置，`conf_normalize` 把不安全取值压回合法范围，`conf_map_opt`/`conf_arena_opt`/`desk_apply_conf`/`conf_venue_cfg` 在建图时应用一次；`[desk]`、`[capacity]` 与 `[yard]` 的容量只在启动前生效，物理数组保持编译期上限，热路径不再读取文件。新柜台或不同交易时段的品种可在 `run/sessions.conf` 用命名 `profile` 定义时区、周末、共享日历开关与日内阶段梯子，再以 `instruments.conf` 的 `session=<id>` 绑定，控制台与交易网关共用同一份阶段表，无需改动核心或角色层。

代码按区域分层：`desk`、`book`、`order`、`time`、`study`、`net`、`util` 与 `host`；编译单元与测试分别在 `src/`、`tests/` 下按同名目录组织，延迟程序是 `tests/time/perf.cpp`。逐文件说明见 `doc/API_CN.md`。

## 共享区

映射文件以魔数 `PITLANE1` 开头，布局版本为 22（`kDeskVersion`）。布局 22 在未使用读者掩码的环上采用位置标记确认，跳过每轮 ack/need 缓存行写入，使 `Intent` 发布只写一条热缓存行；布局 21 把 `FanRing` 槽位的消息体放到发布字之前，使 56 字节的 `Intent` 与发布字共用一条热缓存行，并移除未使用的 `seq` 字段；布局 20 在 desk 头部保存启动时配置的策略席位数量（`seat_count`），物理席位环数组仍按编译期上限固定，可用 1..64 条席位通道；布局 19 把信号环改为广播，使一个信号进程可服务所有策略席位；布局 18 让每条广播环的深度掩码独占缓存行；布局 14–17 增加了信号 bar、每合约四档时间窗、因子/采样/开放 bar 历史以及公司行为乘数；布局 13 在一档行情旁增加十档深度通道；布局 12 增加逐单（MBO）通道；布局 11 增加了按席位隔离的意图通道、广播式策略回报镜像与行情/回报读取位；布局 10 把策略意图与已批准委托（`orders`）拆开，并增加策略回报镜像；布局 9 增加了单行 `QuoteLite` 行情环；布局 8 增加了 `Intent::biz` 与 `Intent::px_mode`；布局 7 增加了 `execs` 行权环与 64 字节回报；布局 6 增加了跨进程查询的完整账本行、控制回执与柜台订单快照三条环。共享同一区域的进程必须一起重启。`desk_view` 只在魔数与布局都匹配时打开文件；空白文件在允许创建时初始化一次；版本不同的旧文件不会被当作当前布局。

| 内容 | 容量 | 写者 | 读者 |
| --- | ---: | --- | --- |
| 策略意图（intents） | 32768 | 策略进程、Python desk、手工单入口 | 引擎（风控/OMS） |
| 策略席位意图（每席位） | 4096 × 8（最多 64） | 策略席位进程 | 引擎（风控/OMS） |
| 已批准委托（orders） | 32768 | 引擎（风控/OMS） | 交易网关、跨机中继 |
| 回报 | 32768 | 纸面交易线程、实盘引擎、CTP 适配 | 引擎、控制台、跨机 hub |
| 策略回报 | 32768 | 引擎 | 策略进程 |
| 策略行情（lite） | 8192 | 引擎（镜像行情） | 策略进程 |
| 十档深度（ladders） | 1024 | 行情引擎、feed hub | 策略席位 |
| 逐单行情（mbo） | 65536 | 行情引擎 | 策略席位 |
| 行情 | 8192 | 行情引擎、feed hub | 订单簿、策略引擎、跨机 hub |
| 算法单 | 32768 | 策略引擎、控制台 | 算法执行器（实盘引擎） |
| 控制 | 16384 | 控制台/运维 | 会话循环 |
| 控制回执 | 4096 | 会话循环 | 控制台/发起方 |
| 行权请求 | 1024 | 策略引擎、控制台 | 实盘引擎（发往柜台） |
| 柜台订单 | 16384 | 实盘 OMS 持仓表 | 控制台、风控 |
| 推送 | 4096 | 各引擎、策略 | 控制台、会话循环 |
| 逐笔 | 4096 | 行情引擎、feed hub | 纸面交易线程、策略引擎 |
| 查询 | 1024 | 策略引擎、控制台 | 实盘引擎、策略引擎 |
| 账本资产 | 2048 | 实盘引擎（账本持有者） | 策略引擎、控制台 |
| 账本持仓 | 2048 | 实盘引擎（账本持有者） | 策略引擎、控制台 |
| 篮子请求 | 2048 | 策略引擎、控制台 | 实盘引擎 |
| 篮子应答 | 16384 | 实盘引擎 | 策略引擎、控制台 |
| 日志 | 2048 | 任意线程（热路径） | 日志 worker、控制台 |
| 订阅 | 2048 | 策略引擎、控制台 | 行情引擎 |
| 信号 | 4096 | 信号进程，或未运行信号进程时的引擎 | 策略席位 |
| 信号架（定长） | 512 合约 × 32 | 信号进程、引擎 | 策略席位 |
| 市场委托 | 4096 | 行情引擎 | 策略引擎 |
| 重建行情 | 2048 | 行情引擎 | 策略引擎 |
| 资金行（定长） | 512 | OMS、RMS、清算，`RowGate` 保护 | 前置检查/风控、清算、控制台 |
| 持仓行（定长） | 4096 | OMS、清算，`RowGate` 保护 | 前置检查/风控、纸面撮合、控制台 |

资金与持仓是定长行数组，而不是环。`conf_normalize` 可以在启动时把环的可用深度调小，但不会超过编译期上限。每条环只有一个写入者，每个读者自己记录读取位置。`quote_lites`、`ladders`、`mbo`、`signals` 与 `strat_reports` 是广播环，其余使用 `FanRing`：委托环满时写入失败，而广播读者落后时直接跳到最新槽位。对 `FanRing` 发布时可以指定必须确认的读者；不指定时，第一个确认的读者取走消息；指定后，所有被指定的读者都确认完毕，槽位才能复用。会话循环使用读者位 7，发给它的消息必须带这一位或不指定读者。控制消息种类为 1 时停止会话循环；重复间隔为 0 的定时器只触发一次。大于槽位的负载必须走调用方自己的环，超长发送会失败。

组件容量采用同样的“编译期物理上限 + 启动期软容量”规则：`[desk]` 与 `[capacity]` 在组件处理第一笔事件前选定可用部分；`conf_normalize` 把越界值压回合法范围，2 的幂字段向下取整，直接构造组件的调用方则由 `Caps` 构造函数执行同样的钳制。热路径不分配、不扩容。

| 组件 | 默认 | 物理上限 | 启动配置键 |
| --- | ---: | ---: | --- |
| 策略席位 | 8 | 64 | `[desk] strategy_seats` |
| PaperVenue | 256 合约 / 1024 委托 / 10 深度 / 2048 tag | 同左 | `paper_names`, `paper_tickets`, `paper_depth`, `paper_tags` |
| MatchingKernel | 2048 委托 / 256 档位 / 1024 槽 / 8192 tag / 32 深度 | 同左 | `match_orders`, `match_levels`, `match_slots`, `match_tags`, `match_depth` |
| VenueBooks / VenueHub | 4 柜台 / 1024 tick / 1024 委托 / 256 档位 / 32 深度 | 同左 | `venue_hub_venues`, `venue_hub_ticks`, `venue_hub_orders`, `venue_hub_levels`, `venue_hub_depth` |
| PaperRouter | 8 路 | 16 | `paper_legs` |
| KernelLane | 32 合约槽 | 64 | `kernel_lane_slots` |
| SignalProducer | 8 槽 | 64 | `signal_producer_slots` |
| MboFeed | 8 槽 | 64 | `mbo_slots` |

## 跨机部署

不是每个角色都在同一台机器上时，各机通过 `pitlane_consensus` 接入同一份委托路径，每台机器一个守护进程。守护进程持有一份定长 Raft 日志（`include/pitlane/cluster/raft.hpp`）、一个带 CRC 的 UDP 网格，以及持久化的任期/投票/日志存储。日志承载委托、回报、控制与订阅请求；一条记录在提交前一直留在本地环里，重发的 `Submit` 由去重表按请求号回答，因此换主不会把同一笔委托写进日志两次。行情绕开日志，使用自己的报文类型传输。提交需要配置节点中的多数；节点最多 5 台，没有多数时 follower 停止推进 commit，本地环也随之停住。

`pitlane-trading/conf/cluster.conf.example` 声明节点号、对端地址（最多 5 个）、本机运行的角色，以及要桥接的 desk 边。`pitlane_trading --role engine|td|md --cluster FILE` 据此选择读者掩码：远端角色改用读者位 4，而不是进程内的网关位或策略位。历史单机 `md/engine/td` 协同 `--mp` 布局已移除；`--mp` 现在要求 `gateway_processes = 1` 的单机直连多网关拓扑，跨机/角色分离统一使用 cluster 模式。故障处理与交易系统笔记一致：只有 leader 交易核心写委托，交易网关按 tag 去重，重启的交易核心先采纳网关对账后的账本再开始交易。

多柜台与单柜台多账户都按 `acct` 路由，单机与跨机语义相同：

- 一台交易网关机可以只跑一个 `--role td`，用 `gateways = <id>[,<id>...]` 声明本机拥有的全部交易网关；每个网关是一个独立客户端或纸面 venue，委托按 `acct` 进入对应柜台。`gateways.conf` 的 td 行可用 `conf=<adapter.conf>` 为每个柜台指定独立的适配配置。
- 一个柜台可以承载多个资金账户：同一 `--role td` 进程内的多个 venue/客户端共享一条委托环读取位置，各自按账户成交与回报；控制台下单时选择账户即可。
- 多台行情机各自运行 `--role md`，行情与行情板按标的合并到交易核心机；交易网关、行情网关与交易核心可以是完全独立的进程和机器。
- `paper`/`tape` 是不需要券商会话的本机适配器，用于离线演练同样的跨机拓扑。
- 单机多网关不要求 cluster：系统 conf 设置 `gateway_processes = 1` 后，宿主进程创建并独占核心 desk 与共享块，按 `gateways.conf` 中每条 `md`/`td` 行各启动一个独立网关进程（例如 `xtp-md`、`xtp-td`、`ctp-md`、`ctp-td`）。每个网关只读写自己在共享块中的单写者分片通道，**引擎热路径直接读写这些分片环**（直接消费 MD 行情与 TD 回报/账本，按账户把已批准委托/撤单直接写入对应 TD 订单环），宿主进程只保留合并市场板、席位板、订阅路由、账本刷新与恢复状态等控制面；控制台的 Start/Stop/Restart 针对每个网关进程独立生效，不启动任何 `pitlane_consensus`。`instruments.conf` 的 `gw=<gateway>` 把标的绑定到交易网关，同一适配器的 `md` 行自动承接对应行情；`paper`/`tape` 虚拟适配器也可使用同一套直连分片拓扑。
- 多系统统一控制台：一个控制台前端可以同时监控、操作和运维多台机器上的多套完整交易系统。各系统保留自己的 desk/共享内存、engine 控制台、网关、账户、风控与策略，不做跨机行情/委托复制；控制台后端只在 `systems.conf` 中配置远端系统 URL/凭据/token，把 `/api/remote/<id>/api/...` 代理到目标控制台后端（自动登录、token 缓存、401 重登、400 ms 连接/2 s 总超时、本地权限映射）。前端不使用全局下拉选择器：头部系统胶囊展示各系统状态并可聚焦，“系统”页是统一运维墙（每系统卡片含网关逐行启停/重启、控制按钮、告警确认与页签跳转），其余每个页签只嵌入一份统一视图：交易/算法/组合/两融/清算按账户/柜台/产品路由，参考配置统一同步，系统墙动作携带目标系统只作用于对应子系统。模板见 `pitlane-trading/conf/systems.conf.example`。
- 策略也以若干独立进程接入同一块共享内存：C++ 用 `--role strat --seat N [--name NAME] [--acct N] [--qty N]`，Python 用 `pitlane.Desk.open(desk_path, seat=N)`（示例 `python/examples/desk_strategy.py`）；`strategy_seats` 决定引擎排空的席位通道数量，`strategy_spawn` 决定宿主自动 fork 多少个内置 C++ 策略实例，其余席位可留给外部 C++/Python 策略进程。

`run/cluster-{engine,gw,md}.conf` 是一个三节点布局；给每个节点设置不同的 `PITLANE_WORK_DIR` 即可在一台机器上演练：

```sh
# 交易核心机
PITLANE_WORK_DIR=run/node-engine ./build/pitlane_trading --role engine --web 8080 \
    --cluster run/cluster-engine.conf conf/live.conf
PITLANE_WORK_DIR=run/node-engine ./build/pitlane_consensus --cluster run/cluster-engine.conf conf/live.conf
# 交易网关机（这台机器可同时拥有多个柜台和各柜台的多账户）
PITLANE_WORK_DIR=run/node-gw ./build/pitlane_trading --role td --cluster run/cluster-gw.conf conf/live.conf
PITLANE_WORK_DIR=run/node-gw ./build/pitlane_consensus --cluster run/cluster-gw.conf conf/live.conf
# 行情机
PITLANE_WORK_DIR=run/node-md ./build/pitlane_trading --role md --cluster run/cluster-md.conf conf/live.conf
PITLANE_WORK_DIR=run/node-md ./build/pitlane_consensus --cluster run/cluster-md.conf conf/live.conf
```

要再加一台行情机或交易网关机，把 `nodes` 改为 4/5，增加对应的 `peerN`，并在新机器的集群配置里写上 `gateways = ...`。交易核心机的控制台会读取各机上报的网关状态，把远端网关显示为 `running`/`stopped`；启停按钮通过同一条报文通道下发到真正拥有该网关的进程。进程配置也按归属处理：控制台把读取和保存请求送到该进程所在主机，由本机守护进程读写它上报的实际路径，并在该主机命令板上排队重启，不会把修改写到控制台所在机器的同名路径。

每台机器的 `pitlane_consensus` 同时监管本机角色：读取 `<work_dir>/cluster_roles.conf`（`role = engine|md|td|strat|signal|collector|collector-host|app-host [gw=<id>] [seat=N] [name=..] [auto=0|1] [args="..."] [params="k=v;..."]`），以 `--cluster <cluster.conf> --ops-conf <ops.conf> <live.conf>` 启动各角色并在守护进程退出时一并停止（守护进程参数 `--ops-conf`、`--trading-bin` 指定本机配置目录与交易二进制）。运行时修改清单或 `gateways.conf` 会增删/重启/停止对应角色或网关进程；守护进程把本机角色/网关行写入共享板并经网格转发。控制台通过守护进程的 `@host` 配置 RPC（`kHostSys/Gateways/Accounts/Instruments/Apps/Roles`）读写目标主机的配置与角色清单，因此跨机运行中热接入网关对与角色进程、以及单机多进程模式下的同样操作都可在统一控制台完成；`GET /api/cluster` 返回节点号与节点数，运维表单据此显示目标/MD/TD 节点选择。

`engine_hosts` 声明有多少台机器运行交易核心。只有一份交易核心时，它的守护进程可以把委托经任意 leader 转发；有多份时，每份只在自身节点为 leader 时发布，follower 上的守护进程不读取本地委托环，因此两本账不可能同时下单。`account` 只指定控制台默认账户；`accounts.conf` 里的每个资金账户都可按账户下单，分布式交易核心会为每个账户建立独立的现金与持仓门禁。

传输默认走普通 UDP。需要时可加 `-DPITLANE_AERON=ON -DPITLANE_AERON_ROOT=/path/to/aeron` 编入可选 Aeron 客户端；先构建 Aeron C 客户端并保持媒体驱动 `aeronmd` 运行，再在集群配置里写 `transport = aeron`。两种传输承载相同的帧，只有所有机器配置一致时才可混用。

控制台仍在交易核心机。行情、行情板与订阅席位板都会从行情机跨到交易核心机，因此策略、行情面板与手工下单可以跨机使用。合约目录在本版本中仍保留在行情机本地。账户交易门禁也跟随远端网关状态：某个账户的柜台停掉后，该账户的新单会在交易核心侧直接拒绝，其他账户不受影响。

## 委托、持仓与行情

订单号是 64 位位域：站点、种类、交易日个位、十秒时段、序号，种类由调用方定义。合约目录最多包含 1024 个合约名，编号从 1 开始，可记录关联、标的、衍生品与跟踪关系；夜盘允许开市晚于收市。

报单前先归一化开平与方向。股票、债券、基金、科创板、指数和回购按开仓处理；今昨分账的柜台保留平今与平昨并把普通平仓改为平昨，普通平仓柜台把平今与平昨合并为普通平仓。是否为今昨分账不硬编码品种列表，而是依次按：`InstrSpec` 中显式配置的 `close_style=split|plain`、合约代码的交易所后缀、柜台目录的交易所字段解析，均无则默认为普通平仓。买入、融资买入、买券还券、申购为多头；卖出、融券卖出、卖券还款、赎回为空头。限价 0 会被拒绝。

期货数量有三种拆分方式：先平今再平昨、剩余开仓；只平仓；只平昨。每段不超过最大手数，小于最小手数则不发。向目标持仓调整时一次只发一笔；今昨分账时先平昨；商品期货检查开仓上限，股指按净仓且只平昨。平今、平昨与普通平仓冻结不同持仓；股票卖出扣减可卖量；成交按当时的开平与方向写回今仓、昨仓与总仓。

每笔意图在 `Intent::off` 里带上开平（七个码 `Open 0`、`Close 1`、`ForceClose 2`、`CloseToday 3`、`CloseYday 4`、`ForceOff 5`、`LocalForceClose 6`，编号与 CTP 一致），因此手工单、篮子分段和算法子单可以平仓，而不只是开仓；该字段复用槽位原有的填充字节，记录仍为 56 字节。强平原因放在 `Intent::force_reason`，回报在 `Report::cause` 中原样带回，`Report` 为 64 字节。篮子与 T0 子单若减少净仓即标记为平仓，并截断到可平数量，超出部分留到后续节拍按开仓发出。CTP 适配器把开平映射到 `CombOffsetFlag`，把委托方式映射到柜台条件：`Day` 与 `Passive` 为 GFD 限价，`Immediate` 为 IOC 限价（FAK），`All` 为 IOC 全成或全弃（FOK），`BestFive` 为最优五档即时成交剩余撤销。`Intent::hedge` 携带投机、套利、套保或备兑标记，映射到 `CombHedgeFlag`；C ABI 的 `pl_cmd` 与 Python 的 `insert` 暴露同一字节，未设置时保持投机。

Side 的扩展语义不共用同一枚举：方向仍由 `Side` 表示，锁定、解锁、拆分、合并、分红在订单或清算层表达，行权是独立通道——`ExecNote` 经 `publish_exec` 进入 `execs` 环，由 `TdClient::exercise` 调用 `ReqExecOrderInsert`。清算中的公司行为支持现金分红、送股、拆股与合并（`kClrMerge`），并按 `(name, event_id)` 幂等。合约事实可在盘中由 `reload_facts` / `reload_hours` 在冷路径刷新，不新建槽位，未知合约直接失败；热路径只读。风控超时时按应答、存续、撤单三类计数，进入 `StatusSnapshot` 与控制台状态 JSON。

报柜台前可以限制单笔数量、名义金额与在途笔数，并按未确认、存活期、撤单等待三条时限清理在途单。持仓与资金查询按引擎排队（32 个引擎、64 个账号），同一账号的请求会合并，队列满则失败。

订阅默认接收全部合约，也可以只接收事先允许的合约。涨跌停缺失时用调用方备用价补齐，原始价除以调用方给定的分母，`S` 会话切换记录丢弃。行情时间归入所属交易日：8 点至 18 点不回退，18 点后周一减 3 天、其余减 1 天，凌晨周一减 2 天、其余减 1 天，再跳过周末与休市日。纸面报单与撤单时延在 9:30 前为 0，之后按 10:00、10:30、11:00、11:30、13:30、14:00、14:30、15:00 分成九段，也可以用采样点插值；报单时延为负表示该委托未进入盘口。

## 纸面撮合

纸面撮合同时处理 256 个合约、1024 笔在途委托。新单先经过报单时延，再按当时盘口决定成交、挂出或过期；撤单同样要经过撤单时延。当日单触及自身限价时剩余全部成交，可多于可见量；仅被动挂单的委托一旦会穿越对手价即过期；立即成交单只成交可见量；全成或全弃单在可见量不足时整笔过期。成交价取被动方价格，某档数量归零即删除，同账户买卖自成交时该委托停止撮合。集合竞价取成交量最大的价格，并列时取较高价或更接近参考价者。挂单后逐笔成交减少其前方数量，同向主动成交不与该单成交，后续档位变化不重复扣减。

纸面模式固定使用 `PaperVenue`；`--backtest` 由 `MatchingKernel` 经 `KernelLane` 驱动，入参可以是 v1 七列 tape，也可以是带 `last_qty`、`phase` 的 v2 tape。`phase` 从集合竞价切回连续竞价时，`KernelLane` 调用 `uncross` 并回写竞价成交。Level-2 数据通过 `DepthSnapshot`（每侧最多五档）进入 `DepthFeed`，`Center` 可把它接到 `KernelLane` 或 `PaperVenue::set_levels`；没有 L2 数据时仍走一档行情。

## 运维控制台

`ops/` 与 `order/flowgate.hpp`、`order/precheck.hpp` 构成 desk 之上的控制面：封存状态板、按序号应答的操作员环，以及暂停/熔断/风控阻断/停止/重载标志的唯一写入者；按账户与市场维护滚动流量窗口，开平黑名单、分类上限、撤单率与自成交按固定顺序检查；告警按 `reject`/`risk`/`stale`/`jump`/`link`/`gateway`/`order`/`clearing` 分级，行情过期或跳变达到阈值时撤掉该合约全部委托并审计。清算、终表、估值、对账、基金净值、A/H 与日终流水线在 `clear/`、`study/ah.hpp` 中实现，研究/回测/数据质量/分钟线/策略跟随见 `pitlane-trading/README_CN.md` 与 `doc/API_CN.md`。

一个 hub 服务多个浏览器会话。账号存于 `run/users.conf`（PBKDF2-HMAC-SHA256），登录选择 **test** 或 **live** 并保持不变，token 通过 `Authorization: Bearer` 或 HttpOnly Cookie 传递，首次启动创建 `admin` / `pitlane` 并强制改密。除 `health` 与 `login` 外每个 `/api/*` 先检查权限位；交易路径不查这些位，权限门只在 HTTP。

| 角色 | 权限 |
| --- | --- |
| `viewer` | 行情、风控查看、运维查看 |
| `trader` | viewer + 手工单、篮子、算法 |
| `risk` | viewer + 控制动作、审计、清算与告警 |
| `ops` | viewer + 网关启停、审计 |
| `admin` | 全部，含账号管理 |

`run/gateways.conf` 声明网关与模式，`run/accounts.conf` 把资金绑定到模式与网关，`run/instruments.conf` 描述标的、tick、乘数、费率、做空与 `gw` 绑定；`run/ops.conf` 保存端口、限额、风控阈值、策略/手工容量与风控规则，`run/` 下的 `products.conf`、`traders.conf`、`rates.conf`、`indicators.conf`、`roles.conf`、`blacklist.conf`、`app-versions.conf`、`risk-acct.conf` 等参考数据由运维页统一维护。手工单与策略共用 OMS/EMS/PMS/RMS，执行容量为启动期软容量（`basket_legs`、`basket_slots`、`algo_slots`、`algo_curve`、`cond_slots`、`chase_slots`、`netting_rows`），`reload` 保持容量不变。`strategies.conf` 每行定义 `id/acct/instrument/kind/window/sign/threshold_ppm/qty/cooldown_ms` 及模式；其余字段与配置语义见 `doc/API_CN.md` 与 `pitlane-trading/README_CN.md`。

HTTP 服务使用单 `poll` 线程，每连接一请求，上限 8 KB；多系统外壳含登录页、系统胶囊与 17 个页签，系统页为统一运维墙，其余页签嵌入统一视图。核心接口：`/api/health`、`/api/login`、`/api/status`、`/api/system`、`/api/instruments`、`/api/accounts`、`/api/gateways`、`/api/gateway`、`/api/site`、`/api/order`、`/api/basket`、`/api/algo`、`/api/control`、`/api/strategy`、`/api/research`、`/api/backtest`、`/api/ledger`、`/api/clearing`（含 `pipeline`/`history`/`period`）、`/api/ah`、`/api/host/health`、`/api/alarms`、`/api/events`、`/api/series`、`/api/ticks`、`/api/history`、`/api/tape/*`、`/api/users`、`/api/user`；完整字段见 `doc/web-api_CN.md`。返回码：0 接受、1 格式错误、2 被阻断、3 被拒、4 环满、5 未知命令。

纸面回放，并在 tape 结束后保持页面打开：

```bash
cd pitlane-trading
../build/pitlane_trading --backtest --tape run/tape.csv --web 8080 conf/paper.conf
TOKEN=$(curl -s -X POST -d '{"user":"admin","password":"pitlane","mode":"test"}' http://127.0.0.1:8080/api/login |
        sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p')
curl -s -H "Authorization: Bearer $TOKEN" http://127.0.0.1:8080/api/status
curl -s -H "Authorization: Bearer $TOKEN" -X POST -d '{"name":1,"side":1,"qty":2,"acct":"sim-test"}' http://127.0.0.1:8080/api/order
```

控制台默认只绑回环；需要从其他主机访问时加 `--web-bind 0.0.0.0` 或在 `run/ops.conf` 设置 `bind`，并把网络视为可信：除非反向代理补 TLS，会话走明文 HTTP。

## 构建和安装

需要 CMake 3.16 或更高版本，以及支持 C++17 的编译器。在仓库根目录执行：

```bash
cmake -S . -B build
cmake --build build
cd build && ctest --output-on-failure
```

共享或虚拟化主机请在配置时加 `-DPITLANE_RELAX_LATENCY=ON` 再跑 `ctest`；默认的严格构建会执行行情到委托的上限，需要 [doc/HOST_TUNING_CN.md](doc/HOST_TUNING_CN.md) 中的静默主机配置。需要地址错误与未定义行为检测时，用 `-DPITLANE_SANITIZE=ON` 另建一个构建目录。安装用 `cmake --install build --prefix /opt/pitlane`。

`ctest` 还会跑 `perf` 与 `perf_shared`：先丢弃一段预热，再记录最小、中位数、99 分位和 999 分位周期数；名次保持顺序、更长的空转抬高中位数，且中位数低于宽上限才通过。同一次还会测量环、委托检查、纸面撮合，以及纸面中心的行情、订单簿、策略与撮合各段；`trading_bench` 在不链接券商库的情况下重复这组测量。

同一次测试还会用三个进程在同一块共享映射上测量从行情到委托的延迟：行情进程发布行情，引擎更新订单簿并询问策略，风控与委托单执行，报单进程在委托可见时取周期戳。样本取自行情戳到报单戳，回报不计入，周期用测量段之外的比例换算。测试先丢弃 50,000 个预热样本，再跑五个测量批次，使 `powersave` 调频和环工作集进入稳态。热路径按 `trading-system-notes` 的缓存行、就地写入与轮询原则持续收敛：`FanRing` 槽位把 56 字节消息体放在发布字之前，使 `Intent` 消息体与发布字共用一条热缓存行；未使用读者掩码（`need == 0` 且环从未使用掩码）时采用位置标记确认，`ack` 保存已消费位置而不是读者位，发布路径不再读写 ack/need 缓存行，`Intent` 发布只写一条热缓存行；引擎与报单进程通过 `view` 单次读取发布字后零拷贝读取槽位，行情与委托均在槽位内就地写入；`NameList::has`、`lane_accepts`、`deviation_cause`、`wash_cause`、`FlowWindow` 以及环的 `claim`/`publish_claimed`/`view`/`ack` 全部内联，`FlowWindow` 的 128 槽环形下标改用位掩码消除整数除法，`QuoteFold::apply` 为两侧同价正量 `Set` 增加无备份快路径，引擎复用 `Sheet`/特征/计划对象；引擎与报单等待回路改用 `SpinWait` 先紧凑自旋、持续空闲后再 `PAUSE` 退避。同一时段与上一提交 4 轮交替运行 A/B（每轮取 5 批中位数）：上一提交中位 p50/p99/p999 为 228.0/343.0/405.5 纳秒，本轮为 193.0/273.0/348.0 纳秒（−15.4%/−20.4%/−14.2%）；相对最初 312.5/408.5/537.0 纳秒基线累计约 −38%/−33%/−35%。下表为本轮一次干净运行的全部五批，中位批次 p50 195 纳秒、p99 269 纳秒、主体 p999 322 纳秒。p99/p999 使用主体口径：高于 max(2000 纳秒, 8×p50) 的样本单独计数，原始 p999 列保留它们。调频稳定后 p50 约 195 纳秒。该容器与构建、代理进程共享主机，使用 `powersave` 调频且未隔离核，因此 p999 尾部会随运行批次波动。严格构建对 p99 与 p999 都执行 2 微秒上限，适用于按 [doc/HOST_TUNING_CN.md](doc/HOST_TUNING_CN.md) 配置好的主机；共享或虚拟化主机可加 `-DPITLANE_RELAX_LATENCY=ON` 配置，CI 即如此。检测构建同样使用更宽的上限。

| 批次 | p50 纳秒 | p99 纳秒 | p999 纳秒 | 原始 p999 纳秒 | 单独计数 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 194 | 269 | 312 | 312 | 0 |
| 2 | 195 | 269 | 312 | 312 | 0 |
| 3 | 195 | 271 | 322 | 322 | 1 |
| 4 | 194 | 266 | 341 | 341 | 0 |
| 5 | 195 | 267 | 325 | 325 | 0 |
| 中位数 | 195 | 269 | 322 | 322 |  |

```mermaid
xychart-beta
    title "行情到委托，纳秒"
    x-axis [p50, p99, p999]
    y-axis "纳秒" 0 --> 2000
    bar [195, 269, 322]
    line [2000, 2000, 2000]
```

同一次运行中，纸面中心的中位数为 hop_md 60 周期、hop_book 96、hop_strat 240、hop_match 448、hop_tick 832。

关闭 cache warming（`PITLANE_T2T_PREWARM=0` 跳过 50,000 样本预热）后，每批仍保留原有丢弃样本（首批 1024、后续 64）以保持分位口径一致。默认预热与无预热交替 4 轮（每轮取 5 批中位数）：默认预热中位 p50/p99/p999 为 198.0/272.5/365.0 纳秒，无预热为 197.0/1432.5/1744.5 纳秒；p50 基本持平，p99/p999 尾部增加约 1.16 微秒与 1.38 微秒（约 5.3 倍与 4.8 倍），四轮均通过严格的 2 微秒上限。下表为无预热一次干净运行的全部五批：

| 批次 | p50 纳秒 | p99 纳秒 | p999 纳秒 | 原始 p999 纳秒 | 单独计数 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 199 | 1425 | 1653 | 1653 | 1 |
| 2 | 198 | 1416 | 1746 | 1819 | 2 |
| 3 | 200 | 1419 | 1879 | 1941 | 2 |
| 4 | 201 | 1426 | 1634 | 1634 | 1 |
| 5 | 205 | 1408 | 1724 | 1808 | 2 |
| 中位数 | 200 | 1419 | 1724 | 1808 | 2 |

```mermaid
xychart-beta
    title "行情到委托（无 cache warming），纳秒"
    x-axis [p50, p99, p999]
    y-axis "纳秒" 0 --> 2000
    bar [200, 1419, 1724]
    line [2000, 2000, 2000]
```

测试环境：Docker 容器，Intel Xeon E5-2667 v2 @ 3.30 GHz（两路、每路 8 核、32 线程、两个 NUMA 节点），三个进程钉在 0、2、4 号核，每批 2000 个样本。容器未隔离核、未预留大页，`RLIMIT_MEMLOCK` 为 64 KiB，调频为 `powersave`；短时睿频约 3.6–3.7 GHz，持续运行后回落到全核睿频附近。按主机清单配置可收紧尾部。

当前容器为共享宿主机上的非特权 Docker 容器（Linux 5.4.0-216-generic，`CapEff=0`），16 核 32 线程（超线程开启），2 个 NUMA 节点，性能测试的三个进程钉在 NUMA node0 的 0、2、4 号核；显式大页池为 0，THP 为 `madvise` 模式。该 CPU 为 Ivy Bridge，支持 SSE4.2 与 256 位 AVX，不支持 AVX2、FMA、BMI2 与 AVX-512；`-march=native` 因此只启用 SSE4.2/AVX，AVX2 专用的 4 路覆盖路径在编译期回退到 SSE4.2 2 路/标量，AVX-512 路径始终关闭。由于没有大页池、`RLIMIT_MEMLOCK` 仅 64 KiB 且容器无 `CAP_SYS_ADMIN`/`CAP_IPC_LOCK`，desk 与 `ByteArena` 的显式大页与 mlock 请求会回退普通页（或锁定失败），无法提高锁页额度、预留大页或通过 sysfs 关闭 THP；即使调用 `conf_apply_host`，`host.hugepages`、`host.thp_disable`、`host.mlockall` 与 `host.policy` 在本容器也只能返回失败提示。`SCHED_FIFO`/`RR`（无 `CAP_SYS_NICE`）、`isolcpus`/`nohz_full`/`rcu_nocbs`、IRQ 分离与 `performance` 调频在本容器中均不可用或未配置，`numa` 绑定也未启用；配置指导优化（PGO）可以使用，但在本容器上实测无稳定收益而保持可选默认关闭；内核旁路、交易所托管网络与真实低延迟柜台会话不在本仓库与本环境范围内。

默认构建使用 `-O3`、LTO、`-march=native`，以及 `CMakeLists.txt` 中的无运行时开销选项（`-fno-exceptions`、`-fno-rtti`、`-fno-semantic-interposition`、`-fno-plt`、`-fno-stack-protector`、`-fno-threadsafe-statics`、`-ffp-contract=fast`、`-fno-math-errno`），自动向量化上限为 256 位（`-mprefer-vector-width=256`、`-mno-avx512f`），链接使用 `-z now -z relro`。换 CPU 或工具链不支持 IPO 时用 `-DPITLANE_NATIVE=OFF` 与 `-DPITLANE_LTO=OFF`。配置指导优化（PGO）覆盖核心库、`pitlane_trading`、CTP 适配器、测试与 bench；两次构建必须复用同一个构建目录，GCC 才能找到 `.gcda`：

```sh
cmake -S . -B build-pgo -DCMAKE_BUILD_TYPE=Release -DPITLANE_PGO=GENERATE
cmake --build build-pgo -j
./build-pgo/pitlane_trading_bench
(cd pitlane-trading && ../build-pgo/pitlane_trading --full conf/paper.conf)
cmake -S . -B build-pgo -DPITLANE_PGO=USE
cmake --build build-pgo -j
```

训练要覆盖你关心的路径；`USE` 会把未训练到的代码当作冷路径，不会因此构建失败。本容器上用 `trading_bench` 加一次纸面盘全流程训练后，PGO 相对上述选项没有可复现的收益，因此保持可选；换目标主机前先重新测量。热路径的打包清零、拷贝与价格比较使用 SSE2/SSE4.2 与 256 位 AVX/AVX2 内建函数，并提供标量回退，不使用 AVX-512。共享区与 `ByteArena` 默认走显式大页（hugetlbfs / `MAP_HUGETLB`，不用 THP），不可用时回退普通页；`thp_disable`、`hugepage_count_ensure`、`mem_lock_all` 与 NUMA membind 共同完成进程环境配置。警告保持开启并视为错误。

一次构建得到 `libpitlane.a` 与 `libpitlane.so`，目标文件位置无关，静态库也可再链入其他动态库；只需静态库时加 `-DPITLANE_BUILD_SHARED=OFF`。安装会放入 `include/pitlane` 下的头文件。其他程序用 `-lpitlane` 链接，并确保运行时能找到 `libpitlane.so`。

`pitlane_trading` 提供这几种运行方式：`--full` 启动纸面中心（加 `--web PORT` 同时开网页），`--serve` 让实盘控制台常驻、接受手工与算法单，`--backtest` 回放 tape，`--research` 扫描因子网格，`--record` 录制 CSV 行情 tape，`--record-block` 按合约录制块式 tape 供数据页回看，`--mbo-feed FILE|UNIX_SOCKET|udp://GROUP:PORT` 把逐笔深度接入 `--full`/`--serve`（可配 `--mbo-feed-alt` 做 A/B 双路、`--mbo-snapshot` 做缺口重同步、`--mbo-slots` 扩槽）；各模式见 `pitlane-trading/README.md`。`pitlane_trading_bench` 量纸面中心与逐笔接入路径，不链接券商库。

## 使用限制

每个环只能有一个写入进程，读者各自保存读取位置。写好魔数的映射不要再次初始化。纸面撮合的合约编号必须小于 256。信号最多 128 个订阅、队列 256 条，写满后新信号被拒绝。`MboFeed` 默认 8 个 `(venue, name)` 槽，最多 64 个；更大范围的多品种接入按品种拆进程或扩槽。仓库内置 CTP 期货适配器，并提供与柜台/品种无关的适配器契约以扩展其他接入；但不含内核旁路、交易所托管网络和真实低延迟柜台会话。

## 许可证

MIT。见仓库根目录 `LICENSE`。
