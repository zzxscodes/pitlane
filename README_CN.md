# pitlane

pitlane 是一个 C++17 交易内核（以头文件为主，另有少量编译单元），并提供 `pitlane-trading` 多柜台实盘/模拟控制台，涵盖行情与订单簿、连续竞价与集合竞价撮合、风控、清算、回测、因子与配对价差策略以及网页运维界面。热路径行为确定。内置柜台覆盖 CTP 期货、CTP 股票期权、金证 maCli A 股与 FIX 4.2 港股。

### pitlane 交易台

`pitlane-trading/` 是自包含项目，也是本仓库唯一可运行的程序。每个柜台放在独立的 `adapters/<name>/` 目录中，各自带有 `config.hpp`，通过系统配置里的 `adapter = <name>` 选择；其私有配置项从 `conf/adapters/<name>.conf` 加载，不写入核心配置。内置四个柜台：`ctp`（CTP 期货，基于 `MdEngine`/`TdClient`）、`ctp_sopt`（CTP 股票期权，复用 CTP 源码并以期权命名空间编译）、`macli`（金证 A 股，行情+交易）与 `fix`（QuickFIX 4.2 港股交易）。每个柜台由各自的 CMake 开关（`PITLANE_TRADING_CTP`、`PITLANE_TRADING_OPTION`、`PITLANE_TRADING_MACLI`、`PITLANE_TRADING_FIX`）控制，只有存在对应厂商 API 时才会编译。库本身不链接券商柜台 API，也不包含对应的适配头文件。详见 `pitlane-trading/README.md`。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j --target pitlane_trading
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # 填密码
# 7×24 窗口（交易日 16:00 起）：
../build/pitlane_trading --full conf/live.conf
```

该项目也可以单独构建：默认优先复用同级的 pitlane 源码树；用 `-DPITLANE_SOURCE_DIR=<dir>` 指定其他位置；两者都不可用时，由 CMake 拉取上游仓库。

```bash
cmake -S pitlane-trading -B build-trading && cmake --build build-trading -j
```

### 网页控制台

一个页面覆盖整个交易台：策略实例与配对价差卡片、人工配对包与信用额度、条件单与追价单、研究网格、带净值与回撤曲线的回测、块式行情查看、按品种类别分组的行情图、分红调整后的 A/H 跨市比价、按资金账号下单、盘前规则与告警、运维、清算与账号。页面本身是 `pitlane-trading/client/index.html`，样式表与 ES 模块脚本分别位于 `pitlane-trading/client/assets/app.css`、`pitlane-trading/client/assets/js/main.js` 与 `dock.js`，与控制台程序放在同一目录。以下截图来自纸面盘运行：四个实例同时在运行，研究任务与回测均已完成，并加载了一段块式 tape：

| 策略 | 研究 |
| --- | --- |
| ![策略页](doc/images/console-strategies-zh.jpg) | ![研究页](doc/images/console-research-zh.jpg) |
| ![回测页](doc/images/console-backtest-zh.jpg) | ![数据页](doc/images/console-data-zh.jpg) |
| ![运维页](doc/images/console-ops-zh.jpg) | ![风控页](doc/images/console-risk-zh.jpg) |
| ![行情页](doc/images/console-market-zh.jpg) | ![交易页](doc/images/console-trade-zh.jpg) |
| ![清算页](doc/images/console-clear-zh.jpg) | ![账号页](doc/images/console-account-zh.jpg) |
| ![品种交易页](doc/images/console-product-zh.jpg) | ![两融页](doc/images/console-credit-zh.jpg) |
| ![算法页](doc/images/console-algo-zh.jpg) | ![组合页](doc/images/console-portfolio-zh.jpg) |
| ![跨市页](doc/images/console-ah-zh.jpg) | ![进程清单与进程配置](doc/images/console-apps-zh.jpg) |

调用约定见 `doc/API_CN.md`，请求参考见 `doc/web-api_CN.md`。带侧栏的静态文档在 `doc/site/zh/`：可打开本地文件、安装后的 `share/doc/pitlane/site/zh/`，或仓库的 GitHub Pages（在 `github.com/.../blob/...` 里点开 HTML 只会看到源码）。改库后请更新文档并执行 `python3 doc/gen_site.py`；docs CI 会重新生成并对 `doc/site` 做 diff，站点或截图（`doc/images`）不同步就会失败。

```cmake
find_package(pitlane REQUIRED)
target_link_libraries(your_target PRIVATE pitlane::pitlane)
```

pitlane 是面向**同一台机器或同一组机器**上多个交易进程的 C++17 辅助库：它提供一块定容共享工作区，管理委托、持仓、交易日与纸面撮合。价格使用整数，时间使用微秒。它不连接交易所，也不接入券商柜台 API；可选的 UDP 链路只承载 pitlane 进程之间的消息。

名字取自赛道边的维修通道：委托和行情从这里进来，检查、排队、撮合后再交回柜台或策略。

## 架构

![pitlane 核心架构：进程围绕一块共享内存 desk 运行](doc/images/architecture-zh.svg)

行情、策略、风控与清算通常分属不同进程。它们不互相调用，而是共享同一份 `PITLANE1` 映射：行情网关写 `quotes`，策略读取行情并写 `intents`，风控与纸面撮合读取委托并写 `reports`，清算读取回报以及原地更新的 `Cash`/`Hold` 行。每条环只有一个写入者，每个读者各有自己的读取位置；环满时这次写入失败，不扩容，也不覆盖未确认的槽位。热路径不加锁、不分配堆内存，也不做文件 I/O。可选的跨机层用 `TermLog`、`UdpLink`、`ReplicaLog` 承载同样的帧。

## 它做什么

行情、策略与委托常常分属不同进程。它们通过同一份内存映射 desk 交换委托、回报、行情、信号与查询：消息定长，容量在编译期固定；环满时本次写入失败（不扩容，也不覆盖未确认的槽位）。委托槽、账本与在途单都放在定长数组中，资金和持仓原地修改，临界区很短。

包含 `pitlane/pitlane.hpp`，链接 `libpitlane.a`（或 `libpitlane.so`），所有类型都位于命名空间 `pitlane`。这是同机与跨机共用的交易枢纽接口，提供一套定长类型：各进程通过共享区或 C ABI 接入。

发行版本为 **1.0.0**（`pitlane::kVersion`）。soname 是 `libpitlane.so.1`，desk 布局为 `kDeskVersion` 11，标的与行情池 `Yard`（魔数 `PITYARD2`，`kYardVersion`）为 2。1.0.0 同时提供跨机部署与多柜台能力：每台机器运行一个 `pitlane_consensus` 守护进程，用 Raft 日志复制委托路径；`--role engine|td|md|strat|collector|collector-host|app-host --cluster FILE` 可让行情、交易网关与交易核心分机运行；交易网关可部署多台，也可接入多个柜台，一个柜台可承载多个资金账户，控制台按账户选择下单。

网页控制台覆盖完整柜台。除行情、跨市、策略、研究、回测、数据、交易、风控、清算、运维与账号外，还增加了带类别选择器的品种交易页（期货、股票、港股通、期权、ETF、债券、美股）、算法页、组合页与两融页。行情页把由一次 `GET /api/quotes` 读取驱动的可排序看板与图表并排显示，看板每行带有走势缩略图；品种交易页按品种类别过滤行情、持仓与订单，复用同一套直通单与风控，并在盘口旁绘制深度图；风控页在持仓上方增加权益曲线；交易页增加账户条、报价板、快捷价格与数量控件、名义/保证金估算、可选下单确认，以及带成交进度的订单簿与全撤按钮；持仓行可直接平仓或反手。清算页增加日终流水线，展示导入、清算、估值、核对、报表五步状态与持仓核对差异；页头显示时钟与交易时段，界面状态会被记住，并支持页签切换、买卖、搜索、刷新与帮助快捷键。运维页把监控与运维合成一页，由可停靠的面板组成：指标按产品、账户、策略及其组合共七个维度各成一表，另有指标明细、分桶走势、子系统站点与站点进程、账户分组风控与阈值设置，运维面板（主机状态、进程清单、角色心跳、网关、解码、逐跳延迟、性能、席位、日志、灰度、回放、操作日志）与它们并排。面板可拖动改布局、拖分隔条缩放、叠成标签页、折叠或最大化，布局记在本机并可一键恢复；主机状态按 CPU、内存、磁盘、网络四组以文字加进度条呈现，操作日志就在其下方。站点上可直接启动、停止或重启该子系统的全部进程，网关亦可单独重启以重读适配器配置。进程清单里带 `exec=` 的行由本机 `--role app-host` 代理拉起，控制台可对其单独启停与重启，并在线编辑 `params=`（以环境变量注入，不经 shell）；正在运行的进程若参数已改会标出漂移，需重启才生效。supervisor 拉起的 md、engine、td、strat、collector-host、app-host 角色进程同样出现在清单中，可按角色单独启停与重启，并在“进程配置”面板查看和修改其实际读取的主配置与柜台配置后一键重启。组合页支持目录自动扫单（`run/file-order.conf` 投放目录）与双文件篮子轧差（按账户+柜台+合约配对相反方向并导出余量，不发往柜台）。另有按账户限额面板（每账户一套盘前规则，可选按柜台细分，解析顺序为柜台行→账户行→全局），每分钟挂单金额面板，以及历史采样按文件回看并可用日期区间收窄。另有一个参考数据面板，用同一套编辑器维护产品、交易员、汇率、指标名、角色、黑名单与应用版本记录七张表。

1.0.0 覆盖完整的柜台报单枚举：开平直接采用 CTP 的 0–6 七个码（含强平 `ForceClose`、强减 `ForceOff`、本地强平 `LocalForceClose`）；`Intent::biz` 提供证券信用业务轴（融资融券、还款还券、担保品划转、锁定解锁、拆分合并委托），纸面撮合按业务记录，CTP 对非普通买卖明确拒绝；价格类型除限价、市价外，还包含对方最优与本方最优；套保包含备兑，行权不再写死为投机。同时包含五档市价、期权行权通道、清算合并与三类超时计数。

pitlane 控制台打通了从 tape 到运行中策略的完整链路。`study/factor_lab.hpp` 在 kind × window × horizon 网格上扫描，按 IC、rank IC、命中率、上下分位、换手与 8 段 ICIR 打分；`study/backtest.hpp` 用一组整数费用参数回放 tape，输出收益、年化、Sharpe、最大回撤、胜率、暴露、换手、净盈亏以及净值/回撤曲线；`ops/strategy.hpp` 管理 8 个策略槽，带有状态机、定长命令环与 seqlock 行快照。研究与回测只在后台 worker 线程运行；策略实例在交易线程上由固定 `FactorEngine` 环驱动，热路径不加锁、不分配堆内存，也不做文件 I/O。

`study/block_tape.hpp` 按列记录逐笔：只追加的 64 KiB 块（8 列 int64 × 1024 行）、64 字节文件头，以及每次提交时发布一个不可变版本的 64 字节提交记录。读取方可以查询旧版本、投影列、按时间跨块跳过并在块内二分；读取使用 `pread`，不做文件映射，因此截断的尾部不会触发 `SIGBUS`。`study/tape_source.hpp` 把整份版本或尾部适配成 `Quote` 行，现有研究与回测代码无需改动。`study/mbo_tape.hpp` 把逐单事件带（快照、增删改成交、成交打印、定时）按不可变版本落盘，读取端可直接重放进 `SameSession`；`mbo_snapshot_rows` 与 `MboJoin` 负责快照抽取和晚加入对齐。`order/queue_policy.hpp` 用 `OrderBook::ahead` 做被动单持有、改价与撤单决策；`book/venue_book.hpp` 合并多柜台 L3 簿、标注最优价所属柜台，并把在线柜台交给 SOR。可选 C ABI（`include/pitlane/capi/pitlane_c.h`，编成 `libpitlane_c.so`）提供打开/关闭、meta、rows、describe、write、单合约回测、版本号与单调时钟，并提供策略桥：`pl_bridge` 由一条无等待事件环、一条无等待命令环和一条有界日志环组成，单向送出行情、重建、逐笔委托与成交、委托与算法响应、信号与批量信号、资产、持仓、篮子、定时、控制、属性、日志与参数/日期生命周期事件，反向接收下单、撤单、暂停、订阅、资产与持仓查询、算法单插入与撤销、数据源查询、日志级别与控制回复，并把策略日志送回引擎；队列满时丢弃并计数，不阻塞调用方。`python/pitlane` 用 ctypes 封装 tape 接口，并以 `Bridge`、`Event`、`Cmd`、`Log`、`Context`、`Strategy`、`pump`、`run`、`now_us` 暴露策略桥，另以 `Desk`、`DeskStrategy`、`desk_run` 支持策略以独立进程挂接共享 desk；策略上的 `info`、`warn`、`error`、`debug` 各写一行日志，引擎从不回调 Python。网页端新增 Data 页签，复用同一组接口。

本机与跨机职责都由库内实现：`seed_facts` / `seed_hours` / `seed_holidays` 写入合约与日历；`TopicBus` + `RouteBook` 负责本机 topic 分发与算法路由；`TermLog` + `UdpLink` + `ReplicaLog` 负责跨机帧与确定性复制。启动阶段允许分配内存或建立 mmap；辅助层热路径不分配、不释放资源。

启动配置使用可选的 INI 文件（键见 `desk/config.hpp` 中 `PitConf` 的成员初值，`pitlane-trading/conf/paper.conf` 是一份可用配置）。`conf_load` 在默认值之上叠加配置（空值保留默认），`conf_normalize` 把不安全取值压入合法范围并输出提示行，`conf_map_opt` / `conf_arena_opt` / `desk_apply_conf` / `conf_venue_cfg` 在建图时应用一次。热路径不再读取文件。`[desk]` 下的环与信号架容量、以及 `[yard]` 下的标的池规模，都只在启动前（desk 首次格式化或 `--reset-desk`、yard_open）生效：软容量不超过编译期上限，映射字节仍按编译期布局；运行中不能改。`pitlane-trading` 在 `desk_open` 时自动套用 `[desk]`。

代码按区域分层：`desk` 放共享区及记录，`book` 放行情、交易日与纸面撮合，`order` 放委托生命周期、检查、持仓、OMS/EMS/SOR/PMS/RMS 与执行节奏，`time` 放时钟与延迟记录，`study` 放特征、事后偏移与因子评估，`net` 放帧、term log、UDP 与复制，`util` 放数值、文本、组帧与定长缓冲，`host` 放亲和性、调度、IRQ、大页、`mlockall` 与 NUMA。含编译单元的区域在 `src` 下按同名目录组织，测试在 `tests` 下按同名目录组织，延迟程序是 `tests/time/perf.cpp`。单独包含时请写出区域，例如 `pitlane/order/sheet.hpp`。

辅助层的覆盖面有意做得较宽：价格窗与可见量求和、fill/fan 环、快照窗、自旋锁、DAG 排序、带类型的票据、序号门控、令牌桶、报文模板、稀疏价位块、命令快照、母单日程、K 线、公司行为因子、周期读取、延迟直方图、轨迹 tape 与主机调优调用。它们要么是定长表，要么是对调用方数据的纯函数；不建立会话、不读取行情、不发单、不撮合。逐文件说明见 `doc/API_CN.md`。

## 共享区

映射文件以魔数 `PITLANE1` 开头，布局版本为 11（`kDeskVersion`）。布局 11 增加了按席位隔离的意图通道、广播式策略回报镜像与行情/回报读取位；布局 10 把策略意图与已批准委托（`orders`）拆开，并增加策略回报镜像；布局 9 增加了单行 `QuoteLite` 行情环；布局 8 增加了 `Intent::biz` 与 `Intent::px_mode`；布局 7 增加了 `execs` 行权环与 64 字节回报；布局 6 增加了跨进程查询的完整账本行、控制回执与柜台订单快照三条环。共享同一区域的进程必须一起重启。`desk_view` 只在魔数与布局都匹配时打开文件；空白文件在允许创建时初始化一次；版本不同的旧文件不会被当作当前布局。

| 内容 | 容量 | 写者 | 读者 |
| --- | ---: | --- | --- |
| 策略意图（intents） | 32768 | 策略进程、Python desk、手工单入口 | 引擎（风控/OMS） |
| 策略席位意图（每席位） | 4096 × 8 | 策略席位进程 | 引擎（风控/OMS） |
| 已批准委托（orders） | 32768 | 引擎（风控/OMS） | 交易网关、跨机中继 |
| 回报 | 32768 | 纸面交易线程、实盘引擎、CTP 适配 | 引擎、控制台、跨机 hub |
| 策略回报 | 32768 | 引擎 | 策略进程 |
| 策略行情（lite） | 8192 | 引擎（镜像行情） | 策略进程 |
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
| 信号 | 4096 | 行情引擎 | 策略引擎 |
| 市场委托 | 4096 | 行情引擎 | 策略引擎 |
| 重建行情 | 2048 | 行情引擎 | 策略引擎 |
| 资金行（定长） | 512 | OMS、RMS、清算，`RowGate` 保护 | 前置检查/风控、清算、控制台 |
| 持仓行（定长） | 4096 | OMS、清算，`RowGate` 保护 | 前置检查/风控、纸面撮合、控制台 |

资金与持仓是定长行数组，而不是环。`conf_normalize` 可以在启动时把环的可用深度调小，但不会超过编译期上限。每条环只有一个写入者，每个读者自己记录读取位置。发布时可以指定必须确认的读者；不指定时，第一个确认的读者取走消息；指定后，所有被指定的读者都确认完毕，槽位才能复用。会话循环使用读者位 7，发给它的消息必须带这一位或不指定读者。控制消息种类为 1 时停止会话循环；重复间隔为 0 的定时器只触发一次。大于槽位的负载必须走调用方自己的环，超长发送会失败。

## 跨机部署

不是每个角色都在同一台机器上时，各机通过 `pitlane_consensus` 接入同一份委托路径，每台机器一个守护进程。守护进程持有一份定长 Raft 日志（`include/pitlane/cluster/raft.hpp`）、一个带 CRC 的 UDP 网格，以及持久化的任期/投票/日志存储。日志承载委托、回报、控制与订阅请求；一条记录在提交前一直留在本地环里，重发的 `Submit` 由去重表按请求号回答，因此换主不会把同一笔委托写进日志两次。行情绕开日志，使用自己的报文类型传输。提交需要配置节点中的多数；节点最多 5 台，没有多数时 follower 停止推进 commit，本地环也随之停住。

`conf/cluster.conf` 声明节点号、对端地址（最多 5 个）、本机运行的角色，以及要桥接的 desk 边。`pitlane_trading --role engine|td|md --cluster FILE` 据此选择读者掩码：远端角色改用读者位 4，而不是进程内的网关位或策略位。不带 `--cluster` 时，同机 `--mp` 仍沿用原来的掩码。故障处理与交易系统笔记一致：只有 leader 交易核心写委托，交易网关按 tag 去重，重启的交易核心先采纳网关对账后的账本再开始交易。

多柜台与单柜台多账户都按 `acct` 路由，单机与跨机语义相同：

- 一台交易网关机可以只跑一个 `--role td`，用 `gateways = <id>[,<id>...]` 声明本机拥有的全部交易网关；每个网关是一个独立客户端或纸面 venue，委托按 `acct` 进入对应柜台。`gateways.conf` 的 td 行可用 `conf=<adapter.conf>` 为每个柜台指定独立的适配配置。
- 一个柜台可以承载多个资金账户：同一 `--role td` 进程内的多个 venue/客户端共享一条委托环读取位置，各自按账户成交与回报；控制台下单时选择账户即可。
- 多台行情机各自运行 `--role md`，行情与行情板按标的合并到交易核心机；交易网关、行情网关与交易核心可以是完全独立的进程和机器。
- `paper`/`tape` 是不需要券商会话的本机适配器，用于离线演练同样的跨机拓扑。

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

`engine_hosts` 声明有多少台机器运行交易核心。只有一份交易核心时，它的守护进程可以把委托经任意 leader 转发；有多份时，每份只在自身节点为 leader 时发布，follower 上的守护进程不读取本地委托环，因此两本账不可能同时下单。`account` 只指定控制台默认账户；`accounts.conf` 里的每个资金账户都可按账户下单，分布式交易核心会为每个账户建立独立的现金与持仓门禁。

传输默认走普通 UDP。需要时可加 `-DPITLANE_AERON=ON -DPITLANE_AERON_ROOT=/path/to/aeron` 编入可选 Aeron 客户端；先构建 Aeron C 客户端并保持媒体驱动 `aeronmd` 运行，再在集群配置里写 `transport = aeron`。两种传输承载相同的帧，只有所有机器配置一致时才可混用。

控制台仍在交易核心机。行情、行情板与订阅席位板都会从行情机跨到交易核心机，因此策略、行情面板与手工下单可以跨机使用。合约目录在本版本中仍保留在行情机本地。账户交易门禁也跟随远端网关状态：某个账户的柜台停掉后，该账户的新单会在交易核心侧直接拒绝，其他账户不受影响。

## 委托、持仓与行情

订单号是 64 位位域：站点、种类、交易日个位、十秒时段、序号，种类由调用方定义。合约目录最多包含 1024 个合约名，编号从 1 开始，可记录关联、标的、衍生品与跟踪关系；夜盘允许开市晚于收市。

报单前先归一化开平与方向。股票、债券、基金、科创板、指数和回购按开仓处理；上期所与能源中心把普通平仓改为平昨，其他期货交易所把平今与平昨合并为普通平仓。买入、融资买入、买券还券、申购为多头；卖出、融券卖出、卖券还款、赎回为空头。限价 0 会被拒绝。

期货数量有三种拆分方式：先平今再平昨、剩余开仓；只平仓；只平昨。每段不超过最大手数，小于最小手数则不发。向目标持仓调整时一次只发一笔；今昨分账时先平昨；商品期货检查开仓上限，股指按净仓且只平昨。平今、平昨与普通平仓冻结不同持仓；股票卖出扣减可卖量；成交按当时的开平与方向写回今仓、昨仓与总仓。

每笔意图在 `Intent::off` 里带上开平（CTP 七个码 `Open 0`、`Close 1`、`ForceClose 2`、`CloseToday 3`、`CloseYday 4`、`ForceOff 5`、`LocalForceClose 6`），因此手工单、篮子分段和算法子单可以平仓，而不只是开仓；该字段复用槽位原有的填充字节，记录仍为 56 字节。强平原因放在 `Intent::force_reason`（CTP `THOST_FTDC_FCC_*`），回报在 `Report::cause` 中原样带回，`Report` 为 64 字节。篮子与 T0 子单若减少净仓即标记为平仓，并截断到可平数量，超出部分留到后续节拍按开仓发出。CTP 适配器把开平映射到 `CombOffsetFlag`，把委托方式映射到柜台条件：`Day` 与 `Passive` 为 GFD 限价，`Immediate` 为 IOC 限价（FAK），`All` 为 IOC 全成或全弃（FOK），`BestFive` 为最优五档即时成交剩余撤销。`Intent::hedge` 携带投机、套利、套保或备兑标记，映射到 `CombHedgeFlag`；C ABI 的 `pl_cmd` 与 Python 的 `insert` 暴露同一字节，未设置时保持投机。

Side 的扩展语义不共用同一枚举：方向仍由 `Side` 表示，锁定、解锁、拆分、合并、分红在订单或清算层表达，行权是独立通道——`ExecNote` 经 `publish_exec` 进入 `execs` 环，由 `TdClient::exercise` 调用 `ReqExecOrderInsert`。清算中的公司行为支持现金分红、送股、拆股与合并（`kClrMerge`），并按 `(name, event_id)` 幂等。合约事实可在盘中由 `reload_facts` / `reload_hours` 在冷路径刷新，不新建槽位，未知合约直接失败；热路径只读。风控超时时按应答、存续、撤单三类计数，进入 `StatusSnapshot` 与控制台状态 JSON。

报柜台前可以限制单笔数量、名义金额与在途笔数，并按未确认、存活期、撤单等待三条时限清理在途单。持仓与资金查询按引擎排队（32 个引擎、64 个账号），同一账号的请求会合并，队列满则失败。

订阅默认接收全部合约，也可以只接收事先允许的合约。涨跌停缺失时用调用方备用价补齐，原始价除以调用方给定的分母，`S` 会话切换记录丢弃。行情时间归入所属交易日：8 点至 18 点不回退，18 点后周一减 3 天、其余减 1 天，凌晨周一减 2 天、其余减 1 天，再跳过周末与休市日。纸面报单与撤单时延在 9:30 前为 0，之后按 10:00、10:30、11:00、11:30、13:30、14:00、14:30、15:00 分成九段，也可以用采样点插值；报单时延为负表示该委托未进入盘口。

## 纸面撮合

纸面撮合同时处理 256 个合约、1024 笔在途委托。新单先经过报单时延，再按当时盘口决定成交、挂出或过期；撤单同样要经过撤单时延。当日单触及自身限价时剩余全部成交，可多于可见量；仅被动挂单的委托一旦会穿越对手价即过期；立即成交单只成交可见量；全成或全弃单在可见量不足时整笔过期。成交价取被动方价格，某档数量归零即删除，同账户买卖自成交时该委托停止撮合。集合竞价取成交量最大的价格，并列时取较高价或更接近参考价者。挂单后逐笔成交减少其前方数量，同向主动成交不与该单成交，后续档位变化不重复扣减。

纸面模式固定使用 `PaperVenue`；`--backtest` 由 `MatchingKernel` 经 `KernelLane` 驱动，入参可以是 v1 七列 tape，也可以是带 `last_qty`、`phase` 的 v2 tape。`phase` 从集合竞价切回连续竞价时，`KernelLane` 调用 `uncross` 并回写竞价成交。Level-2 数据通过 `DepthSnapshot`（每侧最多五档）进入 `DepthFeed`，`Center` 可把它接到 `KernelLane` 或 `PaperVenue::set_levels`；没有 L2 数据时仍走一档行情。

## 运维控制台

`ops/status.hpp`、`ops/command.hpp`、`ops/control.hpp`、`ops/http.hpp`、`ops/host.hpp`、`ops/auth.hpp`、`ops/gateway.hpp` 与 `ops/series.hpp` 构成 desk 之上的控制面。封存状态板、按序号应答的操作员环，以及暂停/熔断/风控阻断/停止/重载标志的唯一写入者，让策略、手工单与网页看到同一状态。

`order/flowgate.hpp` 按账户与市场维护滚动一秒的下单、撤单与名义金额窗口；`order/precheck.hpp` 按固定顺序检查熔断、开平黑名单、分类上限、账户与市场流量、带预热笔数的撤单率、撤单金额比与自成交，返回首个失败项。规则接在手工单 `Rms` 之后，零分配，上限为 0 即关闭。`ops/group_risk.hpp` 汇总各组的总额、净额与单账户上限；`time/replay_pace.hpp` 用整数速度区段把行情时间映射为墙钟。

一个 hub 服务多个角色的浏览器会话。账号存于 `run/users.conf`，为 PBKDF2-HMAC-SHA256（210000 轮、每人加盐），登录发放 64 个十六进制字符的 token（8 小时 TTL），同时写入 HttpOnly Cookie 与响应体，之后以 `Authorization: Bearer` 回传。浏览器只在内存中保存 token，刷新后依赖 HttpOnly Cookie；种子管理员首次登录必须改密。除 `health` 与 `login` 外，每个 `/api/*` 都先检查权限位；交易路径不查这些位，权限门只在 HTTP。

| 角色 | 权限 |
| --- | --- |
| `viewer` | 行情、风控查看、运维查看 |
| `trader` | viewer + 手工单、篮子、算法 |
| `risk` | viewer + 控制动作、审计、清算与告警 |
| `ops` | viewer + 网关启停、审计 |
| `admin` | 全部，含账号管理 |

`run/gateways.conf` 声明 `gateway = <id> <md|td> <adapter> <acct> <auto 0|1> [test|live]`；hub 维护 `stopped`/`starting`/`running`/`failed` 四种状态，网页通过带审计的命令通道启停网关，`auto=1` 表示随 hub 启动。`run/accounts.conf` 把资金绑定到模式与网关：`account = <id> <display> <class> <ccy> <cash> <test|live>`，现金单位为 1e-6。`run/instruments.conf` 描述 `instrument = <name> <class> <ccy> <tick> <mult> <margin_ppm> <fee_ppm>`，可选 `min_fee`、`stamp_ppm`、`short`、`gw`、`close_fee_ppm`、`close_today_fee_ppm`、`fx_ppm` 与 `lot`/`min_qty`/`max_qty`/`tickb`。`short=1` 才允许开空，否则净卖出不得超过 `long - short`。会话登录时选择 **test** 或 **live** 并保持不变，所有对象按模式过滤，跨模式请求返回 `409`。

`ops/alarm.hpp` 按类别（`reject`、`risk`、`stale`、`jump`、`link`、`gateway`、`order`、`clearing`）记录 `info`/`warn`/`critical`。被拒手工单把原因回传页面并产生告警。行情跳变或过期达到阈值的三分之二时告警；达到完整阈值时，hub 撤掉该合约在所有网关上的委托、写审计并产生严重告警，交易网关继续运行；回放模式豁免。

`clear/clearing.hpp` 按多空两侧分别维护 FIFO 批次（含成交价、结算价与今昨标记），平仓按最早反向批次、昨仓优先，结算时将全部持仓转为昨仓。费用含每笔最低、平仓与平今费率及卖方印花税；估值给出已实现、结算后已实现、浮动与结算后浮动。现金是含入金、出金、分红、费用、融资利息与申赎的流水账，盈亏剔除出入金与申赎流水。公司行为（现金分红、送股、拆并股）按 `(name, event_id)` 幂等，份额、净值与回撤共用同一组数字。每次结算追加一条保留 32 天的日记录，`clr_period` 汇总当日、7 日、30 日与年初至今，快照经 seqlock 发布；`?run=1` 写 CSV，`?settle=1` 按结算价估值并关账。`clear/statement.hpp` 导入托管方对账单并做两方或三方对账；`clear/report.hpp` 把净值环折成日、周、月、年报表。`clear/fx.hpp` 新增三层汇率梯子与按绝对值从大到小的未结盈亏结汇；`clear/eval.hpp` 按产品、策略、交易员、对手、账号、标的与方向归并估值行；`clear/follow.hpp` 用数量、权重、指定价或成交回放目标，以及固定、多头市值、多空总市值或基金份额规模，对目标组合与实盘账本估值；`clear/fund.hpp` 计算产品单位净值、A/B 类净值与申赎修正、托管锚定、日期补齐、高点回撤、托管费差、两融利息与年度结转；`clear/pipeline.hpp` 编排导入、清算、估值、核对、报表五步，带上游补齐、失败阻塞与下游失效；`clear/verify.hpp` 与券商、托管核对持仓、交易费用与单位净值；`study/ah.hpp` 计算分红调整后的 A/H 溢价并带双边交易日闸门。`ops/health.hpp` 采样 CPU、内存、负载、线程、文件描述符、磁盘、网络、运行时长与心跳年龄，80% 告警、100% 升级。

手工单与策略共用 `Rms`、`Oms`、`Pms` 与 `IdMint`：直接单每次发一笔，篮子每个节拍只发目标与净持仓之差，算法单按时间跨度均分。手工与网页篮子单次最多 8 条腿；程序化 `BasketBook` 单账本最多 2048 条腿，更大的批次走调用方 `Parcel` 环。熔断停止策略母单、撤掉手工在途单，并保持到恢复。

库调用方可用 `order/algo.hpp` 做 TWAP、成交量曲线 VWAP 或不定时直通，含挂单/吃价切换、重挂间隔、参与率与单笔上限、封板一次触及与涨跌停停止；`basket_child` 提供单腿控制；`order/auction.hpp` 处理集合竞价；`book/session_frame.hpp` 把场所展开为集合竞价、连续竞价、休市与收盘竞价的日内阶梯，`ops/session_gate.hpp` 给出盘前时段闸门；`book/sessions.hpp` 回答会话时钟问题；`ops/instruments.hpp` 提供交易参数与分档 tick。这些都只返回子单决策，记账与路由仍由调用方完成。

HTTP 服务使用单 `poll` 线程，每个连接处理一个请求，请求上限为 8 KB；启动时把 `index.html` 读入内存并固定，同目录 `/assets/` 下的样式表与模块脚本按请求读取。页面包含登录页、常驻总览条和十五个页签：行情、跨市、策略、研究、回测、数据、交易、品种交易、算法、组合、两融、风控、运维、清算、账号。每个页签只在具备对应权限时出现；品种交易、算法与组合页需要交易权限，两融页需要风控查看权限。总览每两秒轮询一次。

| 方法 | 路径 | 权限 | 用途 |
| --- | --- | --- | --- |
| GET | `/api/health` | 无 | 存活探针 |
| POST | `/api/login` | 无 | `{"user","password","mode"}` 返回角色、权限、模式与 token |
| GET | `/api/status` | 行情 | 封存快照：状态、链路、计数、风控、主机、持仓与委托 |
| GET | `/api/system` | 行情 | 总览条计数 |
| GET | `/api/instruments` | 行情 | 分类、币种、tick、乘数、费率、做空标志与交易参数 |
| GET | `/api/accounts` | 行情 | 当前模式的资金账户及其网关 |
| GET | `/api/gateways` | 运维查看 | 网关状态、备注、账户与自启动 |
| POST | `/api/gateway` | 网关 | `{"action":"start\|stop\|restart","id":...}`，仅同模式。`restart` 是停再起：适配器自己的 conf 只在新建会话时读取，改过配置的网关必须重连才会用上新配置 |
| POST | `/api/site` | 网关 | `{"action":"start\|stop\|restart","id":<site>}`，对 `monitor.conf` 里该子系统绑定的全部进程整体执行：启动与重启按 `order` 正序、停止按反序，返回每个进程的 `ok`/`failed`/`unmanaged`（不由本机托管） |
| POST | `/api/order` | 交易 | `{"name","side","qty","px","acct","off"}`，`px` 为 0 取对手价，`off` 取 0–3 表示开仓、平仓、平今、平昨 |
| POST | `/api/basket` | 交易 | `{"legs":[{"name","target"}],"acct"}` |
| POST | `/api/algo` | 交易 | `{"action":"create\|pause\|resume\|cancel\|update","id","name","side","qty","horizon_ms","slice_ms","t0"}` |
| POST | `/api/control` | 风控控制 | `pause`、`resume`、`halt`、`resume_risk`、`reload`、`cancel_all`、`stop` |
| GET | `/api/clearing` | 清算 | 按账户报表；`?run=1` 写 CSV，`?settle=1` 关账 |
| GET | `/api/clearing/pipeline` | 清算 | 日终步骤状态与持仓核对汇总；`?run=1` 执行整轮 |
| GET | `/api/ah` | 行情 | 读取 `run/ah.conf` 的分红调整 A/H 配对、平均溢价与逐对变化 |
| GET | `/api/clearing/history` | 清算 | 每账户最多 32 条已结算日记录 |
| GET | `/api/clearing/period` | 清算 | 当日、7 日、30 日与年初至今盈亏 |
| GET | `/api/ledger` | 风控 | 柜台完整资金与持仓快照；`?tier=`、`?acct=`、`?name=`、`?direction=` |
| POST | `/api/clearing/cash` | 清算 | 入金或出金 |
| POST | `/api/clearing/corp` | 清算 | 幂等公司行为 |
| POST | `/api/clearing/reconcile` | 清算 | 三方对账 |
| GET | `/api/host/health` | 风控查看 | 主机采样、限额、级别与触发位 |
| GET | `/api/alarms?since=N` | 风控查看 | 增量告警与下一游标 |
| GET | `/api/events?since=N` | 运维查看 | 增量审计与下一游标 |
| GET | `/api/series` | 行情 | OHLC 与最新行情 |
| GET | `/api/ticks` | 行情 | 实时环中的最近逐笔 |
| GET | `/api/history` | 行情 | 从 tape 文件读回逐笔 |
| GET | `/api/tape/meta` | 行情 | 块式 tape 文件头 |
| GET | `/api/tape/rows` | 行情 | 指定版本并按列投影 |
| GET | `/api/tape/describe` | 行情 | 逐列统计 |
| GET | `/api/strategies` | 行情 | 当前模式的策略行 |
| POST | `/api/strategy` | 交易 | `add`、`remove`、`start`、`stop`、`pause`、`resume` |
| GET | `/api/research` | 行情 | 最近一次研究结果 |
| POST | `/api/research` | 运维查看 | 入队研究，返回 `202` |
| POST | `/api/research/apply` | 网关 | 用最优行写 `research.conf` |
| GET | `/api/backtest` | 行情 | 最近一次回测指标与曲线 |
| POST | `/api/backtest` | 运维查看 | 入队回放，返回 `202` |
| GET | `/api/users` | 用户 | 账号、角色与启用状态 |
| POST | `/api/user` | 用户 | `add`、`remove`、`role`、`password`、`enable`、`disable` |

完整字段见 `doc/web-api_CN.md`。`strategies.conf` 使用 `strategy = <id> <acct> <instrument> <kind> <window> <sign> <threshold_ppm> <qty> <cooldown_ms> [test|live] [b=<instrument> ratio=<ppm>]`；`kind` 1–8 为因子类策略，9 为配对价差，其中 `instrument` 是 A 腿，`b=` 与 `ratio=` 指定 B 腿；`window` 取 2–256。网页增删只改当前进程，不回写文件。`run/ops.conf` 含端口、文档根、手工限额、日亏损、回撤、拒单率、过期阈值、行情安全阶梯与 `pre_*` 规则；`reload` 重新读取。`run/` 下还有一组参考数据文件，原先都在数据库里：`products.conf`（产品簿）、`traders.conf`（交易员名册）、`rates.conf`（汇率，ppm 计价、反向取倒数）、`indicators.conf`（指标字典，把风控代码翻成可读名）、`roles.conf`（角色与权限，权限用名字写，可按需增补窄角色）、`blacklist.conf`（开平黑名单，改完立即下发盘前闸门）与 `app-versions.conf`（应用升级记录，按序号幂等）。它们都由运维页的「参考数据」面板统一编辑，改完即写回文件并生效。`run/risk-acct.conf` 按账户收紧或放宽盘前规则，一行一套且是完整集合（未写的键即关闭，不继承全局），页面上改完立即下发到闸门、无需重启；没有行的账户沿用 `ops.conf` 的全局规则。返回码：0 接受、1 格式错误、2 被阻断、3 被拒、4 环满、5 未知命令。

纸面回放，并在 tape 结束后保持页面打开：

```bash
cd pitlane-trading
../build/pitlane_trading --backtest --tape run/tape.csv --web 8080 conf/paper.conf
TOKEN=$(curl -s -X POST -d '{"user":"admin","password":"pitlane","mode":"test"}' http://127.0.0.1:8080/api/login |
        sed -n 's/.*"token":"\([0-9a-f]*\)".*/\1/p')
