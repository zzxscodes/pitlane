# pitlane API

本文是调用说明；项目介绍见仓库根目录的 `README_CN.md`。

包含一个头文件：

```cpp
#include "pitlane/pitlane.hpp"
```

所有名字都位于命名空间 `pitlane` 中。静态链接 `libpitlane.a`，或用 `-lpitlane` 链接动态库；动态库的 soname 为 `libpitlane.so.1`。两种链接方式共用同一套头文件。

发行版本由 `kVersion` 给出，当前为 1.0.0，并拆分为 `kVersionMajor`、`kVersionMinor` 和 `kVersionPatch`。`kDeskVersion` 是 desk 映射文件的布局版本，当前为 22；`kYardVersion` 是独立的标的/行情池布局版本，当前为 2。某次新发行可以不改动其中任一布局版本。

带左侧分节导航的静态网页位于 `doc/site/zh/`（由 `python3 doc/gen_site.py` 生成）。请打开本地的 `doc/site/zh/index.html` 或 GitHub Pages 站点；直接访问 `github.com/.../blob/...` 只能看到源码。启动期设置见 **启动配置**。

头文件分置于 `pitlane/desk/`、`pitlane/book/`、`pitlane/order/`、`pitlane/clear/`、`pitlane/match/`、`pitlane/strat/`、`pitlane/time/`、`pitlane/study/`、`pitlane/feed/`、`pitlane/net/`、`pitlane/util/` 和 `pitlane/host/` 各目录下；`version.hpp` 与 `pitlane.hpp` 位于同一层。下文各表的路径中已标明所属区域。柜台适配层（`adapters/ctp/decode.hpp`、`adapters/ctp/book.hpp`、`adapters/ctp/fanout.hpp`、`adapters/xtp/mapping.hpp`、`adapters/xtp/decode.hpp`、`adapters/market_view.hpp`）在 `pitlane-trading/` 中，不随核心库安装；其他柜台置于同级的 `adapters/<name>/` 目录，由配置中的 `adapter = <name>` 选择。

价格和数量均为整数，时间以微秒计，方向 1 表示买入、2 表示卖出。普通拒绝通过 `false`、负数或非 `Why::None` 的 `Why` 返回，不抛出异常。环或队列写满时，本次写入失败，已有内容保持不变。

## 架构

![pitlane 核心架构：进程围绕一块共享内存 desk 运行](images/architecture-zh.svg)

一块文件映射（`PITLANE1`，`kDeskVersion` 22）承载所有环以及资金、持仓行。只有魔数与布局都匹配时，`desk_view` 才会挂接；挂接后每条环只有一个写入者，每个读者各有自己的读取位置。`FanRing` 满时写入失败、环内容不变；`BroadcastRing` 会回收最旧槽位，被套圈的读者直接跳到最新消息，不会读到撕裂的消息体。下文依次介绍映射文件、消息的发布与读取、会话循环的运行，以及如何把委托送入纸面撮合。

## 历史行情 Parquet

`pitlane/study/parquet.hpp` 提供可选的历史行情 Parquet 适配：`parquet_available()`、`parquet_write_quotes` / `parquet_write_events`、`parquet_read_quote_meta` / `parquet_read_event_meta`、`parquet_load_quotes` / `parquet_load_events` 以及带时间过滤的 `parquet_read_quote_page` / `parquet_read_event_page`。quote 列为 `exch_us, local_us, name, bid_px, ask_px, last_px, bid_qty, ask_qty, last_qty, phase`，event 列为 `exch_us, local_us, seq, id, px, qty, aux, aux2, aux3, aux4, name, kind, last, side, act`；footer 写入 `pitlane.format`、`pitlane.schema_version`、`pitlane.time_unit=us`、`pitlane.price_scale=10000`、`pitlane.instrument`、`pitlane.symbol`。读取器兼容 `ts_event`/`ts_init`/`ts` 别名、纳秒时间戳自动转微秒、浮点价格按 10000 取整。

实现位于独立静态库 `pitlane_parquet`（CMake `PITLANE_PARQUET` 默认 ON 自动探测 Apache Arrow C++）；未找到时链接 stub，`parquet_available()` 为 false。该库使用独立翻译单元，核心热路径库仍保持 `-fno-exceptions -fno-rtti`，不包含 Arrow 头文件或热路径分配。转换与 CLI/控制台接入见 `pitlane-trading/README_CN.md`、`doc/web-api_CN.md`。

## 控制台截图

`pitlane-trading` 的网页控制台（`pitlane-trading/client/index.html`）采用多系统外壳，直接读写下文所述的各种环、簿与策略槽位：没有全局系统下拉选择器，头部系统胶囊展示各系统状态并可聚焦，“系统”页是统一运维墙，其余每个页签只嵌入一份跨系统统一视图（`legacy.html?embed=1&unified=1`），前端合并行情/账户/订单/持仓/清算/进程数据并按账户/柜台/产品把操作路由到所属系统，参考表/监控/风控限额统一同步到所有系统；远端系统按当前 live/test 登录模式过滤。以下截图取自 2026-12-18/19 双系统复核：主系统并行运行 XTP/CTP 四个实盘网关（CTP 正常盘中前置 30011/30001）与四个直连分片进程，第二套系统运行 paper 直连分片网关，涵盖 A/H 跨市比价、交易订单簿、带类别选择器的品种交易页、算法与组合页、两融、风控、带日终流水线与持仓核对的清算页、多系统运维墙、账号、策略、研究、回测与数据各页。策略页截图更新为 2026-12-19 的双系统统一策略表现校验：一个单进程 paper 控制台（4 个进程内策略，含配对）与一套多进程 paper 策略席位（3 个 `seatN`）合并展示，含 KPI、指标与对比模式切换、图例勾选显隐、全部策略对比图、选中策略盈亏分解图、元/ppm 格式化与表格内走势线。研究与回测页截图于 2026-12-23 更新：研究页展示样本外（最后 30%）的 N/RankIC/Score 卡片，回测页新增 Sortino、Calmar 与买入持有基准收益指标。

| 策略 | 研究 |
| --- | --- |
| ![策略页](images/console-strategies-zh.jpg) | ![研究页](images/console-research-zh.jpg) |
| ![回测页](images/console-backtest-zh.jpg) | ![数据页](images/console-data-zh.jpg) |
| ![运维页](images/console-ops-zh.jpg) | ![风控页](images/console-risk-zh.jpg) |
| ![清算页](images/console-clear-zh.jpg) | ![账号页](images/console-account-zh.jpg) |
| ![品种交易页](images/console-product-zh.jpg) | ![品种交易页·两融品类](images/console-credit-zh.jpg) |
| ![算法页](images/console-algo-zh.jpg) | ![组合页](images/console-portfolio-zh.jpg) |
| ![跨市页](images/console-ah-zh.jpg) | ![多系统运维墙](images/console-systems-zh.jpg) |
| ![跟随页](images/console-follow-zh.jpg) | |

数据页除块式 tape 查看外，还提供行情/成交/委托质量检查、清洗导出、带会场时段的分钟线、分钟完整度、日频打分、多源融合与数据文件新鲜度检查；清算页包含清算任务、终表、结算明细/托管对账（含 A/B 类字段）、ETF 申赎展开与账户日费用拆分；跟随页展示交易记录盈亏，支持收盘/开盘/昨收/TWAP/VWAP 估值、实盘持仓与动态规模，以及模型/实盘净值合并报告。

策略页顶部是跨部署模式的统一策略表现卡片：汇总 KPI、指标选择器（盈亏/持仓/因子/累计下单/累计成交/拒单）、对比模式（原始值/归一化，归一化按各策略自身首点与最大波动缩放）、全部策略对比折线图、可勾选隐藏/显示的图例与选中策略的已实现/未实现/总盈亏曲线；盈亏按合约乘数折算为元并显示收益率 ppm。本机运行的策略、独立策略进程和已接入其他系统的策略共享同一组曲线与表格，表格每行带运行方式、盈亏（元+ppm）、成交和走势线。独立进程若由 app-host 或 supervisor 托管，可直接在操作列启停对应策略进程。其下是配对价差卡片（价差、均值、以 ppm 为单位的 `z`、两腿持仓、回合数、胜场、已实现盈亏）与单腿因子表；`GET /api/strategy/series` 提供逐策略历史采样（见 `doc/web-api_CN.md`）。研究页把选出的因子放到与策略进程相同的策略逻辑上重放，结果里写出同路径成交，并用「用该结果回测」把该因子带进回测页。回测页与独立策略进程走同一套策略逻辑，备注标明 same path。研究与回测读取的是 **Tape** 一节中的同一套 API；数据页通过 `GET /api/tape/meta`、`/rows`、`/describe` 直接读取块式 tape。

## 启动配置

库在进程启动时接受的各项可调参数都放在可选的 INI 风格文件中（`pitlane-trading/conf/paper.conf` 是一份可用的程序配置），默认值取自 `desk/config.hpp` 中 `PitConf` 的成员初值。省略某个键或将值留空，即保留该默认值；未知键忽略。出现硬解析错误（行被截断、需要数字却给出非数字）时，`conf_load` 返回 false。

`broker` 的 `ack_limit_us` / `life_limit_us` / `pull_limit_us` 默认均为 `60000000`（60 秒），对齐常见的 60 秒心跳；设为 `0` 即关闭该轴。`host` 默认启用 `thp_disable` 与 `mlockall`。Desk FanRing 的软容量仍以编译期上限为界（`kIntentCap` 等）。十万级标的/行情池位于独立的 `[yard]` / `Yard` 映射中（启动期一次建好，热路径不再分配）。基础数据表与 topic 分发均由库内完成（`seed_facts` / `TopicBus` / `RouteBook` / `TermLog` / `ReplicaLog`），库内不保存连接串或券商 URI。

`conf_normalize` 只在加载后执行一次：它把环容量压缩为 `[2, 编译期 Cap]` 范围内的 2 的幂，对仅编译期定长的尺寸（`QueryFold`、`BrokerWatch::kCap`）恢复原值并写入提示，再把每项调整写成一行可读文字放入调用方缓冲。启动时打印这些文字，此后热路径不再读取配置文件。

```cpp
pitlane::PitConf conf{};
if (!pitlane::conf_load("/etc/pitlane.conf", conf)) return 1;
char hints[1024]{};
if (pitlane::conf_normalize(conf, hints, sizeof hints) > 0) {
    std::fputs(hints, stderr);
}

pitlane::MapOpt mop = pitlane::conf_map_opt(conf);
pitlane::MapInfo map{};
if (pitlane::map_create("desk.bin", pitlane::desk_bytes(), &map, mop) != 0) return 1;
pitlane::Desk* desk = pitlane::desk_view(&map, 1);
if (!desk) return 1;
if (!pitlane::desk_apply_conf(*desk, conf)) return 1;  // FanRing::tune，仅空环
```

`conf_map_opt` / `conf_arena_opt` / `conf_risk_caps` / `conf_yard_plan` / `conf_study_plan` 将纠偏后的字段写入映射、arena、风控、Yard 与 study 所用的选项结构。`desk_apply_conf` 在各环仍为空时对每条 `FanRing` 和 `BroadcastRing` 调用 `tune`，再按配置设置信号架规模。软容量不会超过编译期槽数组；磁盘上的 `Desk` 布局仍为 `kDeskVersion`。

| 节 | 键（摘要） |
| --- | --- |
| `[map]` | `hugepage`、`lock`、`prefault`、`numa_node`、`hugepage_dir` |
| `[arena]` | `hugepage`、`lock`、`prefault`、`numa_node` |
| `[desk]` | 各环容量（`intent_cap` 到 `mbo_cap`、`seat_intent_cap`）、`strategy_seats`、`signal_slots`、`factor_names`、`sample_names`、`open_names`、`signal_depth`、`cash_cap`、`hold_cap` |
| `[capacity]` | 组件软容量：`paper_names`、`paper_tickets`、`paper_depth`、`paper_tags`、`match_orders`、`match_levels`、`match_slots`、`match_tags`、`match_depth`、`signal_producer_slots`、`mbo_slots`、`venue_hub_venues`、`venue_hub_ticks`、`venue_hub_orders`、`venue_hub_levels`、`venue_hub_depth`、`paper_legs`、`kernel_lane_slots` |
| `[broker]` | `max_qty`、`max_notional`、`max_live`、`*_limit_us`、`watch_cap`（仅提示） |
| `[query]` | `engines`、`accounts`、`queue`、`kinds`（仅提示；编译期定长） |
| `[host]` | `cpu`、`policy`、`priority`、`nice` / `set_nice`、`hugepages`、`thp_disable`、`mlockall`、`numa_node`、`irq_list` |
| `[shed]` / `[pace]` | StayShed / TokenBook–GCRA 默认值，由调用方构造 |
| `[yard]` | `sym_slots`、`quote_lanes`、`quote_depth`、`order_*` / `trade_*` / `rebuild_*` / `mix_*`（深度 2 的幂）、`base_info_cap`、`trade_time_cap` |
| `[study]` | `signal_pools`、`sample_pools`、`factor_pools`、`nonstruct_pools`、`sample_depth`、`factor_depth`、`nonstruct_depth` |

`conf_load_ex` 回报失败行号（从 1 起）。`conf_apply_host` 以尽力而为的方式应用设置。`cash_apply_conf` / `hold_apply_conf` 对行表上限做软调整。共享区每一条环，包括已批准订单、一档和十档广播、逐笔、账本回包、席位委托环，以及信号架（`signal_slots`、`factor_names`、`sample_names`、`open_names`、`signal_depth`），都在 `[desk]` 里，由 `desk_apply_conf` 在第一次发布之前应用一次。`strategy_seats` 写入 `Desk::seat_count`（0..64），角色按该字段限制实际运行的席位数。大于编译期数组的值会被收到上限。映射占用的字节仍是编译期那一份；启动之后可用深度不再变化。`conf_paper_caps` / `conf_match_caps` 把 `[capacity]` 映射为 `PaperVenue::Caps` 与 `MatchingKernel::Caps`；组件在构造或初始化时（第一笔事件之前）完成同类钳制，热路径不分配、不扩容。

## 打开共享区

一块文件映射即构成整个工作区：由写入进程创建，其他进程挂接到同一路径。

```cpp
pitlane::MapInfo map{};
if (pitlane::map_create("desk.bin", pitlane::desk_bytes(), &map) != 0) return 1;
pitlane::Desk* desk = pitlane::desk_view(&map, 1);
if (!desk) return 1;
```

`map_create` 负责创建或扩展文件，不会清除已存在的映射。默认的 `MapOpt` 使用显式大页：长度按 Hugepagesize 对齐，优先在 hugetlbfs（默认 `/dev/hugepages`，逻辑名映射为 `pitlane_<基名>`）上建文件；若路径本身已在 hugetlbfs 上，则直接使用。不使用 THP / `MADV_HUGEPAGE`。显式大页不可用时回退到调用方路径，并置 `MapInfo::fallback`。默认尝试 `mlock`，并在 `numa_node >= 0` 时对该区间执行 `MPOL_BIND`。只有当魔数为 `PITLANE1` 且布局版本为 `kDeskVersion` 时，`desk_view` 才返回工作区；当前布局版本为 20。仅当第二个参数非 0 时，才会初始化仍为空白的文件。魔数不符的文件保持原样，调用返回空指针。魔数写入后不要再执行初始化。

其他进程用 `map_attach` 挂接，再把 0 传给 `desk_view`（须与创建时使用同一逻辑路径，以便解析到同一 hugetlbfs 文件）。`map_release` 解除映射：若曾 `mlock`，先 `munlock`，再关闭文件。每条环只有一个写入者，读者不得共用一个读取位置。

`desk->clock_us` 是会话时钟，单位为微秒；`DeskLoop::beat` 会把当次传入的时间写入此处。

## 标的 / 行情池（Yard）

`Yard` 是独立的启动期映射（魔数 `PITYARD2`，布局 `kYardVersion` 2），用于存放启动期定长的池：稠密标的，行情/委托/成交/重建/混合通道，以及 `YardFacts` / `YardHours` 表。默认量级为标的/行情 15 万×256、order/trade 10×32768、rebuild 10×128、mix 10×32768、facts 35000、hours 500。`yard_open` 一次性定长；claim / bind / publish / latest 热路径不分配。池满即失败关闭。命名沿用 pitlane 自有前缀（`YardTick`、`YardPrint`、`YardFacts`、`YardHours`）。

```cpp
pitlane::YardPlan plan = pitlane::conf_yard_plan(conf);  // 测试可用更小 plan
pitlane::YardView yard{};
if (pitlane::yard_open("yard.bin", plan, &yard, pitlane::conf_map_opt(conf), 1) != 0) return 1;
uint32_t id = pitlane::yard_claim_sym(yard, "IF2501");
if (!id || !pitlane::yard_bind_quote(yard, id) || !pitlane::yard_bind_order(yard, id)) return 1;
pitlane::YardMark mark{/* bid/ask px qty, ts_us */};
if (!pitlane::yard_publish(yard, id, mark)) return 1;
pitlane::YardTick tick{/* px qty side ts_us */};
if (!pitlane::yard_publish_tick(yard, id, tick)) return 1;
```

`conf_study_plan` 复制研究量级的默认值，供调用方 `FactorSeries` / `NamedFactorRing` 确定容量（不落在共享 mmap 上）。

## 发布和读取

`Desk` 共有二十六条环，另有一块按合约划分的信号架：`intents`、按席位的 `seat_intents[0..N-1]`、`orders`、`reports`、`strat_reports`、`quotes`、`quote_lites`、`ladders`、`mbo`、`algos`、`controls`、`ctl_acks`、`execs`、`ext_ords`、`pulses`、`prints`、`queries`、`ledger_assets`、`ledger_positions`、`pack_reqs`、`pack_rsps`、`logs`、`subs`、`signals`、`mkt_ords` 与 `rebuilds`。编译期容量按交易/篮子规模对齐：`kIntentCap`/`kOrderCap`/`kReportCap`/`kAlgoCap` 32768、每席位 `kSeatIntentCap` 4096、`kQuoteCap`/`kQuoteLiteCap` 8192、`kControlCap`/`kExtOrdCap` 16384、`kPulseCap`/`kPrintCap`/`kSigCap`/`kMktCap`/`kCtlAckCap` 4096、`kExecCap`/`kQueryCap`/`kLadderCap` 1024、`kPackReqCap`/`kLogCap`/`kSubCap`/`kRebuildCap`/`kLedgerCap` 2048、`kPackRspCap` 16384、`kMboCap` 65536。经 `desk_apply_conf` / `FanRing::tune` 调整后的软容量不超过该上限，并由 `capacity()` 报告。资金与持仓分别存放在 `cash`（`kCashCap` 512）和 `hold`（`kHoldCap` 4096）中。`quote_lites`、`strat_reports`、`ladders`、`mbo` 与 `signals` 为 `BroadcastRing`；其余为带确认掩码的 `FanRing`。信号架保存 512 个合约、每个 32 行历史，每个合约各有 20 个因子名、100 个采样名和 10 个开放 bar 名。

`publish` 接收一条消息和一个读者掩码。掩码为 0 时，第一个确认的读者即可取走该槽。其他掩码列出必须确认的读者，只有这些读者全部确认后，该槽才能再次使用。读者编号从 0 到 63；会话循环为读者 7，即 `kLoopReader`。

```cpp
pitlane::Intent in{};
in.tag = 1;
in.name = 1;
in.acct = 2;
in.px = 100;
in.qty = 5;
in.stamp_us = 1;
in.side = static_cast<uint8_t>(pitlane::Side::Buy);
in.act = static_cast<uint8_t>(pitlane::Act::Enter);
in.style = static_cast<uint8_t>(pitlane::Style::Day);
in.off = pitlane::Off::Open;

const uint64_t readers = 1ull << pitlane::kLoopReader;
if (!desk->intents.publish(in, readers)) {
    // 环已满，该新单未写入。
}
```

读者用 `at` 复制一个槽；位置是绝对序号，从 0 开始。该读者尚未确认时，`fresh` 为真。`ack` 记下这次确认。`latest` 复制最新发布的一条，`tail` 是写入者下一次将使用的位置。

```cpp
pitlane::Intent got{};
bool fresh = false;
if (desk->intents.at(0, pitlane::kLoopReader, got, &fresh) && fresh) {
    desk->intents.ack(0, pitlane::kLoopReader);
}
```

