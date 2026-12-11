# pitlane-trading

基于 pitlane 内核的自包含模拟/实盘交易控制台：MD → 策略 → 真实 IOC → TD 接受，并具备本地/闸门/往返 T2T。

它是 pitlane 代码树中可运行的程序，同时也是一个独立的 CMake 项目。它既可以作为 pitlane 的子目录构建，也可以独立地针对 pitlane 源码树或上游仓库构建。

## 控制台

每个面板读取的都是 C++ 调用所用的同一批环形缓冲、订单簿和策略槽位；手工委托与策略委托共享同一条 `Rms` → `Oms` → `Pms` 链路。以下画面来自一次模拟运行，包含一个配对价差实例、三个因子实例、一个已完成的研究网格、一次已完成的回测以及已加载的块式 tape：

| 策略 | 研究 |
| --- | --- |
| ![策略页](../doc/images/console-strategies-zh.jpg) | ![研究页](../doc/images/console-research-zh.jpg) |
| ![回测页](../doc/images/console-backtest-zh.jpg) | ![数据页](../doc/images/console-data-zh.jpg) |
| ![运维页](../doc/images/console-ops-zh.jpg) | ![交易页](../doc/images/console-trade-zh.jpg) |
| ![产品页](../doc/images/console-product-zh.jpg) | ![信用页](../doc/images/console-credit-zh.jpg) |

## 交易、算法、组合与信用面板

交易页包含直接 IOC 委托、盘口深度、行情板、成交进度流水以及全部撤单。委托搜索框会查询柜台合约目录（`GET /api/instruments/search`），因此输入 `au`、`ag 2612` 或合约名称即可列出候选合约及其交易所、产品类别、tick 和乘数。交易网关在账本核对完成后用 `ReqQryInstrument` 拉取一次该目录，并与引擎进程共享。尚未订阅的候选项仍可选择：选中后会调用 `POST /api/instruments/subscribe`，行情进程分配下一个名称、完成订阅并发布该席位；随后控制台即可显示其行情与深度。订阅容量受行情源 1024 个名称的表限制，由上游决定使用多少。模拟模式没有柜台，因此搜索会回退到配置中的名称。算法页包含目标持仓篮子，以及一个 TWAP/VWAP 委托和两个执行委托。VWAP 委托接受一条紧凑的正成交量曲线（最多 16 段）和一个稀疏阈值；服务端在开盘时一次性展开累计排程，因此每次切分都是一次点查，而不是逐次切分相除。每分钟数量低于一手五分之一的父单会被合并进少数几个更宽的时间窗，而不是拆成大量碎片。组合页包含配对委托、组合包和文件导入：

- **篮子净额** 使用 `order/netting.hpp` 折叠其下方的行。范围可以是账户与柜台、单账户跨柜台，或同一名称跨账户；净额向下取整到手数，余数保留在回报中而不会发送到交易场所。预览显示毛额、净额、对冲数量和手数余量；发送时每条净额腿提交一笔 IOC。
- **解锁持仓** 取单一名称上的可卖多头和可平空头，并用 `order/unlock.hpp` 将其配对至较小的一侧。一键发送数量相同的一笔卖出和一笔买回；对剩余数量重复操作即可完成释放。单笔上限（clip）会限制每条腿，手数余量会被回报。
- **配对委托** 在一次操作中先发送腿 A 再发送腿 B。`fx_ppm` 仅在价差预览中把腿 B 换算为腿 A 的币种；CTP 期货以单一币种结算，因此不会对发往柜台的委托价格做换算。
- **文件委托** 读取 CSV、TSV 或 JSON 文件或粘贴的文本，并在发送前预览解析结果。每行包含名称、方向、数量和价格；价格以元为单位，发出时会换算为 `px`，JSON 中的 `px_1e6` 按原值使用，表头行会被跳过。发送时通过 `POST /api/order` 为每行提交一笔直接 IOC，并统计闸门接受的行数。
- **产品工作区** 是一个带类别选择器（期货、股票、港股、期权、ETF、债券、美股）的标签页。它按合约类别过滤行情、持仓和委托，复用直接委托与风控闸门，并在盘口旁绘制深度图。
- **信用** 读取各账户的信用条款，并通过 `POST /api/order` 提交证券信用业务轴（biz 1–6）。

