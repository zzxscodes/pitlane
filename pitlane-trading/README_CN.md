# pitlane-trading

基于 pitlane 内核的自包含模拟/实盘交易控制台：MD → 策略 → 真实 IOC → TD 接受，并具备本地/闸门/往返 T2T。

它是 pitlane 代码树中可运行的程序，同时也是一个独立的 CMake 项目。它既可以作为 pitlane 的子目录构建，也可以独立地针对 pitlane 源码树或上游仓库构建。

## 控制台

每个面板读取的都是 C++ 调用所用的同一批环形缓冲、订单簿和策略槽位；手工委托与策略委托共享同一条 `Rms` → `Oms` → `Pms` 链路。控制台采用多系统外壳：没有全局系统下拉选择器，头部系统胶囊只显示各系统状态并可聚焦，“系统”页是统一运维墙，其余每个页签只展示一份统一视图：跨系统数据合并、交易操作按账户/柜台/产品自动路由、参考表/监控/风控限额统一同步；运维页可在运行中热添加/更新网关对或添加/变更角色进程，无需重启宿主。以下为单机实盘运行的关键页面截图（系统总览、运维、交易、研究）：

| 系统总览 | 运维 |
| --- | --- |
| ![系统总览页](../doc/images/console-systems-zh.jpg) | ![运维页](../doc/images/console-ops-zh.jpg) |
| ![交易页](../doc/images/console-trade-20261226-zh.jpg) | ![研究页](../doc/images/console-research-20261226-zh.jpg) |

## 统一策略表现与图表

策略页顶部集中展示当前部署模式下所有运行中策略的表现，不再只是单腿/配对表格：

- 数据口径：本机运行的策略来自 `StrategyRegistry`（含 `strategies.conf` 与页面新增实例），独立策略进程（`--role strat`）每约 250ms 发布到共享块 `seat_perf`，已接入的其他系统由统一控制台分别请求本机与各系统的 `/api/strategies`、`/api/strategy/series` 后按 `<sys>:` 前缀合并。单腿策略的已实现/未实现盈亏来自该实例自己的成交账本（平均成本、最新中间价盯市），同一账户同一合约多策略时仍按实例归属；配对策略保留配对引擎的回合统计与已实现盈亏。
- 图表：顶部 KPI 汇总策略数、运行数、总盈亏（元）、累计成交量与拒单；指标选择器可切换盈亏/持仓/因子/累计下单/累计成交/拒单，对比模式可在“原始值”与“归一化”间切换（归一化按各策略自身首点与最大波动缩放，纵轴为百分比，避免大额策略把小额曲线压平）；左侧多折线图对比全部策略，图例按钮点选策略、勾选框可单独隐藏/显示某策略，右侧显示选中策略的已实现、未实现与总盈亏曲线；单腿与配对表格每行增加部署来源、盈亏（元）、成交与走势线（sparkline）。
- 盈亏口径：接口保留定点原始值；前端按合约乘数折算为元（原始价差 × 数量 × `mult` / 1e4），并在选中策略 KPI 与表格盈亏单元格显示按累计成交额计算的收益率 ppm。
- 席位按钮：`run/apps.conf` 由 app-host 拉起的策略进程（`params=PITLANE_APP_NAME=...`）或 supervisor 的 `stratN` 角色会带上 `app` 字段，策略页操作列可直接启动/停止对应策略进程；也可在运维页的进程清单中启停。停止/启动后的轨迹按 `started_us` 自动开始新一段采样。
- 接口：`GET /api/strategy/series?id=&limit=` 返回每个策略的 `[ts_us,pnl,realized,unrealized,position,factor,orders,fill_qty,rejects]` 采样点，交易线程约每 500ms 写入一次固定 512 点环（本次进程内有效）；`GET /api/strategies` 增加 `origin`、`seat`、`fills`、`fill_qty`、`turnover`、`fees`、`wins`、`rounds`、`pnl`、`app` 字段。详细字段见 `doc/web-api_CN.md`。
- 多进程示例：`--mp` 或手工 `--role engine/md/td/strat` 时设置 `strategy = remote` 与 `strategy_seats = N`；若用 `run/apps.conf` 管理各席位，可分别指定 `--role strat --seat S --name N --acct A --qty Q`，并在 `work_dir/research.conf` 中放共享因子参数。单进程 paper 的 `strategies.conf` 与多进程席位可以同时出现在同一策略页。

## 交易、算法、组合与品种交易（含两融）面板

交易页包含直接 IOC 委托、可点击的十档盘口、单标的行情查询（最新价、昨收、涨跌与行情延迟）、当前持仓工作集、带单笔撤单的成交进度流水、全部撤单，以及下单确认框。确认框在行情超过 3 秒未更新，或委托价接近涨跌停时给出提示。委托价高于涨停价或低于跌停价时，控制台在发出前直接拦住。风控页与两融品类还提供按标的融券台账，柜台尚未接入约券接口时仍可在控制台使用。查询框会搜索柜台合约目录（`GET /api/instruments/search`），因此输入 `au`、`ag 2612` 或合约名称即可列出候选合约及其交易所、产品类别、tick 和乘数。选定一只合约后，页面才通过 `GET /api/quotes?name=N` 获取并展示该标的行情。CTP 交易网关在账本核对完成后用 `ReqQryInstrument` 拉取一次该目录，并与引擎进程共享；XTP Pro 的 `TraderApi` 不提供合约目录查询，使用 `adapter = xtp` 时搜索保持在已配置的代码。尚未订阅的候选项仍可选择：选中后会调用 `POST /api/instruments/subscribe`，行情进程分配下一个名称、完成订阅并发布该席位；随后控制台即可显示其行情与深度。订阅容量受行情源 1024 个名称的表限制，由上游决定使用多少。模拟模式没有柜台，因此搜索会回退到配置中的名称。算法页包含目标持仓篮子，以及一个 TWAP/VWAP 委托和两个执行委托。VWAP 委托接受一条紧凑的正成交量曲线（最多 `algo_curve` 段，默认 32，上限 64）和一个稀疏阈值；服务端在开盘时一次性展开累计排程，因此每次切分都是一次点查，而不是逐次切分相除。每分钟数量低于一手五分之一的父单会被合并进少数几个更宽的时间窗，而不是拆成大量碎片。手工执行容量是 `run/ops.conf` 中的启动期软容量（`basket_legs` 默认 32/上限 64、`basket_slots` 8/16、`algo_slots` 16/32、`algo_curve` 32/64、`cond_slots` 64/128、`chase_slots` 32/64、`netting_rows` 64/128），会钳制到编译期定长数组，热路径不分配内存；`/api/system` 会回报当前 `caps` 与 `manual` 活动数。组合页包含配对委托、组合包和文件导入：

- **篮子净额** 使用 `order/netting.hpp` 折叠其下方的行。范围可以是账户与柜台、单账户跨柜台，或同一名称跨账户；净额向下取整到手数，余数保留在回报中而不会发送到交易场所。预览显示毛额、净额、对冲数量和手数余量；发送时每条净额腿提交一笔 IOC。
- **解锁持仓** 取单一名称上的可卖多头和可平空头，并用 `order/unlock.hpp` 将其配对至较小的一侧。一键发送数量相同的一笔卖出和一笔买回；对剩余数量重复操作即可完成释放。单笔上限（clip）会限制每条腿，手数余量会被回报。
- **配对委托** 在一次操作中先发送腿 A 再发送腿 B。`fx_ppm` 仅在价差预览中把腿 B 换算为腿 A 的币种；CTP 期货以单一币种结算，因此不会对发往柜台的委托价格做换算。
- **文件委托** 读取 CSV、TSV 或 JSON 文件或粘贴的文本，并在发送前预览解析结果。每行包含名称、方向、数量和价格；价格以元为单位，发出时会换算为 `px`，JSON 中的 `px_1e6` 按原值使用，表头行会被跳过。发送时通过 `POST /api/order` 为每行提交一笔直接 IOC，并统计闸门接受的行数。
- **产品工作区** 是一个带类别选择器（期货、股票、港股、期权、ETF、债券、美股、两融）的标签页。先按类别搜索并选定一只合约，再获取该标的行情，同时按类别过滤持仓和委托，复用直接委托与风控闸门，并在盘口旁绘制深度图。
- **两融** 是品种交易页类别选择器中的一种品类（不再占用独立页签），读取各账户的信用条款，并通过 `POST /api/order` 提交证券信用业务轴（biz 1–6）。

端点包括 `POST /api/netting`、`POST /api/unlock`、`POST /api/pair/order`，以及用于文件行的 `POST /api/order`；除非某行自带账户，否则都使用会话账户。环境切换已由登录模式（`paper` 或 `live`）决定。目标篮子每个周期都会重新发出未成交的缺口，因此不需要单独的回补计数器。融券额度查询是券商权益类 API，CTP 没有对应接口；两融品类改为显示 `credit.conf` 中的条款。风控页的“两融额度（手工录入）”写入 `credit.conf`，用于两融品类展示及前端提交前额度提示；本地 RMS 只执行通用风控与柜台校验，不把融资/融券额度、担保比例作为后端拦截条件，实际资格与额度以柜台为准。

## 数据治理、清算任务与策略跟随面板

数据页提供行情/成交/委托质量检查（`GET /api/data/quality?kind=quote|trade|order`，可用 `session=` 去掉会场时段外的逐笔）、清洗导出（`POST /api/data/clean`）、分钟线（`GET /api/data/minbar`，同样支持会场时段）、收盘后分钟完整度（`GET /api/data/complete`）、日频相对参照打分（`GET /api/data/score`，字段相对误差均方根，阈值 10000 ppm，不少于 5% 的品种超阈值则记为低质量）、多源融合（`GET /api/data/fuse`，行情/成交按相对参照的最低分选取，委托按行数）、文件检查（`GET /api/data/checks`，读取 `run/data_checks.conf`）以及数据目录与血缘（`GET /api/data/catalog?dir=run/data&max_age_sec=86400`，按扩展名/文件头识别 CSV、行情/逐笔 tape、块式 `.plt`、`.mbo`、Parquet 与配置，校验字段结构、行数、大小、年龄与新鲜度；命令行 `--data-catalog DIR` 输出同一份清单）。样例文件位于 `run/data/`。核心实现位于 `ops/data_quality.hpp`、`ops/data_fuse.hpp` 与 `ops/data_catalog.hpp`。