`Intent::off` 取 `Open 0`、`Close 1`、`ForceClose 2`、`CloseToday 3`、`CloseYday 4`、`ForceOff 5`、`LocalForceClose 6` 七个码（编号与 CTP 一致），用于决定这笔子单是开仓还是平仓；它占用记录原本预留的字节，`Intent` 仍为 56 字节。强平原因写在 `Intent::force_reason`（适配器自定义原因码，CTP 使用 `THOST_FTDC_FCC_*`），并经由回报的 `Report::cause` 带回。`Report` 为 64 字节。`ManualBook::direct` 接受开平参数；篮子与 T0 子单在方向减少净仓时标记为 `Close` 并截断到可平数量，普通平仓则由柜台解析出的开平规则归一化。`Intent`、`Report` 和 `Quote` 定义在 `desk/types.hpp`。`FanRing` 槽位把消息体放在发布字之前，56 字节的 `Intent` 与发布字共用一条热缓存行；未使用读者掩码的环采用位置标记确认，发布路径不再写 ack/need 缓存行；`view` 可单次检查发布字并返回槽内指针，避免整条拷贝。`Intent::hedge` 用于选择投机、套利、套保或备兑。其余槽类型——`AlgoJob`、`AlgoRung`、`ControlNote`、`ControlAck`、`ExecNote`、`ExtOrder`、`LedgerAssetNote`、`LedgerPositionNote`、`Pulse`、`TapePrint`、`QueryNote`、`SubNote`、`SigNote`、`MktNote`、`MboNote`、`PackageNote`、`LogNote`——定义在 `desk/wire.hpp`。`MboNote` 是逐单行情通道：行情网关把它发布到广播环 `mbo`，每个策略席位用自己的游标排空并应用到本地 `OrderBook`；序号缺口表示需要重新加载该标的的快照。`publish_exec` 发布行权（kind 1）或放弃行权（kind 2）请求，`TdEngine` 将其交给 `TdClient::exercise`。比这些槽更大的数据由调用方放在自己的环上，类型为 `Parcel<Bytes>`；长度大于 `Bytes` 时，`publish_parcel` 失败。热路径可用 `desk_log_publish` 写入 `LogNote`，再由冷路径排空 `logs` 环。`WireLog` 是进程日志：`log` 将一行写入一个 `PackedLine`（字面量用 `lit`，动态串复制到槽，标量走 `memcpy`），满环时丢弃该行，热路径不做格式化，随后由后台线程或调用方 `flush` 把槽写成文本。日志文件放在 tmpfs 上，热路径因此不会访问块设备。

## 运行会话循环

`DeskLoop` 以读者 7 读取各条环、触发定时器，并在读到 `kind` 为 1 的控制消息后停止。循环已停止时，`beat` 直接返回。定时器编号 0 会被拒绝；`every_us` 为 0 的定时器只触发一次。定时器共 32 个。

```cpp
void on_quote(void*, const pitlane::Quote&) {}

pitlane::DeskLoop loop;
loop.add_timer(1, /*when_us=*/1000, /*every_us=*/0);
pitlane::LoopHooks hooks{};
hooks.on_quote = on_quote;
loop.beat(*desk, /*now_us=*/1000, hooks);
```

钩子是函数指针，包括 `on_quote`、`on_report`、`on_pulse`、`on_print`、`on_algo`、`on_query`、`on_pack_req`、`on_pack_rsp`、`on_log`、`on_control` 和 `on_timer`。只有已设置的钩子会被调用。若希望循环看到某条消息，发布时须带上读者位 7，或使用掩码 0。

## 准备一笔委托

`IdMint` 生成可跨重启识别的订单号：字段包括站点、种类、交易日个位、十秒槽和流水号，打包进一个 64 位整数。种类由调用方定义。

```cpp
pitlane::IdMint mint(/*site=*/1, /*kind=*/1);
uint64_t tag = mint.next(/*day_index=*/4, /*sec_of_day=*/10 * 3600);
```

`normalize_gate` 在委托入库前整理开平与方向。现货类强制开仓；今昨分账柜台保留平今与平昨并把普通平仓改为平昨，普通平仓柜台把平今和平昨合并为普通平仓。今昨分账依次由 `InstrSpec` 显式 `close_style` 覆盖、合约代码交易所后缀、柜台目录交易所字段解析，均无则默认普通平仓，不硬编码品种列表。开平取 0–6 七个码（开仓、平仓、强平、平今、平昨、强减、本地强平），强平类按平仓计入持仓，但保留原码。协议方向 0–7 对应买卖与信用业务（融资买入、融券卖出、卖券还款、买券还券、申购、赎回），8–14 对应现金还款、还券、余券划转、担保品划入划出、锁定、解锁，17–18 对应拆分、合并委托；前八种带多空方向，其余不带，业务种类写入 `GateResult::biz`。价格类型支持限价、市价、对方最优、本方最优，非限价不要求价格；限价为 0 时拒绝。结果中的 `Why` 说明原因。

```cpp
pitlane::GateForm form{};
std::snprintf(form.symbol, sizeof form.symbol, "rb2410.SHF");
form.side = static_cast<uint8_t>(pitlane::Side::Sell);
form.off = static_cast<int8_t>(pitlane::Off::Close);
form.px_mode = static_cast<int8_t>(pitlane::PxMode::Limit);
form.px = 3500;
form.qty = 2;
pitlane::GateResult gate = pitlane::normalize_gate(form);
```

`split_lots` 将期货数量拆成若干段。模式包括 `TodayThenYdayThenOpen`、`CloseOnly` 和 `YdayThenStop`，其他模式返回 -1。超过最大手数的部分会被拆开，不足最小手数的片段会被丢弃。`split_against` 先平反向持仓。`CloseStyle::SplitYday`（上期所、能源中心）将今仓和昨仓分开，`Plain` 则合并为一笔平仓；不足的数量再按最大手数拆成开仓。

`commodity_plan` 与 `index_plan` 各自给出推向目标仓的下一笔委托；今仓与昨仓分开时优先平昨仓。`index_plan` 中的昨仓等于持仓减去当日已开出的数量。`plan_px` 对买入取卖一、对卖出取买一。`next_child_qty` 按完成率曲线给出下一笔数量，落后部分按 `share_ppm` 分摊；领先量达到母单约一成并计入在途量后，下一笔数量为 0。`price_at_quote_vwap` 是盘口一档的量加权价，或主动一侧某一档的价格，再按最小变动价位对齐。`pre_px`、`post_px`、`chasing_px` 仅依据这份盘口返回价格。

`lock_future` 和 `lock_cash_sell` 冻结平仓或股票卖出所需的数量。`book_fill` 按成交写回今仓、昨仓和总仓。`apply_open_fill` 增加总仓，昨仓不变，新增部分即为今仓。`apply_close_fill` 减少总仓；普通平仓先消耗尚未冻结的昨仓，平今不消耗昨仓。`roll_session` 将剩余持仓全部转为昨仓。`add_session_us` 只在连续竞价时段内加时间。

## 纸面撮合

`PaperVenue` 最多处理 256 个合约（`kNames`）、1024 张未完成委托（`kTickets`）、10 档深度（`kDepth`）与 2048 槽 tag 表（`kTagMap`）。构造时可用 `PaperVenue::Caps` 选择可用部分：各字段被压到编译期上限，`tags` 向下取整为 2 的幂（最小 64）；因此名称编号大于等于 `caps().names` 的委托返回 `Name`，超出机票上限返回 `Full`。新单先经过报单时延，再按当时的盘口判断；撤单同样需经过撤单时延。回测不使用 `PaperVenue`，而由 `KernelLane` 驱动 `MatchingKernel`：`MatchingKernel::Caps` 在第一笔委托前限定委托数、档位数、价格窗口槽、tag 槽与输出深度；行情顶档或 `DepthSnapshot` 多档先种成合成单，`phase` 从集合竞价切回连续竞价时执行 `uncross`（成交笔数出参在成交量与笔数不同时给出实际写入的笔数）。

```cpp
pitlane::VenueCfg cfg{};
cfg.lot = 1;
pitlane::PaperVenue venue(cfg);
const pitlane::Rung asks[] = {{100, 5}};
venue.set_levels(1, nullptr, 0, asks, 1);

pitlane::Report reps[4]{};
pitlane::VenueOut out = venue.admit(in, in.stamp_us, reps, 4);
```

`on_ext` 用序号和买卖委托号匹配未完成的挂单。`print_hits` 要求成交不早于该单；开启 `rigid` 时，价格必须严格穿过滑点后的限价。`same_side_print` 在该方向的委托号更晚时为真。同向成交仍计入该挂单，成交价取逐笔价；另一方向计入时则用委托价。`match_quote` 是主动路径：买价触及卖盘、卖价触及买盘时，按可见量成交。一笔逐笔成交的数量可在多张挂单之间共用。

`admit` 将回报写入调用方缓冲区，并设置 `out.why`。`trade_open=0` 时，新开仓得到 `Why::Closed`。`on_clock` 在延迟到期后推进暂存委托，并完成到期撤单（`hang` 时跳过）。`on_print` / `on_tape` 削减队列前方数量；开启 `rigid` 时，`tape_keep` 丢弃同向主动成交。`force_fill` / `force_pull` / `force_deny` / `drill_apply` 通过 `DrillCue` 提供强制注入（`DrillCue::Closed` = 10，即休市）。`TouchMode` / `resolve_px` 解析对手/本方/最新/中间/五档价格。主动方为 0 时保留每笔成交。`on_shown` 应用后续的显示量变化，且不会重复扣减已有成交。

PitConf `[venue]` 的九段 go/pull 延迟可写成整数微秒（`go_usN` / `pull_usN`），也可写成以秒为单位的小数（`go_secN` / `pull_secN`）；此外还有 `rigid`、`tape_first`、lot/rate/notional 与 `cancel_pow_x1000`。用 `conf_venue_cfg` 生成 `VenueCfg`。

`Center::step` 是交易中心循环（对应交易中心进程角色）：先由可选的 `TapeMd` 或实盘 `MdEngine` 将行情顶档写入 `PaperVenue`（若已挂 `KernelLane`，则写入 Kernel，委托经 `kernel_beat` 执行），再驱动 `StratEngine`，最后处理已就绪的 `TdEngine` 或 `TradeLane`。它把 `now_us` 写入 desk 时钟。`RouteAllow` 位图为 0 表示不过滤。心跳向推送环 `pulses` 写入主题 `hb`。`TapeMd` 重放调用方持有的行情数组。

`Engine` 是进程角色，涵盖 `set_up`、`pre_run`、`loop_task`、`post_run`、定时器、控制消息、合约表和 `housekeep`。`MdEngine` 排空 `subs`（行情、信号、重建、市场委托、市场成交）；连续五次订阅失败后不再发送。`copy_subs` 先复制订阅名单，再执行发送。`write_quote`、`write_print`、`write_signal`、`write_factor`、`write_mkt`、`write_rebuild` 是网关写入接口。`TdClient` 是网关需实现的柜台面（`insert`、`cancel`、`on_algo`、`query_asset`、`query_position`、`exercise`）。`TdEngine` 依次处理报单、资金查询、持仓查询、算法单、行权请求，最后处理 `BrokerWatch` 超时；应答、存续、撤单三类超时分别计数。`risk_filter` 可在调用柜台前拒掉一笔报入。`StratEngine` 同时是策略及其上下文：它接收回报、行情、重建、市场委托、逐笔、算法单、查询应答和信号，并发布报单、订阅和查询。`order_precheck` 在发布前丢弃数量、方向、编号或时间不合法的子单。库内不含券商套接字；柜台网关位于继承这些类型的程序中，内置的 `pitlane-trading/adapters/ctp`（CTP 期货）与 `pitlane-trading/adapters/xtp`（XTP Pro A 股现货）为示例，与柜台无关的契约及行情/订单簿类型位于 `pitlane-trading/adapters/`。

`SimRole` 标出纸面的四种角色（回放、行情适配、交易、撮合）。`order_delay` 和 `tape_speed` 控制回放节奏。`timer_due` 处理到期的撮合与撤单。`adjust_offset` 指先平反向持仓、再开仓的拆分。

组合层（热路径仍不分配堆内存）：`FeedHub`、`TradeLane`、`StratHook`（含算法单、篮子、日志与暂停）以及 `seed_cash` / `seed_hold`；本地基础数据用 `seed_facts` / `seed_hours` / `seed_holidays` 和冷加载 `load_facts` / `load_hours` / `load_holidays`，盘中刷新用 `reload_facts` / `reload_hours`（只更新已存在的槽位，未知合约返回 -1，版本幂等）；本机 topic 用 `TopicBus`；策略到算法的绑定用 `RouteBook`。`pulse_bridge` 将推送板 `PulseBoard` 的队列扇入 Desk `pulses`（本机 topic 分发）。

`Style::Day` 在触及限价时使剩余数量全部成交，可以多于该档显示量。`Style::Passive` 一旦会穿越对手价即过期。`Style::Immediate` 只成交可见量（FAK）。`Style::All` 在可见量不足时整笔过期（FOK）。`Style::BestFive` 最多吃对手前五档的可见量，剩余部分过期。同一账户的买卖发生自成交时，该委托停止撮合。

9 点 30 分之前，时延表全为 0。此后 `session_band` 按 10:00、10:30、11:00、11:30、13:30、14:00、14:30 和 15:00 划分全天。未载入采样点时，`SimClock` 使用这九段。`SimClock::go` 返回负数，表示该委托未进入盘口，如何处理由调用方决定。`admit` 自身不读取该时钟。

`auction_clear` 选择成交量最大的价格；`tie_higher` 在成交量相同时取更高的价格；否则取更接近参考价的价格。

## 合约、信号和柜台

`NameBook` 最多保存 1024 个合约。`insert` 写出从 1 开始的编号；符号已存在或目录已满时返回 false。`link` 记录关系：0 相关、1 标的、2 衍生、3 跟踪标的、4 跟踪衍生。`set_session` 允许开市分钟晚于收市分钟，以表示跨过午夜的时段。

推送板 `PulseBoard` 提供 128 路订阅和 256 条队列。`watch` 建立一路订阅；没有匹配或队列已满时，`offer` 失败。`drain` 将队列中的推送复制出去。

`BrokerWatch::screen` 检查数量、方向、名义金额和在途笔数。`remember` 跟踪已发出的委托。`expire` 移除未及时确认、超过存活时间，或撤单后等待过久的委托。上限小于等于 0 时，该项检查关闭。

`QueryFold` 最多接受 32 个引擎和 64 个账号，每个引擎可排队 16 条请求，查询种类最多 8 种。`push(engine, acct)` 保留仅按账号合并的旧路径。`push(engine, acct, kind, page)` 可携带 page token；引擎、账号或 kind 越界，或队列已满时失败。`fold` 合并队列。`pending` 为每个账号列出一次。`pending_kind` 列出互不相同的 `(acct, kind)` 及最后一次 page；输出缓冲过短时返回 -1。库不会在两页之间等待，下次查询时机由调用方决定。

`session_date` 将一个时刻归入其所属的交易日。8 点至 18 点不回退。18 点之后，周一回退 3 天，其余日子回退 1 天；凌晨时段则周一回退 2 天，其余日子回退 1 天。随后再跳过周末和 `ClosedDays` 中的日期。

## 辅助函数

`QuoteFold::apply` 写入一批 `Add`、`Set` 和 `Del`；其中任一条不合法时，原有档位保持不变。`copy` 先给出最优价。`PrintLog::push` 只记录逐笔，不接收行情簿。`DayRoll::on_msg` 更新当前分钟；时间戳倒退时返回 false。时间单位为微秒，早于一天的分钟会被丢弃。

```cpp
pitlane::QuoteFold<8> book;
const pitlane::FoldEdit edits[] = {{pitlane::FoldOp::Add, 1, 10, 4}};
book.apply(edits, 1);
```

方向 1 为买盘，方向 2 为卖盘。价格已存在时，`Add` 失败；`Set` 的数量为 0 时删除该档；`Del` 一个不存在的价格仍然成功。

`band_at_hold` 在价格正好等于下一档起点时，仍归入较低的一档。`walk_up` 和 `walk_down` 从该档开始逐 tick 移动；一旦落到下一档起点之后，后续 tick 改用新档的步长。`clamp_px` 仅在上限高于下限时夹取价格。`TickGrid` 最多十档，带涨跌停，并在热路径缓存当前档下标。`span_index` 返回包含该分钟的时段，没有则返回 -1；结束分钟不大于开始分钟的时段跨过午夜。`session_part` 对给定的 `SessionRow` 返回开市、午休或休市。

`life_next` 返回下一个 `Phase`；当前阶段无法接受该事件时，结果为 `Phase::None`。撤单等待期间发生的成交仍留在 `PullWait`。`Resume` 和 `ResumePartial` 将被拒绝的撤单退回已报或部分成交状态。

`margin_need` 按乘数 × 价格 × 数量，再乘保证金分子、除以保证金分母计算。`charge_class` 对股票、债券、基金、科创板、指数和回购使用现货公式，其余品种使用费率公式。乘数与保证金比例由 `scale_of` 给出。

`rest_room` 表示一条腿还能挂出的数量；两腿同时下单时为 0。`cut_hedge` 在一条腿被削减后，按差额削减另一条腿。`slice_weight` 对半进位，新段不大于 0 时返回 false。`align_leg` 先除以行情系数，再按最小变动价位四舍五入，对半进位。`pair_qty_ok` 要求 688 和 689 至少 180，其他沪深代码至少 80。`chase_px` 买入时向上走，卖出时向下走。

`IdBind::put` 写入一条待确认的对照记录；表已满或柜台键已存在时失败。`confirm` 将其标记为已关联。`erase` 留下空位，后续 `put` 可再次使用。本地号 0 会被拒绝。

订单处于未设置、已发送或已确认状态时，`bind_fill` 将数量和金额累加到提前到达的字段。`bind_status` 把这些字段复制到订单。已确认且已有成交时，状态变为部分成交。柜台剩余少于本地剩余时，`bind_final` 先保留全成或已撤状态；剩余为 0 时，`bind_catchup` 写入该状态。撤单尚未回来且新价格等于成交价时，`quote_repost` 返回 false。

`lane_accepts` 读取 `LaneRule`：撤单看 `pull`，新单看价格类型和开平。`lane_can_amend` 读取 `amend`。`Cause` 中，10 起为字段检查，40 起为资金和持仓，70 起为风控，100 起为本进程以外。`cause_band` 返回该分组，`cause_text` 返回一个固定的短词。

`list_cause` 查询开仓名单或平仓名单。`FlowWindow::allow` 将本次也计入，只有总数仍低于 `limit` 才通过；时间窗与传入的时刻使用同一单位。样本笔数低于 `min_n` 时，`count_ratio_ok` 直接通过，比例恰好等于上限时也通过。`cash_ratio_ok` 在金额比例等于上限时不通过。`cancel_ok` 和 `reject_ok` 在比例相等时不通过。`fill_ok` 在等于下限时通过。`px_shift` 表示相对最新价的有符号距离，再乘以 `den`；`deviation_cause` 使用该距离的绝对值。`wash_hit` 要求同一合约、相反方向，且价格相遇或穿越；账户相同，或组号非 0 且相同，均算命中。

`ByteFrame::begin` 先预留四个字节，`end` 回填正文长度并返回总长度；失败时返回 -1。缓冲区短于该长度时，`frame_read` 失败。`seq_feed` 对下一个序号返回 0，跳过若干序号时返回正缺口，旧序号返回 -1；第一个序号会启动这次监视。`SeqHold::start` 设定 `take` 下一步要放出的序号；`offer` 只保留接下来 `Cap` 个序号以内的消息。`SpanMark::mark` 拒绝负数时刻；任一节点尚无时刻时，`between` 失败。

## 调用方自己保管的辅助函数

这些调用不挂接共享工作区：存储由调用方保留，数字由调用方传入，结果如何使用也由调用方决定。

`IdSlip::issue` 给出下一个编号；仅当该编号仍为最新且尚未调用 `keep` 时，`undo` 才能将其退回。`WireMold::seal` 将前缀写入调用方缓冲区。`put_u64` 和 `put_i64` 在这段前缀的偏移处写入小端字节。`read_block` 接受长度至少为 `know` 的块，更短的块会被拒绝。`block_end` 跳过声明长度的块，包括本版本不读取的字节。

`StayShed::drop` 使用调用方自己的时间单位：停留短于目标时退出丢弃状态；第一次达到或超过目标时开始计算窗口，这一条保留；窗口结束后，仍然偏晚的条目被丢弃；停留再次短于目标时，再次退出丢弃状态。

`floor_chunk` 将负数 tick 向远离 0 的方向对齐到块起点。`ChunkMap<Ticks,Blocks>` 按每块 `Ticks` 个价格保存数量，最多 `Blocks` 块；`Ticks` 取 8 到 256，且为 64 的倍数；`Blocks` 取 1 到 64。数量为 0 时清除该 tick；只有正数量才占用新块。目录已满时写入失败，原有数量保持不变。`chain_link` 将调用方自己的节点接到链尾，并返回槽位和复用计数；复用计数不一致时，`chain_unlink` 失败。`chain_zero` 让节点留在链上而数量为 0，`chain_take` 则减少该数量。

`ticket_pull` 和 `ticket_amend` 只能从 `Working` 或 `Partial` 出发：每次都先保留原票据，再将版本加一。`ticket_rewind` 仅在版本仍为该命令写入的值时恢复快照。`ticket_fill` 同样会将版本加一，因此成交会阻止尚未退回的命令。`PullWait` 期间的成交仍留在 `PullWait`。