curl -s -H "Authorization: Bearer $TOKEN" http://127.0.0.1:8080/api/status
curl -s -H "Authorization: Bearer $TOKEN" -X POST -d '{"name":1,"side":1,"qty":2,"acct":"sim-test"}' http://127.0.0.1:8080/api/order
```

首次启动会创建 `run/users.conf`（`admin` / `pitlane`），首次登录强制修改密码；对外暴露前请修改。控制台默认只绑回环；需要从其他主机访问时加 `--web-bind 0.0.0.0` 或在 `run/ops.conf` 设置 `bind`，并把网络视为可信：除非反向代理补 TLS，会话走明文 HTTP。

## 构建和安装

需要 CMake 3.16 或更高版本，以及支持 C++17 的编译器。在仓库根目录执行：

```bash
cmake -S . -B build
cmake --build build
cd build && ctest --output-on-failure
```

共享或虚拟化主机请在配置时加 `-DPITLANE_RELAX_LATENCY=ON` 再跑 `ctest`；默认的严格构建会执行行情到委托的上限，需要 [doc/HOST_TUNING_CN.md](doc/HOST_TUNING_CN.md) 中的静默主机配置。需要地址错误与未定义行为检测时，用 `-DPITLANE_SANITIZE=ON` 另建一个构建目录。安装用 `cmake --install build --prefix /opt/pitlane`。

`ctest` 还会跑 `perf` 与 `perf_shared`：先丢弃一段预热，再记录最小、中位数、99 分位和 999 分位周期数；名次保持顺序、更长的空转抬高中位数，且中位数低于宽上限才通过。同一次还会测量环、委托检查、纸面撮合，以及纸面中心的行情、订单簿、策略与撮合各段；`trading_bench` 在不链接券商库的情况下重复这组测量。

同一次测试还会用三个进程在同一块共享映射上测量从行情到委托的延迟：行情进程发布行情，引擎更新订单簿并询问策略，风控与委托单执行，报单进程在委托可见时取周期戳。样本取自行情戳到报单戳，回报不计入，周期用测量段之外的比例换算。测试现在会先丢弃 50,000 个预热样本，再跑五个测量批次。这样 `powersave` 调频和环的工作集会进入稳定状态；没有这段预热时，p99 会把升频过渡算进去，读数约为 1.6 微秒。在下表这次五批稳态运行中，每一批的 p99 都处于 395–405 纳秒之间，主体 p999 处于 459–543 纳秒之间。中位批次为 p50 286 纳秒、p99 399 纳秒、主体 p999 500 纳秒，另有 2–4 个远高于主体的样本单独计数；严格构建的 2 微秒上限现在有很大余量。五次重跑（共 25 批）的中位数为 p50 296 纳秒、p99 405 纳秒、主体 p999 504 纳秒（范围 436–3746 纳秒）；p99 处于 390–1346 纳秒之间，其中一次运行受主机负载影响，p50 为 940 纳秒。表中的 p99/p999 是主体口径：高于 max(2000 纳秒, 8×p50) 的样本被单独移入最后一列，原始 p999 列则保留它们。每批只有 2000 个样本，原始 p999 基本等于第二高的样本，因此一次主机抢占就能把它推到约 12 微秒。调频稳定后 p50 约为 300 纳秒；此前的 275 纳秒出现在短时睿频阶段，此时 p99 尾部明显更宽。该容器与构建、代理进程共享主机，使用 `powersave` 调频且未隔离核，因此 p999 尾部会随运行批次波动。下表列出全部五批及其中位数。严格构建对 p99 与 p999 都执行 2 微秒上限，适用于按 [doc/HOST_TUNING_CN.md](doc/HOST_TUNING_CN.md) 配置好的主机；共享或虚拟化主机可加 `-DPITLANE_RELAX_LATENCY=ON` 配置，CI 即如此。检测构建同样使用更宽的上限。

| 批次 | p50 纳秒 | p99 纳秒 | p999 纳秒 | 原始 p999 纳秒 | 单独计数 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 285 | 395 | 543 | 6293 | 3 |
| 2 | 290 | 405 | 500 | 1281 | 2 |
| 3 | 293 | 399 | 460 | 12833 | 4 |
| 4 | 284 | 405 | 505 | 545 | 2 |
| 5 | 286 | 395 | 459 | 2592 | 3 |
| 中位数 | 286 | 399 | 500 | 2592 |  |

```mermaid
xychart-beta
    title "行情到委托，纳秒"
    x-axis [p50, p99, p999]
    y-axis "纳秒" 0 --> 2000
    bar [286, 399, 500]
    line [2000, 2000, 2000]
```

同一次运行中，纸面中心的中位数为 hop_md 80 周期、hop_book 96、hop_strat 256、hop_match 448、hop_tick 896。

测试环境：Docker 容器，Intel Xeon E5-2667 v2 @ 3.30 GHz（两路、每路 8 核、32 线程、两个 NUMA 节点），三个进程钉在 0、2、4 号核，每批 2000 个样本。容器未隔离核、未预留大页，`RLIMIT_MEMLOCK` 为 64 KiB，调频为 `powersave`；短时睿频约 3.6–3.7 GHz，持续运行后回落到全核睿频附近。按主机清单配置可收紧尾部。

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

每个环只能有一个写入进程，读者各自保存读取位置。写好魔数的映射不要再次初始化。纸面撮合的合约编号必须小于 256。信号最多 128 个订阅、队列 256 条，写满后新信号被拒绝。`MboFeed` 默认 8 个 `(venue, name)` 槽，最多 64 个；更大范围的多品种接入按品种拆进程或扩槽。仓库包含 CTP/FIX/MAC/期权适配层，但不含内核旁路、交易所托管网络和真实低延迟柜台会话。

## 许可证

MIT。见仓库根目录 `LICENSE`。