清算页包含清算任务、终表、结算明细/托管对账、ETF 申赎展开与账户日费用拆分：`GET/POST /api/clearing/task` 管理日终/实时子任务（五步 `import/clear/eval/verify/report` 状态机、步骤位与日期/交易员/产品/策略/账号/标的过滤、失败掩码、取消与固定 16 槽淘汰）；`GET /api/clearing/report` 由已结算日序列生成终表（净值变化、YTD、当日结算/收盘盈亏、累计盈亏、累计净值、当前/历史最大回撤、产品规模、距预警/止损线，可导出 CSV）；`POST /api/clearing/statement` 解析多券商结算明细与托管估值，含 A/B 类份额与单位净值；`POST /api/clearing/etf` 按申赎清单展开（`cash_sub` 0 禁止 / 1 允许 / 2 必须 / 3 退补，T 日预估现金、次日现金差额、同市场缺口记为 T 日现金替代与 T+2 补券、跨市场按成分市价加减溢价/折价、过户费为交付数量的 250 ppm）；`POST /api/clearing/fee-split` 把账户日总费用按成交额、否则按数量拆到品种。核心实现位于 `clear/task.hpp`、`clear/report_pack.hpp`、`clear/statement_detail.hpp`、`clear/etf_pr.hpp` 与 `clear/fee_split.hpp`。

“跟随”页读取 `run/following.conf`（`mode` 为 `quantity/weight/assigned/trade_record`，`scale` 为 `fixed/long_mv/gross_mv/fund_share`，`mark_mode` 为 `close/open/preclose/twap/vwap`，`source` 为 `conf` 或 `book`，并可配置持仓、目标、成交、标记价、分钟线及模型/实盘净值点），通过 `GET/POST /api/following` 展示交易记录明细盈亏（加权均价、买入/卖出/持有/成本/无成交浮动、本币与基准币、收益率 ppm）以及模型与实盘净值合并报告（按日对齐、日差/累计差、月度收益、跟踪误差、当前/实时回撤、胜率、导出 CSV）。TWAP 为最近 `nmin` 根收盘均价，VWAP 为成交额除以成交量。`source=book` 时用清算持仓覆盖，并按多头或总市值计算规模。核心实现位于 `clear/follow_report.hpp`。

## 目录结构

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

控制台页面位于程序旁的 `client/index.html`，样式表位于 `client/assets/app.css`，ES 模块脚本位于 `client/assets/js/main.js`。构建时会记录 `client` 路径，程序在运行时还会探测 `client`、`../pitlane-trading/client`、`../client` 和 `web`，因此只有在页面被移动到其他位置时才需要 `--web-root`。内置 HTTP 服务器会从该目录提供 `/assets/...`，并同时提供内存中的 `index.html`。

Account、各引擎和 `WireLog` 都是 pitlane 框架类型。`Account` 与交易场所无关，只包含合约和运行时路径。`adapters/` 存放各交易场所的网关；每个子目录都继承该库，与一个柜台通信，并拥有自己的配置。`adapters/md_types.hpp`、`adapters/book_view.hpp`、`adapters/md_fanout.hpp` 定义与柜台无关的 `RawFrame`、`DepthSnap`、`PrintEvent`、十档 `DepthBook`/`BookSet` 与 `Fanout`；`adapters/gateway.hpp` 声明 `LiveMd`/`LiveTd` 契约，以及可选的采集回调钩子（`collector_capable`、`set_collector`、`set_raw_fn`）。内置实现有两套：`adapters/ctp/`（系统配置 `adapter = ctp`，CTP 键 broker、investor、password、app id、auth code、fronts 从同目录 `conf/adapters/ctp.conf` 加载）与 `adapters/xtp/`（系统配置 `adapter = xtp`，XTP 键 fund_account、password、auth_key、td_ip/td_port、md_ip/md_port、sh_account/sz_account、client_id 从 `conf/adapters/xtp.conf` 加载，行情配置文件缺省取同目录的 `xtp_quote.ini`）。XTP 适配器面向 A 股现货：`6xxxxx` 走 `XTP_MKT_SH_A`，`0xxxxx`/`3xxxxx` 走 `XTP_MKT_SZ_A`，`business_type = XTP_BUSINESS_TYPE_CASH`、`position_effect = XTP_POSITION_EFFECT_INIT`，委托价单位为元、数量单位为股；`OnDepthMarketData` 的十档盘口进入中性 `DepthSnap` 十档，原始采集帧保留前五档；`QueryAsset`/`QueryPosition` 映射到 `LedgerAsset`/`LedgerPosition`；`QueryOrders`/`QueryTrades` 用于重启对账。`paper` 与 `tape` 是宿主侧虚拟适配器（`adapter_virtual`），无需柜台会话或适配器配置。

接入另一个柜台或品种时，在 `adapters/<name>/` 下实现 `LiveMd`/`LiveTd`，在自己的 `config.hpp` 中解析私有键，并在 `adapters/registry.cpp` 中登记名称与工厂（`adapter_registered`、`adapter_names`）；宿主只读取 `adapter` 和 `adapter_conf`，从不解析适配器私有键。未编译进来的适配器会在启动时连同可用列表一起被拒绝，不会静默回退到 CTP；live 配置必须显式指定适配器（只有 `mode = paper` 在缺省时解析为宿主侧 `paper`）。`adapter_conf = FILE` 会覆盖默认的 `<conf dir>/adapters/<name>.conf`。`mode = paper` 运行交易中心（`Center` + `TapeMd` + `PaperVenue`），不使用经纪商。`mode = live` 使用同一 desk 和选定的网关。进度写入 `run/wire.log`。

```bash
../build/pitlane_trading conf/paper.conf
```

`pitlane_trading_bench` 在无经纪商库的情况下对该模拟交易中心计时。它还会检查 scale、lap 和 histogram 辅助函数，并对环形缓冲、订单闸门和模拟交易场所内的一次调用计时。仅在启用测试且 `-DPITLANE_ENABLE_PERF=ON` 时会构建并作为 `trading_bench` 运行；默认构建不编译延迟探针，也不包含性能测试目标。

```bash
cmake --build build -j --target pitlane_trading_bench
./build/pitlane_trading_bench
```

## 构建

CTP 的 `_se` 头文件和 Linux 共享库位于 `third_party/ctp`（包版本 `v6.7.13_20260225`）。将 `PITLANE_TRADING_CTP_API_ROOT` 指向另一个已解包的 `_se` 包即可覆盖；设置 `PITLANE_TRADING_CTP=OFF` 可关闭 CTP 网关构建。XTP Pro 的头文件和 CentOS 共享库位于 `third_party/xtp`（行情 `1.3.2-r.1`、交易 `1.3.0-r.1`），由 `PITLANE_TRADING_XTP`（默认 ON）控制，`PITLANE_TRADING_XTP_API_ROOT` 可覆盖根目录；未找到 SDK 时以警告降级为不编译 XTP 网关。两套网关默认同时编译，构建后对应 `.so` 会复制到 `pitlane_trading` 同目录并以 `$ORIGIN` 解析。
在 pitlane 根目录下：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j --target pitlane_trading
```

也可以将其作为独立项目构建。若存在 `../include/pitlane/pitlane.hpp`，会自动使用同级的 pitlane 源码树；否则传入 `-DPITLANE_SOURCE_DIR=/path/to/pitlane`，或让 CMake 拉取 `https://github.com/zzxscodes/pitlane`（`-DPITLANE_FETCH_TAG=<branch|tag>`）：

```bash
cmake -S pitlane-trading -B build-trading
cmake --build build-trading -j
```

独立配置只构建库：其测试、共享库和 C ABI 均关闭。使用 `-DPITLANE_TRADING_BUILD_TESTS=ON` 打开控制台自身的检查，并运行 `ctest --test-dir build-trading`。热路径延迟探针和性能测试默认关闭；加 `-DPITLANE_ENABLE_PERF=ON` 才会编译 `PITLANE_LATENCY_PROBES`，启用 `perf`/`perf_shared`/`trading_bench`，并注册多进程拓扑 T2T 测试 `trading_t2t_mp`（`tests/t2t_mp_check.cpp`）。

## 运行

```bash
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # 填 password
cp -n conf/adapters/xtp.conf.example conf/adapters/xtp.conf   # 股票柜台：填 password、auth_key、股东账户
# 在 conf/live.conf 中设置 adapter = xtp、instruments = 600000,000001
# 行情配置模板 conf/adapters/xtp_quote.ini 已随仓库提供，缺省从适配器 conf 同目录读取

../build/pitlane_trading --full conf/live.conf
```

可选：`PITLANE_CTP_PASSWORD` / `PITLANE_CTP_INVESTOR`（或 `SIMNOW_*` 别名）覆盖 CTP 配置；`PITLANE_XTP_PASSWORD` / `PITLANE_XTP_FUND_ACCOUNT` / `PITLANE_XTP_AUTH_KEY` 覆盖 XTP 配置；`PITLANE_WORK_DIR` 覆盖 `work_dir`。

运行时文件只写入 `./run`（或配置中的 `work_dir`）。

## 多进程实盘宿主

`--mp` 在一个 desk 上运行角色拆分，而不是由单个进程运行所有路径：

```
md              selected live adapter (CTP/XTP) market data -> desk quotes, shared market board
signal          desk quotes -> factor bars -> desk signals      (optional)
strat           desk quotes/signals -> strategy -> desk intents  (optional, one per seat)
engine          desk intents -> risk/OMS/PMS/RMS -> desk orders; web console
td              desk orders -> selected live adapter (CTP/XTP) trader -> desk reports and ledger
app-host        run/apps.conf 中 exec= 行；托管应用的启停与重启
collector-host  gateways.conf 中 collector 行的子进程（可选）
```

策略是一等进程边界。账户配置中设置 `strategy = remote` 后，引擎不再根据自身信号开父单，而是消费每个席位的 `seat_intents` 通道；每个意图——无论来自 C++ `strat` 角色还是通过 C ABI 的 Python 进程——在到达 `orders` 之前仍会经过与手工委托相同的盘前风控和 OMS。`strategy_seats = N`（取值 1..64，且不超过 `[desk] strategy_seats`）会在引擎宿主上运行 N 个策略进程：每个席位只写自己的意图通道，因此席位之间不会争用；行情和执行回报只在广播的 `quote_lites` / `strat_reports` 镜像上发布一次，每个席位用自己的游标读取。因此缓慢或失效的席位不会阻塞引擎或其他席位。使用默认的 `strategy = local` 时，引擎保留其原有的进程内因子策略。

监管进程会一次性格式化 desk 和共享块，按角色各 fork 一个进程并传入 `--role md|engine|td|signal|app-host|strat`（当 `gateways.conf` 声明了 collector 行时还会启动 `collector-host`），并在收到 `SIGINT`/`SIGTERM` 时一起停止它们。`app-host` 负责本机的 `exec=` 行，`collector-host` 负责本机的 collector 子进程。当策略为远程模式时，默认会 fork `strategy_seats` 个 strat 子进程，每个都以 `--role strat --seat <i>` 启动；`strategy_spawn = N` 可只 fork N 个内置 C++ 策略实例，其余席位留给独立启动的 C++/Python 策略进程。由于席位通道导致 desk 布局版本变化，升级后现有的 `desk.bin` 需要以 `--reset-desk` 启动一次。历史单机 `md/engine/td` 协同 `--mp` 模式已移除；`--mp` 只运行 `gateway_processes = 1` 的单机直连多网关宿主，角色分离/跨机统一由 cluster 模式提供。