`slice_open` 按时间跨度中的间隔数拆分母单数量，切段最多一百万。某一段低于手数而总量仍够一手时，整笔合并为一段；最后一段带上余数。`slice_poll` 等到到期时刻才给出下一段。`slice_restore` 将未完成的子单退回池中。`slice_late` 先记入成交，能从池中扣减的先扣，返回值是从已再次排出的子单上收回的数量。`basket_make` 接受 `Create`、`Pause`、`Resume`、`Stop` 和 `Update`；种类最多 15 个字符；字节数大于 `max_bytes` 时失败；载荷本身不保存。

`recon_fill` 对同一柜台成交编号只应用一次。本地尚无该委托时，用 `size` 建出，先给出确认，再给出成交。超过委托数量的部分记入 `over`，不计入 `filled`。重复编号返回 `Dup`，不改变订单。`recon_cancel` 将已知且未结束的委托标记为已撤。

`FlightQueue<Cap>` 保存 2 到 64 条命令，按到期时刻排序。队列已满，或编号、合约为 0 时，`push` 失败；`take` 只取出该合约上已经到期的命令。

`BarFold` 忽略调用方标为不可交易的 tick，也忽略非正价格、负数量和负时间戳。桶起点为时间戳减去其对周期的余数。更晚的桶会结束当前 K 线；更早的 tick 被拒绝，当前 K 线保持不变；空周期不会被补出。`seal` 输出尚未结束的 K 线。

`act_mul` 以 `jump_den / jump_num` 作为价格乘数；现金分红仅在 `income` 置上且前收高于分红时才改变该乘数。`mul_fold` 只乘以 `ymd` 不晚于指定日期的公司行为。`scale_px` 向 0 截断。`traded_move` 返回去除原始跳变后的价格变化：1 股拆成 2 股时，跳变取 `1/2`；除权价正好为前收一半时，交易变动为 0。

## 组帧、节奏和快照

这些调用不打开套接字，也不发单；字节、时钟与决策都留在调用方一侧。

`digest_of` 只覆盖传给它的字节。`Sum8` 为求和的低 8 位，`Crc16` 为 CRC-16/CCITT-FALSE，`Crc32` 为 ISO-HDLC 的 CRC-32。`digest_write` 将该值按小端写出。`StreamAsm<Cap>` 将字节追加到自己的缓冲，`Cap` 从 16 到 65536。`FrameSpec` 在 4 到 32 字节的头部中，按 `len_off` 处的小端长度读取正文。头部、正文和校验都到齐后，`pull` 才给出一帧。正文超过 `max_body`，或整帧放不进缓冲时，返回 `BadLen`，缓冲保持原样。校验不符时返回 `BadDig`，丢弃该帧，后面的字节保留。好帧留在缓冲开头，直到 `commit`；帧尚未取走时，`append` 失败。

`SeqGate<Cap>` 在旁路保留 2 到 64 个更晚的序号。`start` 设定下一个期望序号，0 会被拒绝。`live` 仅在序号正好接上时放行。出现空洞时记下缺失区间，并将更晚的序号停入旁路；落在当前空洞内的实时序号会被忽略。`replay` 只接受缺口中的下一个序号。缺口补齐后，连续的旁路序号一并放出；若旁路中还有更靠后的空洞，则再开一个新缺口。旁路已满或输出缓冲过短时，门的状态不变。该门不发送重传请求。

`token_open` 将令牌桶初始填满至 `burst`。每经过 `per` 个时间单位，`token_take` 补充 `rate` 个令牌，存量不超过突发上限；时间倒退不补充；单次取用超过突发上限即失败。`gcra_open` 保存间隔和容忍量。当 `now` 加上容忍量达到理论到达时间时，`gcra_allow` 才通过，并将该时间向前推进一个间隔。`TokenBook` 和 `GcraBook` 保存 1 到 64 个键，键 0 被拒绝。所有槽仍处于闲置时间内时，新键被拒绝；闲置时间为 0 时不会复用旧槽。首次取用失败时，新键不会保留。

`sign_ready` 在拒绝数为 0 且通过数达到 `need` 时为真；一旦拒绝，后续通过也不能清除拒绝。`sign_reset` 清零两个计数，`need` 保持不变。开仓的 `hold_reserve` 扣减数量，并占用一次撤单次数；平仓则两者都不占。`hold_cancel` 只用于开仓记录，并退回未成交数量，且仅在 `rejected_here` 置上时才退回撤单次数。开仓全部成交且该成交不是来自账户外时，`hold_done` 才退回撤单次数。开仓超时的 `hold_late` 退回未成交数量和撤单次数；平仓超时只结束该记录，不改动额度。`hold_cancel_late` 退回撤单次数，持仓记录仍然保留，后续的全部成交不会再退一次。

`key_num` 和 `key_text` 将接口名与柜台键组合在一起；数值键与文本键不相同。文本超过 23 个字符或接口名超过 15 个字符时，写入失败，原键保持不变。`AckBook<Cap>` 保存 2 到 64 行；表满或键已存在时，`put` 失败。`link` 将等待下单确认的行改为已关联。`arm_cancel` 从已关联状态开始撤单计时。`sweep` 只列出到期的本地编号，不修改这些行；存续时间超过自身上限才算到期；距上次巡检仍在 `gap` 以内时不列出；输出缓冲过短时，巡检时钟不动。

`lat_mark` 仅在打点开启且时刻非负时写入；任一节点尚无时刻时，`lat_span` 失败。`skew_sample` 保存柜台时间与本地时间之差的一半，整数除法向 0 截断；`skew_apply` 加上该整数。`LatHist<Buckets>` 使用 4 到 32 个桶：0 和 1 落入 0 号桶，更大的值取不超过它的最高二次幂，超出最后一档的值都留在最后一个桶。`cum` 从 0 号桶累加到指定桶。

`SnapPub<T, Slots>` 在对象中包含 2 个或 3 个槽。单个写者调用 `begin_write`，填完后用 `publish` 使其可见。`pin` 让一个读者占用当前发布的槽；在 `unpin` 之前，第二次 `pin` 失败。只有 2 个槽时，若读者仍占着一个且另一个已经发布，再次写入就会失败；有 3 个槽时，写者可以替换一个已发布、随后又被跳过的槽。库不启动线程。

`SigBook<Buckets, Keys>` 的桶数为 2 到 256 之间的 2 的幂，键数为 1 到 1024 个，每个桶 8 个槽。签名 0 表示空槽；计算出的签名若为 0，则存为 1。签名写在键下标之后。`find` 返回从 1 开始的下标，没有则返回 0。`find4` 一次查询四个键，比对前预取两侧桶；启用 SSE2 时，一个桶的八个签名用一条向量比较完成。键已存在时，`put` 返回真。两个桶都满时，一次插入最多将旧键向其另一个桶转移 8 次；转移不尽则失败，原键仍在。插入侧只有一个写者。

`Grace<Readers>` 跟踪 1 到 64 个读者。`online` 记录当前代；`offline` 将其写成 0，该读者便不再阻止回收。调用方放下共享指针后，用 `quiesce` 记录这一代。`bump` 将代加一并返回新值。若仍有在线读者停在更老的代上，`elapsed` 返回假且不等待。调用方自身也在读者名单中时，须先 `quiesce` 再查询 `elapsed`，否则自己仍会被视为停在旧代。`RetireList<Cap>` 按放入顺序保存 2 到 64 个令牌。`reap` 从最老的令牌开始放出已经过去的令牌，遇到第一个尚未过去的即停止。输出缓冲过短时，列表保持原样。列表不释放调用方的内存。

## 周期计数和定长低延迟表

这些调用不打开套接字、不发单，也不启动线程；存储及推进它的线程均由调用方持有。

`cycles_read` 读取周期计数；`cycles_ordered` 等待前面的指令完成后再读。终点早于起点时，`cycle_gap` 失败。`load_fence`、`compiler_fence`、`cpu_relax` 和 `keep` 置于一次测量的两侧。`SpinWait` 为低延迟轮询提供紧凑自旋与 `PAUSE` 退避：前 `kTightSpins` 次 `relax()` 只增加计数，持续等待后调用 `cpu_relax()`，`reset()` 清零计数。`CycleProbe::arm` 指定要丢弃的预热次数；`begin` 先加栅栏再读取。`end` 返回 1 表示保留该样本，返回 0 表示仍在预热，返回 -1 表示读取失败或计数倒退。

`UsSlot` 独占一条缓存行。`us_store` 以 release 语义写入微秒数，`us_load` 以 acquire 语义读取。该槽由调用方写入。探针开启期间，库不读取时钟。

`scale_set` 用调用方测得的周期数和纳秒数保存乘子与移位。两个数都必须为正，周期数还须能放进宽除法。`scale_ns` 计算 `(cycles * mult + half) >> shift`，四舍五入到纳秒。`scale_span` 换算一段向前的周期差，终点更早时失败。

`DutyPace::open` 保存快档间隔、慢档间隔，以及一毫秒对应的周期数。`step` 返回跳过、快档、慢档或超时，且不轮询描述符。`deadline_at` 将偏移加到起点上，相加溢出则失败。期限尚未到达时，`before_deadline` 为真。

`lap_ns` 将两个时刻相减；负数时刻表示尚未写入，终点早于起点时失败。`hop_ns` 用记录写好的时刻减去触发它的时刻。`order_to_ack`、`tick_to_trade` 和 `tick_to_cancel` 对调用方已记录的时刻沿用同一规则。

`MagHist` 按数量级为每个桶记录一个计数；值落在表外时加入失败，原有计数不变。0 分位为最小样本，100 分位为最大样本；中间分位取跨过该名次的那一格的下沿，名次向上取整。`mag_report` 填入个数、最小、最大、中位数、99 分位和 999 分位。`note_paced` 先记录这段耗时；耗时跨越多个间隔时，再将仍不小于一个间隔的剩余部分逐段记下。最多记录 64 笔，更长的停顿在这 64 笔之后返回 -1。回调返回假时，这一串即停止。

`clock_publish` 将周期比例写入一页：先把代写成奇数，写完字段后再写成偶数。代为 0 表示该页尚未发布。周期数为 0 或无法放入宽除法时，发布失败，页保持原样。`ClockView::refresh` 复制一份稳定的偶数代，并保存整数乘子与移位；若页尚未发布、这份比例无法拼成，或连续读到的代一直是奇数，则返回假。`to_wall` 用这份乘子与移位把周期戳换算为墙钟，换算本身不再做除法，随后再把纳秒折算进秒。

`TickWheel<Cap>` 保存 8 到 4096 个定时器；空闲链表和待挂栈各自独占一条缓存行。标签 0 被拒绝。`arm` 在调用它的线程上插入；`post` 可在其他线程调用，待下一次 `take` 再将其挂入轮子。不严格晚于当前刻度的定时器会被推迟到下一个刻度。`take` 推进到给定界限并写出到期标签；缓冲不足即停止，剩余定时器留在原地。`cancel` 移除一个已挂上的标签。`next_deadline` 是下一个含定时器的近桶，或是下一次并入更远桶的刻度。

`StageRing<T, Cap>` 使用 4 到 1024 个槽，容量为 2 的幂。所有槽仍被占用时，`acquire` 失败。阶段 0 的 `finish` 写入内容；`take` 只交出这一阶段的下一个序号。即使后占的序号先写完，也须等待前面的序号。阶段 1 才发布已释放的计数。仅接受阶段 0 和 1。

`SeqWin<Cap>` 的窗口为 8 到 1024，且为 2 的幂。令牌 0 被拒绝。`push` 返回 `In`、`Dup`、`Busy` 或 `Far`。重复序号保留先到的令牌；离窗口远过两倍的序号为 `Far`，不会被放入。`pull` 先交出已准备好的前缀，再交出连续的窗口头，遇到空洞即停止。滑动时若旁边的队列放不下，`push` 返回 `Busy`，新令牌不保存。

`ReadWin` 跟踪 8 个读者。窗口小于 4 时，`open` 失败。`limit` 等于已加入读者中最慢的位置加上窗口。非常驻读者若落后超过窗口的四分之一，且安静时间达到保持时长，就离开集合；一个读者都不剩时，`limit` 失败。该调用不写入调用方的字节。

`core_slot` 返回调用方内存中某个核槽位的地址。步长至少 64 字节，且为 64 的倍数；核号超出个数时失败。

`Urgent` 独占一条缓存行，仅存放一个非 0 标签。槽中已有标签时，`post` 失败。`take` 返回该标签，槽为空时返回 0。

`TraceGate` 独占一条缓存行；`arm` 保存一个 16 位事件号和一个开关。`CoreTape<Cap>` 仅在开关打开时写入；记录序号单独占一条缓存行。容量为 16 到 4096，且为 2 的幂。写满后覆盖最旧的一条。尚未写入或已被覆盖的记录，`at` 失败。`SegTape<Seg, N>` 有 2 到 16 段，每段 4 到 1024 条；只有下一段已用 `give` 交回时，写满的这一段才封存。否则写者从当前段开头重写，覆盖次数加一，本次 `push` 返回假。`SpikeRing<Cap>` 只记录严格超过阈值的间隔；没有超过阈值时返回假，且不计为丢失。环满时，写者一侧的丢失计数加一，并返回假。读者序号单独占一条缓存行。

`FillRing<T, Cap>` 为单生产者、单消费者，槽数为 2 到 1024。`claim` 返回下一个槽；若已有一次尚未发布的领取，或环已满，则返回空。`publish` 使该槽可见；`cancel` 放弃本次领取，不予发布。`take` 取出下一个已发布的槽；`take_span` 一次取出多条，读取序号只向前推进一次。每个槽独占一条缓存行。

`SendJoinRing<T, Cap>` 为多生产者、单消费者，槽数为 2 到 65536 的 2 的幂。下一格追上 head 时，`try_push` 失败。尾字高位为世代号、低 16 位为下标，环绕后旧值不会与 compare-exchange 匹配。先占槽再写载荷，`ready` 以 release 语义发布。`try_pop` 在 acquire 看到 ready 后才搬走数据，再推进 head。

`hex_encode` 写出小写十六进制，并在末尾放置一个空字符；缓冲须同时容纳这两部分。缓冲过短时返回 -1，原文本不变。`hex_decode` 先检查每一位再写入；长度奇数或某位不是十六进制时返回 -1，且不写入。`bytes_diff` 返回第一处差异的下标，两段相同时返回 -1，指针或长度不可用时返回 -2。

`Mix64` 基于调用方保存的种子继续取值。`below` 会消耗一次取值：上界小于等于 1 时返回 0，更大的上界返回严格小于它的值。`span` 返回从下界到上界、包含两端的值，上界低于下界时失败。该混合算法不是密码学生成器。

`TextBuf<Cap>` 保存 8 到 4096 字节，含末尾空字符。`put`、`put_i64` 或 `put_hex` 失败时，原文本保留。`put_char` 拒绝值为 0 的字节。`put_hex` 的宽度为 1 到 16，值所需位数更多时拒绝。

`SampleBox<Cap>` 保存 2 到 256 个样本。均值向 0 截断，百分位取向上取整后的最近名次；0 分位为最小样本，100 分位为最大样本。`SampleBox` 已满或总和将溢出时，加入失败，新样本不写入。

`StepClock::step` 只向前推进，负步长或会导致溢出的步长被拒绝；`jump` 可跳到任意时刻。`FailBudget::arm` 允许指定次数的成功，之后 `allow` 返回假。`StepList<Cap>` 要求标签非 0，且时间不得早于上一次放入；`take` 复制出已到期标签的一个前缀，缓冲过短时剩余项保留。`ladder_check` 接受空档；买档必须严格递减，卖档必须严格递增；价格或数量非正即失败。`intent_make`、`report_make` 和 `quote_make` 在拒绝时将输出清零。买价高于卖价的行情被拒绝，买价等于卖价则保留。

## 一笔委托

`phase_text` 给出状态名称。`sheet_open` 在调用方自己的委托上写入本地编号、方向、价格和数量；编号为 0、方向无法识别，或价格、数量非正时拒绝，原委托保持不变。`sheet_bind` 记录一次柜台编号；再传入不同的编号会被拒绝。

`sheet_apply` 按状态表推进该委托。状态表不允许的事件不改变任何字段；成交数量大于未完成数量时，整笔不做处理。若一次成交耗尽剩余数量，状态停在部分成交，剩余为 0，须再给一次结束事件才算全部完成。拒绝会记下调用方传入的原因。发送、接受和结束这几类事件只保留第一次非负的时刻，负数时刻不写入。`sheet_ack_ns` 和 `sheet_done_ns` 将这些时刻相减。`sheet_line` 用一行替换文本缓冲，内容为编号、方向、状态、原因、数量、已成和剩余；本地编号无法放入有符号 64 位时拒绝，原行保持不变。

`gate_ask` 对一次下单或一次撤单依次检查，返回第一个命中的原因。名单、通道规则、自成交表、资金行、持仓锁、风控上限、`BrokerWatch` 或流速窗口为空指针时，跳过该项。限价下单要求价格与数量均为正数。名字在名单上即拦截。通道不接受撤单时，返回撤单上限原因；通道不接受该价格类型时，返回价格原因；通道的其他拒绝均为拦截。偏离仅在限价下单且上限大于等于 0 时检查。自成交仅在下单且表存在时检查。设置了 `cash` 与 `cash_need` 时走 `cash_enough`；设置了 `lots` 与 `lock_qty` 时只读检查持仓（`lock_future_ok` / `lock_cash_sell_ok`）：今仓不足返回 `NoToday`，昨仓不足返回 `NoYday`，总仓不足返回 `NoPos`。名单即黑名单。限价下单的 `fee_den` 大于 0 时，冻结额为名义金额加上品种费用（`prelock_ok`）。设置了 `risk` 时检查数量/名义/在途上限（有 `watch` 时走 `BrokerWatch::screen`）。以上检查全部通过后才修改流速窗口；任何更早的失败都不会改动流速窗口与在途侧状态。窗口已达上限时，下单返回流速原因，撤单返回撤单流速原因，窗口保持原样。该调用不发单。

`risk_merge` 对每个正上限取更严格（更小）的一侧，0 表示该轴关闭。`AcctRiskTab` 保存账户级上限，未命中时按 fail-closed 处理。`sign_begin(need)` 复位 `SignSlip` 并设定模块数，各模块随后调用 `sign_pass` / `sign_reject`，最后由 `sign_ready` 汇总（常见 need=3：全局/账户/通道）；拒绝状态一直保持到复位。

`PreTradeGuard` 是 `Rms` 之后的柜台侧规则管线，顺序固定：入参、熔断、开/平黑名单、分类名义上限、账户 1 秒与 10 秒流量、市场 1 秒流量、带预热笔数的累计撤单率、滚动窗口撤单金额比、自成交；首个失败项给出原因（`pre_code_name`）。`FlowGate` 用每账户、每市场 16 个一秒桶承载窗口，单次查询最多 16 个单元，过期桶按纪元忽略，无需清理扫描。`on_submit` 记录下单，可挂单的同时写入 128 槽活动表；开启自成交保护且活动表已满时返回 `ActiveFull` 而不是丢失保护。`on_cancel` 与 `on_done` 维护撤单侧与活动表。全程零分配，上限为 0 即关闭该规则。

`GroupRiskBook` 把带符号数量乘标记价汇总为账户名义，再按组汇总总敞口、净敞口与最大账户敞口。它在 1 Hz 冷线程运行，违规位保持到下次清零，并可查询总/净剩余额度。

`ReplayPace` 将行情时间映射为回放墙钟时间。速度是以 ppm 表示的整数倍（1,000,000 为 1 倍）；最多 16 个有序区段可覆盖默认速度，用于开盘前空档、午休和隔夜。`due` 推进游标，顺序前进为 O(1)，仅在回退时才从起点重算。

## 研究，以及调用方自己的决定

`feat_of` 读取调用方已持有的盘口顶部，给出价差、中间价、不平衡和一个微价格。微价格用对面的数量给本侧价格加权，除法使用宽乘积，商为整数价格；两侧都没有数量时改用中间价。买价缺失，或卖价低于买价时，拒绝。

`horizon_ticks` 将最多四个后续价格换算为整数跳，向零截断。后续价格为负数时表示该档未填写，结果记为 0；价格未变时结果同样为 0。具体填过哪几档由调用方自行掌握。买入在后续价格更高时计为盈利，卖出在后续价格更低时计为盈利。

`RelBook` 为每个名字记录一个标的，最多 64 个名字；同一名字再次绑定会替换其标的。`related` 将指向同一标的的名字复制到缓冲区，直到缓冲区满。`FactorBoard` 为 64 个名字各保留四个最新值，再次写入只替换对应的一格。`Replay` 在调用方已持有的表上向前推进，不自行打开文件。