端点包括 `POST /api/netting`、`POST /api/unlock`、`POST /api/pair/order`，以及用于文件行的 `POST /api/order`；除非某行自带账户，否则都使用会话账户。环境切换已由登录模式（`paper` 或 `live`）决定。目标篮子每个周期都会重新发出未成交的缺口，因此不需要单独的回补计数器。融券额度查询是券商权益类 API，CTP 没有对应接口；信用页改为显示 `credit.conf` 中的条款。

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
  tests/                   # cluster, CTP, recovery, tape and restart checks
  adapters/adapter.hpp     # adapter selection + conf location
  adapters/gateway.hpp     # LiveMd / LiveTd contract shared by every venue
  adapters/registry.*      # name -> factory dispatch
  adapters/ctp/            # CTP futures gateway on MdEngine and TdClient
  adapters/option/         # CTP stock-option gateway (same sources, ctp_sopt namespace)
  adapters/macli/          # maCli stock gateway (market data + trading)
  adapters/fix/            # QuickFIX FIX 4.2 Hong Kong trading gateway
  adapters/ctp/config.hpp  # CTP-only settings (account, fronts, auth)
  adapters/market_view.hpp # venue-neutral market board for the console
  third_party/ctp/         # vendored official CTP API (_se headers + Linux libs)
  third_party/ctp_sopt/    # vendored CTP stock-option API
  third_party/macli/       # vendored maCli C/C++ API
  third_party/quickfix/    # vendored QuickFIX 4.2 headers + shared object
  conf/paper.conf          # center loop, no broker
  conf/cluster.conf.example # one daemon per host; peers and replicated edges
  conf/live.conf.example   # venue-neutral live conf (adapter = ctp)
  conf/live.conf           # local live conf (gitignored)
  conf/adapters/ctp.conf.example
  conf/adapters/ctp_sopt.conf.example
  conf/adapters/macli.conf.example
  conf/adapters/fix.conf.example
  conf/adapters/fix_session.conf.example
  conf/adapters/FIX42.xml  # QuickFIX data dictionary used by the FIX session
  conf/adapters/ctp.conf   # local CTP secrets (gitignored)
  run/                     # flow_*, desk.bin, mp_share.bin, wire*.log (gitignored)
  client/                  # web console: index.html, assets/app.css, assets/js/{main,dock}.js
  README.md