**单机多网关进程模式（无 cluster）**：系统 conf 设置 `gateway_processes = 1` 后，同一宿主进程创建并独占核心 desk 与共享块，按 `gateways.conf` 的本机 live `md`/`td` 行各启动一个独立网关进程（`--role md|td --gw-id <id>`）。每个网关进程只读写自己的单写者共享内存分片通道（行情、深度、订单、回报、账本、恢复计数）；**引擎进程在热路径上直接读写这些分片环**：直接消费各 MD 分片的行情、直接消费各 TD 分片的回报与账本、按 `acct` 把已批准委托和撤单直接写入对应 TD 分片的订单环，不再经过宿主进程聚合或转发。宿主进程只保留控制面：维护控制台使用的合并市场板、席位板、动态订阅路由、账本刷新与恢复状态聚合，并独立监管每个网关子进程的启停/重启。每个网关进程因此可以在不影响其他进程的情况下单独停止、启动、重启或调试：`--mp` 监管器负责子进程生命周期，手工以 `--role md|td --gw-id <id>` 单独启动的网关则由自己的控制循环响应控制台命令。控制台的 Start/Stop/Restart 通过共享板上的单条命令到达对应网关进程或监管器，不需要 `pitlane_consensus`。`paper`/`tape` 虚拟适配器也支持同一套直连分片拓扑（虚拟行情分片发布合成行情，虚拟交易分片按行情簿撮合并回传单笔成交报告）。`instruments.conf` 用 `gw=<gateway>` 把每个标的绑定到交易网关；同一适配器的 `md` 行自动继承对应的行情标的切片，系统 conf 中的全局序号即 desk 的数值 name。

角色热循环采用主动轮询：活跃时用 `SpinWait` 紧凑自旋、持续空闲再 `PAUSE` 退避，不再插入 20–500 微秒固定休眠；空闲或无行情时仍让出 CPU。引擎角色每轮最多排空 64 条行情/回报，并在更新本地簿记前先发布 `QuoteLite` 与转发信号；控制台 `ops` 回调按 1000 微秒节流，共享时钟与心跳写入分别按 50 微秒与 100 毫秒节流；`Box` 的写者仍持锁，单消费者读取改为 acquire/release 无锁。CTP/XTP 下单、撤单与行权字段拼接使用有界定长拷贝并复用已取时间戳，热路径不再调用 `snprintf`。各角色循环复用时间戳或每 64 圈刷新一次墙上时钟，直连分片循环预取下一槽位并使用 release-store `ack_single`，引擎把 `hot_config_tick` 文件统计移到 100 毫秒、`reap_ack_timeouts` 节流到 100 微秒，MD 快照发布节流到 10 毫秒。延迟探针与逐跳计时只在 `-DPITLANE_ENABLE_PERF=ON` 时编译，默认构建不承担探针开销。该轮询模型下，活跃角色在行情/委托持续流入时会占满所在核，需与 [doc/HOST_TUNING_CN.md](../doc/HOST_TUNING_CN.md) 的隔离核/调频建议配合。控制台运维面板可在运行中热添加/更新/移除网关行或整对网关（可同时 onboarding 新账户与产品，自动写回 gateways.conf/accounts.conf/instruments.conf/系统 conf，并重启受影响网关进程，engine 热重载注册表）；进程清单也可在运行中添加/更新/移除角色进程。示例：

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

# instruments.conf（名称 1..4 对应 live.conf 顺序）
instrument = 1 astock CNY 100 1 0 23 min_fee=5 gw=xtp-td lot=100 min_qty=100
instrument = 2 astock CNY 100 1 0 23 min_fee=5 gw=xtp-td lot=100 min_qty=100
instrument = 3 future CNY 200 1000 120000 23 close_today_fee_ppm=46 short=0 gw=ctp-td close_style=split
instrument = 4 future CNY 10000 15 120000 23 close_today_fee_ppm=46 short=0 gw=ctp-td close_style=split
```

策略进程可用 `../build/pitlane_trading --role strat --seat 2 --name 3 --acct 2 --qty 1 conf/live.conf`（C++ 接口）或 `python3 ../python/examples/desk_strategy.py --desk run/multi_test/work/desk.bin --seat 1 --name 1 --acct 1 --order`（Python 接口）单独启动；每个进程只写自己的 `seat_intents[seat]` 环，执行回报从 `strat_reports` 镜像读取，仍经过与手工单相同的 RMS/OMS/Risk 门禁。
角色也可以由外部监管进程运行：

```bash
cd pitlane-trading

# Whole host (the conf must set gateway_processes = 1). --restart relaunches
# a role that exits; without it one exit stops all.
../build/pitlane_trading --mp --restart --web 8080 conf/live.conf

# One role (normally started by the supervisor above).
../build/pitlane_trading --role md conf/live.conf
../build/pitlane_trading --role signal conf/live.conf
../build/pitlane_trading --role strat conf/live.conf
../build/pitlane_trading --role engine --web 8080 conf/live.conf
../build/pitlane_trading --role td conf/live.conf
```

`strat` 会在第一个配置的合约上运行一个内置的简单动量演示；当由操作员手工驱动该进程时，设置 `strategy_src = manual`。Python 策略会挂接同一个 desk，并使用 `pitlane.Desk` / `pitlane.desk_run` 而不是 `--role strat`：

```python
import pitlane