`study_step` 先应用一批行情，再按新的盘口顶部填写特征：盘口先更新，之后才判断特征。选择函数为空或返回假时，委托单保持原样。选择函数返回一笔委托时，若提供了检查，先执行 `gate_ask`；若提供了委托单，再将其记为已暂存。被拒绝的委托不会改动委托单。提供了委托单但本地编号为 0 时拒绝。该调用不发单。调用方传入的函数就是编写策略之处；库不决定方向，也不决定价格。

## 价格窗口、槽池和两笔费用

`PriceWindow<Cap>` 从下限价格起覆盖 `Cap` 个跳；`Cap` 为 64 到 4096 之间、64 的倍数。`reset` 写入下限和步长，并清空窗口。`set` 写入一侧的数量；数量为 0 时清除该跳。价格不在步长上或落在窗口外时拒绝，原有数量保留。`best` 给出最高的有量买价和最低的有量卖价，空档按机器字批量跳过。`shown_before` 累加严格优于某个价格的数量：买价看更高的价格，卖价看更低的价格，且不计该价格自身的数量。加总会溢出时，输出保持原样并返回失败。

`publish_batch` 写入 1 到 `Cap` 条共用同一读者掩码的槽，随后只存一次尾指针。只要有槽仍被占用，调用即返回 0，环中已有的槽保持原样。`ack_span` 为一个读者连续确认若干位置，遇到无法确认的位置即停止；已确认过的位置保持确认。

`SlotPool<T, Cap>` 保存可平凡复制的记录，`Cap` 为 2 到 1024 之间的 2 的幂。`take` 拒绝编号 0、重复编号以及已满的池。`drop` 将槽归还空闲栈。`find` 返回池内指针，该指针在该编号被丢弃之前有效。

`margin_both` 返回 `价格 * 数量 * 乘数 * 金额分子 / 金额分母` 与 `每手 * 数量` 中的较大者。参数不合法时返回 0，溢出时返回有符号最大值。`right_value` 中方向 1 表示认购、2 表示认沽；方向无法识别或价格为负时返回 -1。

`FillRing` 为单写入者、单读取者。`claim` 返回一个可原地填写的槽；`publish` 使该槽可见；`cancel` 丢弃尚未发布的占用。`take` 复制出最早发布的槽；`take_span` 按调用方给定的条数复制若干槽，读取序号只写一次。每个槽独占一条缓存行。写入者记住上次看到的读取序号，读取者记住上次看到的发布序号；只有当本端副本显示环已满或已空时，才再次读取共享序号。环已满或已占用一个槽时，再次占用会失败，已有内容不被覆盖。

`ExtremeWindow<Cap>` 保留最近 `Cap` 个正价格中的最高价和最低价，`Cap` 为 4 到 256 之间的 2 的幂。非正价格被拒绝，窗口保持原样。`clear` 清空全部价格。该窗口不决定成交。

`TimeLine<Cap>` 按由旧到新的顺序保存同一价格上的编号，`Cap` 为 4 到 256 之间的 2 的幂。`push` 拒绝编号 0、重复编号和已满的队列。`pop` 移除最前面的编号；`erase` 移除某个编号，其余编号的先后顺序不变。拒绝时队列保持原样。

`cover_qty` 遍历调用方已持有的价格和数量。买入计入小于等于限价的价格，卖出计入大于等于限价的价格，两者各走一条循环。在 SSE4.2 上，每一步用一次打包比较处理两个价格，其余部分以四级展开的标量循环收尾。价格或数量非正即跳过；累加到 `need` 即停止。数组保持原样。

`touch_lines` 对每条缓存行执行预取和加载，并处理最后一个字节；在 SSE2 上该加载为 16 字节的打包读。空指针或长度为 0 时不做任何操作。

`util/hint.hpp` 提供 `likely` / `unlikely`、冷热段布局、`assume_aligned`、缓存行长度与预取。在 x86_64 上启用 `PITLANE_NATIVE` 时会增加 `-mprefer-vector-width=256 -mno-avx512f`。`util/simd.hpp` 提供打包的 `zero_i64`、`zero_i64_stream`、`copy_bytes`、`bytes_eq`，以及买入和卖出的 cover 辅助。构建定义了 AVX 时一次清零或拷贝四个 int64，定义 AVX2 时一次比较四个 int64；缺少对应指令集时均走标量实现。`ByteArena` 是定容的匿名 bump 字节 arena：默认以 `MAP_HUGETLB` 映射并将长度对齐到 Hugepagesize，不使用 THP；内核未预留时回退普通匿名页并置 `fallback`，默认还会执行 `mlock` 与 NUMA bind；满容量时拒绝分配。`batch_size_for` 按积压给出自适应微批大小。`RankBits` 用字前缀加 popcount 得到稠密下标；`QuadTab` 把静态键装进每行至多四个键的缓存行表。`SpinLock` 是独占缓存行的 TTAS 自旋锁。`util/bound.hpp` 提供单次比较的下标检查与行走预算。`DagPlan` 以灰/黑染色求拓扑序。类型态票据借助编译期标签，使非法成交在类型层面无法调用。`OwnPair` 保存调用方本地双边最优价。`SlotGate` 在 `on_drop` 之后忽略行情，直到 `seeded` 清掉 `need_seed`。`pick_cut` 与 `tandem_lat` 根据调用方已测得的间隔给出路径切分判定。`SeqPublishRing` 是无背压的序号发布环，写端可在读者未消费时覆写槽位。`global_scale_set` 写入进程内共享的整数 TSC 周期换算系数。`DecideScratch` 暂存调用方装载的带评分候选意图。`host/` 提供 `sched_setaffinity`、调度策略与 nice、IRQ `smp_affinity_list`、`nr_hugepages` / `thp_disable`、`mlockall` 与 NUMA `mbind`；无权限时返回失败。

## 持久状态、快照与尾部证据

`wal_open` 映射一块定长文件日志：`cap` 为记录条数，每条带 128 字节载荷；头部包含魔数、版本、载荷大小、容量、已提交尾指针和同步次数。`wal_append` 先写正文、按字段计算 CRC32C，再发布尾指针；未提交的记录不可见。`wal_append_item` 接受不超过载荷大小的可平凡复制类型。`wal_recover` 按顺序重放已提交记录，遇到第一条序号、长度、类型或校验和不正确的记录即停止，并将尾指针退回最后一条好记录。`wal_sync` 执行显式组提交。日志本身不解释记录含义；调用方写入自己的 Intent、Report、资金或持仓载荷，并在恢复回调中应用。

`SnapRing<T, Cap>` 是单写多读的快照环。头部恰好 64 字节；每格先放序号字，再放 `T`，格从偏移 64 开始。`publish` 在复制正文时将序号置为奇数，并在发布计数前进前再置回偶数。`read` 复制一条记录，若序号发生变化就重试。`snap_open` 建立映射，`snap_view` 校验魔数、版本、槽大小、步长和容量。其他语言的读者可映射同一文件，读取 `magic`、`version`、`slot_bytes`、`stride` 和 `cap`，无需 C++ 类型。

`TscClock::calibrate` 在短窗口内采样 TSC 与 `CLOCK_MONOTONIC_RAW`，并写入 `CycleScale`。`now_ns` / `now_us` 只读取 `rdtsc`。`publish(Desk&, offset_us)` 在发布边界写入 desk 时钟；偏移只在边界处加一次，不进入测量区。`publish(UsSlot&)` 写入独立槽。

`TailBoard` 为每个 lane 维护一个等待直方图、一个间隔直方图、样本数、超预算数和最大周期。`tail_note` 记录样本，仅在跨过已装载触发线的那一次返回真；`tail_report` 给出分位。`TailTape<Cap>` 是小型事件 tape，可按需冻结，旁路程序读取最近事件时不会阻塞写端。

`ShadowStats` 对比真实成交与影子成交。买入滑点为 `real_px - sim_px`，卖出为 `sim_px - real_px`；正值表示真实执行更差。`ShadowBook` 为每个执行算法保留一行。`report` 返回计数、带符号与绝对滑点、名义金额和分位。

`ReplayTape` 保存一段有界的环位置与记录。`replay_capture_all` 复制已发布的范围。`replay_ring` 按顺序重发，`FaultPlan` 可以丢弃一次发布，或让某个槽不予确认。若始终不确认，`publish` 最终失败，回放停在原地，不覆盖正在使用的数据。

`MboBook` 用固定槽保存活动委托，并用固定桶链按编号建立索引。`apply` 接受新增、修改、撤单和成交。`best`、`depth`、`qty_at` 与 `invariant` 从活动委托推导视图。`RouteBook::unbind` 解除一条绑定；`generation` 在每次真实变化时前进；`route_control` 解析 `strategy|algo` 控制文本。`StratEngine::routes` 应用这些控制，`pin_cpu` 在建图时为策略线程绑定 CPU。

`OrderBook` 是从逐笔行情重建的满深度逐单订单簿。`add` / `modify` / `cancel` / `trade` 按委托编号应用柜台消息；成交回报不带编号时用 `trade_at` 按价位消耗 FIFO；`best`、`depth`、`qty_at`、`order`、`ahead` 同时给出价格优先与时间优先视图。价格域是固定 tick 窗口，用占用位图和摘要字定位最优价；每个价位是一条侵入式 FIFO 委托链；固定桶链编号表让改单、撤单和成交达到 O(1) 平均。`modify` 在同价减量时保留队位，在改价或增量时移到队尾。`load` 从 L3 快照重建（同侧最优价在前，同价按 FIFO），并可初始化 `SeqWatch`；`apply_ordered` 遇到序号缺口时拒绝消息且不改动簿。`OrderBook::Caps`（ticks、orders、levels）对模板存储做软限制；`set_caps` 仅在空簿时生效，`in_window` 判断价格是否在当前 tick 窗口内，`caps()` 返回生效上限。所有存储定长：无堆、无锁、无浮点。

`SameSession` 用同一策略对象跑一条录好的事件带，覆盖最快回测和历史回放。`SameEngine` 是这条路径的实盘和仿真宿主：把 `MboNote` 应用到策略自己的 `OrderBook`，并把 `Intent` 发到 desk 环上。策略只读注入的 `RunClock`。最快回测把两段委托延迟都压成 0。历史回放把交易所时间和本地到达时间放在同一条时钟上，去程和回程延迟取自行情延迟、一条实盘采样，或行情延迟的四倍和三倍。委托在本地发出时间加上去程延迟后进入交易所，回报在该到达时刻加上回程延迟后可见。主动单只读盘口并逐档成交，盘口保持原样。被动成交用风险厌恶队列：成交消耗前方数量，撤单不改变排队位置，价格被打穿则整笔成交。成交走同一套 `Oms`、`Rms`、`PreTradeGuard` 和 `Pms`，现金按方向变动。事件带是定长 `SameEvent` 数组；`same_shift_local` 把每条本地时间平移同一增量，交易所时间不动。

`MboTapeWriter` / `MboTapeReader` 把 `SameEvent` 事件带按 64 字节头、定长块和提交记录落盘；提交版本不可变，截断或半写尾部会被拒绝而不是猜读。`append` 拒绝本地时间回退或早于交易所时间的行，`replay` 以 128 行一批把某个版本直接交给 `SameSession`。`mbo_snapshot_rows` 从事件带中抽取某个标的的 L3 快照行，`MboJoin` 按快照序号丢弃已经并入快照的增量 `MboNote`，因此晚加入的策略可以从快照加后续逐笔开始，而不会重放旧消息。

`QueueCfg` / `queue_plan` 是队列感知的被动单决策：给定前方数量、剩余量和双边最优价，返回持有、向盘口改价或撤单；改价不会穿过对手价，也不会低于最小边际。传入 `OrderBook` 和本地方案编号时，`queue_plan` 用 `ahead` 读取真实队位。`VenueBooks` 为每个柜台保存一本 `OrderBook`，汇总最优价与合并深度，并把每个在线柜台转成 `VenueTop` 交给 SOR；`attach` 可同时给出费率与延迟惩罚（bps），停机柜台用一个标志跳过，恢复后无需重建书。`VenueBooks::Caps`（venues、ticks、orders、levels、depth）在第一次 `attach` 前为所有柜台簿统一设定软容量；已有柜台挂接后 `set_caps` 拒绝修改，`caps()` 返回当前值。

`net_pack` / `net_unpack` 在 32 字节 `NetHeader` 之后放置定长 desk 记录；头部包含魔数、版本、长度和 CRC32C。`TermLog` 是单写多读的 term log：包含 data、pad、heartbeat 三种帧；term 通过 pad 帧轮转；每个读者有自己的绝对位置；当最慢读者即将被覆盖时，`publish` 直接失败。`UdpLink` 是非阻塞 IPv4 数据报 socket，只承载 pitlane 与 pitlane 之间的流量；`open` / `close` 属于启动和退出路径。`ReplicaLog` 是 leader/follower 日志：`follower_append` 校验 `prev_index` / `prev_term`，leader 按 `match` 的多数派提交，`apply` 按 index 顺序返回已提交条目。`RemoteHub` 将 desk 的回报和行情抽取到出站日志，并把解析出的远端 `Intent` 帧写入 `Desk::intents`；本机 `Center` 仍是唯一枢纽。

`Oms` 用固定池保存调用方委托。`submit` / `ack` / `fill` / `cancel` / `confirm_cancel` / `reject` / `amend` 推动 `Phase`，拒绝重复的柜台成交编号，并维护 `filled`、`leaves`、`avg_px`。`parent_progress` 聚合子单。`sor` 按包含 taker 费用与延迟惩罚的有效买价/卖价比较柜台，遵守柜台上限和最小变动单位，按成交权重分配被动单；`ShownHold` 记录已发出但尚未回来的可见数量。`Ems` 打开父单切片计划，在 `slice_poll` 切出数量时通过 SOR 产生子单，并记录成交。`Pms` 以平均成本维护多空持仓、今昨仓、已实现盈亏、费用和未实现盈亏。`Rms` 是纯盘前检查，覆盖数量、名义金额、当日名义、持仓、在场委托、下单速率、价格带、现金和停机标志。多空总持仓上限只约束开仓单（`RmsReq::off == 0`），平仓单仍然放行，使对冲账户总能降低风险。卖出超过净多头时返回 `RmsCode::Short`，只有设置 `RmsReq::allow_short` 才放行；这就是按品种关闭卖空的方式，无需柜台特例。

`clear/clearing.hpp` 是清算与结算路径，核心为 `ClearingBook`。成交在多头和空头两侧分别开 FIFO 批次，平仓按最早的反向批次撮合，因此上次日终之前的昨仓先于今仓被平。每个批次同时保留成交价（收盘价基准）和结算价（结算价基准）。`settle(now, marks, n)` 按结算价盯市，将盯市变动计入已实现（结算基准），重置批次基准，然后把全部批次转为昨仓、当日计数归零并追加一条日终记录；`settle(now)` 只做日期滚动，不重估。费率分三种：开仓用 `fee_ppm`，平昨用 `close_fee_ppm`（缺省取 `fee_ppm`），平今用 `close_today_fee_ppm`（缺省取平昨费率）；另有每笔最低收费和卖出印花税，佣金与印花税分开累计。资金由 `set_cash` 的期初余额加上流水环构成，环内除 `deposit` / `withdraw` 外还记录分红、计提费用、融资利息与份额申赎，可由 `cash_moves_since` 增量读取；`cash_balance = 期初 + 入金 - 出金 + 收益 - 费用 + 申购 - 赎回`，`equity = cash_balance + 已实现 - 费用 + 未实现`，`equity_settle` 为结算价基准权益，`today_pnl` 扣除上次结算后的出入金与申赎流水，`total_pnl` 为权益减去出资，收益与费用保留在盈亏内。`accrue_expense(kind, amount, now)` 分别累计管理费、托管费、销售服务费与其他费用；`accrue_interest(amount, now)` 累计融资利息，负数表示冲回并按原值记录。`apply_corp(ClrCorp, now)` 处理公司行为：现金分红按 `per10_cash`（1e-4 单位）计税，净空头记为负的应付；送股按 `per10_stock` 生成零成本批次，净空头拒绝执行；拆并股（`kClrSplit` / `kClrMerge`）按 `new = old * num / den` 饱和取整，合并要求 `num < den`，数量归零则整个事件失败；同一 `(name, event_id)` 只入账一次。`subscribe` / `redeem` 按变动前单位净值申赎，更新 `shares`、`shares_in`、`shares_out`，赎回超过当前份额时直接拒绝。`set_shares` 把权益换算为单位净值，`cumulative_nav = 单位净值 + distributions_ppm`，现金分红按 `gross * 1e6 / shares` 抬高分布。每次日终保留 32 条日记录（权益、现金、净值、扣除流水后的当日盈亏、收益、费用、累计净值），`clr_period` 汇总当日、7 日、30 日与年初至今。每个品种行给出今仓/昨仓数量、两种基准的盈亏、收盘价与结算价、保证金、市值与币种；`ccy_id` / `set_rate` 将合计折算为基准币种，`fx_missing` 统计未配置汇率的行。`report` 同时按账号将清算净数量与 `Pms` 对账。`ClearingBoard` 用双槽发布报告，读取方不会阻塞交易线程。

`clear/fx.hpp` 提供三层汇率梯子。`FxLadder` 以 ppm 保存本地币→结算币、结算币→本币、未结盈亏→本币三条报价；`fx_to_base`、`fx_unsettled_to_base`、`fx_mtm` 与 `fx_mtm_close` 逐层折算并做饱和处理。`fx_settle(UnsettledLot*, n, want_local, rate)` 将指定金额的未结盈亏结汇，按绝对值从大到小消耗切片，返回搬动的本币金额，并通过 `kFxSettleOk`、`kFxSettleEmpty`、`kFxSettleSign`、`kFxSettleTooLarge`、`kFxSettleRate` 或 `kFxSettleCapacity` 报告结果；被拒绝的调用不会修改任何切片。

`clear/eval.hpp` 将成交明细归并为估值行。`EvalKey` 由产品、策略、交易员、对手、账号、标的与多空方向组成。`EvalBook<Cap>` 是定长开放寻址表；`merge` 按数量加权维护结算价成本与收盘价成本，并累加已结/未结已实现盈亏、费用与上日总额，表满时本次归并失败而不扩容。`eval_mark` 对剩余数量按两种基准盯市，加上已结算盈亏与按未结汇率折算的未结盈亏，返回总额、当日与展示费用。

`clear/follow.hpp` 在不重新撮合的前提下对目标组合估值。`FollowTarget` 支持数量、权重、指定价与成交回放四种目标；权重数量按规模×权重÷（价格×乘数）计算，并经过汇率腿；`FollowBook` 记录上日锚点，按加权平均成本应用成交，并提供普通、指定与回放三种理论盈亏，分别拆分持有、买入、卖出与成本。`follow_scale_of` 支持固定规模、昨日多头市值、多空总市值与份额×单位净值；`follow_day_nav` 为 1 + 盈亏/规模；`follow_fill_custody` 用托管规模之后的盈亏补齐；`follow_attr` 拆分贡献与时机。`FollowTrack<Cap>` 把模型与实盘净值点折算为收益、缺口、平均绝对缺口与最大缺口。

`clear/follow_report.hpp` 把跟随即时结果扩成可供控制台展示的报告。`follow_trade_rows` 从 `FollowBook` 的持仓、目标、成交与标记价生成 `FollowTradeRow`：逐品种给出昨仓、昨成本、目标数量、买入/卖出数量与金额、加权均价、费用、持有/买入/卖出/成本/浮动盈亏、本币与基准币盈亏及 ppm 收益率；当日没有成交的品种仍给出浮动盈亏。`follow_report_build` 将模型与实盘两组日期序列按日对齐，计算复利累计、日差/累计差、当前与历史最大回撤、实时回撤、月度收益、跟踪误差、胜率与活跃天数，`follow_report_csv` 输出逐日明细。`follow_load_back_csv`/`follow_load_live_csv` 接受小数比率（如 `1.0125`）或整数 ppm；`follow_conf_load`/`follow_conf_apply` 解析 `following.conf` 的 `mode/scale/fixed_scale/fund_shares/unit_nav_ppm/trade_cost_ppm/stamp_ppm/mark_mode/nmin/bar_path/source/position/target/fill/mark/back/live` 行并装载到 `FollowBook`。`follow_load_bars_csv` 读取分钟线；`follow_mark_from_bars` 给出收盘、开盘、昨收、TWAP（最近 `nmin` 根收盘均价）或 VWAP（成交额除以成交量）。

`clear/fund.hpp` 由期初净值、当日盈亏、节假日盈亏、份额变动与托管缺口计算单位净值与累计净值。`fund_class_unit` 在同一资产池上按各自份额、权益比例与缺口计算 A/B 类单位净值；`fund_ab_share_diff` 以两类各自的上日单位净值为份额变动定价，供母基金做申赎修正。`fund_nav_align` 将清算净值重新锚定到最近共同托管净值，`fund_backfill` 为无估值日的产品补齐日期，`fund_extrapolate_max` 与 `fund_drawdown_ppm` 在托管滞后时外推高点并计算回撤。`fund_ytd_ppm`、`fund_line_ppm`、`margin_interest_delta` 与 `fund_share_sync` 覆盖报表列、预警/止损线与应付费用、份额修正。`custody_fee_delta` 对下降的应付计提全额冲回；`custody_fees` 合并托管、管理、销售费用与预估税，并按每月首个非零日处理增值税。`year_carry` 将开仓成本改写为结转日盯市价，除非该批次当日已在另一币种结汇。