```

控制台页面位于程序旁的 `client/index.html`，样式表位于 `client/assets/app.css`，ES 模块脚本位于 `client/assets/js/main.js`。构建时会记录 `client` 路径，程序在运行时还会探测 `client`、`../pitlane-trading/client`、`../client` 和 `web`，因此只有在页面被移动到其他位置时才需要 `--web-root`。内置 HTTP 服务器会从该目录提供 `/assets/...`，并同时提供内存中的 `index.html`。

Account、各引擎和 `WireLog` 都是 pitlane 框架类型。`Account` 与交易场所无关，只包含合约和运行时路径。`adapters/` 存放各交易场所的网关；每个子目录都继承该库，与一个柜台通信，并拥有自己的配置。`adapters/ctp/` 是内置实现：系统配置写入 `adapter = ctp`，CTP 相关键（broker、investor、password、app id、auth code、fronts）从同目录下的 `conf/adapters/ctp.conf` 加载。其余内置柜台为 `ctp_sopt`（股票期权）、`macli`（A 股股票，行情+交易）和 `fix`（港股 FIX 交易）。另一个交易场所就是一个同级目录，拥有自己的 `config.hpp`、在 `kAdapterNames` 中的名称，以及配置中的 `adapter = <name>`；`adapter_conf = FILE` 会覆盖默认的 `<conf dir>/adapters/<name>.conf`。宿主只读取 `adapter` 和 `adapter_conf`，从不解析适配器私有键。`mode = paper` 运行交易中心（`Center` + `TapeMd` + `PaperVenue`），不使用经纪商。`mode = live` 使用同一 desk 和选定的网关。进度写入 `run/wire.log`。

```bash
../build/pitlane_trading conf/paper.conf
```

`pitlane_trading_bench` 在无经纪商库的情况下对该模拟交易中心计时。它还会检查 scale、lap 和 histogram 辅助函数，并对环形缓冲、订单闸门和模拟交易场所内的一次调用计时。启用测试后，`ctest` 会将其作为 `trading_bench` 运行。

```bash
cmake --build build -j --target pitlane_trading_bench
./build/pitlane_trading_bench
```

## 构建

CTP 的 `_se` 头文件和 Linux 共享库位于 `third_party/ctp`（包版本 `v6.7.13_20260225`）。将 `PITLANE_TRADING_CTP_API_ROOT` 指向另一个已解包的 `_se` 包即可覆盖。股票期权、maCli 和 QuickFIX SDK 分别位于 `third_party/ctp_sopt`、`third_party/macli` 和 `third_party/quickfix`，对应根路径为 `PITLANE_TRADING_OPTION_API_ROOT`、`PITLANE_TRADING_MACLI_API_ROOT` 和 `PITLANE_TRADING_FIX_API_ROOT`。可用 `PITLANE_TRADING_OPTION`、`PITLANE_TRADING_MACLI`、`PITLANE_TRADING_FIX` 单独关闭某个网关。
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

独立配置只构建库：其测试、共享库和 C ABI 均关闭。使用 `-DPITLANE_TRADING_BUILD_TESTS=ON` 打开控制台自身的检查，并运行 `ctest --test-dir build-trading`。

## 运行

```bash
cd pitlane-trading
cp -n conf/live.conf.example conf/live.conf
cp -n conf/adapters/ctp.conf.example conf/adapters/ctp.conf   # 填 password

# 股票期权：adapter = ctp_sopt
cp -n conf/adapters/ctp_sopt.conf.example conf/adapters/ctp_sopt.conf

# A 股股票：adapter = macli
cp -n conf/adapters/macli.conf.example conf/adapters/macli.conf

# 港股 FIX：adapter = fix
cp -n conf/adapters/fix.conf.example conf/adapters/fix.conf
cp -n conf/adapters/fix_session.conf.example conf/adapters/fix_session.cfg