class Dip(pitlane.DeskStrategy):
    def on_quote(self, q):
        if q.bid_px and q.ask_px:
            self.ctx.insert(1, 1, (q.bid_px + q.ask_px) // 2, 1)

with pitlane.Desk.open("run/desk.bin") as desk:
    pitlane.desk_run(Dip(desk), desk)
```

### 多系统控制台联邦

一个控制台前端可以同时监控、操作和运维跑在多台机器上的多套完整交易系统。每套系统仍是完全独立的部署：各自的 `desk.bin`/`mp_share.bin`、engine 控制台、行情与交易网关进程、账户、风控与策略；没有集中式大后端，也不跨机复制行情或委托。控制台后端运行在哪台机器并不重要，打开的控制台实例负责把操作代理到其他系统。

控制台后端在 `ops.conf` 同目录读取可选的 `systems.conf`（模板见 `conf/systems.conf.example`）：

```ini
system = <id> <name> <http-base-url> <live|test> [user=... password=...] [token=...]
```

示例：

```ini
system = sz-test 深圳测试节点 http://10.0.0.12:8080 test token=replace-with-token
system = sh-main 上海主节点 http://10.0.0.11:8080 live user=admin password=change-me
```

浏览器只访问当前控制台后端；本机系统以 `local` 表示。后端接口：

- `GET /api/federation/systems`：返回本机与配置的远端系统列表（不暴露密码与 token）；
- `POST /api/federation/reload`：重载 `systems.conf`（需要网关权限）；
- `/api/remote/<id>/api/...`：把请求转发到目标系统的 engine HTTP 控制台。若配置了 `user`/`password` 且没有静态 `token`，后端会自动调用远端 `/api/login` 并按配置的 `live|test` 环境缓存 token；远端返回 401 时清掉缓存重登一次。连接超时 400 ms、总读取超时 2 s，单台远端离线不会长时间卡住控制台。本地权限检查与本地接口使用同一权限位，远端服务账号不会放大本地角色权限。

前端不使用全局下拉选择器，而是同时展示所有系统：导航保留“系统”和 14 个业务页签（共 15 个，两融已并入品种交易的“两融”品类）；“系统”页签是统一运维墙，每 2 秒汇总本机与所有远端系统的 `/api/status`、`/api/gateways`、`/api/alarms?since=0`、`/api/apps`，并额外读取 `/api/roles`、`/api/ops/seats`、`/api/host/health` 与 `/api/strategies`。每个系统卡片展示在线状态、MD/TD、网关/进程/策略/行情/委托/成交/拒单/严重告警汇总、主机 CPU/内存/磁盘/运行时长、角色心跳、席位状态、告警确认与系统控制（暂停/恢复/全撤/熔断/解除熔断/重载/停止，按当前状态禁用无效操作）；“进程与网关”表合并 apps.conf、supervisor 角色、网关进程与单进程内置宿主，逐行显示角色/适配器/账户、健康状态、PID、生效配置（多配置文件用 `+` 连接并带完整路径提示）与启动/停止/重启/配置按钮；配置按钮打开生效配置编辑器，可同时查看/修改主配置与适配器配置并选择“保存”或“保存并重启”，跨主机进程经远端配置 RPC 写入并由所属主机重启。卡片还保留跳转到交易/风控/运维页签的入口；头部系统胶囊显示各系统状态；远端系统按当前登录的 live/test 模式过滤，避免跨模式混显。其余每个页签只嵌入一份统一视图（`/assets/legacy.html?embed=1&unified=1&tab=<tab>`）：前端从所有系统拉取并合并行情、账户、订单、持仓、清算、进程等数据，实体 id 重映射为全局唯一值，交易/算法/组合/两融/清算操作按所选账户/柜台/产品自动路由到所属系统；参考表、监控配置、风控限额与用户操作统一同步到所有连接系统；研究/回测/数据页提供内联数据源选择。运维网关面板可热添加单网关或网关对（可同时新增资金账户与产品，自动写回 `gateways.conf`/`accounts.conf`/`instruments.conf` 与系统 conf 并热更新 supervisor/engine/host bridge），也可更新网关参数（仅重启受影响网关进程）或移除末尾网关；进程清单可在运行中添加/更新/移除带 `exec=` 的角色进程（`apps.conf` 变更由 app-host 热加载）。在 cluster 模式下，`/api/cluster` 返回节点号与节点数，网关/进程表单出现目标节点、MD 节点、TD 节点选择；控制台把配置分别下发到目标节点守护进程（`@host` 配置 RPC），并在对应节点的 `cluster_roles.conf` 里增删角色，因此不同机器上的角色进程/网关对也能以同样方式热接入；统一前端在各部署模式下使用同一套页签、路由与表单。因此浏览器只需要连接一个控制台地址；跨不可信网络部署时在 SSH 隧道/VPN/HTTPS 反向代理之后使用即可。`run/` 下的 `systems.conf` 属于本机部署配置，不提交仓库。

## 信号进程

设 `strategy_signal = 1` 后，`strat` 席位不再在本地计算因子，而是消费 desk 广播信号；`--mp` 监管进程会同时 fork 一个 `--role signal` 进程。信号进程从共享行情环读取 quotes，按 `research.conf` 的 `factor_kind` / `factor_window` 计算同一套整数因子（含 OFI 确认值），把 `SigNote` 发布到广播信号环并写入信号架。`signal_role = 1` 可在没有内置席位时也运行信号进程（例如 Python 策略直接读 desk）；`signal_gap_us` 控制逐合约的发布间隔，行情仍逐笔进入因子。信号进程只写信号环，不碰委托；它存在时引擎不再重复发布，因此研究、回测、纸面与实盘消费同一组因子值。desk 布局版本为 22，升级后需以 `--reset-desk` 启动一次。

算法页的 TWAP / VWAP 表单新增 `signal` 类型：排程仍按量分布切片，但每一片的方向由信号架上的最新因子决定。正向预测达到 1.5 个 tick 时跨价成交；强烈反向预测时在己方盘口后退 1–2 个 tick 挂单，挂单等待 10–30 秒后重定价；落后排程超过 5% 时即使信号中性也跨价，回落到 3% 以下恢复挂单。成交/撤单回报会释放旧子单，暂停、改单、撤单都会先撤销在途子单。没有信号进程时自动退回普通盘口价，不影响原有 TWAP/VWAP。

```bash
# One signal process beside the other roles.
../build/pitlane_trading --role signal conf/live.conf
```

### 模拟多进程与多个策略席位

模拟账户可以在没有经纪商的情况下驱动同样的角色拆分。设置 `mode = paper` 和 `adapter = paper`（行情角色可用 `tape`）、`strategy = remote` 以及 `strategy_seats = N`。每个策略席位都是一个拥有自己意图通道的进程；`--seat i` 选择席位，引擎会消费全部 N 条通道。按如下方式运行一个宿主：

```bash
../build/pitlane_trading --role engine --reset-desk --web 8080 conf/paper_role.conf
../build/pitlane_trading --role md conf/paper_role.conf
../build/pitlane_trading --role td conf/paper_role.conf
../build/pitlane_trading --role signal conf/paper_role.conf
../build/pitlane_trading --role strat --seat 0 conf/paper_role.conf
../build/pitlane_trading --role strat --seat 1 conf/paper_role.conf
```

Python 客户端可以占用另一个席位，而无需启动 `strat` 进程：

```python
with pitlane.Desk.open("run/desk.bin", seat=2) as desk:
    desk.insert(1, 1, ask_px + 8, 1, acct=1, style=pitlane.STYLE_IMMEDIATE)
```

跨机器时，在每台宿主上运行 `pitlane_consensus`，使用相同的对等节点，并为每台宿主的 work dir 各准备一份账户配置。引擎宿主还运行策略（`local_roles = engine strat`、`order_in`、`report_out`、`quote_in`），交易宿主运行 `td`（`order_out`、`report_in`、`quote_in`），行情源宿主运行 `md`（`quote_out`）。行情绕过日志，直接到达引擎和模拟网关；委托、行权/放弃指令和回报则经过复制日志。行权指令在引擎宿主写入 `desk->execs` 后由守护进程以 `EntryKind::Exec` 复制，网关宿主应用到本地 `desk->execs` 供 TD 消费；TD 写入的 `ExecLogBoard` 进展行按来源节点经 `ExecLog` 报文转发合并到其他宿主，因此运行在引擎宿主上的控制台也能显示跨机行权结果。同机部署的模拟网关使用自己的行情读取位，因此它与引擎都能看到每个 tick。集群守护进程同时充当本机角色监管器：读取 `<work_dir>/cluster_roles.conf`（`role = engine|md|td|strat|signal|collector|collector-host|app-host [gw=<id>] [seat=N] [name=..] [auto=0|1] [args="..."] [params="k=v;..." ]`），用 `--cluster <cluster.conf> --ops-conf <ops.conf> <live.conf>` fork 各角色并随守护进程退出；启动参数 `--ops-conf`/`--trading-bin` 指定本机配置目录与可执行文件。运行时修改清单会增删/重启对应角色，修改 gateways.conf 中的网关参数会重启该网关角色；守护进程把角色/网关状态写入共享板并随网格转发，控制台通过 `@host` 配置 RPC 读取/写回目标主机的配置与角色清单，实现跨机运行中热接入网关对与角色进程。

日志按席位划分（`wire-strat0.log`、`wire-strat1.log`、……），并且由于席位通道导致 desk 布局版本变化，升级后现有的 `desk.bin` 需要以 `--reset-desk` 启动一次。

desk 在启动时从不 unlink。已有的 desk 会被复用；`--reset-desk` 会将其清空，且它是唯一应在没有角色挂接时执行的操作。主配置里的 `[desk]` 与 `[capacity]` 软容量（环深、策略席位、信号架槽位、纸面撮合/MatchingKernel/多柜台簿/信号/MBO/路由/通道组件容量等）只在 desk 首次格式化或 `--reset-desk` 时生效，并在组件处理第一笔委托前应用；物理数组保持编译期上限，启动值选择可用部分，热路径不分配、不扩容。改容量必须先停角色再 `--reset-desk`。适配器与运维子表仍保持编译期固定。共享块（`run/mp_share.bin`）承载行情板、md 延迟账本、角色心跳和网关游标。交易网关会把已批准委托的游标持久化到那里，因此重启既不会重发已发送的委托，也不会让引擎阻塞在未确认的槽位上。每次引擎启动都会预留一个新的 tag 序列块，因此重启生成的 tag 不会与上一进程生成的 tag 冲突。

Web 控制台保留在引擎进程中，因为它检查的是同一份 OMS/PMS/RMS 订单簿；HTTP 服务器运行在独立线程上，因此慢客户端永远不会触及交易循环。在多进程宿主中，`/api/depth` 和行情面板读取宿主合并的共享行情板，引擎直接消费各网关共享内存分片的回报与账本；单机 `gateway_processes=1` 直连模式下宿主完全不接触分片热环。日志按角色划分（`run/wire-md.log`、`wire-engine.log`、`wire-td.log`、`wire-strat<i>.log`），因为多个进程不能交错写入同一文件。

网关在每次发送前写入 `run/orders.idx`：一张固定表，把本地 tag 映射到柜台句柄（front、session、order ref、exchange system id），并记录已登记的数量。登录和结算确认后，它会流式查询当日的委托和成交：每一行到达时都与索引匹配，因此拥有数千笔委托或成交的交易日不需要固定的暂存缓冲区，也不会丢弃落在某一页之后的活动记录。它会接管仍然有效的记录，结束柜台已关闭的本地记录，并为上一网关从未送达的任何成交定价。不带本地 tag 的活动委托会被上报，并且仅当针对本进程单独交易的账户设置了 `recover_cancel_orphans` 时才会被撤销。新委托在核对完成前保持阻塞；无法打开索引的网关会拒绝这些委托，而不是盲目交易。`recover_timeout_ms` 限制每次尝试的时长；失败的尝试会退避并自行重试，在多次失败后显著升级，同时新委托仍保持阻塞。被保留的孤儿委托会升级为严重报警；设置 `recover_orphan_grace_ms` 后，一旦该时间窗过去就会撤销它们。

重启后的引擎会释放其积压，等待网关的核对标记和持仓快照，然后把活动记录接管进 OMS/EMS，并登记柜台报告的成交差额。持仓快照是权威来源，被接管的委托携带其柜台成交数量而无需再次应用 PMS，因此完整重启不会重复计算。仅网关重启会推进共享 epoch；仍在运行的引擎会看到它，重新暂停新的父单，并针对持久化记录进行核对，而不是基于过时的订单簿交易。这一轮还会关闭网关离开期间柜台已结束的子单。暂停仅在接管完成后解除；当控制台驱动同一进程时，还要等到账本持仓快照被填充之后。核对失败会让策略保持暂停，并体现在日志和共享恢复计数器中，孤儿活动委托会触发控制台报警。当部署按进程运行一个柜台账户时，`conf/adapters/ctp.conf` 中的 `acct` 指定网关、引擎和控制台所依据的本地账户。

逐委托 T2T 和尾部直方图只在单进程路径（`--full`、`--serve`、`--bench-hot`）中保留：网关回报不携带 TSC 采样。多进程拓扑下，可选的 `PITLANE_ENABLE_PERF=ON` 构建提供 `trading_t2t_mp`，通过文件映射探针记录 MD 分片发布与 TD 网关收到的周期戳（`t2t_probe.hpp`，由 `PITLANE_T2T_PROBE_FILE`、`PITLANE_T2T_ORDER_ON_QUOTE`、`PITLANE_T2T_QUOTE_GAP_US` 控制），默认生产构建不承担探针开销。

## 全流程验证

`pitlane-trading` 是使用 pitlane 核心的应用：网页控制台 + 精简命令行。因子研究、历史回测、控制台单腿策略页，以及多进程策略席位，共用同一条 `FactorStrategy`。`FullFlow` 只做 OMS / 风控 / 控制台下单宿主（以及无界面 `--full` 的 EMS 集成），不再充当标准研究回测路径。

命令行 `--backtest` / `--research` 与多进程策略席位共用同一条 `FactorStrategy`：

```
tape quotes -> FactorStrategy (SameSession / SameEngine) -> Intent
  -> 席位环（mp）或即时成交（命令行 / 控制台回测）
```

`--backtest --maker`（以及控制台回测的「被动做市」模式）走 `order/queue_policy.hpp`：在盘口挂一笔被动单，按队位决定持有 / 改价 / 撤单，成交后翻边。深度 `.mbo` tape 用订单簿队列撮合；行情 tape 用 `last_px` 合成成交触发。`--maker-cooldown-us`（默认 0，实盘建议 1000）限制同一做市单的撤补频率；控制台回测页在「被动做市」下显示同一个冷却参数。

`--backtest --portfolio`（控制台回测 `mode:2`「可实现组合」）走冷路径目标权重引擎 `study/portfolio_backtest.hpp`：按因子信号确定目标方向，逐 bar 标记权益，支持可交易过滤（无效/交叉/锁价盘口、`min_top_qty`、`max_spread_ppm`）、最小调仓阈值 `rebalance_threshold_ppm`、`rebalance_bars` 与 `buckets` 错峰分仓，以及 `exec_mode`（0 同 bar 对手价、1 次 bar 对手价、2 TWAP、3 VWAP，按历史盘口深度形状分配执行量）、`exec_bars`、`slippage_ppm`、`fee_ppm`、`allow_short`。拒绝/回补的执行切片会顺延到下一可交易 bar；引擎每 bar 无堆分配、无浮点，交易热路径不被调用。回测报告 `study/backtest_report.hpp` 以整数定点输出基准/超额收益、月度信息比率（`info_ratio_milli`）、年度/月度收益表与最多 8 个最大回撤区间（峰值/低点/修复索引、深度、长度、至低点与修复 bar）；控制台回测页与 CLI 同时展示这些表格与 `rebalances`/`blocked`/`threshold_skips` 计数。命令行参数为 `--portfolio --exec-mode N --exec-bars N --rebalance-bars N --buckets N --rebalance-threshold-ppm N --max-spread-ppm N --min-top-qty N --slippage-ppm N --allow-short 0|1 --skip-locked 0|1`。

研究网格覆盖 12 类因子：除原有 8 类外新增 `kind=10` 收益自相关（Autocorr）、`kind=11` 区间位置（RangePos）、`kind=12` 非流动性（Illiquidity）与 `kind=13` 订单流压力（FlowPressure）；`kind=9` 保留给配对策略。`GET /api/research/factors` 返回类型/名称/最小窗口/说明，`GET /api/jobs/history` 返回最近 16 条研究/因子回测/做市/组合回测历史与确定性 `param_hash`，所有异步结果都携带 `param_hash`；控制台研究/回测页显示最近任务表。以上均为冷路径工具，不改变下单与撮合关键路径。

显式传入的 `--tape` 无法打开时会直接失败，不再回退到演示 tape；只有完全不传 `--tape` 才使用内置 synthetic tape。控制台的 tape 接口先按进程目录、再按 `work_dir` 解析路径，二者都找不到时返回 `missing tape`，回测作业返回 `tape not found`。

`--full` / `--serve` 仍走 EMS/OMS。SOR 不再手写 `VenueTop`：`VenueHub` 持有 `VenueBooks`，把各柜台 BBO 合成两侧各一笔委托（有真实多柜台 L3 时直接 `on_mbo`）：

```
tape quotes -> FactorPipeline (Momentum / OFI / ZScore) -> signal
  -> RMS pre-trade check -> EMS parent slice -> VenueHub tops -> SOR
  -> OMS state machine -> PaperVenue (paper) or real CTP IOC (live)
  -> PMS position/PnL -> WAL append + recover -> snapshot publish -> tail latency
```

### 逐笔行情接入层

`--mbo-feed FILE_OR_URL` 把逐单（MBO）行情接进 `pitlane::feed::MboFeed`。参数是 `.mbo` tape 时在交易线程上流式回放；`udp://GROUP:PORT` 按每个数据报一条 `SameEvent` 接收（组播组会自动 join）；否则按 Unix 流式 socket 连接：帧为 `uint32` 小端长度加一条 `SameEvent`（88 字节），长度不符的帧会被丢弃并计数。适配器只负责把厂商帧解码成 `SameEvent`（或 `MboNote`）并 `push` 进无锁 SPSC inbox，不直接碰订单簿；交易线程每次 `pump(32)` 消费，因此柜台解码线程不会与策略或 `VenueHub` 竞争。`--mbo-feed-alt` 可再接一条独立的 socket 或 UDP 源作为 A/B 备份线，两条线可以同时推送重复、短重排或先后到达的同一序号。

```bash
# 回放逐笔 tape，并每秒把 (venue, name) 订单簿写成快照。
../build/pitlane_trading --full --mbo-feed run/demo.mbo --mbo-snapshot run/feed.snap conf/paper.conf

# 同机适配器进程通过 Unix socket 喂入（4 字节长度 + SameEvent），A/B 双路。
../build/pitlane_trading --full --mbo-feed /tmp/pitlane.a.sock --mbo-feed-alt /tmp/pitlane.b.sock conf/paper.conf

# 组播源：每个 UDP 数据报一条 SameEvent，组地址会自动 join。
../build/pitlane_trading --full --mbo-feed udp://239.1.2.3:9000 conf/paper.conf
```

- 每个 `(venue, name)` 维护一本 L3 `OrderBook`；`seq` 连续时顺序应用，低于期望序号的重复事件计入 `dups`，同一条线跳号视为真实缺口并从 `--mbo-snapshot` 重载，另一条线提前到达的事件最多缓存 16 条等待补洞，避免 A/B 抖动触发无谓重同步。缺口重载失败则冻结该合约，丢弃计入 `dropped`。
- `--mbo-slots N` 设置 `(venue, name)` 槽位数，默认 8、上限 64；全市场或多品种时按需扩大。
- 快照由交易线程每秒写一次、`close()` 时再写一次，格式为 `PLMBSNP` v1（文件头 + 每个合约的 tick/seq + `BookSnapRow` 行），其中 `seq` 是最后应用的柜台序号，可直接作为下一次启动或缺口重同步的基线。
- `MboNote.venue` 携带柜台号，`VenueHub::on_note` 据此把事件路由到对应柜台簿；`venue=0` 表示主柜台。
- `--mbo-venue` 和 `--mbo-tick` 指定没有显式柜台号时的默认路由与最小变动价位。
- `summary` 输出 `feed events= quotes= gaps= resyncs= dropped= dups= reordered= snapshots= p50_ns= p99_ns= max_ns=`。延迟口径是 feed 收到事件的单调纳秒时钟到发布行情；tape 回放也取当前时钟，而不是事件时间，因此不会出现秒级的“假延迟”。
- `pitlane_trading_bench` 额外输出 `feed_apply` 的吞吐（200k 事件）与 `feed_apply_lat_ns` 的 p50/p99；`trading_mbo_feed` 覆盖 100 万事件压力、双路去重/重排、快照序号恢复、错误帧和半包断线。
- `sor_aggressive_buy/sell` 在有效价里同时计入 `taker_fee_bps` 和 `latency_bps`，`VenueBooks::attach` 可把柜台延迟惩罚一起配置，慢柜台不会因为一档更优价格而排到快柜台前面。

只有第一个订阅的合约被用作因子序列；其他合约仍会连接并接收行情。

同一产品的命令行阶段：

```bash
cd pitlane-trading

# 1. 无 FactorStrategy 回测录制 tape（无柜台）。
../build/pitlane_trading --backtest --tape tape.csv conf/paper.conf
```

`--backtest` 与控制台回测任务、多进程策略席位走同一条 `FactorStrategy`（`SameSession` 上即时成交）。加上 `--web` 时，会在打印同路径结果后打开运维控制台。`--full` 的模拟模式继续使用 `PaperVenue`。

```bash
# 深度 tape 上的被动做市（队位 + 改价）：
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

实盘配置必须配合 `--full` 或 `--serve` 运行；单独使用 `--live` 会被拒绝，以免生产委托落入未过滤的测量路径。`--bench-hot` 是延迟测试工具：它直接在 MD 线程上插入，从不启动 Web 控制台，也不是一种交易模式。

账户配置中的 `cash` 字段是盘前现金闸门，使用与 RMS 名义金额相同的 `px*qty` 单位。一旦柜台账本回复，闸门会改用柜台的 `Available`，并通过 `instruments.conf` 中的合约乘数和初始保证金率换算；配置值只是首次回复之前的兜底。超过 30 秒的快照会按失败关闭（fail closed）。没有保证金率的合约回退到全额名义金额。平仓委托跳过多头/空头的总限额，因此对冲账户始终可以降低风险；开仓委托仍受这些限额约束。`accounts.conf` 中的现金数字是控制台账本的币种余额，不用于该闸门。实盘时买入委托会预留其名义金额；当委托达到终态回报时释放预留，成交部分从现金中扣除。策略在连续 20 次拒绝后还会触发 30 秒冷却；手工委托继续可用，触发会发出 `reject` / `critical` 报警。每个控制台策略实例都独立携带相同的熔断器。

### 柜台合约目录与订阅

CTP 交易网关在账本核对后用 `ReqQryInstrument` 查询一次，并把合约目录发布到共享块，因此控制台和策略无需静态文件就能搜索整个柜台合约全集（SimNow 上约 17k 行）；XTP Pro 的 `TraderApi` 不提供合约目录接口，`adapter = xtp` 时搜索只列出已配置代码。选中搜索结果会提交 `/api/instruments/subscribe`；行情源分配下一个席位、调用 `SubscribeMarketData` 并发布该名称，因此所选合约在委托发送前就有行情。取消订阅会释放席位，行情源会在两秒宽限期后回收该行。订阅数量受行情源固定的 1024 个席位限制。

柜台只会推送行情源已订阅的代码。全市场筛选需要外部行情源或录制的 tape；仅凭合约目录只能得到代码和合约要素，没有价格。所选适配器的 `acct`（CTP 为 `conf/adapters/ctp.conf`，XTP 为 `conf/adapters/xtp.conf` 中的 `acct`）必须等于 `accounts.conf` 中该 live 行的数字 id（文件顺序 + 1）；当启用控制台且该 id 不是资金账户时，启动会拒绝交易。

CTP 目录同时解析期权要素（`underlying`、`strike`、`expiry`、`opt_type`、`exercise`），`/api/instruments/search` 与 `/api/instruments` 一并返回；统一控制台会保留已订阅合约的界面 ID，并在订阅后刷新目录。品种页期权面板显示这些要素与多头持仓，并通过 `POST /api/exercise`（`action=exercise|abandon`、`name`、`qty`、可选 `acct`）提交行权/放弃，`GET /api/exercise` 返回最近 64 条进展（`tag/name/acct/qty/code/kind/action/phase/state/msg`）。CTP 适配器在 `OnRtnExecOrder` 中区分进行中与拒绝/完成，并按最近持仓快照处理上期所平今/平昨；行权状态写入共享 `exec_log`，引擎启动时清空。期权对接的有限状态穷举与路由/日志验证位于 `pitlane-trading/tests/option_exercise_check.cpp`（CTest `trading_option_exercise`）。核心交易状态机的有界模型检查位于 `pitlane-trading/tests/formal_verify_check.cpp`（CTest `trading_formal_verify`）：RMS 250,000 组规则/优先级组合对照参考规则，L3 订单簿 8,000 步对照独立 map 模型，FanRing 6,000 步与 drain/tag 语义，BroadcastRing 8,000 步读者游标/跳读/晚接入/停滞追新，订单生命周期表 90 个转移全枚举，OMS 12,000 步对照独立参考订单模型（成交/撤单/拒绝/过期/amend/版本/重复成交），FactorEngine 12 类因子（1..8 与 10..13）× 400 步对照独立公式（ready/value/stamp），回测报告模型 800 组随机净值曲线对照暴力最大回撤/回撤区间/年度月度复利校验；另有 `tests/backtest_model_check.cpp`（CTest `trading_backtest_model`）覆盖组合回测的各成交模式、阈值、盘口过滤、错峰分仓、费用/滑点与数据目录分类。这些是运行真实实现的有界模型检验，不替代并发内存序证明、sanitizer 与实盘联调。

### 研究循环

`--record` 从 CTP 回调线程（实盘）或模拟交易中心接入行情流，将其推入一个有界环形缓冲（满则丢弃并计数，绝不阻塞），并由写线程刷新为 CSV；`close()` 会 fsync 并把 `FILE.tmp` 重命名为 `FILE`。当 `--record` 目标名以 `.parquet` 结尾时，热路径仍写无锁 CSV，关闭时再解析并原子转写为标准 Parquet（失败则保留 `.csv`）。四个阶段共用上述 tape 格式：

```bash
cd pitlane-trading

# 1. Collect quotes only, no orders. Ctrl-C when done (live needs market hours).
../build/pitlane_trading --record run/tape.csv conf/live.conf

# 2. 研究：扫因子网格，写出 run/research.conf，再用 FactorStrategy 重放（打印 same_fills）。
../build/pitlane_trading --research --tape run/tape.csv conf/paper.conf

# 3. 用同一条 FactorStrategy 回测该产品。
../build/pitlane_trading --backtest --tape run/tape.csv conf/paper.conf

# 4. 多进程策略席位读取同一份 research.conf。
../build/pitlane_trading --mp conf/live.conf
```

`--record` 也可与 `--backtest` 或 `--full` 一起使用，以捕获模拟交易时段。`--record-block FILE` 写出块式 tape（`.plt`）而不是 CSV 行情 tape，每个订阅合约一个文件，因此 Web 数据页可以通过 `GET /api/tape/meta` 和 `/rows` 加载实盘时段；当有多个合约时，代码会插入到扩展名之前（`run/live.plt` 变为 `run/live-au2612.plt` 和 `run/live-ag2612.plt`）。`--study FILE` 覆盖默认的 `<work_dir>/research.conf`，`--out FILE` 覆盖研究输出路径。没有产品时，策略保留内置的 Momentum(16) / 10 ppm 默认值。

`--record-mbo FILE` 录制行情源发布到 desk 的深度逐笔事件（快照、新增、改单、撤单、成交），每条都带交易所时间与本地时间，写成 `.mbo` tape。该文件可直接作为 `--research --tape FILE`、`--backtest --tape FILE` 和 Web 数据页的输入：研究和回测都通过 `FactorStrategy` + `SameSession` 重放，回测使用订单簿队列撮合（`FullMatcher`）而不是行情瞬间成交，因此与多进程策略席位看到的是同一条路径。多进程部署用 `--role md --record-mbo FILE`，由行情进程录制同一格式。Web 数据页对 MBO tape 通过 `GET /api/tape/meta|rows|describe` 展示事件行（事件类型、合约、方向/动作、价格、数量、序号）和事件统计。

### 原始行情采集器

`--role collector` 是一个独立的采样进程：它打开自己的柜台会话，订阅配置的合约，并把每个解码后的深度帧和每条重建的成交（print）写入二进制 tape。它不打开 desk，也不向交易角色发布行情，因此既可以与实盘宿主并排运行，也可以完全运行在另一台机器上。它只挂接共享网关块，并且仅用于发布自己的行和消费控制台的启动/停止命令。

一个进程对应一个柜台。可在同一宿主上用不同的 `work_dir`/`collector_name` 运行多个，或把每个放到各自的宿主上；它们之间不会争用。采集角色与适配器无关：任何内置适配器的 `LiveMd` 只要报告 `collector_capable()` 并接受原始回调（`set_collector`/`set_raw_fn`）即可驱动采集，CTP 与 XTP 适配器均已实现；宿主侧 `paper`/`tape` 会被明确拒绝，而不是静默写出空 tape。tape 格式本身也是柜台中性的（`RawFrame`/`DepthSnap`/`PrintEvent`）。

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

文件落在 `<collector_dir>/<collector_name>/<trading_day>/` 下，并在交易所交易日变化时自动轮转，因此跨越午夜的夜盘会生成两个文件。文件以 `.plmd.tmp` 写入，带 `PLMD` 版本头和固定 415 字节的记录；`close()` 会刷新、`fdatasync` 并重命名为 `.plmd`，因此读取方永远不会看到不完整的文件。每条记录是一个 `event`（原始价格、5 档、成交量/成交额/持仓量、限价、交易所时间）、一个 `print`（重建的价格/数量/主动方向），或一个在每个文件中重复出现的 `inst` 映射。记录同时携带墙钟和单调接收时间，因此回放不依赖之后的时钟调整。环形缓冲满时会丢弃帧并计数（退出摘要中的 `dropped`），而不是阻塞回调。

采集器是一等的控制台网关。在 `gateways.conf` 中新增一行，类型为 `collector`；其 id 必须与 `collector_gateway`（或 `collector_name`）匹配：

```ini
gateway = simnow collector ctp sim-live 0 live
```

网关表会显示 `kind=collector` 以及类似 `ev=12345 pr=678 drop=0 210KB` 的实况备注。**Stop** 会终止采集器进程；**Start** 会启动一个新的采集器，它重新加入行情源并在新文件中继续写 tape。`--role collector-host` 是拥有这些进程的本地代理：它读取每个 `collector` 行，为每行派生一个子进程（用 `--gw-id` 指定其网关行和 tape 子目录），把 `Start` 作为恢复采集转发给正在运行的子进程，并在 `Stop` 时发送 `SIGTERM`。它本身就是一个受监管的角色，因此部署时可以在 systemd 下运行它，或用 `--mp` 启动；当 `gateways.conf` 声明了 collector 行时，`--mp` 会自动 fork 它。因此同一宿主上的多个采集器无需额外配置：

```ini
# gateways.conf: two counters on this machine, the first boots with the host.
gateway = simnow collector ctp sim-live 1 live
gateway = shfe   collector ctp shfe-live 0 live
```

要使用独立采样器，可自行运行该宿主：

```bash
../build/pitlane_trading --role collector-host --ops-conf run/ops.conf conf/live.conf
```

跨宿主控制使用同一路径：共识守护进程转发 collector 行和操作员命令，因此引擎宿主上的控制台会显示远程 tape 计数器，其 Start/Stop 能到达另一台机器上的采集器宿主。没有宿主时，直接运行 `--role collector` 仍然可用；在该模式下 Stop 只会暂停采集。共享块布局为版本 10；请一起升级所有角色，因为第一个 v10 进程会重新格式化该块。

### 从原始 tape 到研究、回测与实盘

`--md-export` 是从 `.plmd` 到 v2 CSV（或 `--format parquet` 的标准 Parquet）tape 的离线桥梁，而 `--research` 和 `--backtest` 已经能自动读取后者。默认 `--format auto` 保持原有 CSV 行为，`--format parquet` 写出 `<code>.parquet` 与 `<code>.prints.parquet`。它会遍历采集器目录，按合约拆分文件，按单调接收时钟排序以保持夜盘的真实顺序，并从成交量增量推导 `last_qty`。没有有效盘口顶部的行会被跳过。

```bash
# 1. collect (console or standalone), then export one CSV per instrument.
../build/pitlane_trading --md-export data/md_raw --out data/csv

# 2. research on one instrument, then backtest the same product.
../build/pitlane_trading --research --tape data/csv/au2612.csv --out run/research.conf conf/live.conf
../build/pitlane_trading --backtest --tape data/csv/au2612.csv --study run/research.conf conf/live.conf

# 3. live uses the identical research.conf and strategy path.
../build/pitlane_trading --full --study run/research.conf conf/live.conf
```

`--md-export` 既接受单个 `.plmd` 文件，也接受采集器目录树。当输入只有一个合约时，`--out` 可以是带 `.csv`/`.parquet` 扩展名的文件路径；没有扩展名的路径按目录处理（自动创建，有多个合约时也必须是目录）。除每个 `<code>.csv`/`<code>.parquet` 快照文件外，它还会写出同格式 sidecar `<code>.prints.csv` 或 `<code>.prints.parquet`（CSV 列为 `exch_us,px,qty,aggressor,volume,turnover,seq`），包含每条重建的成交，按同一接收时钟排序，因此微观结构研究可以看到每一笔交易，而研究和回测继续读取快照 tape。控制台 API 以 `POST /api/md-export` 暴露同一步骤，请求体为 `{"src":"...","out":"..."}`（可选 `"format":"csv|parquet|auto"`），返回 `rows`、`prints`、`files` 和 `instruments`；现有的 `/api/research` 和 `/api/backtest` 通过 `"tape":"..."` 接受生成的 CSV 或 Parquet，因此整条链路都可以从控制台（数据页）驱动，无需 shell。导出在独立进程中进行时，控制台 Web UI 和所有其他角色保持运行。

期货夜盘无需重启。实盘 K 线、策略和控制台使用墙钟 `local_us`，因此跨越 00:00 时保持不变。块式 tape 在连续会话时钟上跨午夜拼接 `exch_us`，CSV 读取器也如此，因此研究和回测会保留 00:00 之后的记录。当 CTP front 在交易日切换期间保持连接时，交易端会在 20:00 和 08:00 的盘前时段再次确认结算通知，在收到结算未确认的拒绝（`90`）之后也会如此。

网格会打印 IC、rank IC、命中率以及最高/最低五分位均值。`research.conf` 保存 `factor_kind`、`factor_window`、`factor_sign`（rank IC 为正的一侧；`-1` 表示交易反向）、`signal_ppm`（|因子| 的 75 分位）、`horizon_bars` 以及评估数值。回测和实盘会记录 `study kind=.. window=.. sign=.. signal_ppm=..`，以便识别每次运行；摘要还会增加：

- `perf` — 权益起始/结束/峰值/最小值、以 tick 和 ppm 表示的最大回撤、逐样本夏普。
- `cost` — 成交额、手续费、丢失的父单、零成交、发送失败、RMS 拒绝。
- `study` — 解析出的因子和阈值。

命令行 `--backtest` 打印 FactorStrategy 摘要后退出。加上 `--web` 时再打开运维控制台；控制台里的研究/回测按钮同样走这条路径。

不带 `--tape` 的 `--backtest` 会回退到内置的合成 tape。CSV tape 每行一条行情，表头可选，不需要空格：

```
exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase
1710000000000000,1,999950,1000050,1000000,5,5,0,0
```

价格采用 `pitlane::Quote` 使用的整数 tick 表示（`px_x10000`）。`exch_us` 和 `local_us` 都设为时间戳列。前七列是 v1 tape；`last_qty` 和 `phase` 是可选的 v2 列。`phase` 为 `0` 连续交易、`1` 集合竞价、`2` 停牌、`3` 收盘；省略它则保持历史上的连续交易行为。当某产品从 `1` 变为 `0` 时，`KernelLane` 会调用 `MatchingKernel::uncross` 并发布竞价成交。无法解析为至少七个整数的行会被跳过；`#` 开始注释。加载 CSV tape 时，`--name N` 只保留产品 `N` 的行。

模拟撮合时序来自配置的 `[venue]` 段（`go_us0`、`pull_us0`、`tape_first`）；`conf_load` 填充 `VenueCfg`，`run_paper` 和 `run_sim_flow` 都使用它。

### 历史行情格式与 Parquet 适配

历史数据现在按用途共存三种格式：`.plt`（内部块式 tape，适合低延迟按列回放）、`.mbo`（逐单深度 `SameEvent` 流，适合队列撮合和精确深度回放）、`.parquet`（推荐的标准历史交换格式，带 pitlane footer 元数据，pyarrow/DuckDB/Polars 可直接读取）；`.csv` v1/v2 仍保留导入、导出和诊断能力，不再作为唯一历史格式。Parquet 的 quote/event 列、元数据键和别名/纳秒/浮点价格兼容规则见根目录 `README_CN.md` 与 `doc/API_CN.md`。

构建：Parquet 使用可选 Apache Arrow C++ 后端，CMake `PITLANE_PARQUET` 默认 ON 并自动探测头文件与库；找不到时构建 stub，`parquet_available()` 返回 false，非 Parquet 构建与 CI 保持可用。后端只在冷路径静态库 `pitlane_parquet` 中，不向热路径引入异常、RTTI 或 Arrow 头文件。Debian/Ubuntu 本地研究机可安装 Arrow C++ 开发包后重新配置；已有构建目录会自动重新探测。

录制、转换和导出一致支持：

```bash
cd pitlane-trading
# 直接录制 Parquet（热路径保持无锁 CSV 写入，关闭时转写 Parquet 并原子改名）
../build/pitlane_trading --record run/tape.parquet conf/live.conf
# 内部/CSV/Parquet 互转（按文件魔数识别输入，按目标扩展名选择输出）
../build/pitlane_trading --convert run/tape.csv --out run/tape.parquet
../build/pitlane_trading --convert run/tape.parquet --out run/tape.plt
../build/pitlane_trading --convert run/tape.plt --out run/tape.parquet
../build/pitlane_trading --convert run/tape.parquet --out run/tape.csv
../build/pitlane_trading --convert data/raw.mbo --out data/raw.parquet
../build/pitlane_trading --convert data/raw.parquet --out data/raw.mbo
# .plmd 采集树导出 Parquet；也支持 --format csv|parquet
../build/pitlane_trading --md-export data/md_raw --format parquet --out data/parquet
# 研究与回测自动识别 .parquet/.plt/.mbo/.csv
../build/pitlane_trading --research --tape run/tape.parquet --out run/research.conf conf/live.conf
../build/pitlane_trading --backtest --tape run/tape.parquet --study run/research.conf conf/live.conf
```

`.plmd` 导出 Parquet 时每个合约输出 `<code>.parquet`，逐笔成交输出 `<code>.prints.parquet`（event schema，`kind=Print`，`qty` 为成交量，`aux`/`aux2` 保留原始 volume/turnover 扩展列）。控制台 `/api/tape/meta|rows|describe`、`/api/research`、`/api/backtest`、`/api/md-export`（可带 `"format":"parquet"`）和数据质量/分钟线接口都接受 Parquet/块式/事件 tape；Data 页可直接浏览 `.parquet` 元数据、行页和统计。转换写文件使用临时文件 + 原子改名，损坏或截断的 Parquet 会被拒绝并返回明确错误。

研究与回测复核增强：研究 job 输出并展示样本外（最后 30%）的 `oos_n/oos_rank_ic/oos_turnover/oos_score`，控制台研究页新增 OOS 卡片；回测新增 `sortino_ppm`、`calmar_ppm` 与买入持有基准 `benchmark_return_ppm` 并显示在回测页，命令行新增 `--fee-ppm` 与 Web 任务一致；数据质量、分钟完整度和清洗接口现在同样支持 Parquet quote、块式 tape 与 Parquet event prints。CSV 导入、研究/回测/控制台既有行为保持不变。

### Level-2 数据

`pitlane::DepthSnapshot` 每侧最多携带五档，外加 `MarketPhase`。源适配器填充它并将其推入 `pitlane::DepthFeed`（固定大小的 SPSC 队列）；`Center` 将队列排空到回测用的 `KernelLane`，或模拟模式用的 `PaperVenue::set_levels`。`KernelLane` 把每一档转换为合成的 Day 委托，因此撮合、队列位置和竞价 `uncross` 都能看到深度。未配置深度源时，仍原样使用单档行情路径。

Web 控制台已经调用 `/api/depth` 并渲染多档盘口；Level-2 源只需为该端点背后的深度视图提供数据。CSV tape 仍是单档；仅当某个源确实提供深度行时才添加它们。

### Web 控制台

`--web PORT` 会为 `--full`、`--serve` 和 `--backtest` 阶段启动中心控制台。与 `--full` 不同，`--serve` 从不提交策略委托，也从不自行退出：它会让实盘会话、账本和 Web 控制台一直运行，直到收到 `SIGINT`、`SIGTERM` 或触发停止控件。
它会加载 `run/ops.conf`（端口、绑定地址、文档根目录、策略限额）、`run/users.conf`（首次启动时创建 `admin` / `pitlane` 账户）、`run/gateways.conf`（控制台可启动和停止的行情网关与交易网关）、`run/accounts.conf`（资金账户及其模式）以及 `run/instruments.conf`（产品类别、乘数、保证金、费用和网关）。首次出现的 `--web PORT` 优先于配置文件中的 `port`。

```bash
cd pitlane-trading
../build/pitlane_trading --full --web 8080 --ops-conf run/ops.conf conf/paper.conf
```

打开 `http://127.0.0.1:8080/` 并登录。登录表单同时选择模式：

- `test` — 使用 `tape`/`paper` 网关以及标记为 `test` 的账户。这正是 `pitlane-trading` 所运行的。
- `live` — 使用已编译的实盘网关（`ctp` 或 `xtp`，取决于 `adapter`）以及标记为 `live` 的账户。所选网关只有被链接进当前构建时才能启动。

模式在会话期间固定。页头会显示“测试/实盘”徽标，`/api/gateways`、`/api/accounts`、`/api/status`、`/api/alarms` 和 `/api/clearing` 只返回该模式的数据。指定另一模式的网关或资金账户会返回 `409`，因此一个控制台无法从测试登录动用实盘资金。

标签页按角色出现：viewer 可查看系统、跨市、策略、研究、数据、风险和运维等只读视图；trader 增加交易、品种交易（含两融品类）、算法与组合；risk 增加控制、报警和清算；ops 增加网关启停；admin 增加账户。除 `login` 和 `health` 外，每次 `/api/*` 调用都需要 bearer token，因此远程读取者只能在可信网络上使用 `--web-bind 0.0.0.0`。委托价格为 `0` 时，会取该品种最新 tick 的反方向；如果中心没有该品种的 tape，则返回 `rejected: no quote for name N`，而不是假装成交。

#### 运维指标板

运维页把每个健康信号列成一行，含当前值、预警区间、严重区间与状态，因此临近阈值的指标在告警之前就能看到。主机行来自采样器；
风险行额外给出聚合维度（`product`、`account`、`strategy`、`product&strategy`、`account&strategy`、`account&market`）
与所属对象。点表头可排序，触发的行会着色。`GET /api/monitor` 提供同样的数据，供脚本或外部监控读取。

区间为 0 表示不启用、不会触发：部署不关心的指标显示正常而不是误报；预警带默认取严重阈值的 80%，指标板与告警环因此
不会互相矛盾。

#### 策略免风控

自己定价、自己控风险的策略可以跳过逐笔闸门：把策略 id 写进 `run/ops.conf` 的 `risk_exempt`。范围包括数量与金额限额、
自成交、开平仓黑名单、整手与 T+1 结算规则。做市或价差引擎是典型使用方。

```
risk_exempt = mm-strat, arb-1
```

场所状态闸门仍然生效：熔断、暂停、链路断开、柜台账本恢复中，都会像拒绝手工单一样拒绝免风控策略，因为这些描述的
是场所而不是单笔委托。同时不会静默：`/api/status` 与 `/api/risk/precheck` 报告 `bypassed`，风控卡片列出免风控
id 与该计数，因此未受风控的策略会显示出来，而不是从拒单统计里消失。手工单永远不免检。

#### 交易时段

控制台不按浏览器时钟猜交易时间。`GET /api/session` 发布每个时段档的日内阶梯，以及当前可见标的所处的阶段：开盘集合竞价前、集合竞价申报（可撤/不可撤）、集合竞价撮合、撮合后冻结窗口、连续竞价、午间休市、收盘集合竞价、盘后固定价格或休市。阶梯来自 `run/calendar.conf`、`run/instruments.conf` 的 `session=` 与品种类别：A 股与 ETF 按 2026 年 7 月新规统一含收盘集合竞价与 15:00–15:30 盘后固定价格；商品期货的日盘与夜盘各有 20:55/8:55 开盘集合竞价申报与 20:59/8:59 撮合分钟，夜盘收盘按品种（02:30/01:00/23:00，集运指数无夜盘），法定节假日前一交易日晚间不交易；中金所股指期货含 14:57–15:00 收盘集合竞价，国债期货连续交易至 15:15；港股半日市、场内期权与中金所各档独立。夜盘品种表与节假日规则由 `book/session_frame.hpp` 内置，`calendar.conf` 的 `holiday` 同时决定节假日前夜盘是否开市。内置境内与港股档固定按会场时区 UTC+08:00 编写并换算到服务器本地时间，UTC 或其他时区的服务器同样按会场时间判断；自定义档用 `tz=` 指定会场时区。

顶部胶囊显示阶段，委托卡横幅同时给出下次开市时间并在休市时禁用「下单」，`/api/order`、`/api/basket`、`/api/algo` 与净额执行会直接返回 `409` 与原因，而不是把柜台必然拒绝的单发出去。集合竞价与盘后固定价格阶段只接受带价限价单：市价、对手价、己方价都被拒绝，前端在竞价阶段只保留「当日 GFD」；经盘前闸门的手工/篮子/算法/条件单在竞价阶段由 `ManualBook` 自动改写为限价当日单，绕过控制台的策略意图由网关在柜台侧按同一阶段规则改写（XTP 映射为 `XTP_PRICE_LIMIT`，CTP 映射为 `LimitPrice` + `GFD`），无价单返回明确拒因。集合竞价撮合分钟内不接受新单；隔夜夜盘在次日凌晨（含周五夜盘跨周六 02:30 前）仍可通过上一交易日的跨零点段下单。撤单从不拦截，本版本未建模的品种也不会被拦截。`run/ops.conf` 的 `session_gate` 与 `session_auction_price` 可分别关闭这两条规则。

```
# run/calendar.conf
holiday = 20261001, 20261002
halfday = 20261224, 20261231
```

`run/accounts.conf` 的格式为 `account = <id> <display> <class> <ccy> <cash> <test|live>`，其中 cash 以 1e-6 货币单位计；`run/gateways.conf` 的格式为 `gateway = <id> <md|td> <adapter> <acct> <auto> [test|live] [conf=<adapter.conf>]`。交易行可以自带 `conf=`，因此一个宿主可以用不同的经纪商会话运行多个柜台；一个柜台可以服务多个资金账户，委托会按所选账户路由。当各角色通过 `--cluster` 运行在不同机器上时，同一控制台和路由仍然适用；控制台会叠加每台宿主上报的网关状态。
`run/instruments.conf` 的格式为 `instrument = <name> <class> <ccy> <tick> <mult> <margin_ppm> <fee_ppm> [min_fee=N] [stamp_ppm=N] [short=1] [gw=<id>] [close_fee_ppm=N] [close_today_fee_ppm=N] [fx_ppm=N] [session=<profile>]`，其中 `min_fee` 以整数货币单位计。`close_fee_ppm` 覆盖平仓（平昨）的手续费，`close_today_fee_ppm` 进一步覆盖平今手续费（`-1` 表示回退），`fx_ppm` 是从产品币种到账户基础币种的汇率（`0` 表示 1:1 并标记 `fx_missing`）。示例附带 8 个产品，涵盖 A 股、港股、期货、期权、美股、ETF 和债券，因此品种交易页可以按类别分组。产品 1 是期货（`short=1`），因为模拟策略会卖出它；没有 `short=1` 的产品不能卖出超过其净多头，`Rms` 会在委托确认中说明这一点。

新增柜台或不同交易时段的品种不必修改核心：在 `run/sessions.conf` 中按 `profile = <id> [tz=+09:00|-05:00|local] [weekend=sat,sun|none] [calendar=shared|none] HH:MM-HH:MM:<kind> ...` 定义时段梯子（`kind` 为 `a/n/m/c/b/x/h/p`，分别对应集合竞价、不可撤竞价、撮合分钟、连续、休市、收盘竞价、盘后、盘前；结束早于开始表示跨零点），再在 `instruments.conf` 里用 `session=<id>` 绑定到任意数量合约。`tz` 以会场本地时区写时段，构建日历时按会场本地日期判断周末/节假日，再把与服务器日历日相交的时段裁剪到服务器日；服务器位于会场以西（如纽约服务器上的 A 股早盘落在服务器周日晚上）也不会误判休市；`weekend` 指定当作周末关闭的星期（默认 `sat,sun`，中东会场可写 `fri,sat`，`none` 表示每天开市）；`calendar=shared` 才共享 `run/calendar.conf` 的节假日，默认 `none` 避免把国内假日套到海外会场。控制台启动、重载、热更新或新增合约时会重建并发布时段帧；XTP/CTP 交易网关同样从部署的 `run/sessions.conf` 与 `run/instruments.conf` 读取 `session=` 绑定（可用 `PITLANE_SESSIONS_CONF` / `PITLANE_INSTRUMENTS_CONF` 覆盖路径），因此手工单与绕过控制台的策略单使用同一份会场时段，无需为每个新柜台重写调度逻辑，新适配器也可直接调用 `VenuePhaseCache::bind_profile` 注入自己的时段。模板见 `conf/sessions.conf.example`；`instruments.conf` 里同时写 `session=<profile>` 时优先使用它，再回退到按类别与代码推导的内置档。

自动风控与策略熔断均可配置开关和阈值，热重载 `run/ops.conf` 即生效；控制台「风控」页的「熔断策略」卡片通过 `GET/POST /api/risk/breaker` 查看当前生效值、修改参数，并在保存后写回 `run/ops.conf` 与触发热重载，无需重启进程：

- 自动风控守护（1 Hz）由 `risk_guard` 总开关控制，设 0 时不产生自动阻断/熔断，手动「熔断/解除熔断」仍独立有效；`max_daily_loss`、`max_drawdown_ppm`、`max_reject_ppm` 各自为 0 时关闭对应规则（拒单率规则要求至少 20 笔柜台委托，达到阈值执行 `BlockNew`，达到一半只告警）；`max_daily_loss`/`max_drawdown_ppm` 触发的 `Halt` 会全撤并锁存，`/api/control` 的 `resume_risk` 同时清除 `RiskGuard` 锁存与 RMS halt；`stale_tick_us = 0` 关闭过期行情/`md_up` 检查。`max_jump_ppm` 属于单品种市场安全阶梯，设 0 关闭。
- 策略连续拒单熔断由 `strategy_breaker` 开关、`strategy_reject_limit`（连续拒单次数，默认 20）和 `strategy_pause_us`（冷却微秒，默认 30,000,000）控制。它覆盖内置 `--full` 策略和控制台 `strategies.conf` 中每个策略实例（配对与单腿策略均计入拒单），实例之间互不影响；手工委托不受此熔断影响，`stop` 后重新 `start` 会重置该实例的熔断状态。设 `strategy_breaker = 0` 或重载关闭后，暂停门立即失效。

有两个阈值会实际采取动作，而不仅是通知：

- 被拒绝的委托在到达交易场所之前就被拒绝。原因通过 `msg` 返回（`rejected: qty 11 > max 10`），页面会弹出提示；同样的原因会以 `reject` 类型写入 `/api/alarms`。
- `run/ops.conf` 中的 `max_jump_ppm` 驱动市场安全分级处置。波动达到阈值的三分之二时发出警告。达到阈值时，中心会在所有网关上撤销该产品的全部委托，停止该产品的交易网关，写入审计记录，并触发 `jump` / `critical` 报警。超过 `stale_tick_us` 的过期行情遵循同样的处置流程。模拟回放不受此限制。

风险页还会暴露实时的 `Rms`：`GET /api/risk/limits` 读取当前的 `max_order_qty`、`max_order_notional`、持仓、当日名义金额、每秒委托数、实盘委托、价格带、tick 和手数限制，以及 `halted` 和 `precheck` 标志；`POST /api/risk/limits` 覆盖其收到的字段。被接受的更新会写入 `run/risk.limits` 并在启动时加载，因此重启不会悄悄恢复编译时的默认值；若要如此，请删除该文件。手工委托和策略子单共享这些限额。直接发布到 desk 环形缓冲的委托被视为可信生产者并跳过 `Rms`，这是有意设计的分层边界。

清算页读取 `/api/clearing`：入金、出入金、收入与支出、申购与赎回、现金余额、已实现与结算时已实现、两种基准下的浮动盈亏、佣金与印花税、保证金、市值、权益、结算权益、可用资金、当日与累计盈亏、份额、单位净值 / 累计净值 / 峰值 / 回撤、成交笔数、成交额，以及与 `Pms` 的逐产品核对，全部以整数货币单位计。每一行把多头/空头拆分为当日和昨日。页面还会显示最近四个已结算日、最近八笔资金流水，以及费用拆分（管理费、托管费、销售费、融资利息）。`GET /api/clearing/history?days=N` 最多返回 32 条日记录，`GET /api/clearing/period` 把环形缓冲折叠为当日、七日、三十日和年初至今盈亏。流水表来自 `/api/clearing/trades?acct=1`，快照按钮会写出 `run/clear-YYYYMMDD-<mode>.csv`（TOTAL 加上逐产品行，共 29 列，最后四列是累计净值、收入、支出和净流入）。日终结算按钮请求 `/api/clearing?settle=1`，它按结算价标记未平仓头寸，写出同一文件，并滚动日计数器；累计字段保持不变。现金表单把 `{acct,action,amount,ccy}` POST 到 `/api/clearing/cash`，交易线程会在下一次心跳时应用。

公司行为、费用计提、份额变动和对账单核对使用各自的表单与端点：`POST /api/clearing/corp`（含代扣税的现金分红、送股、拆并股，按 `event_id` 幂等）、`/api/clearing/expense`（`mgmt`、`custody`、`sales`、`other`、`interest`；负数金额表示冲正）、`/api/clearing/shares`（按变动前单位净值进行 `subscribe` 或 `redeem`）以及 `/api/clearing/reconcile`（`statement_a`、可选的 `statement_b`、`qty_tol`、`money_tol`；写出 `recon-YYYYMMDD-HHMMSS-<mode>.csv`）。这四项都需要清算权限，并在需要时排队到交易线程。运维页读取 `/api/host/health` 以获取宿主采样、限额、等级、触发位和心跳时长；CPU、内存、磁盘和 fds 在达到限额的 80% 时告警，在 100% 时升级为严重，心跳超过两秒会触发其对应的位。CPU 占比分成 user、system、idle 与 iowait 四项，其中 iowait 是从 idle 里取出来的，而不是并进 idle：下单路径与 WAL 或 tape 共用设备时，机器可能一边显示「95% 空闲」一边卡住。`run/ops.conf` 的 `mon_iowait_ppm` 设置该阈值，默认 0 表示不监控。

`GET /api/roles` 从共享块读出各角色的心跳年龄，显示在进程清单下方。它存在的原因是 supervisor 只看 `waitpid`：
角色退出会立刻被发现，而还活着却卡住的角色 pid 照样有效，在不再产生成交的同时看起来完全正常。从未写过心跳的角色
显示为 `unknown`（未运行，不是故障），所以单进程台面显示空表而不是常驻一条故障；`run/ops.conf` 的
`role_stale_us` 决定静默多久算卡住（默认五秒，而心跳至少每秒写一次）。在模拟回放中核对结果为零，因为 `Rms` 和清算使用与策略相同的做空规则。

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

当至少一个父单完成、至少一个子单成交、WAL 回放计数与追加计数一致、快照最新序列与已发布序列一致，并且 OMS 和 PMS 都持有行时，一次运行即为 `PASS`。摘要会打印 OMS/EMS/PMS 计数器、因子值与评估、WAL/快照状态，以及行情/回报的尾部分位数。

`run/` 下创建的文件：

- `flow.wal` — 父单标记、意图、确认和成交的框架式追加日志。
- `flow.snap` — 流程状态的跨进程只读快照环形缓冲。
- `wire.log` — 与 T2T 模式相同的进度日志。

实盘故障会在 `run/wire.log` 中连同柜台错误 id 一起报告。CTP 常见情况：密码过期（`141`）、密码错误（`3`）、缺少认证、合约在当前交易时段不交易，或结算未确认（`90`）。XTP Pro 常见情况：交易登录认证服务器失败（`12100010`）、行情登录认证服务器失败（`12110001`）、客户端编号冲突或无效、股东账户与市场不匹配；登录失败时日志会显示 `[td] login fail`/`[md] login fail` 及 SDK 的 `error_id`/`error_msg`。

SimNow 会定期使密码过期。当交易 front 返回 `141` 时，在 `conf/adapters/ctp.conf` 中设置 `new_password`（至少 10 个字符且包含 3 种字符类型）。网关会以 `ReqUserPasswordUpdate` 响应，然后用新密码重新登录。成功后，用新值替换 `password` 并删除 `new_password`；账户密码确实会改变，因此请更新使用同一账户的任何其他工具。

合约列表必须包含 front 所报告交易日仍在挂牌的合约（例如 2026 年底的 `au2612,ag2612`）；已到期合约可以成功订阅，但永远不会产生 tick。