`clear/pipeline.hpp` 将日终流程编排为导入、清算、估值、核对、报表五步。`ClearPipeline::request` 自动补齐仍然需要的上游步骤：仅因依赖被拉入且已成功的步骤保留结果，调用方显式点名的步骤则强制重跑。`next` 返回第一个上游已完成或已跳过、可以开始的步骤；`begin`、`complete`、`skip` 推进状态并携带业务错误码。任一步失败都会阻塞其后的全部步骤；某一步重跑成功会把下游结果重置为待运行，避免新旧结果混用。`summary` 返回各状态计数、失败掩码与耗时，`cancel` 取消本轮。

`clear/task.hpp` 把流水线包装成控制台可长期持有的清算任务板。`ClearTaskReq` 携带动作（Start/Cancel）、模式（DailyTask/RealSub）、步骤位、起止日期与交易员/产品/策略/账号/标的过滤；`ClearTaskMeta` 是逐行匹配的元数据，`clear_task_match` 对未填写字段通配。`ClearTaskSlot` 保存任务身份、过滤条件、流水线状态、创建/开始/结束时间、成功/失败/跳过/阻塞/待运行计数、失败掩码、行数、差异数、备注与步骤状态；`ClearTaskBoard<Cap>` 以固定 16 槽管理 `submit`、`start`、`begin_step`、`complete_step`、`skip_step`、`finalize`、`cancel_id`、`evict_one`、`find` 与 `at`，满槽时淘汰最旧已完成任务，全程无堆分配。

`clear/verify.hpp` 按日终台面所需的粒度与对手方核对。`PositionVerify<Cap>` 以产品、账号、标的与方向（多、空或净）为键，报告券商减清算的数量差；`CostVerify<Cap>` 以产品、账号、标的为键，报告券商减清算的费用差；`UnitNavVerify<Cap>` 以产品为键，比较单位净值、累计净值与份额。三张表均为定长开放寻址；对手方缺行记为失败，而非按零处理。`VerifySum` 返回核对数、失败数、缺失数、绝对差合计与最大差。全程不分配内存。

`clear/statement.hpp` 负责托管方对账单的导入与核对。`StmtBook::load_csv` 读取 `name,qty,equity,realized,unrealized`，支持 `#` 注释、空行、CRLF 与省略金额列；同名行以最后一行为准。`recon_three_way(report, a, b, qty_tol, money_tol, out)` 将内部账与对账单 A、B 三方对齐，给出每个品种的三个数量与权益（缺失源为 `INT64_MIN`）、内部−A、内部−B、A−B 三组差异；超过容差（含等于）即置 `qty_bad` / `money_bad`。`recon_csv` 输出差异表。

`clear/statement_detail.hpp` 解析多券商结算明细与托管估值报告。`StmtDetailBook::load` 支持英文/中文表头、逗号或 Tab、`"` 引号、单独或合并的费用列、无表头兜底以及负数数量推断方向，把每行归并为 `StmtDetailRow` 并按品种累加买卖数量/金额、佣金、印花税、过户费、其他费用和总费用；`resolve_names` 可把外部代码映射为内部品种名。`recon_detail` 将汇总结果与内部清算持仓/费用/成交额按品种对齐并按 `qty_tol`/`fee_tol`/`amount_tol` 标记差异，`detail_recon_csv` 写出差异表。`CustodyBook::load` 读取 `key=value` 元数据与资产明细表，含 A/B 类份额与单位净值，`custody_reconcile` 核对单位净值、份额、净资产与逐品种持仓。

`clear/etf_pr.hpp` 把 ETF 申赎清单展开为创设与赎回腿。`cash_sub` 0 禁止替代、1 允许、2 必须现金、3 事后退补。T 日记预估现金；若给出次日现金差额则替换预估。同市场缺口记为 T 日现金替代数量与 T+2 补券数量。跨市场品种按成分市价现金结算，创设加溢价、赎回减折价。交付份额的过户费为数量的 250 ppm。

`clear/fee_split.hpp` 把账户日总费用按成交额分摊到品种，全部金额为零时改按数量。最后一个有权重的品种承接余数，使分摊合计等于输入总额。

`clear/report.hpp` 将已结算的净值序列折算为区间报表。`NavTrack<Cap>` 是定长环：同一时间戳覆盖尾部，更早的时间戳被拒绝，`since` 复制起点之后的点。`report_fold` 返回收益率、年化、区间均值与平均绝对收益（波动）、Sharpe（均值/波动）、最大与实时回撤、胜率、最好与最差区间、基准收益、超额、跟踪误差、信息比率与费用，全部为整数 ppm。`rpt_since` 解析 UTC 日、周一起算的周、月、年起点，`report_csv` 输出一行。控制台在自己的线程上用清算快照更新该环。

`clear/report_pack.hpp` 生成控制台终表。`clr_ymd_of` 把结算时间戳转换为日期与年份；`ClearFinalCfg` 携带预警/止损单位净值（ppm）、初始净值与年份；`ClearFinalTable` 保存逐日 `ClearFinalRow`（日期、序号、权益、单位净值、累计/累计净值、净值变化、YTD、当日结算/收盘盈亏、累计盈亏、产品规模、当前/历史最大回撤、距预警/止损线 ppm、费用、成交额与成交笔数）及合计与末行摘要。`clear_final_build` 按已结算日序列计算：净值变化相对上一日单位净值，YTD 以年初前累计净值为基，回撤基于累计净值，预警/止损距离为 `(unit_nav - line) × 1e6 / line`（线小于等于 0 时填 1,000,000）；`clear_final_csv` 输出明细 CSV。

`study/ah.hpp` 计算 A/H 比价。`ah_adjust_a` 用 H 侧每股现金与送股比例调整 A 价；`ah_premium_ppm` 以调整后 A 除以（H×H 兑 A 汇率）；`AhBook` 维护定长配对表、行情、汇率、分红与上次溢价。`AhCalendar` 给出仅 A、仅 H、双边与下一个共同交易日；`AhCarry` 将单边交易日的盈亏保留到双边日；`AhTrack<Cap>` 保存等权溢价供控制台绘图。

`order/algo.hpp` 是自适应母单执行器。`ExecCfg` 设定风格（直线 TWAP、成交量曲线 VWAP、不定时直通）、总量、时间跨度、整手、最小变动价位、单笔与最小单笔、参与率、追赶带、重挂间隔、迟到容忍、行情过期、挂单与吃价步数、封板只发一次标志，以及可选的涨停价与跌停价。`target_at` 按直线或权重曲线返回累计应完成量。`poll` 每次最多输出一条下单或撤单：落后计划的子单以 `Style::Immediate` 吃价，按计划的子单以 `Style::Day` 挂价；工作超过 `reorder_us` 的子单先撤一次再重报；行情过期则暂停；结束时间加上 `timeout_us` 后强制推送剩余量。未设置 `allow_at_limit` 时，买单触及跌停、卖单触及涨停即停止。`on_ack`、`on_fill`、`on_cancel`、`on_reject`、`pause`、`resume` 与 `stop` 补全状态机，`row` 给出进度、均价与计数。`BasketLegCtl` 与 `basket_child` 将同样的控制按篮子单腿、针对带符号净持仓应用。

`book/session_frame.hpp` 把标的所属场所展开为日内时段阶梯。`session_profile_for` 按标的类别与柜台代码映射到具体档：主板 A 股与 ETF（含 2026 年 7 月新规的收盘集合竞价和 15:00–15:30 盘后固定价格）、科创板/创业板、场内期权、港股、日夜盘商品期货、中金所股指期货（含 14:57–15:00 收盘集合竞价）与国债期货。`session_profile_id` 与 `session_profile_parse` 给每个内置档一个稳定名称（`astock`、`astock-ah`、`hkstock`、`future-night-2300`、`index-future`、`bond-future`），可直接写在配置与 JSON 里；`SessionProfile::Custom` 与 `book/session_profiles.hpp` 的 `SessionProfileTable` 解析 `run/sessions.conf` 的命名自定义会场（`profile = <id> [tz=...] [weekend=...] [calendar=shared|none] HH:MM-HH:MM:<kind> ...`），自带时区换算、周末掩码与共享日历开关，新柜台/海外会场无需改核心。`session_day_build` 生成某一天的 `PhaseSpan` 列表——`pre_open`、`auction`（申报，可撤）、`auction_nocancel`、`auction_match`（撮合分钟，不接新单与撤单）、`continuous`、`break`、`close_auction`、`after_hours`——每段都带下单与撤单标志（`phase_kind_access` 统一给出）。商品期货日盘与夜盘分别建模 8:55–8:59 / 20:55–20:59 申报与 8:59–9:00 / 20:59–21:00 撮合；夜盘收盘按品种（02:30/01:00/23:00，集运指数 EC 无夜盘），法定节假日前一交易日（跳过周末向前找下一个工作日）为节假日时当晚不生成夜盘段；同时处理周末、`ClosedDays` 节假日以及港股半日市的 `halfday`。`session_phase_at` 与 `session_phase_lookup` 回答某一秒处于哪个时段，后者还能看到昨晚开盘、跨零点的夜盘尾段（含周五夜盘在周六凌晨的尾段）。`session_next_begin`、`session_span_remaining`、`session_day_open` 用于倒计时；`phase_limit_only` 标记只接受带价限价单的时段。内置 A 股、港股、场内期权、商品期货与中金所各档固定按会场时区 UTC+08:00 编写，生成日历时换算到服务器本地秒（自定义档使用 `tz=`），因此服务器运行在 UTC 或其他时区也不会错判交易时段；`session_clock` 与 `session_stamp_us` 在微秒时间戳与本地日期+当日秒之间换算，`hk_half_day` 内置港股三个固定半日市与近年的农历除夕。全部是纯整数表：查询不分配、不加锁、不读时钟。

`ops/session_board.hpp` 发布这些时段表：每个档一行 `SessionRowView`，用 seqlock 写入，HTTP 线程整行拷贝；`SessionBook::phase` 给出某一秒的 `SessionPhaseView`，无梯子的档（如美股）返回未建模，不参与拦截。`ops/session_gate.hpp` 把该视图变成盘前裁决：`session_check_entry` 在休市、午休、集合竞价撮合分钟、开盘撮合后的冻结窗口拒绝新单，在集合竞价与盘后固定价格阶段拒绝非限价价格模式（市价、对手价、己方价），允许带价限价单，并且从不拦截撤单，也不拦截本版本未建模的标的；隔夜尾段不因次日无交易日而误判休市。`order/style_flags.hpp` 的 `phase_counter_flags` 按阶段把任意委托方式改为限价当日单；`order/manual.hpp` 的 `ManualBook::set_phase` 回调让手工/篮子/算法/条件单在集合竞价阶段自动走该改写。

`book/sessions.hpp` 以整分钟为粒度回答交易时钟问题。`session_total_min`、`session_elapsed_min`、`session_remaining_min`、`session_open_at`、`session_next_open_min` 与 `session_next_close_min` 使用与日历相同的 `Span` 表，其中包含跨夜 `Span`。`session_add_min` 与 `session_sub_min` 在开盘区间内推进或回退，跳过午休与夜盘休市，可跨过午夜，并通过 `day_shift` 返回跨过的自然日数。空表、零长度 span、负 delta 与 `INT64_MIN` 均有确定行为。

`order/auction.hpp` 处理开盘或收盘集合竞价。`AucCfg` 给出买卖方向、竞价类型、时间窗、总量、整手、最小变动价位、可选分档表以及涨跌停价。`px_mode` 可取指定限价（按网格向有利方向对齐）、对手价加减 `adjust_ticks`，或中间价向有利方向对齐。子单以 `Style::Day` 发出（集合竞价只接受限价当日单）。`poll` 同一时刻只发一笔子单，在途时不重复发单；拒单或撤单后换新 id 重发，并按 `max_clip` 与整手裁剪。未设置 `allow_at_limit` 时，买单触及跌停、卖单触及涨停即停止。窗口结束后要么停止，要么进入 `Roll`，由 `roll_out` 将未成交量交给连续竞价母单。`AucRow` 给出进度、均价与计数。

`order/unlock.hpp` 用于解对锁：同一标的上锁仓的多头与空头按配对数量同时减仓。`UnlockPlan::open` 接收两侧当日可平数量，取较小者向下取整手作为配对目标。`step` 仅在某条腿尚未达到目标时给出对应的卖出多头或买回空头子单，因此单边成交或撤单后，另一条腿会在下一拍补齐，不会留下半解开的锁仓。`clip` 限制每条腿的单拍数量；`on_fill` 在目标处截断；`on_cancel` 与 `on_reject` 将数量退回并重新发出。`row` 给出两侧锁仓量、配对目标、已完成与在途数量、较小一侧或整手取整留下的余量，以及各项计数。

`order/basket_pair.hpp` 把两份篮子按行配对：A 中每一行在 B 里找第一条同账户、同柜台、同合约且方向相反的未匹配行，取较小数量并从两侧扣减，余量留给操作员导出。它不发往柜台——这与 `NetBook` 在单篮子内做买卖净额不同。

`order/netting.hpp` 在发出任何子单之前先对篮子做净额：同一作用域内的买卖相抵，差额按每个键输出一笔净单。作用域可以是账户加柜台、账户内跨柜台，或在允许跨账户净额时仅看标的。键按首次出现的顺序保留；净额为零的键直接丢弃，其余按 `lot` 向下取整，余量只记账、不对外发送。表在构造时定容：超出容量的新键计为溢出，已有键的后续行仍可继续合并。`legs` 给出总量、净量、取整余量、被抵消的数量以及各项行数。

`ops/app_list.hpp` 用普通文件而不是数据表保存期望的进程清单：`app = <name> <role>`，另可带 `order`、`depends`、`path`、`config`、`site`、`exec`、`args`、`params`、`python`、`window=HHMM-HHMM`、`enabled`。`site` 把进程绑定到 `monitor.conf` 里的子系统，控制台据此区分「进程停了」和「不在它的运行时段」。`exec` 是本机 `--role app-host` 代理会为该行拉起的命令；没有它的行只作清单展示，启停/重启会被拒绝。`args` 是 argv 尾部，`params` 以环境变量注入子进程（不经 shell）；`app_params_hash` 对 `params` 做摘要，控制台据此标出「文件已改、进程未重启」的漂移。`load_apps` 在启动时解析一次，`sort_apps` 按启动顺序排序，控制台把结果显示在网关旁边，操作员因此能看到「应该有哪些进程、按什么顺序起」，而不只是「哪个网关停了」。清单还要和实际运行的进程对照，`app_health` 给出每行的状态：`running`、`stopped`、`failed`、`missing`、`disabled`、`unknown`。其中 `missing` 单独存在，是因为「文件里写了、宿主上从没起过」多半是名字写错或角色漏发，和「起过又停了」是两种故障，混成一个状态就藏掉了配置错误。

`ops/role_beat.hpp` 把共享块里的角色心跳变成 supervisor 给不出的那个信号：`waitpid` 只能报告退出的角色，而还活着却卡住的角色 pid 照样有效，要等到成交不再出现才被发现。`role_beat_state` 把心跳与 `role_stale_us` 比较：从未写过心跳的角色是 `unknown`，既覆盖「这个部署不跑它」也覆盖「还没启动」，因此单进程台面不会常驻一条故障；只有写过又安静下来的才是 `stale`。年龄在零处截断，避免 NTP 跳变把健康角色排到「最差优先」表的最上面。

`ops/command.hpp` 里的 `OpsAuditRec` 按台面操作日志的方式保存动作：`user`、简短请求摘要 `req`、回执文字 `rsp`、目标网关，以及 `stamp_us` 与 `done_us` 两个时间。`OpsChannel::ack` 把回执原因拷进记录，使其不随临时的结果槽丢失。

`ops/monitor_board.hpp` 是运维指标板：每个信号一行 `IndicatorRow`，含 `current`、`warn`、`critical` 与推导出的`level`（0 正常、1 预警、2 严重）。`indicator_level` 按区间比较，区间为 0 表示不启用、永不上报，因此未配置的指标显示正常而不是误报。`indicators_from_health` 把 `HealthSample` 转成行，预警带默认取严重阈值的 80%，与 `health_eval` 一致，指标板与告警环因此不会互相矛盾。`MonitorBoard` 用 seqlock 发布：`begin`、逐行 `add`、`finish`，读取方用 `at` 整行拷贝。

`ops/table_file.hpp` 是这些表共用的底层：一行一条记录、位置字段定身份、`name=value` 存放其余字段，写回走临时文件加重命名。`ops/data_conf.hpp` 收四张最常用的表——产品簿（`product`）、交易员名册（`trader`）、汇率（`rate`，ppm 计价，反向取倒数，同币种为平价）、指标字典（`indicator`，把风险指标代码翻成可读名，未收录的代码仍显示原码）。`ops/roles_conf.hpp` 收角色与权限（权限用名字写，可读可 diff，并从编译期五档播种）、应用升级记录（按 `sn` 幂等，重放同一序号只更新不追加）以及资金账户文件的写回。`ops/blacklist_conf.hpp` 分开平黑名单：两种名单在同一文件里各占一行，因为“禁止开仓”是风控判断，而“禁止平仓”会锁住持仓、需要更高的确认门槛，操作员应当能只动一边。

`ops/data_fuse.hpp` 用字段相对误差均方根给源日频相对参照日频打分，按品种选取最低分来源，按行数给委托文件排序，去掉命名会场时段外的逐笔，并列出时段应有但分钟线未产出的分钟。

`ops/data_quality.hpp` 收行情治理与分钟线。`DqReason` 是拒收原因位掩码，覆盖坏价、买一卖一倒挂、非法数量、时间非单调/重复、价格跳变、宽价差与零成交量；`dq_check` 输出原因，`DqCleaner::push` 逐行过滤并把合格行情写入调用方结构，`DqCleanStats` 记录保留/丢弃/空洞、首尾时间、最后盘口与累计量；`dq_merge` 对多源报价投票，冲突时回退最新源并置分歧标记。`DqBarBuilder<Cap>` 按分钟聚合 OHLC、成交量、成交额与 VWAP，支持首尾填充（`fill_head`/`fill_tail`）、停牌填充（`fill_suspended`）与 `finalize`，输出 `DqBar`：真实/首/尾/停牌/中间空洞填充位、停牌标志、涨跌停可买卖标记以及 5/10/30/60 分钟滚动成交量与 VWAP。`dq_load_quotes_csv`、`dq_load_ticks_csv` 一次性解析 CSV；`dq_file_rows` 按 64 KB 块流式计算文件行数，`dq_file_stat`/`dq_check_path` 验证文件存在、mtime 年龄、同日、最小行数与交易日，`DqCheckTable::load` 解析 `check = <id> <name> <path> [max_age_sec=][same_day=][min_rows=][trading_day=][enabled=]`。

`ops/acct_limits.hpp` 把每账户的盘前规则放进 `run/risk-acct.conf`：`acct = <num> [counter=<id|n>]` 一行一套（可选按柜台），可带 `max_notional`（最多八个值，槽 0 为默认、1..7 按品种类别覆盖）、`max_orders_1s`、`max_orders_10s`、`max_market_orders_1s`、`max_cancel_ratio_ppm`、`min_orders_for_ratio`、`max_cancel_amount_ratio_ppm`、`cancel_amount_window_s` 与 `self_trade`。一行是**完整的**规则集，语义与 `ops.conf` 的全局规则一致：未写的键即关闭，而不是继承全局——否则读一行的人无法知道哪条上限在生效。解析顺序为柜台行 → 账户行 → 全局。`acct_limits_load` 跳过畸形行与重复的 (账户, 柜台) 键（重复按首次出现），`acct_limits_save` 用临时文件加重命名落盘，`acct_limits_upsert`/`acct_limits_remove` 保持文件行序。`PreTradeGuard` 增加 `set_acct_limits`/`acct_limits`/`effective`，`check()` 在入口解析一次生效集合，因此同一次检查里的每条规则都对着同一个账户（及柜台）的同一套数字。