../build/pitlane_trading --full conf/live.conf
```

可选：`PITLANE_CTP_PASSWORD` / `PITLANE_CTP_INVESTOR`（或 `SIMNOW_*` 别名）会覆盖适配器配置，`PITLANE_WORK_DIR` 会覆盖 `work_dir`。

运行时文件只写入 `./run`（或配置中的 `work_dir`）。

## 多进程实盘宿主

`--mp` 在一个 desk 上运行角色拆分，而不是由单个进程运行所有路径：

```
md              CTP market data -> desk quotes, shared market board
strat           desk quotes -> strategy -> desk intents          (optional, one per seat)
engine          desk intents -> risk/OMS/PMS/RMS -> desk orders; web console
td              desk orders -> CTP trader -> desk reports and ledger
app-host        run/apps.conf 中 exec= 行；托管应用的启停与重启
collector-host  gateways.conf 中 collector 行的子进程（可选）
```

策略是一等进程边界。账户配置中设置 `strategy = remote` 后，引擎不再根据自身信号开父单，而是消费每个席位的 `seat_intents` 通道；每个意图——无论来自 C++ `strat` 角色还是通过 C ABI 的 Python 进程——在到达 `orders` 之前仍会经过与手工委托相同的盘前风控和 OMS。`strategy_seats = N`（取值 1..8）会在引擎宿主上运行 N 个策略进程：每个席位只写自己的意图通道，因此席位之间不会争用；行情和执行回报只在广播的 `quote_lites` / `strat_reports` 镜像上发布一次，每个席位用自己的游标读取。因此缓慢或失效的席位不会阻塞引擎或其他席位。使用默认的 `strategy = local` 时，引擎保留其原有的进程内因子策略。

监管进程会一次性格式化 desk 和共享块，按角色各 fork 一个进程并传入 `--role md|engine|td|app-host|strat`（当 `gateways.conf` 声明了 collector 行时还会启动 `collector-host`），并在收到 `SIGINT`/`SIGTERM` 时一起停止它们。`app-host` 负责本机的 `exec=` 行，`collector-host` 负责本机的 collector 子进程。当策略为远程模式时，它会 fork `strategy_seats` 个 strat 子进程，每个都以 `--role strat --seat <i>` 启动。由于席位通道导致 desk 布局版本变化，升级后现有的 `desk.bin` 需要以 `--reset-desk` 启动一次。
角色也可以由外部监管进程运行：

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

### 模拟多进程与多个策略席位

模拟账户可以在没有经纪商的情况下驱动同样的角色拆分。设置 `mode = paper` 和 `adapter = paper`（行情角色可用 `tape`）、`strategy = remote` 以及 `strategy_seats = N`。每个策略席位都是一个拥有自己意图通道的进程；`--seat i` 选择席位，引擎会消费全部 N 条通道。按如下方式运行一个宿主：

```bash
../build/pitlane_trading --role engine --reset-desk --web 8080 conf/paper_role.conf
../build/pitlane_trading --role md conf/paper_role.conf
../build/pitlane_trading --role td conf/paper_role.conf
../build/pitlane_trading --role strat --seat 0 conf/paper_role.conf
../build/pitlane_trading --role strat --seat 1 conf/paper_role.conf
```

Python 客户端可以占用另一个席位，而无需启动 `strat` 进程：

```python
with pitlane.Desk.open("run/desk.bin", seat=2) as desk:
    desk.insert(1, 1, ask_px + 8, 1, acct=1, style=pitlane.STYLE_IMMEDIATE)