`ops/monitor_conf.hpp` 把监控自身的描述放进普通文件而不是数据表，共三类：`site` 声明一个子系统及其星期跨度与运行时段（`site = <id> <name> [machine=<host>] [week=<1-7>-<1-7>] [window=HHMM-HHMM] [enabled=0|1]`），`limit` 给某个维度下某个分桶的某个指标两档阈值（`limit = <axis> <bucket> <indicator> <warn> <critical>`），`group` 把若干资金账户合成为一个组合并给出总额、净额与单账户上限。`site_state` 把日历、报告新鲜度与应用健康合成一个状态，`off-week` 与 `off-hours` 不在告警之列——「这个时段本来就不该起」和「该起却没起」混成一种状态，运维就会在每个傍晚被自己的部署叫醒。`MonitorConf::resolve` 按精确桶、桶兜底、维度兜底、全局兜底的顺序解析阈值，指标名两侧的 `_ppm` 单位后缀不参与比较，因此文件写 `count_cancel_ratio_ppm` 与指标板上的 `count_cancel_ratio` 命中同一行。`save` 把整份配置按读取时的格式写回并原子替换，控制台上的改动因此重启后仍然生效。

`ops/monitor_rollup.hpp` 收三张滚动表。`site_tally` 把一个站点的进程清单与实时进程集对照，并按各进程自己的 `window=` 只统计当前应运行的子集，`app_row_state` 让时段外的进程显示 `off-hours` 而不是 `missing`：只做日盘的策略在深夜缺失不是故障。`BucketHistory` 为每个（维度、分桶、指标）留一条短环，交易线程每次上报追加一行，`samples` 按时间窗取回，`export_csv` 与 `import_csv` 让一个会话的采样可以落盘再回看。`group_fold` 用调用方给出的持仓与标记价读函数把各账户折成分组行，给出总额、净额、最大单账户以及剩余额度，没有任何持仓的分组仍报告它的上限，因此闲置的组合在页面上是可见的而不是消失。

`ops/risk_axis.hpp` 把风险计数折叠成分台汇报的六个维度：产品、账户、策略、产品&策略、账户&策略、账户&市场。`risk_fold_bucket` 为一个桶给出每个指标一行（委托与撤单的数量和金额、两个 ppm 比率、秒级委托流、持仓、名义金额、回撤），`risk_flow_buckets` 从 `FlowGate` 推导账户与账户&市场两个桶，`risk_sort` 按维度再按键排序，读取方可以逐维度遍历。

`ops/policy.hpp` 是控制台的运行策略：按账户的下单限额、交易时段闸门开关，以及 `risk_exempt`——以逗号分隔的免风控策略 id 列表。`risk_exempt_has(list, id)` 精确匹配，因此 `mm` 不会放过 `mm2`。名单内的策略跳过限额、自成交、黑名单、整手与 T+1 检查，但熔断、暂停、链路断开、柜台账本恢复等场所状态闸门仍然生效，因为它们描述的是场所而非单笔委托。每一笔免检都计入 `StatusSnapshot::risk_bypassed`，所以未受风控的策略会显示在控制台上，而不是仅仅从拒单计数里消失。

`ops/instruments.hpp` 保存按合约的参考数据：分类、币种、标量 tick、乘数、保证金与费率、可选整手、单笔最小与最大委托量，以及最多八档 `tickb=<lo>:<hi>:<step>,...`。`px_step(px)` 与 `qty_ok(qty)` 回答盘前的两个问题，`InstrumentRegistry` 按名称转发。`t1_settles(class)` 说明该类别在交易上是否 T+1（内地股票与 ETF 是），正因如此，当日买入的持仓在次日之前「可卖量」小于「持仓量」。`intraday_allowed(allow, name)` 读取部署的豁免集合：做市商、专项程序或可转债可以当日回转当日买入的数量。

`order/rms.hpp` 把这些事实逐单落实：`RmsReq::lot`、`lot_min`、`lot_max` 检查整手与最小/最大数量（lot 为 0 时期货与美股不受整手约束）；`RmsReq::sellable` 是 T+1 持仓当日可卖的数量，平仓卖出超过该数量时返回 `RmsCode::Settle`，而融券开仓与 T+0 品种（sellable = -1）不受此限。`RmsReq::allow_short` 仍是独立的融券卖出限制。

`ops/health.hpp` 采集主机健康数据。`health_sample` 读取 `/proc/stat`、`/proc/meminfo`、`/proc/loadavg`、`/proc/self/status`、`/proc/self/fd`、`statfs("/")`、`/proc/net/dev` 与 `/proc/uptime`，并将网络计数换算为相对上次调用的速率；`health_beat` 记录心跳，心跳年龄写入 `heartbeat_us`。`health_eval` 为每个越界指标置位并给出等级：达到阈值 80% 为 1（告警），达到阈值为 2（严重）；每次调用重新计算，恢复即清除。CPU 占比拆成 user、system、idle 与 iowait 四项：iowait 是从 idle 里取出来的，而不是并进 idle，因为下单路径与 WAL 或 tape 共用设备时，机器可能一边显示「95% 空闲」一边卡住。`cpu_ppm` 仍把 iowait 算作非忙，已有阈值含义不变；iowait 阈值默认 0，即该项默认不启用。

每条 `SigReading` 带 `corp_ppm`，即公司行为的价格乘数，单位是百万分之一（`1000000` 表示原始价不变）。`apply_corp` 用 128 位中间积把原始价乘上这个乘数，`chain_corp` 把新的一次行为乘进已有乘数。`SignalShelf::poke_span` 为每个标的在原地维护四档，窗口是 30 秒、60 秒、120 秒和 300 秒：`blend` 平滑一步收益和盘口不平衡的平均值，`gap` 平滑最新价减中间价。更新是常数步整数运算，不额外发布一根信号 bar。

`FactorEngine` 使用一条固定价格环和一条行情环，以整数缩放单位计算 Return、Momentum、Volatility、ZScore、Ema、Rsi、Ofi 和 Imbalance。`FactorEval` 记录因子与未来收益，输出 Pearson IC、Spearman rank IC、命中率和分位收益。`FactorPipeline` 在研究、回测、纸面和实盘阶段复用同一条因子路径；只有研究与回测写入评估，`signal` 在任意阶段超过阈值时发出 `SigNote`。

## 因子网格、回测和策略实例

`FactorLab` 在行情 tape 上扫描因子 kind、window 和 horizon 的固定网格。`sweep` 覆盖 kind 2、4、5、6、7、8，window 4/8/16/32/64，horizon 1/4/16，共 90 行；缓冲至少提供 `kMaxRows`（96）个位置，并返回行数。`eval_combo` 只计算一个组合。每个 `LabRow` 带 `n`、`ic_ppm`、`rank_ic_ppm`、`hit_ppm`、`top_ppm`、`bottom_ppm`、`turnover_ppm`、`icir_milli` 和 `score_ppm`；ICIR 将 `[t_begin,t_end)` 均分为 8 段，用各段 rank IC 的均值除以标准差。`sort` 先按 score、再按 rank IC 绝对值降序。`pick` 取 `|factor|` 的 75 分位（至少 1）作为阈值，符号取自 rank IC，并回填 `LabPick` 的 `sign`、`threshold_ppm`、`trigger` 和 `ready`。

`Backtester<Cap>` 对单一合约按 tick 回放。`run(tape, n, cfg, out)` 将每个 tick 输入因子引擎，每 `stride` 个 tick 评估一次。目标仓为 `sign * factor`：达到 `threshold_ppm` 时为 `+qty`，低到相反数以下时为 `-qty`，其余为空仓。买入支付 `ask + slip_ticks * tick`，卖出获得 `bid - slip_ticks * tick`；一侧没有有效盘口时跳过本次调仓。费用为 `名义 * fee_ppm / 1e6`，向上取整并取 `min_fee`。`BtMetrics` 给出 `points`、`trades`、`round_trips`、`wins`、`gross_pnl`、`fees`、`net_pnl`、`turnover`、`return_ppm`、`annual_ppm`、`sharpe_ppm`、`max_dd_ppm`、`win_ppm`、`exposure_ppm`、`final_equity`、`peak_equity` 和 `span_us`。`curve` 按时间顺序复制采样后的权益与回撤点，最多 `Cap` 个。参数不合法（window 不在 2..256、`qty <= 0`、`cash <= 0`）或可用样本不足两个时返回 false。

`StrategyRegistry` 管理 8 个策略实例。`StratSpec` 记录 id、账户、合约、因子 kind 与 window、符号、阈值、数量、冷却和模式；槽位在 `Idle -> Running -> Paused -> Running` 与 `Stopped` 之间迁移，出错时进入 `Failed`。HTTP 侧用 `submit` 将 `StratCmd` 推入定长 32 槽 SPSC 环，交易侧用 `take` 取出；`apply` 返回槽位，失败时返回 -1 并将原因写入行备注。Add 拒绝重复 id 或已满的表；命令若携带另一模式的 `env` 会被拒绝。`publish` / `read` 通过 seqlock 读写 `StratRow`，读者不会看到写了一半的行。`save` 供 worker 或退出路径写配置，交易线程不碰文件。kind 9 为配对：`instrument_b` 与 `ratio_ppm` 扩展规格，行快照额外带 B 腿持仓、价差、均值、标准差、轮次、胜、负、超时、止损次数与就绪标志。控制台将冷路径放在 `pitlane-trading/jobs.hpp`：单 worker 线程、8 槽请求环、seqlock 发布结果；tape 文件不存在时使用内置的确定性合成 tape。

## 块存储 tape 与 C ABI

`study/block_tape.hpp` 用只追加的列式文件保存逐笔数据。写入端批量攒行，再通过提交发布版本：

```cpp
pitlane::BlockTapeWriter w;
w.open("ticks.plt", 1);          // 合约号为 1；建立文件
w.append(ticks, n);              // 行先复制进定长暂存块
w.commit();                      // 刷出未满块，追加提交记录并 fsync
```

`append` 每攒满 1024 行写一个块。只有 `commit` 会执行 `fsync`，也只有它会发布版本；从未提交的写入端不会留下可见版本。`rows()` 和 `versions()` 返回进度，析构时关闭文件。

```cpp
pitlane::BlockTapeReader r;
if (!r.open("ticks.plt")) return 1;           // 魔数、头、或尾部截断都会失败
pitlane::TapeMeta m{};
r.meta(m);                                     // versions、blocks、symbol、rows、bytes、首尾时间
pitlane::TapeTick buf[256];
uint32_t n = 0;
r.rows(0, INT64_MIN, INT64_MAX, 0, 256, pitlane::kTapeColLast, buf, 256, n);
```

`open` 校验魔数、格式版本、列数与每块行数，以及整条提交链；文件缺失、格式不符、尾部截断或带垃圾都会失败。`meta` 填充 `TapeMeta`。`describe(version, TapeStats&)` 填充 `version`、`rows` 以及逐列的 `min`、`max`、`last` 和 `mean`（`double`）。`load_quotes(version, Quote*, cap, n)` 读取整份版本供回测使用。`blocks_read` / `reset_blocks_read` 给出查询实际访问的块数。

### 盘上布局

| 部分 | 大小 | 内容 |
| --- | ---: | --- |
| 文件头 | 64 B | 魔数 `PLTAPE01`、格式版本 1、8 列、每块 1024 行、合约号 |
| 块 | 64 B + 64 KiB | 块头（`PLBLK001`、行数、块序号、首尾 `exch_us`），随后是 8 列 × 1024 行 × 8 B，按列存放；尾部未用行补 0 |
| 提交记录 | 64 B | `PLCMT001`、版本号、累计行数、结束偏移、首尾 `exch_us`、块数 |

块写入后不再改变。一次提交在已写行数处发布版本 N，下一次提交在同一前缀上发布 N+1。版本 0 表示最新；`1..versions` 中的版本永远不变。读取不加锁、不做文件映射：`pread` 每次只取一个块的一段列，因此 `open` 之后即使文件被截断也不会触发 `SIGBUS`。

### rows() 的语义

`rows(version, since_us, until_us, offset, limit, cols, out, cap, n)`：

- `version` 为 0 取最新；小于 1 或大于 `versions` 失败。
- `since_us` / `until_us` 为闭区间；`INT64_MIN` / `INT64_MAX` 表示不限。区间外的块按块头时间跳过，边界在块内二分查找。
- `offset` 与 `limit` 在时间过滤之后生效。`limit` 为 0 时最多复制 `cap` 行，`cap` 也是单次调用的硬上限。
- `cols` 是按盘上顺序的位掩码：`kTapeColExch`（bit 0）到 `kTapeColLastQty`（bit 7），`kTapeColAll`（`0xff`）；0 表示全选。未选中的列保留输出缓冲原值，只需要部分列时请先清零。
- 版本非法或 I/O 出错返回 false；`n` 是实际复制的行数。

时间必须非递减；块头过滤与块内二分均以此为前提。

### tape_source 适配器

`study/tape_source.hpp` 定义 `TapeLoadFn` 和 `TapeSourceApi{name, load}`，研究代码只需持有一个函数指针，不必绑定具体文件。`tape_load_block` 将整份版本读取为 `Quote` 行并回传版本号；`tape_tail_block` 只读取最后 `cap` 笔，供实盘式回放使用。路径缺失、不是块存储 tape，或容量不足时均返回 false。

### C ABI

`include/pitlane/capi/pitlane_c.h` 是可选的 C 接口，编译为 `libpitlane_c.so`，从不会链接进热路径。`pl_tick`、`pl_meta`、`pl_stats`、`pl_query`、`pl_bt_cfg`、`pl_bt_metrics` 都是普通 C 结构体，`pl_tape` 为不透明类型。`pl_event` 与 `pl_cmd` 是 64 字节记录，`pl_log` 是 128 字节日志行，`pl_bridge` 是三条有界环形队列的不透明句柄：两条无等待的单生产/单消费环分别承载引擎到策略的事件、策略到引擎的委托与查询，第三条将策略日志送往引擎。队列满时丢弃并计数，不阻塞。

| 函数 | 返回 | 用途 |
| --- | --- | --- |
| `pl_tape_open(path)` | `pl_tape*` | 打开并校验 tape；文件缺失、魔数错误或尾部截断返回 `NULL` |
| `pl_tape_close(t)` | `void` | 关闭并释放句柄 |
| `pl_tape_meta(t, out)` | 1/0 | 文件头摘要 |
| `pl_tape_rows(t, q, out, cap, n)` | 1/0 | 按时间、offset、limit 和列投影读取 `q->version` 的行 |
| `pl_tape_describe(t, version, out)` | 1/0 | 逐列统计 |
| `pl_tape_write(path, symbol, ticks, n)` | 1/0 | 把 `n` 笔写成一次提交的版本 |
| `pl_backtest(path, cfg, out)` | 1/0 | 读整份 tape 并跑 `Backtester` |
| `pl_version()` | `const char*` | 库版本，例如 `"1.0.0"` |

策略桥新增一个句柄和十九个调用：

| 函数 | 返回 | 用途 |
| --- | --- | --- |
| `pl_bridge_open(event_cap, cmd_cap)` | `pl_bridge*` | 分配各条环；传 0 取 4096 事件与 1024 命令，向上取 2 的幂；日志环固定 1024 行 |
| `pl_bridge_close(b)` | 无 | 释放句柄与各条环 |
| `pl_bridge_post(b, ev)` | 1/0 | 引擎侧：发布一个事件，满则返回 0 |
| `pl_bridge_poll(b, out, cap, n)` | 1/0 | 策略侧：按序排空至多 `cap` 个事件 |
| `pl_bridge_send(b, cmd)` | 1/0 | 策略侧：发布一条委托或查询，满则返回 0 |
| `pl_bridge_take_cmd(b, out)` | 1/0 | 引擎侧：取一条命令，无命令返回 0 |
| `pl_cmd_set_algo(cmd, plan)` | 1/0 | 把 `pl_algo` 的 TWAP/VWAP 计划压进 `PL_CMD_INSERT_ALGO`；品种、方向、id、seq 保持不变 |
| `pl_cmd_get_algo(cmd, out)` | 1/0 | 从 `PL_CMD_INSERT_ALGO` 解出计划，供引擎侧展开 |
| `pl_cmd_set_sub_code(cmd, code)` | 1/0 | 把柜台代码（最多 31 字节）压进 `PL_CMD_SUBSCRIBE_CODE` |
| `pl_cmd_get_sub_code(cmd, out, cap)` | 1/0 | 引擎侧取回代码 |
| `pl_cmd_set_unsub_code(cmd, code)` | 1/0 | 把柜台代码压进 `PL_CMD_UNSUBSCRIBE_CODE`；行情进程在宽限期后回收席位 |
| `pl_cmd_get_unsub_code(cmd, out, cap)` | 1/0 | 引擎侧取回要退订的代码 |
| `pl_bridge_log(b, level, text)` | 1/0 | 策略侧：发布一行日志，文本截断到 `PL_LOG_TEXT`-1 字节，满则返回 0 |
| `pl_bridge_take_log(b, out)` | 1/0 | 引擎侧：取一行日志，无日志返回 0 |
| `pl_bridge_events_pending(b)` / `pl_bridge_cmds_pending(b)` / `pl_bridge_logs_pending(b)` | 计数 | 队列深度 |
| `pl_bridge_events_lost(b)` / `pl_bridge_cmds_lost(b)` / `pl_bridge_logs_lost(b)` | 计数 | 队列满时丢弃的记录数 |
| `pl_now_us()` | 微秒 | 两侧共用的单调时钟 |

事件用 `PL_EV_QUOTE`、`PL_EV_ORDER`、`PL_EV_TRADE`、`PL_EV_SIGNAL`、`PL_EV_ASSET`、`PL_EV_POSITION`、`PL_EV_PACKAGE_REQ`、`PL_EV_PACKAGE_RSP`、`PL_EV_TIMER`、`PL_EV_REBUILD_QUOTE`、`PL_EV_MKT_ORDER`、`PL_EV_MKT_TRADE`、`PL_EV_ALGO_REQ`、`PL_EV_ALGO_RSP`、`PL_EV_SIGNAL_BATCH`、`PL_EV_CONTROL_REQ`、`PL_EV_CONTROL_RSP`、`PL_EV_PROPERTY`、`PL_EV_LOG`、`PL_EV_NEW_PARAM`、`PL_EV_ONE_PARAM_DONE`、`PL_EV_NEW_DATE`、`PL_EV_ONE_DATE_DONE`、`PL_EV_BACKTEST_DONE` 标记；命令用 `PL_CMD_INSERT`、`PL_CMD_CANCEL`、`PL_CMD_PAUSE`、`PL_CMD_RESUME`、`PL_CMD_SUBSCRIBE`、`PL_CMD_UNSUBSCRIBE`、`PL_CMD_QUERY_ASSET`、`PL_CMD_QUERY_POSITION`、`PL_CMD_SIGNAL_SUB`、`PL_CMD_SIGNAL_UNSUB`、`PL_CMD_INSERT_ALGO`、`PL_CMD_CANCEL_ALGO`、`PL_CMD_SUB_MKT_ORDER`、`PL_CMD_SUB_MKT_TRADE`、`PL_CMD_SUB_REBUILD`、`PL_CMD_QUERY_SOURCE`、`PL_CMD_SET_LOG_STATE`、`PL_CMD_CONTROL_RSP`、`PL_CMD_UNSUBSCRIBE_CODE` 标记。方向 0 无、1 买/多、2 卖/空。每条记录是引擎侧类型行的紧凑整数投影，完整盘口、委托、算法、资产与持仓字段留在 C++，线上记录固定 64 字节。

`pl_cmd` 固定为 64 字节，因此 `PL_CMD_INSERT_ALGO` 携带的是紧凑计划而非整条曲线：`qty` 为母单总量，`a` 为总时长（微秒），`b` 为切片间隔，`status` 为类型（0 TWAP、1 VWAP），`hedge` 为曲线点数，`pad[0..11]` 最多存放十二个正字节权重，`pad[12..13]` 为小端 16 位 `min_slice`。`pl_cmd_set_algo` / `pl_cmd_get_algo` 与 `pl_algo` 互相转换。引擎侧只在开单时展开一次累计计划，与网页控制台路径一致；热调度不重算，也不做曲线总和除法。权重超过 255 或阈值超过 65535 时会被拒绝，从而保持记录定长。

`PL_CMD_SUBSCRIBE_CODE` 将柜台代码放入未使用的 `px/qty/a/b` 四个 8 字节字（最多 31 字节、以 NUL 补齐），`id` 作为请求令牌；`pl_cmd_set_sub_code` / `pl_cmd_get_sub_code` 负责打包与解包。策略在已有合约列表但尚无席位时使用它：引擎将代码转给行情进程，行情进程分配下一个品种号并发布席位。这样订阅集合由策略自行决定，无需柜台全量订阅。

`PL_CMD_UNSUBSCRIBE_CODE` 使用相同的布局与打包规则（`pl_cmd_set_unsub_code` / `pl_cmd_get_unsub_code`）。行情进程退订柜台行情，立即从席位板移除该代码，并在短暂宽限期后回收席位行；因此扫描大股票池的策略可以主动释放席位，而不必耗尽定长表。策略也可通过 `PL_CMD_UNSUBSCRIBE` 按数字品种号退订。

`ctypes` 可直接映射这些结构体：

```python
import ctypes

lib = ctypes.CDLL("build/libpitlane_c.so")
lib.pl_version.restype = ctypes.c_char_p
print(lib.pl_version().decode())

class Tick(ctypes.Structure):
    _fields_ = [(name, ctypes.c_int64) for name in
                ("exch_us", "local_us", "bid_px", "ask_px",
                 "last_px", "bid_qty", "ask_qty", "last_qty")]

lib.pl_tape_open.argtypes = [ctypes.c_char_p]
lib.pl_tape_open.restype = ctypes.c_void_p
tape = lib.pl_tape_open(b"run/tape.plt")
```

`python/pitlane` 所做的正是这件事，并额外提供 `version`、`Tick`、`Tape`、`write_tape` 和 `backtest`。它还通过 `Bridge`、`Event`、`Cmd`、`Log`、`Context`、`Strategy`、`pump`、`run`、`now_us` 暴露策略桥：继承 `Strategy`，覆写 24 个回调中的任意一个（`on_quote` 到 `on_backtest_done`），并通过 `self.ctx.insert`、`cancel`、`pause`、`resume`、`subscribe`、`unsubscribe`、`query_asset`、`query_position`、`signal_sub`、`signal_unsub`、`insert_algo`、`cancel_algo`、`subscribe_mkt_order`、`subscribe_mkt_trade`、`subscribe_rebuild`、`query_source`、`set_log_state`、`control_rsp`、`log` 发送指令；`self.info`、`warn`、`error`、`debug` 与 `bridge.log(level, text)` 一样写入桥日志环，引擎侧用 `bridge.take_log()` 取走。`pitlane.run(strategy, bridge)` 服务到 `stop()` 为止。核心仍是 header-only，引擎从不回调 Python。算法母单使用 `insert_algo(name, side, qty=..., horizon_us=..., slice_us=..., style="vwap", curve=[...], min_slice=...)`，打包出的紧凑 TWAP/VWAP 计划与 `pl_cmd_set_algo` 一致；`ALGO_CURVE` 是权重数量上限。`subscribe_code("rb2701", token=...)` 发送 `SUBSCRIBE_CODE`，让策略主动请求尚未分配席位的合约代码。

## 账本行、控制回执、算法档位与柜台订单

查询环上的资产/持仓标量回包仍然保留。网关同时将完整账本行发布到 `ledger_assets` 与 `ledger_positions`（`LedgerAssetNote`、`LedgerPositionNote`）。每条记录回显请求的 `req`，携带批次 `seq`，并在最后一行置 `last`；空批次同样会收尾。写入通过 `TdEngine::write_ledger_asset` 和 `write_ledger_position` 完成；环满时写入失败，由网关计数并丢弃。

引擎消费的每条控制都会在 `ctl_acks` 上产生一条 `ControlAck`，`code` 为 0 表示已生效。自由函数为 `publish_control_ack(desk, note, code)`，`Engine::ack_control` 是它的封装。

`AlgoJob` 在 `rungs` 中最多携带八档 `AlgoRung`，由 `rung_n` 指定。为 0 时沿用单一 `px/qty`；超过八档时按 `phase` 5 拒绝。

`sheet_ext(sheet, name, acct, out)` 将调用方自有的 `Sheet` 转换为微秒时间戳的 `ExtOrder`（-1 仍表示未设置），`publish_ext_order(desk, order, need)` 将其写入 `ext_ords`。

## 跨机共识

`cluster/proto.hpp` 定义固定帧与复制日志条目的布局：24 字节头部（魔数、版本、发送者、长度、CRC32C），其后为 `VoteReq`、`VoteRsp`、`AppendReq`（最多六条日志）、`AppendRsp`、`Submit`、`SubmitRsp` 或行情体。`Entry` 是固定 216 字节槽，带种类（`Noop`、`Intent`、`Report`、`Control`、`Seat`、`Sub`、`Catalog`、`Epoch`）与最多 192 字节负载。`pack_msg` / `unpack_msg` 在触碰调用方状态之前，先拒绝魔数、版本、长度或 CRC 错误的输入。

`cluster/raft.hpp` 是定长 Raft 核心（`Raft<MaxEntries>`），由调用方驱动：`tick(now_us)` 发起选举与心跳，`poll_out(Out&)` 取出一个打包帧，`on_datagram` 送入收到的帧，`submit(kind, data, len, now_us)` 在 leader 上追加。leader 在 `nodes()` 中多数节点存下某个下标之后才提交；每个节点通过 apply 回调恰好应用一次已提交条目。`restore_meta` / `restore_entry` 载入持久状态；`compact(index)` 丢弃已应用前缀并保留尾部下标。核心在 `init` 之后不分配内存，也不打开套接字。

`cluster/transport.hpp` 是 `UdpMesh`：所有对端共用一个非阻塞套接字，并按头部中的发送者校验源地址必须为配置的对端。`pitlane-trading/cluster/aeron_mesh.hpp` 提供可选的 Aeron 客户端，收发接口相同；集群配置中可用 `transport = aeron` 切换。`cluster/wal.hpp` 是 `Wal`：带 CRC 的追加式日志文件，外加一份 32 字节的任期/投票记录。冲突追加会先将文件回退到被替换条目的偏移，因此重启后不会重放 Raft 已经覆盖的条目。

`pitlane-trading/cluster/daemon.hpp` 中的守护进程持有一份 `Raft`、一份 `Wal` 和一个 `UdpMesh`。它读取 `ClusterCfg` 中标记为 `*_in` 的 desk 边，提交每条记录（本节点不是 leader 时转发 `Submit`），并将已提交的 `Intent`、`Report` 与 `Sub` 写回本地 desk 或共享块。行情通过独立的 `Quote` 报文传输，不进入日志。`pitlane_trading` 的 `--cluster FILE` 决定读者掩码：本机角色保留进程内读者位，远端角色改用读者位 4。守护进程还通过 `cluster/role_supervisor.hpp` 读取 `<work_dir>/cluster_roles.conf` 监管本机角色进程（增删/重启/停止、网关配置变更重启、状态写入共享板），并通过 `cluster/conf_rpc.hpp` 的 `@host` 配置 RPC 让控制台读写目标主机的系统/网关/账户/产品/进程清单/角色清单配置。

## 网页控制台

`pitlane_trading --web <port>` 用同一个页面驱动上述所有端点。测试与实盘模式的版式完全一致，模式徽标仅决定页面允许操作哪些对象。单机直连模式下宿主只维护控制面，引擎直接读写各网关的共享内存分片；多系统联邦模式下，控制台后端读取 `ops.conf` 同目录的 `systems.conf`，通过 `/api/remote/<id>/api/...` 代理其他机器上的独立交易系统。前端不使用全局下拉选择器：头部系统胶囊展示各套系统状态，“系统”页签是统一运维墙，其余每个页签只展示一份跨系统统一视图（跨系统数据合并，交易操作按账户/柜台/产品路由，参考表/监控/风控限额统一同步），系统墙上的网关/控制/告警按钮携带目标系统（详见 `pitlane-trading/README_CN.md` 与 `doc/web-api_CN.md`）。以下为双系统实测运行：

行情不再单独占用页签：交易页与品种交易页提供合约搜索、按需订阅和十档盘口展示。行情只按当前选中的合约获取。带类别选择器的品种交易页（期货、股票、港股/港股通、期权、ETF、债券、美股、两融）先在该类别内搜索并选定一只合约，再展示其行情、持仓与订单，并复用直通单与风控。

![品种交易页](images/console-product-zh.jpg)

品种交易页显示当前选中合约的行情、品种参数、带深度图的盘口、直通单，以及该类别自身的持仓与订单；期权、股票、期货各有独立工作集，无需离开页面。期权合约额外展示目录解析出的标的、行权价、到期日、看涨/看跌与多头持仓，并提供“行权/放弃行权”操作与最近记录；`POST /api/exercise` 提交 `{"name","qty","action":"exercise|abandon","acct","hedge"}`，`GET /api/exercise` 返回最近 64 条进展，经 `OpsKind::Exercise`/`ExecNote` 路由到对应 TD 分片。风控页在持仓上方新增了权益曲线。

![交易页](images/console-trade-zh.jpg)

交易页保留账户条、单标的行情查询（最新价、昨收、涨跌与行情延迟）、可点击的十档盘口、带确认框的直通单（行情超过 3 秒未更新，或价格接近涨跌停时提示；委托价高于涨停价或低于跌停价时前端直接拦住）、当前持仓工作集、带单笔撤单与成交进度的订单簿以及全撤。每个回包都以 toast 呈现后端消息，被风控拒绝时直接显示原因。持仓行可直接平仓或反手，二者走同一条手工单链路。风控页另有按标的融券台账。

![算法页](images/console-algo-zh.jpg)

算法页承载 TWAP/VWAP（暂停、恢复、改量、撤销与 T0 往返）、条件单、追价单、篮子净额与解对锁。搜索到但尚未订阅的合约可直接选中：票据会请求行情进程订阅，并显示其报价与五档。组合页承载配对委托、双腿配对包与文件单导入；配对包簿记在重启后仍然保留。

![品种交易页·两融品类](images/console-credit-zh.jpg)

两融不再作为独立页签，而是品种交易页类别选择器中的“两融”品类；它读取按账号的信用额度与按标的融券台账，并通过同一个下单端点与风控提交证券信用业务轴（融资买入、融券卖出、买券还券、卖券还款、申购、赎回）。

![风控页](images/console-risk-zh.jpg)

风控页将告警横幅、盘前规则、滚动流量计数与按账号持仓放在同一屏，同屏还显示“两融额度（手工录入）”表及手工录入表单，以及按标的融券台账。录入结果写入 `credit.conf` 与 `borrow.conf`，用于展示和前端下单前提示；本地 RMS 仍只执行通用风控与柜台校验，实际两融资质、额度与担保比例以柜台为准。

![清算页](images/console-clear-zh.jpg)

清算页给出清算任务列表（模式、步骤位、日期与过滤、状态与失败原因）、终表（净值变化、YTD、当日结算/收盘盈亏、累计盈亏、单位/累计净值、回撤、预警/止损距离）、结算明细与托管估值对账（含 A/B 类份额与净值）、ETF 申赎展开、账户日费用拆分，以及每账号汇总、今/昨仓、双基准估值、日终历史、资金流水与运行快照/日终结算按钮。

![跟随页](images/console-follow-zh.jpg)

跟随页读取 `run/following.conf`，给出交易记录明细盈亏（昨仓/昨成本、数量、买入/卖出均价、持有/买入/卖出/成本/浮动盈亏、本币/基准币与收益率 ppm）以及模型/实盘净值合并报告（收益、差异、累计差、跟踪误差、历史与实时回撤、活跃/胜率天数、月度收益表与逐日净值/回撤表），支持加载配置、重新评估与导出 CSV。估值价可为收盘、开盘、昨收、TWAP 或 VWAP；`source=book` 使用清算持仓，并按多头或总市值计算规模。

## 调用所在的头文件