```

跨机器时，在每台宿主上运行 `pitlane_consensus`，使用相同的对等节点，并为每台宿主的 work dir 各准备一份账户配置。引擎宿主还运行策略（`local_roles = engine strat`、`order_in`、`report_out`、`quote_in`），交易宿主运行 `td`（`order_out`、`report_in`、`quote_in`），行情源宿主运行 `md`（`quote_out`）。行情绕过日志，直接到达引擎和模拟网关；委托和回报则经过复制日志。同机部署的模拟网关使用自己的行情读取位，因此它与引擎都能看到每个 tick。

日志按席位划分（`wire-strat0.log`、`wire-strat1.log`、……），并且由于席位通道导致 desk 布局版本变化，升级后现有的 `desk.bin` 需要以 `--reset-desk` 启动一次。

desk 在启动时从不 unlink。已有的 desk 会被复用；`--reset-desk` 会将其清空，且它是唯一应在没有角色挂接时执行的操作。主配置里的 `[desk]` 软容量（环深、信号架槽位等）只在 desk 首次格式化或 `--reset-desk` 时写入环内；改容量必须先停角色再 `--reset-desk`。交易台自身几乎没有额外的定容旋钮（子表与适配器缓冲仍是编译期常量）。共享块（`run/mp_share.bin`）承载行情板、md 延迟账本、角色心跳和网关游标。交易网关会把已批准委托的游标持久化到那里，因此重启既不会重发已发送的委托，也不会让引擎阻塞在未确认的槽位上。每次引擎启动都会预留一个新的 tag 序列块，因此重启生成的 tag 不会与上一进程生成的 tag 冲突。

Web 控制台保留在引擎进程中，因为它检查的是同一份 OMS/PMS/RMS 订单簿；HTTP 服务器运行在独立线程上，因此慢客户端永远不会触及交易循环。在多进程宿主中，`/api/depth` 和行情面板读取共享行情板，账本通过 desk 环形缓冲从交易网关到达。日志按角色划分（`run/wire-md.log`、`wire-engine.log`、`wire-td.log`、`wire-strat<i>.log`），因为多个进程不能交错写入同一文件。

网关在每次发送前写入 `run/orders.idx`：一张固定表，把本地 tag 映射到柜台句柄（front、session、order ref、exchange system id），并记录已登记的数量。登录和结算确认后，它会流式查询当日的委托和成交：每一行到达时都与索引匹配，因此拥有数千笔委托或成交的交易日不需要固定的暂存缓冲区，也不会丢弃落在某一页之后的活动记录。它会接管仍然有效的记录，结束柜台已关闭的本地记录，并为上一网关从未送达的任何成交定价。不带本地 tag 的活动委托会被上报，并且仅当针对本进程单独交易的账户设置了 `recover_cancel_orphans` 时才会被撤销。新委托在核对完成前保持阻塞；无法打开索引的网关会拒绝这些委托，而不是盲目交易。`recover_timeout_ms` 限制每次尝试的时长；失败的尝试会退避并自行重试，在多次失败后显著升级，同时新委托仍保持阻塞。被保留的孤儿委托会升级为严重报警；设置 `recover_orphan_grace_ms` 后，一旦该时间窗过去就会撤销它们。

重启后的引擎会释放其积压，等待网关的核对标记和持仓快照，然后把活动记录接管进 OMS/EMS，并登记柜台报告的成交差额。持仓快照是权威来源，被接管的委托携带其柜台成交数量而无需再次应用 PMS，因此完整重启不会重复计算。仅网关重启会推进共享 epoch；仍在运行的引擎会看到它，重新暂停新的父单，并针对持久化记录进行核对，而不是基于过时的订单簿交易。这一轮还会关闭网关离开期间柜台已结束的子单。暂停仅在接管完成后解除；当控制台驱动同一进程时，还要等到账本持仓快照被填充之后。核对失败会让策略保持暂停，并体现在日志和共享恢复计数器中，孤儿活动委托会触发控制台报警。当部署按进程运行一个柜台账户时，`conf/adapters/ctp.conf` 中的 `acct` 指定网关、引擎和控制台所依据的本地账户。

逐委托 T2T 和尾部直方图只在单进程路径（`--full`、`--serve`、`--bench-hot`）中保留：各角色不共享 TSC 采样，因此网关回报携带计数器和成交，但不携带跨进程延迟时间戳。

## 全流程验证

`pitlane-trading` 是使用 pitlane 核心的应用：网页控制台 + 精简命令行。因子研究、历史回测、控制台单腿策略页，以及多进程策略席位，共用同一条 `FactorStrategy`。`FullFlow` 只做 OMS / 风控 / 控制台下单宿主（以及无界面 `--full` 的 EMS 集成），不再充当标准研究回测路径。

命令行 `--backtest` / `--research` 与多进程策略席位共用同一条 `FactorStrategy`：

```
tape quotes -> FactorStrategy (SameSession / SameEngine) -> Intent
  -> 席位环（mp）或即时成交（命令行 / 控制台回测）