| 头文件 | 内容 |
| --- | --- |
| `version.hpp` | 库的发行版本 `kVersion` |
| `pitlane.hpp` | 汇总头文件，引入所有公开区域；下方按区域逐个头文件直接包含 |
| `book/arrive.hpp` | 纸面到价成交：被动单遇交叉即撤销，当日单余量继续成交，买单逐档穿过（`ArrivalHit`） |
| `book/bar.hpp` | 由调用方标成可交易的 tick 生成的 K 线 |
| `book/depth.hpp` | 固定深度展示簿与聚合侧（`DepthBoard`、`AggSide`）；五档 L2 快照 `DepthSnapshot` 与 SPSC 队列 `DepthFeed`，`Center` 可接入 KernelLane/PaperVenue |
| `book/gap.hpp` | 模拟挂单前方的待成交量（`Gap`） |
| `book/calendar.hpp` | 交易日和交易时段 |
| `book/sessions.hpp` | 会话总时长、已过与剩余分钟、下一开盘与收盘、跳过休市的加减 |
| `book/session_frame.hpp` | 按交易场所生成的日内阶段梯子：集合竞价、连续交易、休市、收盘集合竞价与盘后固定价格尾巴；支持自定义会场的时区、周末掩码与共享日历开关 |
| `book/session_profiles.hpp` | `run/sessions.conf` 的命名自定义时段档解析与定长表（新柜台/海外会场无需修改核心） |
| `ops/session_board.hpp` | 发布上述阶段梯子，并给出某一秒所处的阶段 |
| `ops/session_gate.hpp` | 盘前时段裁决：拒绝的时段、集合竞价价格规则、撤单始终放行 |
| `book/slice.hpp` | 按时间戳有序行的半开时间区间与“某时刻之前最新值”查询 |
| `book/snapshot.hpp` | 十档快照盘口与当日统计，含微价格、深度失衡与陈旧判定 |
| `book/cover.hpp` | 满足限价的可见数量 |
| `book/cumtick.hpp` | 由两帧累计成交量与成交额推算分价位手数 |
| `book/cross.hpp` | 限价簿和集合竞价 |
| `book/lags.hpp` | 时段时延和采样时延 |
| `book/ladder.hpp` | 固定价格窗口和有量的最优价 |
| `book/mbo.hpp` | 逐单盘口构建器（`MboBook`） |
| `book/orderbook.hpp` | 逐笔重建的满深度价格-时间优先订单簿（`OrderBook`） |
| `book/venue_book.hpp` | 多柜台 L3 簿合并、最优价/深度归属与 SOR 计划（`VenueBooks`） |
| `book/kernel_lane.hpp` | 由 `MatchingKernel` 驱动的回测通道：行情注入合成当日单，策略意图进入撮合，成交以 desk 回报发布（`KernelLane`） |
| `order/queue_policy.hpp` | 被动单队位决策：持有、改价或撤单（`QueueCfg` / `queue_plan`） |
| `study/mbo_book.hpp` | 共享区 `MboNote` 到 `OrderBook` 的转换与序号门控应用 |
| `study/mbo_tape.hpp` | 逐单事件带落盘、版本读取、快照抽取与晚加入对齐（`MboTapeWriter` / `MboJoin`） |
| `study/samepath.hpp` | 最快回测、历史回放和实盘共用的策略宿主：注入时钟、L3 事件带、风险厌恶队列、同一套 OMS/PMS |
| `feed/mbo_feed.hpp` | 通用逐笔行情接入：可配槽位逐单簿、双路 A/B 去重与短重排、Unix socket/tape/UDP 组播源、无锁跨线程交接、缺口重同步、快照与纳秒延迟统计（`MboFeed`） |
| `book/own.hpp` | 调用方本地双边最优价 |
| `book/quote.hpp` | 行情批次、有序 apply、逐笔记录和分钟滚动 |
| `book/quote_stats.hpp` | 由行情流维护的单合约日内统计：开高低、成交额、VWAP 输入与盘口一档数量（`QuoteStats`） |
| `book/steps.hpp` | 价位档、价格移动，以及带档位游标缓存的 `TickGrid` |
| `book/touch.hpp` | 纸面/柜台价格解析模式（`TouchMode`）与逐笔过滤视图（`TouchView`） |
| `study/factorcal.hpp` | 定长因子日历序列、日历映射、对齐存储与按名挂载环 |
| `study/faces.hpp` | 因子、采样与开放信号的命名环，独立消费游标与启动期 face 池 |
| `book/extprint.hpp` | 按买卖序号的逐笔撮合，以及主动盘口路径 |
| `book/venue.hpp` | `PaperVenue` |
| `book/tradelane.hpp` | 本地交易通道 `TradeLane` / `lane_beat` |
| `book/drill.hpp` | `DrillCue` / `DrillBook` |
| `desk/acct.hpp` | 交易员→多账户表与 `acct_idle` |
| `desk/broker.hpp` | `BrokerWatch`、`QueryFold` 与 `QueryWant` |
| `desk/risk.hpp` | `risk_merge` 与 `AcctRiskTab` |
| `desk/cash.hpp` | 资金/持仓板与 `cash_enough` |
| `desk/config.hpp` | 启动期 `PitConf` 加载、纠偏、host 应用、资金/持仓软上限、`conf_yard_plan` / `conf_venue_cfg` |
| `desk/feedhub.hpp` | 本地行情组合层 `FeedHub` / `feed_push_*` |
| `desk/seed.hpp` | 启动期 `CashSeed` / `HoldSeed` |
| `desk/shelf.hpp` | 本地基础数据种子（`seed_facts` / hours / holidays / `load_facts` / `load_hours` / `load_holidays`） |
| `desk/bus.hpp` | 本地 topic 总线（`TopicBus`） |
| `desk/routebook.hpp` | 本地算法路由表（`RouteBook`） |
| `desk/router.hpp` | 柜台路由与请求关联（`RouteTable`、`route_binding`、`RequestBook`） |
| `desk/pulsehub.hpp` | `pulse_bridge`：推送板 `PulseBoard` → Desk `pulses` |
| `desk/yard.hpp` | 启动期标的/行情池（`YardPlan`、claim/bind/publish/latest） |
| `desk/center.hpp` | `Center` 进程内交易中枢与引擎路由白名单 |
| `desk/instmap.hpp` | `InstMap` 启动期定长名称表（1024 个合约），热路径开放寻址查找 |
| `desk/layout.hpp` | `Footprint`：desk、名称簿与推送板的字节占用 |
| `desk/session.hpp` | 与柜台无关的会话配置（`Account`、`StratCfg`），启动期读取一次 |
| `desk/store.hpp` | 冷路径列存（`Dict`、`Column`、`TimeIndex`） |
| `desk/tape_md.hpp` | `TapeMd` 行情回放引擎，行情数组由调用方持有 |
| `desk/tape_rec.hpp` | `TapeRecorder` 把行情流录成可回放的 CSV tape |
| `order/prelock.hpp` | 两阶段冻结 reserve / commit |
| `order/ledger_view.hpp` | 按账本层级保存完整资产与持仓快照，键归一化、分页查询与汇总 |
| `order/ledger_feed.hpp` | `LedgerFeed` 快照：柜台适配器写入、控制台读取，用自旋锁保证适配器回包线程与 HTTP 线程不会读到撕裂的行 |
| `clear/clearing.hpp` | `ClearingBook` FIFO 批次、今昨仓、费用、资金流水、公司行为、收益费用、份额与净值、双价估值、结算、流水 |
| `clear/statement.hpp` | 对账单导入（`StmtBook`）与三方核对（`recon_three_way`、`recon_csv`） |
| `clear/statement_detail.hpp` | 多券商结算明细灵活表头解析/品种汇总、与内部持仓/费用/成交额对账、托管估值报告解析与净值/份额/持仓及 A/B 类字段对账（`StmtDetailBook`、`recon_detail`、`CustodyBook`） |
| `clear/etf_pr.hpp` | ETF 申赎展开：现金替代、T+2 补券、预估/次日现金与过户费（`etf_expand`、`etf_load_basket`） |
| `clear/fee_split.hpp` | 账户日费用按成交额、再按数量拆分，末个有权重品种承接余数（`fee_split_day`） |
| `clear/report.hpp` | 定长净值环（`NavTrack`）、区间折叠（`report_fold`）、区间起点（`rpt_since`）与报表 CSV |
| `clear/report_pack.hpp` | 清算终表：净值变化、YTD、结算/收盘盈亏、累计盈亏、回撤、规模与预警/止损距离（`ClearFinalTable`、`clear_final_build`、`clear_final_csv`） |
| `clear/fx.hpp` | 三层汇率梯子与按绝对值从大到小的未结盈亏结汇（`FxLadder`、`fx_settle`） |
| `clear/eval.hpp` | 按产品、策略、交易员、对手、账号、标的与方向归并估值行（`EvalBook`、`eval_mark`） |
| `clear/follow.hpp` | 目标持仓跟踪、三种理论盈亏、规模模式、托管补齐、归因与模型/实盘净值轨（`FollowBook`、`FollowTrack`） |
| `clear/follow_report.hpp` | 交易记录明细盈亏、模型/实盘净值按日合并、月度收益/跟踪误差/回撤、映射价格/实盘序列与分钟线估值、`following.conf` 解析（`follow_trade_rows`、`follow_report_build`、`follow_mark_from_bars`、`FollowConf`） |
| `clear/fund.hpp` | 含份额变动与节假日盈亏的产品单位净值、A/B 类净值与申赎修正、托管锚定与补齐、回撤/高点、托管费差、两融利息与年度结转 |
| `clear/pipeline.hpp` | 定长导入/清算/估值/核对/报表流水线，含上游补齐、失败阻塞与下游失效（`ClearPipeline`） |
| `clear/task.hpp` | 固定 16 槽清算任务板：模式/步骤位/日期与交易员/产品/策略/账号/标的过滤、步骤推进、取消、失败掩码与淘汰（`ClearTaskBoard`） |
| `clear/verify.hpp` | 与券商、托管核对的持仓、交易费用与单位净值，定长表与容差汇总（`PositionVerify`、`CostVerify`、`UnitNavVerify`） |
| `study/ah.hpp` | 分红调整后的 A/H 溢价、配对表、双边交易日闸门、结转与聚合轨（`AhBook`、`AhCalendar`） |
| `match/kernel.hpp` | 连续竞价与集合竞价共用簿的撮合内核（`MatchingKernel`）、队列位置、涨跌停、停牌、撤改单；回测运行时由 `KernelLane` 驱动，纸面撮合仍走 `PaperVenue` |
| `ops/accounts.hpp` | `AccountRegistry`：资金账户按模式与网关绑定 |
| `ops/alarm.hpp` | `AlarmBoard` 定长 info / warn / critical 告警环 |
| `ops/auth.hpp` | `OpsUserStore` / `OpsSessionStore`：PBKDF2 用户、角色与 8 小时会话 |
| `ops/canary.hpp` | 灰度分发计划、拒单与滑点门槛、晋级与回滚（`Canary`） |
| `ops/command.hpp` | `OpsCommand` / `OpsResult`、风控限额下发与带审计的命令通道 |
| `ops/control.hpp` | `ControlPlane` 暂停、熔断、风控、重载与手工意图 |
| `ops/gateway.hpp` | `GatewayRegistry` 行情与交易网关状态 |
| `ops/health.hpp` | 主机健康采集（`health_sample`）与阈值评估（`health_eval`） |
| `ops/host.hpp` | `HostSample` 读取 `/proc` 计数器 |
| `ops/http.hpp` | `HttpServer` 控制台服务：单 poll 线程、8 KB 请求上限 |
| `ops/logsearch.hpp` | 定容日志环与大小写不敏感检索（`LogIndex`） |
| `ops/policy.hpp` | `OpsPolicy` 控制面与风控共用的限额 |
| `ops/replayctl.hpp` | 行情回放时间轴控制（`ReplayCtl`） |
| `ops/seats.hpp` | 席位与通道台账（`SeatRegistry`）、启停、故障与每秒窗口 |
| `ops/series.hpp` | `SeriesRing` / `SeriesSet`：控制台逐笔、OHLC 与 tape 历史 |
| `ops/sha256.hpp` | 基于调用方内存的 SHA-256、HMAC 与 PBKDF2 |
| `ops/status.hpp` | `StatusBoard` 经 seqlock 发布的封存快照 |
| `study/fair.hpp` | 整数公允价、盘口偏置、压力分 |
| `util/breach.hpp` | 首次越界粘滞标志与池水位 |
| `desk/codec.hpp` | 品种、开平和方向 |
| `desk/feed.hpp` | 订阅掩码、价格缩放和原始行情 |
| `desk/ids.hpp` | `IdMint` |
| `desk/logline.hpp` | `Log` |
| `desk/names.hpp` | `NameBook`，包含重名、关联与市场/品种列表查询 |
| `desk/region.hpp` | 工作区、`MapOpt` 文件映射、环容量与 `kDeskVersion` 22 布局 |
| `desk/ring.hpp` | `FanRing` |
| `desk/broadcast.hpp` | 单写多读广播环（`BroadcastRing`）：读者各自持有游标，被套圈的读者直接跳到最新槽位，读者从不写共享内存 |
| `desk/replay.hpp` | 确定性环回放与故障注入 |
| `desk/snapring.hpp` | 固定布局跨语言快照环 |
| `desk/wal.hpp` | 文件后备预写日志 |
| `desk/runtime.hpp` | `DeskLoop` |
| `desk/signal.hpp` | `PulseBoard` |
| `desk/signal_shelf.hpp` | 按合约保存的信号历史（`SignalShelf`）：20 个因子、100 个采样与 10 个开放 bar 环，深度 32，带公司行为因子与四档时间窗 |
| `desk/types.hpp` | `Intent`、`Report`、`Quote`，以及方向、开平、业务种类、价格模式、套保标志、方式、阶段和 `Why` |
| `desk/wire.hpp` | 算法单、控制、行权、推送、逐笔、查询、订阅、信号、市场委托和载荷槽 |
| `desk/engine.hpp` | `Engine` 进程角色 |
| `desk/md_engine.hpp` | `MdEngine` 行情网关 |
| `desk/td_engine.hpp` | `TdEngine` / `TdClient` 交易网关 |
| `desk/plane.hpp` | `SimRole`、回放时延与播放倍率 |
| `study/strat_engine.hpp` | `StratEngine` 策略与上下文 |
| `study/shadow.hpp` | 影子成交对比与按算法滑点 |
| `host/affinity.hpp` | 设置调用线程或进程的 CPU 亲和性掩码 |
| `host/hugepage.hpp` | `nr_hugepages`、Hugepagesize、`thp_disable` |
| `host/memlock.hpp` | 进程级 `mlockall` / `munlockall` |
| `host/irq.hpp` | 读写 IRQ `smp_affinity_list` |
| `host/numa.hpp` | NUMA 节点查询与区间 `mbind` |
| `host/priority.hpp` | `SCHED_FIFO` / `SCHED_RR` / `SCHED_OTHER` 与 nice |
| `order/ack.hpp` | 下单确认和撤单确认计时 |
| `order/bind.hpp` | 柜台单号和乱序回报 |
| `order/idclaim.hpp` | 定容 id 状态表（Wait / Live / Final） |
| `order/inbound.hpp` | 等到到期时刻再放出的命令 |
| `order/judge.hpp` | 名单、流速、比例、偏离和自成交 |
| `order/inflight.hpp` | 只列出超时在途标签的扫描 |
| `order/lane.hpp` | 通道规则、`LaneBook` 和 `Cause` |
| `order/latch.hpp` | 粘滞节奏开关与滞回门（`PaceLatch`、`HysteresisGate`） |
| `order/manual.hpp` | `ManualBook` 手工直接单、目标篮子与 TWAP/VWAP，共用同一发送回调 |
| `order/notion.hpp` | `LinearBook` / `InverseBook` 整数名义金额费率 |
| `order/pace.hpp` | `PaceOrder` / `SliceCfg` 执行节奏状态机，只产出决策不发单 |
| `order/basket.hpp` | 按合约的篮子目标账本（单账本最多 2048 条腿）、单腿控制（`BasketLegCtl`）与下一笔子单（`basket_child`） |
| `order/algo.hpp` | 自适应母单执行器（`ExecAlgo`）：TWAP、曲线 VWAP、直通、追赶、撤补、参与率、涨跌停停止 |
| `order/exec_signal.hpp` | 信号驱动执行策略（`SigCfg`、`sig_make`、`sig_escalate`、`sig_retreat_ticks`、`sig_cross_latch`、`sig_passive_wait_us`）：以 tick 为单位的整数预测决定挂、吃、穿价与被动等待 |
| `order/style_flags.hpp` | 委托方式与价格模式到柜台标志的映射（`CounterPx`、`CounterTime`、`CounterFlags`、`counter_flags`、`phase_counter_flags`），含五档撤单与五档挂单，以及集合竞价/盘后限价当日单改写 |
| `order/tick_ladder.hpp` | 分档整数最小变动价位梯子（`TickBand`、`TickLadder`），用 128 位中间量做精确 floor、ceil 与移动 |
| `order/auction.hpp` | `AuctionAlgo` 开盘/收盘集合竞价执行器：三种定价、触板防护、重发与剩余量交接 |
| `order/ledger.hpp` | 冻结、保证金、费用、成交回写、登录编号和在途槽 |
| `order/linkstate.hpp` | 报单链路状态机（`OrderLink`）：心跳、在途超时、序号缺口、重发代次与降级 |
| `order/life.hpp` | 委托状态迁移和状态名字 |
| `order/line.hpp` | 同一个价格上编号的到达顺序 |
| `order/lots.hpp` | 手数拆分、整手校验与两融数量辅助 |
| `order/parent.hpp` | 母单时间切片、下一笔数量和篮子控制头 |
| `order/quoteprice.hpp` | 只看盘口的挂单价、被动价和追价 |
| `order/plan.hpp` | 下一笔委托、可挂数量、切片和追价 |
| `order/pool.hpp` | 按编号查找的固定槽 |
| `order/recon.hpp` | 本地成交和柜台成交对齐 |
| `order/shed.hpp` | 按停留时长丢弃 |
| `order/sheet.hpp` | 委托单、部分撤与 `gate_ask` |
| `order/sign.hpp` | 多模块签字组合与开仓额度 |
| `order/ticket.hpp` | 命令快照和版本 |
| `order/typed.hpp` | 带编译期标签的票据类型 |
| `study/acb.hpp` | FIFO 手数队列与平均成本持仓账本 |
| `study/corp.hpp` | 公司行为的价格因子 |
| `study/decide.hpp` | 带评分候选意图的暂存与比较 |
| `study/extreme.hpp` | 最近一段固定价格里的最高价和最低价 |
| `study/flow.hpp` | 整数微观结构辅助（`OfiWin`、`FootBin`、`TopSnap`） |
| `study/span.hpp` | 四个原地更新窗口（30、60、120、300 秒）的平滑 blend 与 gap（`SpanKeep`、`SpanRow`） |
| `study/plan.hpp` | 灰/黑染色因子拓扑序与固定动作表 |
| `study/perf.hpp` | `PerfCurve` 整数净值统计、Sharpe 与回撤 |
| `study/study.hpp` | 盘口特征、事后偏移、关联、因子、回放，以及一次研究步骤 |
| `study/strathook.hpp` | 策略门面 `StratHook` / `strat_stage_*` |
| `time/clock.hpp` | 发布出去的周期比例和墙钟 |
| `time/cut.hpp` | 依已测间隔判定是否切分路径 |
| `time/cycle.hpp` | 周期读取、整数比例、缓存的微秒与 `SpinWait` 等待退避 |
| `time/global.hpp` | 进程内共享的整数 TSC 周期换算系数 |
| `time/lap.hpp` | 调用方已经记下的时刻之差 |
| `time/mag.hpp` | 按数量级分桶和按间隔补记 |
| `time/sample.hpp` | 定长样本 |
| `time/simclock.hpp` | `SimClock` |
| `time/span.hpp` | 留在消息旁边的时刻 |
| `time/tape.hpp` | 开关、每核轨迹、封存的段和超阈值通知 |
| `time/tail.hpp` | 按 lane 的 TSC 尾延迟直方图与触发冻结 tape |
| `time/hops.hpp` | 逐跳延迟账本（`HopLedger`）与单笔时间戳轨迹（`HopTrace`） |
| `time/baseline.hpp` | 性能基线捕获、序列化与带容差的回归比较（`PerfBaseline`） |
| `time/flame.hpp` | 嵌套作用域计时累积成 folded stack（`FlameBook`） |
| `time/trace.hpp` | 耗时样本、时钟差和分桶 |
| `time/tsc.hpp` | 校准后的 TSC 微秒时钟与 desk 发布 |
| `time/urgent.hpp` | 不进队列的一个标签 |
| `time/wheel.hpp` | 时间轮 |
| `util/arena.hpp` | 默认显式大页的定容 bump 字节 arena |
| `util/batch.hpp` | 按积压自适应的微批大小 |
| `util/bound.hpp` | 单次比较的边界检查和行走预算 |
| `util/corebank.hpp` | 调用方自持的每核固定步长银行 |
| `util/chunk.hpp` | 稀疏价位块和撤单句柄 |
| `util/drill.hpp` | 测试用的时钟、预算、档位和普通记录 |
| `util/duallane.hpp` | `DualLane` 单调请求道、连续回报道与缺口判定 |
| `util/ema.hpp` | `IntEma` / `IntEmaDev` Q16 整数平滑 |
| `util/fillring.hpp` | 原地填写的槽 |
| `util/authbits.hpp` | MAC 白名单（≤3）与角色位校验 |
| `util/frame.hpp` | 组帧、序号缺口和重排 |
| `util/grace.hpp` | 读者代和回收列表 |
| `util/hex.hpp` | 十六进制和逐字节比较 |
| `util/hint.hpp` | 分支提示、冷热段布局和预取 |
| `util/latest.hpp` | `LatestKeep` 每个 key 只保留最新载荷，落后读者排空脏槽 |
| `util/mix64.hpp` | 分裂混合 |
| `util/mold.hpp` | 预备报文、块长度和可以退回的编号 |
| `util/objpool.hpp` | 线程私有定容对象池 |
| `util/numeric.hpp` | 检查用的宽乘积 |
| `util/natural.hpp` | 合约代码自然排序（`natural_compare`）、日期时间解析与十进制 ppm 解析 |
| `util/page.hpp` | 普通页与 Hugepagesize、按字节向上对齐 |
| `util/pace.hpp` | 令牌桶和理论到达时间 |
| `util/phase.hpp` | 有符号票号 PhaseGate；`flip_ready` 非阻塞等待上一轮排空；ActiveSum 轮换计数器 |
| `util/pinbank.hpp` | PrioSnap 优先级三槽缓冲；PinBank 按槽引用计数的多读者快照 |
| `util/readwin.hpp` | 最慢读者再加上一段窗口 |
| `util/seqgate.hpp` | 序号缺口恢复、`gap_width` 与 `reset` |
| `util/seqpub.hpp` | 无背压、可覆写未消费槽的序号发布环 |
| `util/seqwin.hpp` | 遇到空洞就停下的序号窗口 |
| `util/sendjoin.hpp` | `SendJoinRing` 多生产者发送环，满环拒绝 |
| `util/seqfield.hpp` | `SeqField` 单行小记录的 seqlock |
| `util/rankbits.hpp` | `RankBits` 稠密下标与 `QuadTab` 四键表 |
| `util/sig.hpp` | 签名桶 |
| `util/simd.hpp` | 打包清零、打包拷贝和 cover 辅助 |
| `util/snap.hpp` | 整份发布的快照槽 |
| `util/spin.hpp` | 独占缓存行的 TTAS 自旋锁 |
| `util/stage.hpp` | 按占槽顺序完成的环 |
| `util/stream.hpp` | 帧校验和字节流重组 |
| `util/sticky.hpp` | wait-free `StickyCounter`（写入后读侧可见最终值） |
| `util/shardq.hpp` | 按 key 分片的单序列写队列与热点累加器 |
| `util/stride.hpp` | 某一个核那一槽的地址 |
| `util/textbuf.hpp` | 定长文本 |
| `util/textutil.hpp` | `CellGrid` 与 `FlatMap` 文本辅助 |
| `util/touch.hpp` | 按缓存行预取并加载 |
| `util/wirepx.hpp` | 尾数指数价格与定点换算 |
| `util/wirelog.hpp` | `WireLog` 异步定长环日志，热路径不格式化 |
| `net/frame.hpp` | `NetHeader`、`NetKind`、`net_pack`、`net_unpack`、CRC32C |
| `net/logbuf.hpp` | `TermLog` term 缓冲，含 pad 帧与流控 |
| `net/udp.hpp` | `UdpAddr`、`udp_addr`、`udp_parse`、`UdpLink` |
| `net/fpga.hpp` | 64 字节 wire slot、主机 lane、BAR 窗口与板卡信用 |
| `net/uring.hpp` | 用户态提交/完成环（claim、publish、harvest） |
| `net/replicate.hpp` | leader/follower `ReplicaLog`，多数派提交 |
| `net/hub.hpp` | `RemoteHub`，desk 与日志双向桥接 |
| `cluster/proto.hpp` | 集群帧、`Entry`、`Msg`、`EntryKind`、`pack_msg`、`unpack_msg` |
| `cluster/raft.hpp` | 定长 Raft：选举、追加、提交、应用、快照 |
| `cluster/transport.hpp` | `UdpMesh`，校验头部与源地址 |
| `cluster/wal.hpp` | 带 CRC 的任期/投票记录与追加式日志 |
| `order/oms.hpp` | `Oms`、`OmsOrder`、`OmsFill`，订单状态与父子进度 |
| `order/sor.hpp` | 柜台有效价格、主动/被动路由、`ShownHold` |
| `order/ems.hpp` | `Ems` 通过 `SlicePlan` 和 SOR 切父单 |
| `order/pms.hpp` | `Pms` 平均成本持仓与盈亏 |
| `order/rms.hpp` | `Rms` 盘前限额检查，按业务轴区分方向性与本地记账 |
| `order/risk_guard.hpp` | `RiskGuard` 1 Hz 事后风控，粘滞阻断或熔断；`OpsPolicy::risk_guard` 总开关与阈值可热重载 |
| `ops/breaker.hpp` | `StrategyBreaker` 策略连续拒单熔断器，开关/阈值/冷却可配置，供内置策略与控制台策略实例共用 |
| `order/flowgate.hpp` | `FlowGate` 按账户和市场滚动的下单、撤单、金额窗口 |
| `order/precheck.hpp` | `PreTradeGuard` 按固定顺序执行黑白名单、分类限额、流量、撤单率、自成交检查 |
| `order/unlock.hpp` | `UnlockPlan` 解对锁：配对目标、整手裁剪，并在单边成交后补齐另一条腿 |
| `order/netting.hpp` | `NetBook` 篮子净额：按账户柜台、账户或标的作用域合并买卖，整手取整并汇总总量与净量 |
| `order/basket_pair.hpp` | 双篮子相反方向配对与余量；只预览/导出 |
| `ops/file_order.hpp` | 投放目录扫单配置、扁平 CSV/JSON 解析、备份挪移 |
| `order/credit.hpp` | `CreditTerms` 与 `CreditBook`：按柜台资产查询对齐的账户信用字段、推导担保比例、剩余额度与空头库存 |
| `order/pair_package.hpp` | `PairPackageBook` 人工双腿配对包：定容、建包/改量/撤销/平仓、分腿成交、自动完成与恢复 |
| `ops/instruments.hpp` | `InstrSpec` 与 `InstrumentRegistry`：分档 tick、整手、单笔上下限、`px_step`、`qty_ok` |
| `ops/monitor_board.hpp` | 带预警/严重区间的指标行、主机指标折叠与已发布指标板 |
| `ops/app_list.hpp` | 从 `run/apps.conf` 读取的期望进程清单，以及期望与实际运行的对照（`app_health`、`app_health_tally`） |
| `ops/role_beat.hpp` | `RoleBeat` 与 `role_beat_state`：各角色共享心跳的年龄，进程 pid 仍有效但卡住时控制台也能发现 |
| `ops/table_file.hpp` | 表文件底层：取词、取选项、原子写回、按身份增删 |
| `ops/data_conf.hpp` | 产品簿、交易员名册、汇率表与指标字典 |
| `ops/data_quality.hpp` | 行情质量检查与清洗、多源投票/兜底、分钟线 OHLC/成交额/VWAP/填充/涨跌停与滚动窗口、CSV 加载和文件新鲜度检查 |
| `ops/data_fuse.hpp` | 日频相对参照均方根打分、最低分多源融合、委托行数排序、会场时段过滤与分钟完整度 |
| `ops/roles_conf.hpp` | 角色与权限、应用升级记录、资金账户写回 |
| `ops/blacklist_conf.hpp` | 开平黑名单：一文件两名单，改完即下发盘前闸门 |
| `ops/acct_limits.hpp` | 每账户盘前规则：解析、写回、增删，以及与全局规则的解析顺序 |
| `ops/monitor_conf.hpp` | 监控配置：站点日历、分桶阈值、账户分组，以及解析、写回与原子替换 |
| `ops/monitor_rollup.hpp` | 监控滚动表：站点对照与应用时段、每桶指标短环与 CSV 往返、分组组合折叠 |
| `ops/risk_axis.hpp` | 六维度风险聚合：折叠桶、从流控推导桶、排序 |
| `ops/group_risk.hpp` | `GroupRiskBook` 组合级总敞口、净敞口、单账户名义上限 |
| `time/replay_pace.hpp` | `ReplayPace` 整数化的行情时间到墙钟时间回放节拍 |
| `study/factor.hpp` | `FactorEngine` 整数因子序列 |
| `study/factor_eval.hpp` | `FactorEval` IC、rank IC、命中率、分位 |
| `study/pipeline.hpp` | `FactorPipeline` 研究/回测/纸面/实盘阶段 |
| `study/backtest.hpp` | `Backtester`、`BtCfg`、`BtMetrics`、`BtPoint` 单合约事件驱动回测 |
| `study/block_tape.hpp` | `BlockTapeWriter` / `BlockTapeReader` 只追加的列式逐笔 tape |
| `study/tape_source.hpp` | `TapeSourceApi` 适配器，把块存储 tape 或其尾部读成 `Quote` 行 |
| `study/factor_lab.hpp` | `FactorLab` kind/window/horizon 扫描、IC/rank IC/ICIR、排序与选取 |
| `ops/strategy.hpp` | `StrategyRegistry` 8 个策略槽、状态机、命令环、seqlock 行快照 |
| `strat/pair.hpp` | `PairEngine` 双腿价差策略：滚动 z 值、开/持/平状态机、比例下单、主动腿吃价、被动腿在盘内挂价、被动腿改价与撤单阈值、未回报窗口、顺序双腿、单腿批量上限、组合入场校验、暂停/恢复/停止、单腿超时、行情偏斜防护、已实现盈亏 |