```

`--backtest --maker`（以及控制台回测的「被动做市」模式）走 `order/queue_policy.hpp`：在盘口挂一笔被动单，按队位决定持有 / 改价 / 撤单，成交后翻边。深度 `.mbo` tape 用订单簿队列撮合；行情 tape 用 `last_px` 合成成交触发。`--maker-cooldown-us`（默认 0，实盘建议 1000）限制同一做市单的撤补频率；控制台回测页在「被动做市」下显示同一个冷却参数。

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

交易网关在账本核对后用 `ReqQryInstrument` 查询一次，并把合约目录发布到共享块，因此控制台和策略无需静态文件就能搜索整个柜台合约全集（SimNow 上约 17k 行）。选中搜索结果会提交 `/api/instruments/subscribe`；行情源分配下一个席位、调用 `SubscribeMarketData` 并发布该名称，因此所选合约在委托发送前就有行情。取消订阅会释放席位，行情源会在两秒宽限期后回收该行。订阅数量受行情源固定的 1024 个席位限制。

柜台只会推送行情源已订阅的代码。全市场筛选需要外部行情源或录制的 tape；仅凭合约目录只能得到代码和合约要素，没有价格。`conf/adapters/ctp.conf` 中的 `ctp.acct` 必须等于 `accounts.conf` 中该 live 行的数字 id（文件顺序 + 1）；当启用控制台且该 id 不是资金账户时，启动会拒绝交易。

### 研究循环

`--record` 从 CTP 回调线程（实盘）或模拟交易中心接入行情流，将其推入一个有界环形缓冲（满则丢弃并计数，绝不阻塞），并由写线程刷新为 CSV；`close()` 会 fsync 并把 `FILE.tmp` 重命名为 `FILE`。四个阶段共用上述 tape 格式：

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

一个进程对应一个柜台。可在同一宿主上用不同的 `work_dir`/`collector_name` 运行多个，或把每个放到各自的宿主上；它们之间不会争用。目前只解码期货深度这一种行情。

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

`--md-export` 是从 `.plmd` 到 v2 CSV tape 的离线桥梁，而 `--research` 和 `--backtest` 已经能读取后者。它会遍历采集器目录，按合约拆分为多个 CSV，按单调接收时钟排序以保持夜盘的真实顺序，并从成交量增量推导 `last_qty`。没有有效盘口顶部的行会被跳过。

```bash
# 1. collect (console or standalone), then export one CSV per instrument.
../build/pitlane_trading --md-export data/md_raw --out data/csv

# 2. research on one instrument, then backtest the same product.
../build/pitlane_trading --research --tape data/csv/au2612.csv --out run/research.conf conf/live.conf
../build/pitlane_trading --backtest --tape data/csv/au2612.csv --study run/research.conf conf/live.conf

# 3. live uses the identical research.conf and strategy path.
../build/pitlane_trading --full --study run/research.conf conf/live.conf
```

`--md-export` 既接受单个 `.plmd` 文件，也接受采集器目录树。当输入只有一个合约时，`--out` 可以是文件路径；有多个合约时必须是目录。除了每个 `<code>.csv`，它还会写出 `<code>.prints.csv`（`exch_us,px,qty,aggressor,volume,turnover,seq`），包含每条重建的成交，按同一接收时钟排序，因此微观结构研究可以看到每一笔交易，而研究和回测继续读取快照 tape。控制台 API 以 `POST /api/md-export` 暴露同一步骤，请求体为 `{"src":"...","out":"..."}`，返回 `rows`、`prints`、`files` 和 `instruments`；现有的 `/api/research` 和 `/api/backtest` 通过 `"tape":"..."` 接受生成的 CSV，因此整条链路都可以从控制台（数据页）驱动，无需 shell。导出在独立进程中进行时，控制台 Web UI 和所有其他角色保持运行。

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

| 行情 | 交易 |
| --- | --- |
| ![行情页](../doc/images/console-market-en.jpg) | ![交易页](../doc/images/console-trade-en.jpg) |
| ![风险页](../doc/images/console-risk-en.jpg) | ![清算页](../doc/images/console-clear-en.jpg) |

- `test` — 使用 `tape`/`paper` 网关以及标记为 `test` 的账户。这正是 `pitlane-trading` 所运行的。
- `live` — 使用 `ctp` 网关以及标记为 `live` 的账户。只有当经纪商钩子被链接进来时，`ctp` 网关才可启动。

模式在会话期间固定。页头会显示“测试/实盘”徽标，`/api/gateways`、`/api/accounts`、`/api/status`、`/api/alarms` 和 `/api/clearing` 只返回该模式的数据。指定另一模式的网关或资金账户会返回 `409`，因此一个控制台无法从测试登录动用实盘资金。

标签页按角色出现：viewer 可见行情、风险和运维；trader 增加委托；risk 增加控制、报警和清算；ops 增加网关启停；admin 增加账户。除 `login` 和 `health` 外，每次 `/api/*` 调用都需要 bearer token，因此远程读取者只能在可信网络上使用 `--web-bind 0.0.0.0`。委托价格为 `0` 时，会取该品种最新 tick 的反方向；如果中心没有该品种的 tape，则返回 `rejected: no quote for name N`，而不是假装成交。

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

控制台不按浏览器时钟猜交易时间。`GET /api/session` 发布每个时段档的日内阶梯，以及当前可见标的所处的阶段：开盘集合竞价前、集合竞价、撮合后冻结窗口、连续竞价、午间休市、收盘集合竞价、盘后固定价格或休市。阶梯来自 `run/calendar.conf`、`run/instruments.conf` 的 `session=` 与品种类别，因此 A 股、科创板/创业板、场内期权、港股（含半日市）、商品期货（夜盘收盘按品种）、中金所股指与国债期货各有自己的时段。

顶部胶囊显示阶段，委托卡横幅同时给出下次开市时间并在休市时禁用「下单」，`/api/order`、`/api/basket`、`/api/algo` 与净额执行会直接返回 `409` 与原因，而不是把柜台必然拒绝的单发出去。集合竞价与盘后固定价格阶段会拒绝市价单，因为这两段只有一个成交价。撤单从不拦截，本版本未建模的品种也不会被拦截。`run/ops.conf` 的 `session_gate` 与 `session_auction_price` 可分别关闭这两条规则。

```
# run/calendar.conf
holiday = 20261001, 20261002
halfday = 20261224, 20261231
```

`run/accounts.conf` 的格式为 `account = <id> <display> <class> <ccy> <cash> <test|live>`，其中 cash 以 1e-6 货币单位计；`run/gateways.conf` 的格式为 `gateway = <id> <md|td> <adapter> <acct> <auto> [test|live] [conf=<adapter.conf>]`。交易行可以自带 `conf=`，因此一个宿主可以用不同的经纪商会话运行多个柜台；一个柜台可以服务多个资金账户，委托会按所选账户路由。当各角色通过 `--cluster` 运行在不同机器上时，同一控制台和路由仍然适用；控制台会叠加每台宿主上报的网关状态。
`run/instruments.conf` 的格式为 `instrument = <name> <class> <ccy> <tick> <mult> <margin_ppm> <fee_ppm> [min_fee=N] [stamp_ppm=N] [short=1] [gw=<id>] [close_fee_ppm=N] [close_today_fee_ppm=N] [fx_ppm=N]`，其中 `min_fee` 以整数货币单位计。`close_fee_ppm` 覆盖平仓（平昨）的手续费，`close_today_fee_ppm` 进一步覆盖平今手续费（`-1` 表示回退），`fx_ppm` 是从产品币种到账户基础币种的汇率（`0` 表示 1:1 并标记 `fx_missing`）。示例附带 8 个产品，涵盖 A 股、港股、期货、期权、美股、ETF 和债券，因此行情页可以按类别分组。产品 1 是期货（`short=1`），因为模拟策略会卖出它；没有 `short=1` 的产品不能卖出超过其净多头，`Rms` 会在委托确认中说明这一点。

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

实盘故障会在 `run/wire.log` 中连同 CTP 错误 id 一起报告。常见情况：密码过期（`141`）、密码错误（`3`）、缺少认证、合约在当前交易时段不交易，或结算未确认（`90`）。

SimNow 会定期使密码过期。当交易 front 返回 `141` 时，在 `conf/adapters/ctp.conf` 中设置 `new_password`（至少 10 个字符且包含 3 种字符类型）。网关会以 `ReqUserPasswordUpdate` 响应，然后用新密码重新登录。成功后，用新值替换 `password` 并删除 `new_password`；账户密码确实会改变，因此请更新使用同一账户的任何其他工具。

合约列表必须包含 front 所报告交易日仍在挂牌的合约（例如 2026 年底的 `au2612,ag2612`）；已到期合约可以成功订阅，但永远不会产生 tick。
