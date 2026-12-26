import { createDock, defaultLayout } from "./dock.js";
const $ = (id) => document.getElementById(id);
// The multi-system shell embeds this page once per system, passing the target
// system and tab as query parameters; standalone use keeps the full page.
const QS = new URLSearchParams(location.search);
const EMBED = QS.get("embed") === "1";
const EMBED_SYS = QS.get("sys") || "";
const EMBED_TAB = QS.get("tab") || "";
if (EMBED) {
  document.documentElement.classList.add("embed");
  document.body.classList.add("embed");
}
const P = { MARKET:1, TRADE:2, RISKVIEW:4, RISKCTL:8, OPSVIEW:16, GATEWAY:32, USERS:64, AUDIT:128, CLEAR:256 };
const I18N = {
  zh: {
    title: "pitlane 交易枢纽", login: "登录", logout: "退出", user: "账号", password: "密码",
    tabSystems: "系统", sysFedTitle: "系统总览", sysFedHint: "统一控制台同时展示本机和已接入的其他交易系统；各业务页签按系统分别显示，页面中的操作会自动发送到对应系统。",
    sysFedRefresh: "刷新", sysFedReload: "重载系统配置", sysFedSystem: "系统", sysFedEnv: "环境", sysFedState: "状态", sysFedMdTd: "MD / TD", sysFedGateways: "网关运行", sysFedAlarms: "严重告警", sysFedAction: "操作",
    sysFedSwitch: "切换到此系统", sysFedCurrent: "当前", sysFedOnline: "在线", sysFedOffline: "离线", sysFedNone: "未配置其他交易系统", sysFedLocal: "本机",
    sysFedReloaded: "系统配置已重载", sysFedNoRemote: "当前仅接入本机系统", sysFedError: "系统访问异常",
    tabMarket: "行情", tabTrade: "交易", tabProduct: "品种交易", tabRisk: "风控", tabMonitor: "监控", tabOps: "运维", tabAccount: "账号",
    tabAh: "跨市", ahTitle: "A/H 比价", ahA: "A 标的", ahH: "H 标的", ahFx: "汇率",
    ahAdjusted: "调整后 A", ahPremium: "溢价", ahChange: "较上次", ahAvg: "平均溢价", ahPairs: "有效配对",
    ahEmpty: "未配置 A/H 配对（run/ah.conf）",
    ahHint: "溢价 = 调整后 A ÷ (H × 汇率)。H 侧现金分红与送股会先调整 A 价，单边交易日不计入。",
    clearPipe: "日终流水线", clearPipeRun: "运行日终流水线",
    clearPipeHint: "导入 → 清算 → 估值 → 核对 → 报表；核对为清算持仓对交易系统持仓。",
    pipeImport: "导入", pipeClear: "清算", pipeEval: "估值", pipeVerify: "核对", pipeReport: "报表",
    pipeIdle: "未运行", pipePending: "待运行", pipeRunning: "运行中", pipeOk: "完成",
    pipeFailed: "失败", pipeSkipped: "跳过", pipeBlocked: "阻塞",
    pipeChecked: "核对", pipeBad: "差异", pipeMissing: "缺行", pipeWorst: "最大差",
    pipeNoDiff: "持仓无差异", pipeNoAcct: "当前环境无清算账户", pipeRunOk: "流水线已运行", clearNet: "净",
    symbol: "合约", timeframe: "周期", source: "数据源", srcLive: "实时内存", srcTape: "盘上 tape",
    init: "初始", running: "运行中", paused: "已暂停", halted: "已熔断", stopping: "停止中",
    staged: "已登记", working: "挂单中", partial: "部分成交", pending: "待报", filled: "已成交",
    cancelled: "已撤单", rejected: "已拒绝", buy: "买", sell: "卖",
    pause: "暂停", resume: "恢复", halt: "熔断", resumeRisk: "解除熔断", cancelAll: "全撤",
    reload: "重载配置", stop: "停止", control: "控制",
    equity: "权益", netQty: "净仓", realized: "已实现", unrealized: "未实现", drawdown: "回撤",
    turnover: "成交额", fillsRej: "成交 / 拒单", orders1s: "1 秒下单", rejectPpm: "拒单率 ppm",
    quotes: "行情数", peak: "峰值", fees: "手续费", cpuMem: "CPU / 内存", loadThreads: "负载 / 线程",
    uptime: "运行", cfg: "配置版本", mdTd: "MD / TD", gwRunning: "网关运行",
    positions: "持仓", name: "合约", today: "今仓", yday: "昨仓", avgPx: "均价",
    risk: "风险", preTitle: "下单规则", on: "开", off: "关",
    dSearchHint: "代码 / 合约号",
    rmsCancel: "撤单率", siteConfirmStop: "将停止该子系统的全部进程", siteConfirmRestart: "将重启该子系统的全部进程", rmsTitle: "风控限额", rmsHint: "实时风控逐笔校验：手工委托与策略委托共用；熔断时拒绝全部委托，前置校验表示已启用额外的盘前检查。",
    rmsExempt: "免风控策略", rmsExemptNone: "无", rmsBypassed: "免检委托",
    rmsExemptHint: "名单内的策略跳过逐笔风控（限额、自成交、黑名单、整手、T+1），仍受熔断/暂停/链路状态约束；每一笔免检都会计数。",
    rmsQty: "单笔数量", rmsNotional: "单笔金额", rmsLong: "多头上限", rmsShort: "空头上限",
    rmsDaily: "日内金额", rmsRate: "每秒委托", rmsLive: "在途委托", rmsBand: "价格带 ppm",
    rmsTick: "最小变动", rmsLot: "最小手数", rmsHalted: "熔断", rmsPrecheck: "前置校验", rmsSet: "应用限额",
    brkTitle: "熔断策略", brkHint: "自动风控熔断与策略拒单熔断参数来自 run/ops.conf；保存后写回该文件并立即热重载生效，无需重启进程。",
    brkPath: "配置文件", brkItem: "配置项", brkValue: "当前生效值",
    brkRiskGuard: "自动风控守护", brkDailyLoss: "日内亏损上限（0 关闭）", brkDrawdown: "最大回撤 ppm（0 关闭）",
    brkRejectPpm: "拒单率上限 ppm（0 关闭）", brkStaleUs: "过期行情阈值 us（0 关闭）",
    brkStrat: "策略拒单熔断", brkRejLimit: "连续拒单次数", brkPauseUs: "冷静期 us",
    brkSave: "保存并生效", brkReload: "重新读取",
    parents: "父单", children: "子单", cancels: "撤单",
    tAck: "应答超时", tLife: "存续超时", tPull: "撤单超时",
    recentOrders: "最近订单", tag: "标签", side: "方向", state: "状态", qty: "数量", ordFilled: "成交",
    px: "价格", ts: "时间", events: "事件", seq: "序号", kind: "类型", result: "结果",
    directOrder: "直通单", pxZeroTop: "价格（0=对手价）", sendIoc: "发送 IOC", qtyPositive: "数量必须大于或等于 1",
    depth: "盘口", hedge: "投保", hedgeSpec: "投机", hedgeArb: "套利", hedgeHedge: "套保", hedgeCovered: "备兑",
    pxMode: "价格类型", pxLimit: "限价", pxMarket: "市价", pxOpp: "对手价", pxOwn: "己方价",
    tif: "时效", tifIoc: "即时 IOC", tifFok: "全成或撤 FOK", tifDay: "当日 GFD", tifGtc: "撤销前有效 GTC",
    sendBtn: "下单", noInstrument: "未找到该合约", depthEmpty: "暂无盘口",
    id: "ID", condTitle: "条件单", condTrig: "触发条件", trigPx: "触发价",
    trigLastUp: "最新 ≥", trigLastDn: "最新 ≤", trigAskUp: "卖一 ≥", trigAskDn: "卖一 ≤",
    trigBidUp: "买一 ≥", trigBidDn: "买一 ≤", condAdd: "挂条件单", condOrder: "条件单",
    trigPxRequired: "触发价必须大于 0", chaseTitle: "追价单", stepPx: "追价步长（0=1跳）",
    chaseMs: "重挂间隔 ms", chaseTake: "只吃不追", chaseStart: "启动追价", chaseStop: "停止",
    chaseOrder: "追价单", autoArmed: "已挂", autoWorking: "追价中", autoDone: "已完成",
    autoRejected: "已拒绝", autoCancelled: "已撤销",
    upper: "涨停", lower: "跌停",
    offset: "开平", offOpen: "开仓", offClose: "平仓", offForceClose: "强平", offCloseToday: "平今", offCloseYday: "平昨", offForceOff: "强减", offLocalForceClose: "本地强平",
    basket: "篮子单（目标仓）", applyBasket: "执行篮子", addLeg: "+ 添加腿", removeLeg: "删除",
    basketLegs: "腿数", basketLegLimit: "篮子腿数已达上限", basketTooMany: "篮子腿数超过上限",
    twap: "TWAP / VWAP / 信号算法单", horizonMs: "总时长 ms",
    sliceMs: "切片 ms", startTwap: "启动算法单", flat: "空仓", noOrders: "暂无订单",
    algoStyle: "类型", algoCurve: "量分布", algoMin: "稀疏阈值", algoSignal: "信号算法",
    subscribeHint: "未订阅·选择即订阅", subscribing: "正在订阅", subscribeFailed: "订阅失败",
    unsubscribe: "退订", unsubscribed: "已退订", unsubscribeFailed: "退订失败",
    algoId: "算法 ID", algoT0: "T0 往返", algoPause: "暂停", algoResume: "恢复",
    algoCancel: "撤销", algoUpdate: "改单", algoNeedId: "请先填写算法 ID",
    order: "下单", algo: "算法单", controlFailed: "控制失败", requestFailed: "请求失败",
    pending2: "（待确认）", basketNeedsLeg: "篮子单至少需要一个合约", stateUp: "正常", stateDown: "断开",
    netTitle: "篮子净额", netScope: "作用域", scopeAcctCounter: "账户+柜台", scopeAcct: "账户", scopeName: "标的",
    netCounter: "柜台",
    netLot: "整手", addRow: "加一行", preview: "预览", netApply: "净额执行", netEmpty: "没有可净额的委托",
    netGross: "总量", netNet: "净量", netSaved: "抵消", netResidual: "取整余量", sent: "已发",
    unlockTitle: "解对锁", unlockLong: "多头可平", unlockShort: "空头可平", unlockClip: "单批上限",
    unlockApply: "成对执行", unlockGoal: "配对目标",
    pairOrderTitle: "配对委托", legA: "腿 A", legAName: "腿 A 合约", legB: "腿 B", legBName: "腿 B 合约",
    fxPpm: "腿 B 汇率 ppm", pairSend: "双腿执行", pairSpread: "价差 ppm",
    pkgTitle: "配对包", pkgCreate: "建包", pkgNo: "编号", pkgState: "状态", pkgTarget: "目标 A/B",
    pkgFilled: "已成 A/B", pkgRemain: "余量 A/B", pkgNote: "备注", pkgQty: "腿 A 数量",
    pkgRatio: "B/A 比例 ppm", pkgCancel: "撤销", pkgClose: "平仓", pkgFillA: "A+1", pkgFillB: "B+1",
    pkgNone: "暂无配对包", pkgOpen: "持有", pkgClosed: "完成", pkgCancelled: "已撤销",
    creditRiskTitle: "两融额度（手工录入）",
    creditAcct: "资金账号", creditSource: "来源", creditAsset: "总资产", creditDebt: "总负债",
    creditFundDebt: "融资负债", creditStockDebt: "融券负债", creditAssure: "担保比例 ppm",
    creditFinance: "融资额度", creditFinanceLeft: "融资可用", creditShortQuota: "融券额度",
    creditShortLeft: "融券可用", creditLongQty: "多头持仓", creditShortQty: "空头持仓",
    creditSpecialShort: "专项空头", creditSet: "录入额度", creditClear: "清除", creditNone: "未录入",
    srcCounter: "柜台", srcManual: "手工", srcNone: "未接入",
    fileOrder: "文件单导入", chooseFile: "选择文件", parsePreview: "解析预览", importSend: "批量下单",
    fileOrderWatchHint: "目录扫单由 run/file-order.conf 控制；启用后控制台轮询投放目录并按同格式自动下单。",
    fileOrderReload: "重读扫单配置", fileOrderOff: "扫单关闭", fileOrderOn: "扫单开启",
    fileOrderLast: "最近", fileOrderDry: "仅解析不下单",
    basketPairTitle: "双文件篮子轧差", basketPairHint: "按账户+柜台+合约配对两份篮子中的相反方向，只做预览与余量导出，不发往柜台。与「篮子净额」不同：净额是单篮子内买卖相抵。",
    basketPairA: "篮子 A", basketPairB: "篮子 B", basketPairExportA: "导出 A 余量", basketPairExportB: "导出 B 余量",
    basketPairMatched: "已配对数量", basketPairRemain: "余量", basketPairEmpty: "没有可配对的相反方向",
    basketPairBad: "解析失败",
    importRows: "已解析", importErrors: "错误", importNone: "没有可下单的行", importDone: "文件单已提交",
    gateways: "网关", gwId: "标识", gwKind: "类型", gwAdapter: "适配器", gwAcct: "账户",
    gwState: "状态", gwAuto: "自启", gwSince: "持续时间", gwAction: "操作", gwNone: "当前模式下没有配置网关",
    users: "账号", role: "角色", enabled: "启用", addUser: "新增账号", resetPass: "重置密码",
    userNameRule: "账号名须为 1–31 位字母、数字、下划线、短横线或点", passwordRule: "密码长度须为 6–64 位",
    roleHint: "viewer 只读；trader 可下单与看盘；risk 可控制风控并查看审计；ops 可管理网关；admin 拥有全部权限。",
    start: "启动", stopGw: "停止", restartGw: "重启", yes: "是", no: "否", ok: "成功", failed: "失败", noData: "暂无数据",
    loginFailed: "登录失败", sessionExpired: "会话已过期，请重新登录", delete: "删除", disable: "禁用", enable: "启用",
    notAvailable: "不可用", last: "最新",
    mode: "模式", modeTest: "测试", modeLive: "实盘", modeTestLong: "测试模式", modeLiveLong: "实盘模式",
    tabClear: "清算", fundAcct: "资金账号", acctHint: "直通单、篮子单与 TWAP 共用此账号。",
    acct: "账号", sev: "级别", env: "环境", content: "内容", alarmTitle: "最近告警", noAlarms: "暂无告警",
    clsAstock: "A股", clsHkstock: "港股", clsFuture: "期货", clsOption: "期权",
    clsUsstock: "美股", clsEtf: "ETF", clsBond: "债券", clsOther: "其他",
    gwTest: "测试网关", gwLive: "实盘网关", gwUp: "运行", liveOnly: "仅实盘模式",
    clearing: "清算", runClearing: "运行清算快照", settleClearing: "日终结算", clearBlotter: "成交流水",
    clearCashIn: "期初资金", clearEquity: "权益", clearAvailable: "可用资金", clearDay: "清算日",
    clearTrades: "成交笔数", clearDayFees: "当日手续费", clearDayRealized: "当日已实现",
    clearCommission: "佣金", clearStamp: "印花税",
    clearRealized: "已实现盈亏", clearUnrealized: "浮动盈亏",
    clearMargin: "保证金", clearMv: "市值", clearReconDiff: "对账差异条数", clearRecon: "对账差异",
    clearQtyClr: "清算数量", clearQtyPms: "持仓数量", clearDiff: "差异", clearLong: "多仓", clearShort: "空仓",
    clearAvgLong: "多头均价", clearAvgShort: "空头均价", clearFloat: "浮动", clearNone: "暂无清算数据",
    clearCashBal: "现金余额", clearDeposits: "入金", clearWithdrawals: "出金", clearTodayPnl: "当日盈亏",
    clearTotalPnl: "累计盈亏", clearNav: "单位净值", clearPeakNav: "净值峰值", clearSettleEquity: "结算权益",
    clearSettleFloat: "结算浮动", clearMark: "收盘价", clearSettleMark: "结算价", clearDays: "日终历史",
    clearCash: "资金流水", cashAction: "出入金", dep: "入金", wd: "出金", amount: "金额", clearCcy: "币种",
    clearApply: "提交出入金", clearDayEquity: "权益", clearDaySettled: "结算盈亏", clearTodayQty: "今仓",
    clearYdayQty: "昨仓", clearNoCash: "暂无资金流水", clearNoDays: "暂无日终记录",
    clearIncome: "收益", clearExpense: "费用", clearNetFlow: "净流入", clearShares: "份额",
    clearCumNav: "累计净值", clearSharesIn: "申购份额", clearSharesOut: "赎回份额",
    clearFeeSplit: "管理/托管/销售/利息",
    corpAction: "公司行为", corpKind: "类型", corpCash: "现金分红", corpStock: "送股转增",
    corpSplit: "拆股并股", eventId: "事件号", per10Cash: "每 10 股现金", per10Stock: "每 10 股送股",
    splitNum: "拆分分子", splitDen: "拆分分母", taxPpm: "税率 ppm", corpApply: "提交公司行为",
    feeAction: "费用与利息计提", feeKind: "科目", mgmtFee: "管理费", custodyFee: "托管费",
    salesFee: "销售服务费", otherFee: "其他费用", finInterest: "融资利息", feeApply: "计提",
    shareAction: "份额申赎", shareKind: "方向", subscribe: "申购", redeem: "赎回",
    shares: "份额", shareApply: "提交申赎",
    reconAction: "托管方对账单核对", stmtA: "对账单 A", stmtB: "对账单 B",
    qtyTol: "数量容差", moneyTol: "金额容差", reconRun: "开始核对",
    qtyBreaks: "数量差异", moneyBreaks: "金额差异", present: "来源",
    dividend: "分红", fee: "费用", interest: "利息",
    hostHealth: "主机健康", healthLevel: "状态", healthBits: "告警位", healthFds: "文件描述符",
    healthIoWait: "I/O 等待",
    healthDisk: "磁盘使用", healthNet: "网络 收 / 发", healthBeat: "心跳延迟", healthUptime: "主机运行",
    monHint: "逐项指标带预警/严重阈值；风险指标按六种维度归类，可点表头排序。",
    monGroup: "分组", monAxis: "维度", monName: "指标", monKey: "对象",
    monCurrent: "当前", monWarn: "预警", monCrit: "严重", monLevel: "状态",
    monTripped: "项告警", monRows: "项指标", monOk: "正常", monWarnLv: "预警", monCritLv: "严重",
    monEmpty: "暂无监控数据", monTitle: "监控运维",
    monPageHint: "子系统站点、指标分组、分组风控与阈值均来自配置文件；在此修改会立即生效并写回文件。",
    monReload: "重载配置", monExport: "导出历史", monWarnPause: "暂停告警", monWarnResume: "恢复告警",
    monSites: "子系统站点", monSitesHint: "状态由启停周期、当前时刻、报告新鲜度与应用健康共同决定：非工作日与非工作时间不算故障，缺进程与超时才算。这里只统计 apps.conf 中绑定到站点的应用进程；网关、角色与内嵌宿主见“进程清单”。",
    monSiteId: "编号", monSiteName: "名称", monSiteWeek: "周期", monSiteWindow: "运行窗口",
    monSiteApps: "绑定进程", monSiteState: "状态", monSiteAge: "报告", monSiteAction: "操作",
    monSiteMachine: "主机", monSiteWeekBegin: "周期起（1=周一）", monSiteWeekEnd: "周期止",
    monSiteBegin: "开始（分钟）", monSiteEnd: "结束（分钟）",
    monSiteAdd: "新增站点", monSiteSave: "保存站点", monSiteDel: "删除站点", monSiteForm: "站点",
    monAppAdd: "新增进程", monAppSave: "保存进程", monAppDel: "删除进程", monAppForm: "进程",
    monMembers: "站点成员", monMembersHint: "点左侧站点查看它应有的进程、启动顺序与实时健康。",
    monAxes: "指标分组", monAxisSel: "维度", monBucketSel: "分组", monBucket: "分组", monSeries: "走势", monTrendTitle: "分组走势",
    save: "保存", monAcctLimits: "账户限额", monAcctHint: "一行是一个资金账户的完整规则集，含义与 ops.conf 的全局规则相同：未写的键即该规则关闭，不继承全局。没有行的账户用全局。",
    monAcctCounter: "柜台", monAcctAllCounters: "全部柜台",
    appStart: "启动", appStop: "停止", appRestart: "重启", appPid: "PID", appDrift: "参数已改，需重启",
    appUnmanaged: "非本机托管", appProcessHint: "带 exec= 的进程由本机代理启动；md/engine/td/strat/collector-host/app-host 等角色进程由守护进程启动。启停与重启会下发到对应进程。",
    monAcctNotional: "单笔金额上限", monAcctRate: "每秒委托", monAcctRate10: "十秒委托",
    monAcctRatio: "撤单率 ppm", monAcctRatioMin: "起算笔数", monAcctSelf: "禁自成交", monAcctSave: "保存规则", monAcctDel: "删除规则",
    monPaneRefData: "参考数据", monTableSel: "表", readOnly: "该表只读",
    monRefDataHint: "这些参考数据均为本地文件；在此修改会立即生效并写回文件。",
    monPaneAcctLimit: "账户限额", monAcctLimitHint: "每账户一套完整的盘前规则，未列出的账户沿用 ops.conf 的全局规则；0 表示关闭该条。",
    monAcctNone: "未配置按账户限额（run/risk-acct.conf）", rmsMinOrders: "起算笔数",
    monTrendFrom: "起始", monTrendTo: "结束", monPanePlaceAmt: "每分钟挂单金额", monPlaceAmtHint: "按账户统计最近一分钟的下单名义金额，超过每分钟上限时置位。",
    monPlaceAmt1m: "1 分钟金额", monPlaceAmtCap: "上限",
    monPaneTotal: "指标汇总", monPaneProduct: "产品指标汇总", monPaneAccount: "账户指标汇总",
    monPaneStrategy: "策略指标汇总", monPaneProdStrat: "产品策略指标汇总",
    monPaneAcctStrat: "账户策略指标汇总", monPaneAcctMkt: "账户市场指标汇总",
    monPaneDetail: "指标明细", monResetLayout: "恢复布局",
    monAxesHint: "每一行是一个维度下的一个分组；点「走势」查看该指标在本次运行期间的曲线。",
    monSiteOffWeek: "非工作日", monSiteStarting: "启动中", monSiteStale: "报告超时", monSiteDisabled: "未启用",
    monTrendHint: "同一分组下同一指标在本次运行期间的记录，用于分辨突发与持续变化。导出后可用文件查看。", monTrendPickHint: "点击上方表格的「走势」列查看该分组的指标曲线。",
    monTrendPath: "历史文件", monTrendLoad: "从文件回看",
    monGroups: "账户分组风控", monGroupsHint: "分组把多个资金账户合成为一个组合整体，按总额、净额与单账户上限设限；超限置位并在上升沿产生严重告警。",
    monGroupName: "分组", monGroupAccts: "账户", monGroupGross: "总额", monGroupNet: "净额", monGroupCap: "上限（总/净/单）", monGroupHeadroom: "剩余（总/净）",
    monGroupBreach: "状态", monGroupSave: "保存分组", monGroupDel: "删除分组",
    monGroupMaxGross: "总额上限", monGroupMaxNet: "净额上限", monGroupMaxAcct: "单账户上限",
    monBands: "阈值设置", monBandsHint: "一条阈值规则给出某个维度下某个分组的某个指标的预警与严重两档；分组或指标写 default 表示该维度的默认规则。0 表示关闭该档。",
    monBandSave: "保存阈值", monBandDel: "删除阈值", monConfigHint: "保存即写回文件并立即生效：站点写 monitor.conf，进程写 apps.conf。重启后读到的就是这里看到的内容。", monSiteOffHours: "非工作时间", monSiteStarting: "启动中",
    monSiteUp: "正常", monSiteStale: "报告超时", monSiteWarn: "异常", monSiteDisabled: "未启用", monNoBucket: "暂无分组", monSitesNone: "未配置站点（run/monitor.conf）",
    monGroupsNone: "未配置分组", monBandsNone: "未配置阈值", monNeedSeries: "请先选择序列", monNoHistory: "无历史采样",
    appsSite: "站点", appsPath: "目录", appsConfig: "配置",
    appsExec: "启动命令", appsArgs: "启动参数", appsParams: "参数",
    gaugeMem: "内存", gaugeDisk: "磁盘", gaugeFds: "描述符", gaugeIoWait: "I/O 等待", gaugeBeat: "心跳", gaugeLimit: "阈值",
    evtHint: "谁、请求了什么、返回什么。由系统自己触发的条目（例如风控熔断、柜台告警）没有操作员，操作员一列为空。",
    alarmConfirmHint: "确认即解除：确认后该条告警不再显示；之后新产生的告警仍会正常上报。",
    alarmClearAll: "全部确认", alarmConfirm: "确认", alarmConfirmOk: "告警已确认", alarmCleared: "告警已全部确认",
    evtUser: "操作员", evtReq: "请求",
    appsTitle: "进程清单", appsHint: "来自 run/apps.conf：期望运行的进程、启动顺序与依赖，并与网关实际状态对照，标记运行/未运行/失败/缺失。",
    appsOrder: "顺序", appsName: "名称", appsRole: "角色", appsDepends: "依赖", appsWindow: "运行窗口", appsPy: "Python",
    appsHealth: "实际状态", appsRunning: "运行", appsStopped: "未运行", appsFailed: "失败", appsMissing: "缺失",
    appsUnknown: "未知", appsDisabled: "停用", appsBuiltin: "内置",
    roleTitle: "角色心跳", roleHeartbeatHint: "来自共享块：每个角色写入的心跳。进程还活着但卡住时 pid 依然有效，只有心跳年龄能看出来。",
    roleState: "状态", roleAge: "心跳年龄", roleLive: "正常", roleStale: "卡住", roleUnknown: "未启动", roleEmpty: "当前进程没有共享块",
    appsEmpty: "未配置 run/apps.conf", appsOn: "是", appsOff: "否",
    appConf: "配置", appConfTitle: "进程配置", appConfHint: "显示该进程当前实际读取的配置文件；保存后可选择重启使配置生效。", appNode: "节点",
    appConfMain: "主配置", appConfExtra: "适配器配置", appConfSave: "保存", appConfSaveRestart: "保存并重启",
    appConfReload: "重新读取", appConfRemote: "远程主机进程：保存会送到该进程所在主机，并可在该主机上重启",
    appConfNone: "该进程没有可编辑的配置文件", appConfSaved: "已保存", appConfTrunc: "文件过大，仅显示前部",
    appConfTooBig: "配置合计超过单次保存上限，请在服务器上直接编辑",
    appConfNode: "节点", appConfPath: "路径", appConfPick: "选择进程", appConfNoRestart: "内置进程随控制台运行，不能单独重启",
    trendHint: "风险趋势：每个上报周期的委托/撤单笔数与撤单率，用来判断是突发还是持续。",
    trendPlace: "委托", trendCancel: "撤单", trendRatio: "撤单率",
    healthOk: "正常", healthWarn: "告警", healthCrit: "严重", opsLog: "操作日志",
    tabStrategies: "策略", tabResearch: "研究", tabBacktest: "回测", sysTitle: "系统概览",
    stratTitle: "策略", stratAdd: "新增策略", stratId: "ID", stratState: "状态",
    window: "窗口", sign: "方向", threshold: "阈值 ppm", instrument: "合约 ID", factor: "因子",
    position: "持仓", signals: "信号", orders: "订单", rejects: "拒单", note: "备注", cooldown: "冷却 ms",
    kindReturn: "收益率", kindMomentum: "动量", kindVolatility: "波动率", kindZScore: "ZScore",
    kindEma: "EMA", kindRsi: "RSI", kindOfi: "OFI", kindImbalance: "不平衡", kindPair: "配对价差",
    kindAutocorr: "自相关", kindRangePos: "区间位置", kindIlliquidity: "非流动性", kindFlowPressure: "订单流压力",
    instrumentB: "B 合约 ID", ratioPpm: "B/A 比例 ppm", pairTitle: "配对价差", pairLegs: "腿",
    pairZ: "Z ppm", pairSpread: "价差", pairPos: "两腿持仓", pairRounds: "轮次",
    pairWinLoss: "胜/负", pairPnl: "已实现", pairStops: "超时/止损",
    stratPerfTitle: "策略表现", spMetric: "指标", spMetricPnl: "盈亏", spMetricPos: "持仓",
    spMetricFactor: "因子", spMetricOrders: "累计下单", spMetricFills: "累计成交", spMetricRejects: "拒单",
    spHint: "统一展示本机与已接入其他系统的策略；盈亏按合约乘数折算为人民币，曲线最多保留最近 512 个记录点。",
    spCompare: "全部策略对比", spDetail: "选中策略", spOrigin: "运行方式", spOriginInline: "本机运行",
    spOriginSeat: "独立进程", spPnl: "盈亏 (元)", spFills: "成交", spTrend: "走势",
    spRealized: "已实现", spUnrealized: "未实现", spFillQty: "成交量", spNoSeries: "等待数据…",
    spNoStrat: "当前模式下暂无策略",
    spMode: "对比模式", spModeRaw: "原始值", spModeNorm: "归一化",
    spReturn: "收益率", spAllHidden: "全部策略已隐藏", spHidden: "在对比图中显示/隐藏",
    stIdle: "空闲", stQueued: "排队", stDone: "完成", stStopped: "已停止",
    researchTitle: "研究结果", researchRun: "运行研究", researchApply: "应用到 research.conf",
    researchUse: "用该结果回测", sameFills: "同路径成交",
    rsKindsHint: "研究网格覆盖 12 类因子，包括收益率、动量、波动率、ZScore、EMA、RSI、OFI、盘口不平衡、收益自相关、区间位置、非流动性与订单流压力。",
    sameHint: "选出的因子使用与策略进程相同的策略逻辑重新计算，同路径成交会写入结果。",
    jobHistoryTitle: "最近任务", jobId: "ID", jobKind: "类型", jobState: "状态", jobParams: "参数",
    jobResult: "结果", jobHash: "参数哈希", btYears: "年度收益", btMonths: "月度收益", btPeriod: "期间",
    btReturn: "收益率", btDrawdowns: "回撤区间", btPeak: "高点", btTrough: "低点", btRecover: "修复",
    btDepth: "深度", btLength: "长度", btToTrough: "至低点", btRecovery: "修复期", btUnrecovered: "未修复",
    btModePortfolio: "可实现组合", btExecMode: "成交模式", btExecTouch: "同 bar 对手价",
    btExecNext: "次 bar 对手价", btExecTwap: "TWAP", btExecVwap: "VWAP", btExecBars: "执行 bars",
    btRebalanceBars: "调仓间隔 bars", btBuckets: "错峰分仓", btRebThresh: "调仓阈值 ppm",
    btMaxSpread: "价差上限 ppm", btMinTopQty: "最小盘口量", btSlippage: "滑点 ppm",
    btAllowShort: "允许做空", btSkipLocked: "跳过锁价盘口",
    btPortHint: "「可实现组合」按目标权重模拟：支持可交易过滤、最小调仓阈值、错峰分仓与同 bar / 次 bar / TWAP / VWAP 成交。",
    btExcess: "超额收益", btInfoRatio: "信息比率", btRebalances: "调仓次数", btBlocked: "受阻次数",
    btThresholdSkips: "阈值跳过", dqCatalogTitle: "数据目录与血缘", dqCatalogDir: "数据目录",
    dqCatalogAge: "新鲜阈值 s", dqCatalogRefresh: "扫描目录", dqPathCol: "文件", dqKindCol: "类型",
    dqBytes: "大小", dqAgeSec: "年龄 s", dqFresh: "新鲜度", dqSchema: "结构", dqColumns: "列 / 结构",
    dqFreshOk: "新鲜", dqFreshStale: "陈旧", dqSchemaOk: "正常", dqSchemaBad: "异常", dqCatalogEmpty: "无数据文件",
    btSameHint: "回测与独立策略进程使用同一套策略逻辑：即时行情按报价撮合，逐笔行情按订单簿队列撮合。",
    tape: "tape 路径", tapeHint: "留空时使用守护进程当前的 tape；支持 CSV、块式 .plt 与逐单 .mbo。", horizon: "持有",
    samples: "样本", ic: "IC", rankIC: "RankIC", hit: "命中", rsTurnover: "换手", icir: "ICIR",
    rsOos: "样本外 n/RankIC/score",
    score: "评分", backtestRun: "运行回测", feePpm: "手续费 ppm", cash: "现金",
    btReturn: "收益率", btAnnual: "年化", btSharpe: "Sharpe", btMaxDd: "最大回撤",
    btSortino: "Sortino", btCalmar: "Calmar", btBenchmark: "基准收益",
    btWin: "胜率", btNetPnl: "净盈亏", btTrades: "成交笔数", btEquity: "权益曲线", btDd: "回撤 ppm",
    btMode: "策略", btModeFactor: "因子", btModeMaker: "被动做市", btReprice: "重报价", btCancel: "撤单",
    btAhead: "最大排队", btMakerCooldown: "做市冷却 µs（0=不限）",
    tabData: "数据", dtLoad: "加载 tape", dtVersion: "版本", dtSince: "起始 us", dtUntil: "结束 us",
    mdSrc: ".plmd 目录 / 文件", mdOut: "输出目录 / CSV", mdExport: "导出 CSV",
    mdHint: "原始行情按合约拆分为引用 CSV，并生成 .prints.csv 逐笔成交。",
    dtLimit: "每页", dtPrev: "上一页", dtNext: "下一页", dtLatest: "最新",
    dtKind: "类型", dtVersions: "版本数", dtRows: "行数", dtBlocks: "块数", dtBytes: "字节",
    dtFirst: "起始 ts", dtLastTs: "结束 ts", dtSymbol: "合约", dtDescribe: "列统计", dtCol: "列",
    dtMin: "min", dtMax: "max", dtMean: "mean", dtLastVal: "last", dtBid: "bid", dtAsk: "ask",
    dtLast: "last", dtBidQty: "bid_qty", dtAskQty: "ask_qty", dtNeedBlock: "不是 block tape", dtNoPath: "请填写 tape 路径",
    dtEvent: "事件", dtInst: "合约", dtSide: "方向/动作",
    ledgerTitle: "柜台账本", ledgerAssets: "资金", ledgerPositions: "持仓", ledgerAt: "更新",
    tier: "层级", available: "可用", margin: "保证金", frozen: "冻结", creditAmount: "信用",
    total: "总量", sellable: "可平", lastPx: "最新价", dirLong: "多", dirShort: "空",
    noneLedger: "暂无柜台账本",
    watchlist: "行情看板", changePpm: "涨跌", wlHint: "点击一行切换图表与下单合约，表头可排序。",
    quoteBoard: "行情报价", quoteLookup: "行情查询",
    quoteLookupHint: "输入代码或名称后选择合约，只查询并展示该标的行情。",
    quoteNeedPick: "先查询并选择一个合约", confirmSend: "下单确认", progress: "进度",
    ordHint: "买方绿色、卖方红色；进度为已成/委托数量。", bid1: "买一", ask1: "卖一",
    wlFilter: "过滤代码 / 合约号",
    helpTitle: "快捷键", helpTabs: "切换页签（按顺序）", helpLastTab: "切换到最后一个页签",
    helpSide: "交易页选中买入 / 卖出", helpFocus: "聚焦合约搜索框", helpRefresh: "立即刷新当前页数据",
    helpToggle: "打开或关闭本帮助", helpClose: "关闭帮助",
    helpNote: "输入框内不触发单键快捷键；组合键始终可用。",
    posClose: "平", posReverse: "反", allFlat: "全平", noQuote: "无行情", posSellable: "可卖",
    sellableHint: "可卖为昨仓数量：A 股与 ETF 当日买入不可卖（T+1），港股与期货可当日回转。",
    openPx: "开", highPx: "高", lowPx: "低", tickCount: "笔数", tickSuffix: " 笔",
    prevClose: "昨收", quoteLag: "延迟", quoteStale: "行情超过 3 秒未更新", nearLimit: "价格接近涨跌停",
    pxAboveUpper: "委托价超过涨停价", pxBelowLower: "委托价低于跌停价",
    cancelOne: "撤", tradePos: "交易持仓", clickBookHint: "点击盘口价格填入委托价，并切到对手方向。",
    confirmOrderSnap: "确认下单",
    borrowTitle: "融券额度（按标的）", borrowHint: "按账号+标的录入可融券数量；柜台未提供约券接口时作为本地台账与下单前提示。",
    borrowQty: "可融数量", borrowSet: "录入融券", borrowClear: "清除",
    sessionDay: "日盘", sessionNight: "夜盘", sessionClosed: "休市",
    phPreOpen: "停牌等待", phAuction: "开盘集合竞价", phAuctionNoCancel: "集合竞价·不可撤", phAuctionMatch: "集合竞价撮合", phContinuous: "连续竞价",
    phBreak: "午间休市", phCloseAuction: "收盘集合竞价", phAfterHours: "盘后固定价格", phClosed: "休市",
    phUntil: "至", phNext: "下次开市", phNoMore: "今日交易结束", sessionNoGate: "无交易时段限制",
    sessHint: "交易时段由服务器按交易所日历给出：集合竞价、连续竞价、午休、收盘竞价与港股半日市都单独标识。",
    sessNoOrder: "当前时段不接受新委托", sessNeedPx: "集合竞价与盘后固定价格只接受限价单",
    acctCash: "账户现金", acctGws: "网关", acctTd: "交易通道",
    estNotional: "估算名义", estMargin: "保证金", posTotal: "合计",
    revConfirm: "确认反手？将先平后开同数量。", flatConfirm: "确认一键平掉该合约全部持仓？",
    tabFuture: "期货", tabStock: "股票", tabHk: "港股/港股通", tabOption: "期权", classAll: "全部",
    trend: "走势", depthChart: "深度图", equityCurve: "权益曲线", spreadLabel: "价差",
    tabEtf: "ETF", tabBond: "债券", tabUs: "美股", tabAlgo: "算法", tabPortfolio: "组合", tabCredit: "两融",
    productHint: "同一套直通单与风控，按品种类别过滤。", openChart: "打开图表",
    classQuotes: "品种行情", posAvail: "可平", instrumentInfo: "品种参数", quoteDetail: "盘口",
    productEmpty: "该类别暂未配置品种", creditTitle: "两融 / 信用", creditQuota: "信用额度",
    creditTicket: "信用委托", creditManual: "额度来自柜台适配器或风控页手工录入，仅作展示与前端提示；实际以柜台校验为准。",
    creditHint: "融资买入 / 买券还券 / 申购为买入，其余为卖出；本地信用条款只做展示与前端额度提示，实际资格、额度与担保比例由柜台校验，CTP/XTP 适配器目前只支持普通交易业务。",
    creditRiskHint: "手工录入写入 credit.conf，只用于两融品类展示与前端下单前额度提示；本地 RMS 不校验融资/融券额度与担保比例，实际资格与额度以柜台为准。",
    biz: "业务", bizMarginBuy: "融资买入", bizShortSell: "融券卖出", bizCover: "买券还券",
    bizRepay: "卖券还款", bizSubscribe: "申购", bizRedeem: "赎回",
    creditAsset: "资产", creditDebt: "负债", creditRatio: "担保比例", creditFinance: "融资",
    creditShort: "融券", creditLongShort: "多 / 空", noCredit: "暂无信用账户",
    creditNoFacility: "该账户没有两融额度，或标的不在标的/担保品范围内；融资买入、融券卖出、买券还券与卖券还款都不应在这里提交。",
    creditQuotaShort: "融券可卖不足",
    creditSrc0: "未接入", creditSrc1: "柜台", creditSrc2: "手工", refresh: "刷新",
    tickSize: "最小变动", multiplier: "合约乘数", shortFlag: "可融券",
    category: "类别", gateway: "网关", creditSrc: "来源", contracts: "合约",
    optExecTitle: "期权行权", optExercise: "行权", optAbandon: "放弃行权",
    optExecLog: "行权 / 放弃记录", optAction: "动作", optDetail: "信息", time: "时间",
    optUnderlying: "标的", optStrike: "行权价", optExpiry: "到期日", optType: "期权类型",
    optTypeCall: "看涨", optTypePut: "看跌", optLongQty: "多头持仓",
    optConfirmExec: "确认行权？", optConfirmAband: "确认放弃行权？",
    optActionExec: "行权", optActionAband: "放弃行权",
    optStateSubmitted: "已提交", optStateWorking: "已受理", optStateDone: "已完成", optStateRejected: "已拒绝",
    optOnlyOption: "当前合约不是期权"
  },
  en: {
    title: "pitlane trading hub", login: "Login", logout: "Logout", user: "user", password: "password",
    tabSystems: "Systems", sysFedTitle: "System overview", sysFedHint: "The console shows this system and any connected trading systems together; each tab lists them side by side, and actions are sent to the matching system automatically.",
    sysFedRefresh: "Refresh", sysFedReload: "Reload systems", sysFedSystem: "System", sysFedEnv: "Env", sysFedState: "State", sysFedMdTd: "MD / TD", sysFedGateways: "Gateways up", sysFedAlarms: "Critical alarms", sysFedAction: "Action",
    sysFedSwitch: "Switch to this system", sysFedCurrent: "current", sysFedOnline: "online", sysFedOffline: "offline", sysFedNone: "No other trading systems configured", sysFedLocal: "Local",
    sysFedReloaded: "systems config reloaded", sysFedNoRemote: "only the local system is connected", sysFedError: "system request failed",
    tabMarket: "Market", tabTrade: "Trade", tabProduct: "Products", tabRisk: "Risk", tabMonitor: "Monitor", tabOps: "Ops", tabAccount: "Accounts",
    tabAh: "Cross", ahTitle: "A/H premium", ahA: "A leg", ahH: "H leg", ahFx: "FX",
    ahAdjusted: "adjusted A", ahPremium: "premium", ahChange: "vs last", ahAvg: "average premium", ahPairs: "pairs",
    ahEmpty: "no A/H pairs configured (run/ah.conf)",
    ahHint: "Premium = adjusted A / (H x FX). H-side cash and bonus adjust the A price first; one-sided sessions are skipped.",
    clearPipe: "Day-end pipeline", clearPipeRun: "Run day-end pipeline",
    clearPipeHint: "Import, clear, evaluate, verify, report; verification compares clearing positions with the trading book.",
    pipeImport: "import", pipeClear: "clear", pipeEval: "evaluate", pipeVerify: "verify", pipeReport: "report",
    pipeIdle: "idle", pipePending: "pending", pipeRunning: "running", pipeOk: "done",
    pipeFailed: "failed", pipeSkipped: "skipped", pipeBlocked: "blocked",
    pipeChecked: "checked", pipeBad: "bad", pipeMissing: "missing", pipeWorst: "worst",
    pipeNoDiff: "no position difference", pipeNoAcct: "no clearing account in this environment", pipeRunOk: "pipeline finished", clearNet: "net",
    symbol: "symbol", timeframe: "tf", source: "source", srcLive: "live ring", srcTape: "taped history",
    init: "init", running: "running", paused: "paused", halted: "halted", stopping: "stopping",
    staged: "staged", working: "working", partial: "partial", pending: "pending", filled: "filled",
    cancelled: "cancelled", rejected: "rejected", buy: "buy", sell: "sell",
    pause: "Pause", resume: "Resume", halt: "Halt", resumeRisk: "Resume risk", cancelAll: "Cancel all",
    reload: "Reload", stop: "Stop", control: "control",
    equity: "equity", netQty: "net qty", realized: "realized", unrealized: "unrealized", drawdown: "drawdown",
    turnover: "turnover", fillsRej: "fills / rej", orders1s: "orders 1s", rejectPpm: "reject ppm",
    quotes: "quotes", peak: "peak", fees: "fees", cpuMem: "cpu / mem", loadThreads: "load / threads",
    uptime: "up", cfg: "cfg v", mdTd: "MD / TD", gwRunning: "gateways up",
    positions: "positions", name: "name", today: "today", yday: "yday", avgPx: "avg px",
    risk: "risk", preTitle: "order rules", on: "on", off: "off",
    dSearchHint: "code / name",
    rmsCancel: "cancel ratio", siteConfirmStop: "This stops every process of the subsystem", siteConfirmRestart: "This restarts every process of the subsystem", rmsTitle: "Risk limits", rmsHint: "Pre-trade risk check shared by manual orders and strategy orders; a halt rejects every order, and precheck means an extra pre-open check is enabled.",
    rmsExempt: "exempt strategies", rmsExemptNone: "none", rmsBypassed: "orders without the gate",
    rmsExemptHint: "A listed strategy skips the per-order gate (limits, self-trade, blacklists, board lot, T+1) but still obeys halt, pause, and link state. Every skipped order is counted.",
    rmsQty: "max qty", rmsNotional: "max notional", rmsLong: "max long", rmsShort: "max short",
    rmsDaily: "daily notional", rmsRate: "orders/s", rmsLive: "live orders", rmsBand: "price band ppm",
    rmsTick: "tick size", rmsLot: "lot size", rmsHalted: "halted", rmsPrecheck: "precheck", rmsSet: "Apply limits",
    brkTitle: "Breaker policy", brkHint: "Automatic risk-guard and strategy-reject breaker settings come from run/ops.conf. Saving writes them back and hot-reloads immediately; no process restart is required.",
    brkPath: "Config file", brkItem: "Setting", brkValue: "Effective value",
    brkRiskGuard: "Automatic risk guard", brkDailyLoss: "Max daily loss (0 off)", brkDrawdown: "Max drawdown ppm (0 off)",
    brkRejectPpm: "Max reject rate ppm (0 off)", brkStaleUs: "Stale tick threshold us (0 off)",
    brkStrat: "Strategy reject breaker", brkRejLimit: "Consecutive rejects", brkPauseUs: "Pause cooldown us",
    brkSave: "Save and apply", brkReload: "Reload",
    parents: "parents", children: "children", cancels: "cancels",
    tAck: "ack timeouts", tLife: "life timeouts", tPull: "cancel timeouts",
    recentOrders: "recent orders", tag: "tag", side: "side", state: "state", qty: "qty", ordFilled: "filled",
    px: "px", ts: "ts", events: "events", seq: "seq", kind: "kind", result: "result",
    directOrder: "direct order", pxZeroTop: "px (0=top)", sendIoc: "Send IOC", qtyPositive: "quantity must be at least 1",
    depth: "depth", hedge: "hedge", hedgeSpec: "speculation", hedgeArb: "arbitrage", hedgeHedge: "hedge", hedgeCovered: "covered",
    pxMode: "price type", pxLimit: "limit", pxMarket: "market", pxOpp: "opponent", pxOwn: "own",
    tif: "time in force", tifIoc: "IOC (FAK)", tifFok: "FOK", tifDay: "day (GFD)", tifGtc: "GTC",
    sendBtn: "Send", noInstrument: "instrument not found", depthEmpty: "no depth",
    id: "ID", condTitle: "Conditional order", condTrig: "Trigger", trigPx: "Trigger px",
    trigLastUp: "last ≥", trigLastDn: "last ≤", trigAskUp: "ask ≥", trigAskDn: "ask ≤",
    trigBidUp: "bid ≥", trigBidDn: "bid ≤", condAdd: "Arm condition", condOrder: "conditional",
    trigPxRequired: "trigger price must be above 0", chaseTitle: "Chase order", stepPx: "Reprice step (0=1 tick)",
    chaseMs: "Reprice interval ms", chaseTake: "Take only", chaseStart: "Start chase", chaseStop: "Stop",
    chaseOrder: "chase", autoArmed: "armed", autoWorking: "working", autoDone: "done",
    autoRejected: "rejected", autoCancelled: "cancelled",
    upper: "up limit", lower: "down limit",
    offset: "offset", offOpen: "Open", offClose: "Close", offForceClose: "Force close", offCloseToday: "Close today", offCloseYday: "Close yesterday", offForceOff: "Force off", offLocalForceClose: "Local force close",
    basket: "basket (target position)", applyBasket: "Apply basket", addLeg: "+ Add leg", removeLeg: "Remove",
    basketLegs: "legs", basketLegLimit: "basket leg limit reached", basketTooMany: "too many basket legs",
    twap: "TWAP / VWAP / signal algo", horizonMs: "horizon ms",
    sliceMs: "slice ms", startTwap: "Start algo", flat: "flat", noOrders: "no orders",
    algoStyle: "style", algoCurve: "volume curve", algoMin: "sparse lot", algoSignal: "signal",
    subscribeHint: "not subscribed · pick to subscribe", subscribing: "subscribing", subscribeFailed: "subscribe failed",
    unsubscribe: "unsubscribe", unsubscribed: "unsubscribed", unsubscribeFailed: "unsubscribe failed",
    algoId: "algo id", algoT0: "T0 round trip", algoPause: "Pause", algoResume: "Resume",
    algoCancel: "Cancel", algoUpdate: "Update", algoNeedId: "algo id required",
    order: "order", algo: "algo", controlFailed: "control failed", requestFailed: "request failed",
    pending2: " (pending)", basketNeedsLeg: "basket needs at least one leg", stateUp: "up", stateDown: "down",
    netTitle: "Basket netting", netScope: "Scope", scopeAcctCounter: "Account + counter", scopeAcct: "Account",
    scopeName: "Name", netCounter: "Counter", netLot: "Lot", addRow: "Add row", preview: "Preview", netApply: "Net and send",
    netEmpty: "nothing to net", netGross: "gross", netNet: "net", netSaved: "offset",
    netResidual: "lot residual", sent: "sent",
    unlockTitle: "Unlock position", unlockLong: "Long available", unlockShort: "Short available",
    unlockClip: "Batch cap", unlockApply: "Send pair", unlockGoal: "Paired goal",
    pairOrderTitle: "Paired order", legA: "Leg A", legAName: "Leg A name", legB: "Leg B",
    legBName: "Leg B name", fxPpm: "Leg B FX ppm", pairSend: "Send both", pairSpread: "Spread ppm",
    pkgTitle: "Pair packages", pkgCreate: "Create", pkgNo: "Id", pkgState: "State", pkgTarget: "Target A/B",
    pkgFilled: "Filled A/B", pkgRemain: "Remaining A/B", pkgNote: "Note", pkgQty: "Leg A qty",
    pkgRatio: "B/A ratio ppm", pkgCancel: "Cancel", pkgClose: "Close", pkgFillA: "A+1", pkgFillB: "B+1",
    pkgNone: "No pair packages", pkgOpen: "Open", pkgClosed: "Closed", pkgCancelled: "Cancelled",
    creditRiskTitle: "Margin terms (manual)",
    creditAcct: "Account", creditSource: "Source", creditAsset: "Assets", creditDebt: "Total debt",
    creditFundDebt: "Fund debt", creditStockDebt: "Stock debt", creditAssure: "Assure ratio ppm",
    creditFinance: "Finance quota", creditFinanceLeft: "Finance left", creditShortQuota: "Short quota",
    creditShortLeft: "Short left", creditLongQty: "Long qty", creditShortQty: "Short qty",
    creditSpecialShort: "Special short", creditSet: "Set terms", creditClear: "Clear", creditNone: "Not set",
    srcCounter: "Counter", srcManual: "Manual", srcNone: "None",
    fileOrder: "File orders", chooseFile: "Choose file", parsePreview: "Parse", importSend: "Send all",
    fileOrderWatchHint: "Directory scan is steered by run/file-order.conf; when enabled the console polls the drop folder and posts the same flat rows.",
    fileOrderReload: "Reload scan conf", fileOrderOff: "scan off", fileOrderOn: "scan on",
    fileOrderLast: "last", fileOrderDry: "parse only",
    basketPairTitle: "Two-file basket pair", basketPairHint: "Pairs opposite sides across two baskets by account+counter+name. Preview and remainder export only — nothing is sent. Unlike basket netting, which folds buys and sells inside one bag.",
    basketPairA: "Basket A", basketPairB: "Basket B", basketPairExportA: "Export A remainder", basketPairExportB: "Export B remainder",
    basketPairMatched: "Matched qty", basketPairRemain: "remainder", basketPairEmpty: "No opposite-side pairs",
    basketPairBad: "Parse failed",
    importRows: "rows", importErrors: "errors", importNone: "no rows to send", importDone: "file orders sent",
    gateways: "gateways", gwId: "id", gwKind: "kind", gwAdapter: "adapter", gwAcct: "account",
    gwState: "state", gwAuto: "auto", gwSince: "since", gwAction: "action", gwNone: "no gateways in this mode",
    users: "accounts", role: "role", enabled: "on", addUser: "add account", resetPass: "reset password",
    userNameRule: "User name must be 1-31 letters, digits, underscore, dash, or dot", passwordRule: "Password must be 6-64 characters",
    roleHint: "viewer reads only; trader adds orders; risk drives controls and audit; ops manages gateways; admin owns everything.",
    start: "start", stopGw: "stop", restartGw: "restart", yes: "yes", no: "no", ok: "ok", failed: "failed", noData: "no data",
    loginFailed: "login failed", sessionExpired: "session expired, log in again", delete: "remove", disable: "disable", enable: "enable",
    notAvailable: "unavailable", last: "last",
    mode: "mode", modeTest: "TEST", modeLive: "LIVE", modeTestLong: "Test mode", modeLiveLong: "Live mode",
    tabClear: "Clearing", fundAcct: "funding account", acctHint: "Direct, basket and TWAP all use this account.",
    acct: "account", sev: "sev", env: "env", content: "text", alarmTitle: "recent alarms", noAlarms: "no alarms",
    clsAstock: "A-share", clsHkstock: "HK", clsFuture: "Futures", clsOption: "Options",
    clsUsstock: "US", clsEtf: "ETF", clsBond: "Bond", clsOther: "Other",
    gwTest: "test gateways", gwLive: "live gateways", gwUp: "up", liveOnly: "live mode only",
    clearing: "clearing", runClearing: "Run clearing snapshot", settleClearing: "Settle the day",
    clearBlotter: "trade blotter", clearCashIn: "opening cash", clearEquity: "equity", clearAvailable: "available",
    clearDay: "clearing day", clearTrades: "trades", clearDayFees: "day fees", clearDayRealized: "day realized",
    clearCommission: "commission", clearStamp: "stamp duty",
    clearRealized: "realized PnL", clearUnrealized: "unrealized PnL",
    clearMargin: "margin", clearMv: "market value", clearReconDiff: "recon diffs", clearRecon: "reconciliation diffs",
    clearQtyClr: "clearing qty", clearQtyPms: "position qty", clearDiff: "diff", clearLong: "long", clearShort: "short",
    clearAvgLong: "avg long", clearAvgShort: "avg short", clearFloat: "unrealized", clearNone: "no clearing data",
    clearCashBal: "cash balance", clearDeposits: "deposits", clearWithdrawals: "withdrawals", clearTodayPnl: "today PnL",
    clearTotalPnl: "total PnL", clearNav: "unit NAV", clearPeakNav: "peak NAV", clearSettleEquity: "settle equity",
    clearSettleFloat: "unrealized (settle)", clearMark: "close", clearSettleMark: "settle", clearDays: "day history",
    clearCash: "cash movements", cashAction: "cash", dep: "deposit", wd: "withdraw", amount: "amount",
    clearCcy: "currency", clearApply: "Submit cash", clearDayEquity: "equity", clearDaySettled: "settled PnL",
    clearTodayQty: "today", clearYdayQty: "yday", clearNoCash: "no cash movements", clearNoDays: "no settled days",
    clearIncome: "income", clearExpense: "expense", clearNetFlow: "net flow", clearShares: "shares",
    clearCumNav: "cumulative NAV", clearSharesIn: "subscribed", clearSharesOut: "redeemed",
    clearFeeSplit: "mgmt/custody/sales/interest",
    corpAction: "corporate action", corpKind: "kind", corpCash: "cash dividend", corpStock: "stock dividend",
    corpSplit: "split / merge", eventId: "event id", per10Cash: "cash per 10 shares", per10Stock: "shares per 10",
    splitNum: "split numerator", splitDen: "split denominator", taxPpm: "tax ppm", corpApply: "Apply action",
    feeAction: "fee and interest accrual", feeKind: "bucket", mgmtFee: "management", custodyFee: "custody",
    salesFee: "sales service", otherFee: "other", finInterest: "financing interest", feeApply: "Accrue",
    shareAction: "share subscription / redemption", shareKind: "side", subscribe: "subscribe", redeem: "redeem",
    shares: "shares", shareApply: "Submit shares",
    reconAction: "external statement reconciliation", stmtA: "statement A", stmtB: "statement B",
    qtyTol: "qty tolerance", moneyTol: "money tolerance", reconRun: "Reconcile",
    qtyBreaks: "qty breaks", moneyBreaks: "money breaks", present: "sources",
    dividend: "dividend", fee: "fee", interest: "interest",
    hostHealth: "host health", healthLevel: "state", healthBits: "bits", healthFds: "file descriptors",
    healthIoWait: "I/O wait",
    healthDisk: "disk used", healthNet: "rx / tx", healthBeat: "heartbeat", healthUptime: "host uptime",
    monHint: "Every indicator carries a warn and a critical band; risk rows are grouped by the six aggregation axes.",
    monGroup: "group", monAxis: "dimension", monName: "indicator", monKey: "object",
    monCurrent: "current", monWarn: "warn", monCrit: "critical", monLevel: "state",
    monTripped: "tripped", monRows: "indicators", monOk: "ok", monWarnLv: "warn", monCritLv: "critical",
    monEmpty: "no monitor data", monTitle: "Monitoring",
    monPageHint: "Subsystem sites, indicator groups, group risk, and thresholds come from configuration files; changes here take effect immediately and are written back.",
    monReload: "Reload config", monExport: "Export history", monWarnPause: "Pause alarms", monWarnResume: "Resume alarms",
    monSites: "Subsystem sites", monSitesHint: "State folds the weekday span, the clock, report freshness and app health: off-week and off-hours are not failures, a missing process or a stale report is. Only apps.conf applications bound to a site are counted here; gateways, roles and the built-in host are in Process list.",
    monSiteId: "id", monSiteName: "name", monSiteWeek: "week", monSiteWindow: "window",
    monSiteApps: "bound apps", monSiteState: "state", monSiteAge: "report", monSiteAction: "action",
    monSiteMachine: "host", monSiteWeekBegin: "week from (1=Mon)", monSiteWeekEnd: "week to",
    monSiteBegin: "begin (minute)", monSiteEnd: "end (minute)",
    monSiteAdd: "Add site", monSiteSave: "Save site", monSiteDel: "Delete site", monSiteForm: "site",
    monAppAdd: "Add process", monAppSave: "Save process", monAppDel: "Delete process", monAppForm: "process",
    monMembers: "Site members", monMembersHint: "Pick a site on the left to see the processes it expects, their start order and live health.",
    monAxes: "Indicator groups", monAxisSel: "dimension", monBucketSel: "group", monBucket: "group", monSeries: "series", monTrendTitle: "Group trend",
    save: "Save", monAcctLimits: "Account limits", monAcctHint: "One row is a complete rule set for one funding account, with the same meaning as the global rules in ops.conf: an omitted key is that rule off, not inherited. An account with no row uses the global set.",
    monAcctCounter: "counter", monAcctAllCounters: "all counters",
    appStart: "Start", appStop: "Stop", appRestart: "Restart", appPid: "pid", appDrift: "params changed — restart needed",
    appUnmanaged: "not hosted here", appProcessHint: "Rows with exec= are started by the local agent; md/engine/td/strat/collector-host/app-host roles are started by the daemon. Start, stop, and restart commands are sent to the matching process.",
    monAcctNotional: "notional cap", monAcctRate: "orders / 1s", monAcctRate10: "orders / 10s",
    monAcctRatio: "cancel ratio ppm", monAcctRatioMin: "min orders", monAcctSelf: "block self-trade", monAcctSave: "Save rules", monAcctDel: "Delete rules",
    monPaneRefData: "Reference data", monTableSel: "table", readOnly: "this table is read-only",
    monRefDataHint: "These reference tables are local files; changes here take effect immediately and are written back.",
    monPaneAcctLimit: "Account limits", monAcctLimitHint: "One complete pre-trade rule set per account; an account without a row uses the global rules in ops.conf. Zero turns a rule off.",
    monAcctNone: "no per-account limits (run/risk-acct.conf)", rmsMinOrders: "min orders",
    monTrendFrom: "from", monTrendTo: "to", monPanePlaceAmt: "Place amount per minute", monPlaceAmtHint: "Notional placed per account in the last minute, tripped when it passes the ceiling.",
    monPlaceAmt1m: "1 min amount", monPlaceAmtCap: "ceiling",
    monPaneTotal: "Indicator totals", monPaneProduct: "Product totals", monPaneAccount: "Account totals",
    monPaneStrategy: "Strategy totals", monPaneProdStrat: "Product & strategy totals",
    monPaneAcctStrat: "Account & strategy totals", monPaneAcctMkt: "Account & market totals",
    monPaneDetail: "Indicator detail", monResetLayout: "Reset layout",
    monAxesHint: "Each row is one group of one dimension; the series button draws that indicator's curve for the current run.",
    monSiteOffWeek: "off week", monSiteStarting: "starting", monSiteStale: "stale", monSiteDisabled: "disabled",
    monTrendHint: "Records of one indicator in one group during the current run, to tell a spike from a drift. Export writes them to a file for later review.", monTrendPickHint: "Click the series column of a row above to draw that group's curve.",
    monTrendPath: "history file", monTrendLoad: "Read from file",
    monGroups: "Account group risk", monGroupsHint: "A group folds several funding accounts into one book and bounds gross, net and the largest single account. A breach raises one critical alarm on the upward edge.",
    monGroupName: "group", monGroupAccts: "accounts", monGroupGross: "gross", monGroupNet: "net", monGroupCap: "caps (gross/net/acct)", monGroupHeadroom: "headroom (gross/net)",
    monGroupBreach: "state", monGroupSave: "Save group", monGroupDel: "Delete group",
    monGroupMaxGross: "gross cap", monGroupMaxNet: "net cap", monGroupMaxAcct: "account cap",
    monBands: "Thresholds", monBandsHint: "One row sets the warn and critical limits for one indicator in one group. A group or indicator named default is the fallback for the dimension; 0 turns that level off.",
    monBandSave: "Save threshold", monBandDel: "Delete threshold", monConfigHint: "Saving writes the file back and takes effect at once: sites to monitor.conf, processes to apps.conf. A restart reads exactly what is shown here.", monSiteOffHours: "off hours", monSiteStarting: "starting",
    monSiteUp: "up", monSiteStale: "stale", monSiteWarn: "warn", monSiteDisabled: "disabled", monNoBucket: "no groups yet", monSitesNone: "no sites configured (run/monitor.conf)",
    monGroupsNone: "no groups configured", monBandsNone: "no thresholds configured", monNeedSeries: "pick a series first", monNoHistory: "no samples yet",
    appsSite: "site", appsPath: "path", appsConfig: "config",
    appsExec: "exec", appsArgs: "args", appsParams: "params",
    gaugeMem: "memory", gaugeDisk: "disk", gaugeFds: "fds", gaugeIoWait: "I/O wait", gaugeBeat: "heartbeat", gaugeLimit: "limit",
    evtHint: "Who asked, what they asked for, and what came back. Entries the system raised itself, such as a risk halt or a counter alarm, have no operator and show an empty column.",
    alarmConfirmHint: "Confirming clears the alarm: a confirmed entry stops showing, while alarms raised later still report normally.",
    alarmClearAll: "Confirm all", alarmConfirm: "confirm", alarmConfirmOk: "alarm confirmed", alarmCleared: "all alarms confirmed",
    evtUser: "operator", evtReq: "request",
    appsTitle: "Process inventory", appsHint: "From run/apps.conf: the processes the deployment expects, their start order and dependencies, joined with live gateway state as running / stopped / failed / missing.",
    appsOrder: "order", appsName: "name", appsRole: "role", appsDepends: "depends", appsWindow: "window", appsPy: "python",
    appsHealth: "state", appsRunning: "running", appsStopped: "stopped", appsFailed: "failed", appsMissing: "missing",
    appsUnknown: "unknown", appsDisabled: "disabled", appsBuiltin: "built-in",
    roleTitle: "role heartbeats", roleHeartbeatHint: "From the shared block: the heartbeat each role writes. A process that is alive but wedged keeps a valid pid, so only the heartbeat age shows it.",
    roleState: "state", roleAge: "beat age", roleLive: "live", roleStale: "stalled", roleUnknown: "not started", roleEmpty: "no shared block in this process",
    appsEmpty: "run/apps.conf not configured", appsOn: "yes", appsOff: "no",
    appConf: "config", appConfTitle: "process configuration", appConfHint: "The files this process actually reads; save and optionally restart to apply.", appNode: "node",
    appConfMain: "main config", appConfExtra: "adapter config", appConfSave: "Save", appConfSaveRestart: "Save & restart",
    appConfReload: "Reload", appConfRemote: "remote-host process: save is delivered to the owning host, which can restart it there",
    appConfNone: "this process has no editable config file", appConfSaved: "saved", appConfTrunc: "file is large; only the head is shown",
    appConfTooBig: "configs exceed one save; edit them on the server",
    appConfNode: "node", appConfPath: "path", appConfPick: "pick a process", appConfNoRestart: "built-in process; it restarts with the console",
    trendHint: "Risk trend: orders, cancels, and the cancel ratio per reporting beat, to tell a spike from a slow drift.",
    trendPlace: "orders", trendCancel: "cancels", trendRatio: "cancel ratio",
    healthOk: "ok", healthWarn: "warn", healthCrit: "critical", opsLog: "Operation log",
    tabStrategies: "Strategies", tabResearch: "Research", tabBacktest: "Backtest", sysTitle: "system overview",
    stratTitle: "strategies", stratAdd: "add strategy", stratId: "id", stratState: "state",
    window: "window", sign: "sign", threshold: "threshold ppm", instrument: "instrument", factor: "factor",
    position: "position", signals: "signals", orders: "orders", rejects: "rejects", note: "note", cooldown: "cooldown ms",
    kindReturn: "return", kindMomentum: "momentum", kindVolatility: "volatility", kindZScore: "z-score",
    kindEma: "ema", kindRsi: "rsi", kindOfi: "ofi", kindImbalance: "imbalance", kindPair: "pair spread",
    kindAutocorr: "autocorr", kindRangePos: "range pos", kindIlliquidity: "illiquidity", kindFlowPressure: "flow pressure",
    instrumentB: "leg B id", ratioPpm: "B/A ratio ppm", pairTitle: "pair spread", pairLegs: "legs",
    pairZ: "z ppm", pairSpread: "spread", pairPos: "leg positions", pairRounds: "rounds",
    pairWinLoss: "win/loss", pairPnl: "realized", pairStops: "timeout/stop",
    stratPerfTitle: "Strategy performance", spMetric: "metric", spMetricPnl: "P&L", spMetricPos: "position",
    spMetricFactor: "factor", spMetricOrders: "orders", spMetricFills: "filled qty", spMetricRejects: "rejects",
    spHint: "Strategies from this system and connected systems in one view; P&L is converted to CNY with contract multipliers; up to 512 recent records.",
    spCompare: "All strategies", spDetail: "Selected strategy", spOrigin: "Run mode", spOriginInline: "local",
    spOriginSeat: "separate process", spPnl: "P&L (CNY)", spFills: "filled", spTrend: "trend",
    spRealized: "realized", spUnrealized: "unrealized", spFillQty: "filled qty", spNoSeries: "waiting for data…",
    spNoStrat: "No strategies in this mode",
    spMode: "Scale", spModeRaw: "raw", spModeNorm: "normalized",
    spReturn: "return", spAllHidden: "all strategies hidden", spHidden: "show/hide in comparison chart",
    stIdle: "idle", stQueued: "queued", stDone: "done", stStopped: "stopped",
    researchTitle: "research result", researchRun: "Run research", researchApply: "Apply to research.conf",
    researchUse: "Backtest this result", sameFills: "same-path fills",
    rsKindsHint: "The research grid covers 12 factor kinds: return, momentum, volatility, z-score, EMA, RSI, OFI, imbalance, autocorr, range position, illiquidity, and flow pressure.",
    sameHint: "The chosen factor is replayed with the same strategy logic as the strategy process, and same-path fills are recorded.",
    jobHistoryTitle: "Recent jobs", jobId: "ID", jobKind: "Kind", jobState: "State", jobParams: "Params",
    jobResult: "Result", jobHash: "Param hash", btYears: "Yearly returns", btMonths: "Monthly returns",
    btPeriod: "Period", btReturn: "Return", btDrawdowns: "Drawdown episodes", btPeak: "Peak",
    btTrough: "Trough", btRecover: "Recover", btDepth: "Depth", btLength: "Length",
    btToTrough: "To trough", btRecovery: "Recovery", btUnrecovered: "unrecovered",
    btModePortfolio: "realizable portfolio", btExecMode: "exec mode", btExecTouch: "same-bar touch",
    btExecNext: "next-bar touch", btExecTwap: "TWAP", btExecVwap: "VWAP", btExecBars: "exec bars",
    btRebalanceBars: "rebalance bars", btBuckets: "staggered buckets", btRebThresh: "rebalance threshold ppm",
    btMaxSpread: "max spread ppm", btMinTopQty: "min top qty", btSlippage: "slippage ppm",
    btAllowShort: "allow short", btSkipLocked: "skip locked book",
    btPortHint: "Realizable portfolio mode works on target weights with tradability filters, a minimum rebalance threshold, staggered buckets, and same-bar/next-bar/TWAP/VWAP execution.",
    btExcess: "excess return", btInfoRatio: "information ratio", btRebalances: "rebalances",
    btBlocked: "blocked", btThresholdSkips: "threshold skips", dqCatalogTitle: "Data catalog & lineage",
    dqCatalogDir: "Data directory", dqCatalogAge: "Fresh max age s", dqCatalogRefresh: "Scan directory",
    dqPathCol: "File", dqKindCol: "Kind", dqBytes: "Bytes", dqAgeSec: "Age s", dqFresh: "Fresh",
    dqSchema: "Schema", dqColumns: "Columns / schema", dqFreshOk: "fresh", dqFreshStale: "stale",
    dqSchemaOk: "ok", dqSchemaBad: "bad", dqCatalogEmpty: "no data files",
    btSameHint: "Backtests and separate strategy processes share one strategy logic: quotes fill immediately and tick data fills through the order-book queue.",
    tape: "tape path", tapeHint: "Leave tape empty to use the daemon's current tape; CSV, block .plt, and MBO .mbo are accepted.", horizon: "horizon",
    samples: "samples", ic: "IC", rankIC: "rankIC", hit: "hit", rsTurnover: "turnover", icir: "ICIR",
    rsOos: "OOS n/rankIC/score",
    score: "score", backtestRun: "Run backtest", feePpm: "fee ppm", cash: "cash",
    btReturn: "return", btAnnual: "annualized", btSharpe: "Sharpe", btMaxDd: "max drawdown",
    btSortino: "Sortino", btCalmar: "Calmar", btBenchmark: "buy & hold",
    btWin: "win rate", btNetPnl: "net PnL", btTrades: "trades", btEquity: "equity curve", btDd: "drawdown ppm",
    btMode: "strategy", btModeFactor: "factor", btModeMaker: "passive maker", btReprice: "reprices",
    btCancel: "cancels", btAhead: "max queue", btMakerCooldown: "maker cooldown µs (0=off)",
    tabData: "Data", dtLoad: "Load tape", dtVersion: "version", dtSince: "since us", dtUntil: "until us",
    mdSrc: ".plmd dir / file", mdOut: "output dir / CSV", mdExport: "Export CSV",
    mdHint: "Splits the raw tape per instrument into a quote CSV plus .prints.csv trades.",
    dtLimit: "page size", dtPrev: "prev", dtNext: "next", dtLatest: "latest",
    dtKind: "kind", dtVersions: "versions", dtRows: "rows", dtBlocks: "blocks", dtBytes: "bytes",
    dtFirst: "first ts", dtLastTs: "last ts", dtSymbol: "symbol", dtDescribe: "column stats", dtCol: "column",
    dtMin: "min", dtMax: "max", dtMean: "mean", dtLastVal: "last", dtBid: "bid", dtAsk: "ask",
    dtLast: "last", dtBidQty: "bid_qty", dtAskQty: "ask_qty", dtNeedBlock: "not a block tape", dtNoPath: "enter a tape path",
    dtEvent: "event", dtInst: "instrument", dtSide: "side/act",
    ledgerTitle: "Counter ledger", ledgerAssets: "assets", ledgerPositions: "positions", ledgerAt: "updated",
    tier: "tier", available: "available", margin: "margin", frozen: "frozen", creditAmount: "credit",
    total: "total", sellable: "sellable", lastPx: "last", dirLong: "long", dirShort: "short",
    noneLedger: "no counter ledger",
    watchlist: "Watchlist", changePpm: "Chg", wlHint: "Click a row to switch the chart and ticket; headers sort.",
    quoteBoard: "Quote board", quoteLookup: "Quote lookup",
    quoteLookupHint: "Type a code or name, then pick one instrument to fetch its quote.",
    quoteNeedPick: "Search and pick one instrument first", confirmSend: "Confirm", progress: "progress",
    ordHint: "Buys green, sells red; progress is filled / ordered.", bid1: "Bid 1", ask1: "Ask 1",
    wlFilter: "Filter code / id",
    helpTitle: "Shortcuts", helpTabs: "Switch tabs in order", helpLastTab: "Switch to the last tab",
    helpSide: "Select buy / sell on the trade tab", helpFocus: "Focus the instrument search",
    helpRefresh: "Refresh the current tab now", helpToggle: "Toggle this help", helpClose: "Close help",
    helpNote: "Single-key shortcuts are skipped while typing; chords always work.",
    posClose: "Close", posReverse: "Reverse", allFlat: "Flat all", noQuote: "no quote", posSellable: "sellable",
    sellableHint: "Sellable is the quantity carried from the previous session: an A-share or ETF bought today cannot be sold until tomorrow (T+1), while HK stocks and futures round-trip the same day.",
    openPx: "open", highPx: "high", lowPx: "low", tickCount: "ticks", tickSuffix: " ticks",
    prevClose: "prev close", quoteLag: "lag", quoteStale: "quote is more than 3s old", nearLimit: "price is near the daily limit",
    pxAboveUpper: "price is above the upper limit", pxBelowLower: "price is below the lower limit",
    cancelOne: "Cancel", tradePos: "Trade positions", clickBookHint: "Click a book price to fill the ticket and take the opposite side.",
    confirmOrderSnap: "Confirm order",
    borrowTitle: "Borrow inventory by name", borrowHint: "Per-account, per-name short inventory. Used as a local book and pre-order hint when the counter has no borrow API.",
    borrowQty: "Borrowable", borrowSet: "Set borrow", borrowClear: "Clear",
    sessionDay: "Day", sessionNight: "Night", sessionClosed: "Closed",
    phPreOpen: "queued", phAuction: "opening auction", phAuctionNoCancel: "auction, no cancel", phAuctionMatch: "auction matching", phContinuous: "continuous",
    phBreak: "lunch break", phCloseAuction: "closing auction", phAfterHours: "after hours", phClosed: "closed",
    phUntil: "until", phNext: "opens", phNoMore: "no session left today", sessionNoGate: "no session gate",
    sessHint: "Trading hours come from the exchange calendar on the server: call auctions, continuous trading, the lunch break, the closing auction and HK half days are reported separately.",
    sessNoOrder: "the venue is not taking orders now", sessNeedPx: "call auctions and after hours accept only limit orders",
    acctCash: "Account cash", acctGws: "Gateways", acctTd: "Trade link",
    estNotional: "Est. notional", estMargin: "Margin", posTotal: "Total",
    revConfirm: "Reverse the position? Close then open the same quantity.",
    flatConfirm: "Flatten the whole position on this instrument?",
    tabFuture: "Futures", tabStock: "Stocks", tabHk: "HK/HK Connect", tabOption: "Options", classAll: "All",
    trend: "Trend", depthChart: "Depth", equityCurve: "Equity curve", spreadLabel: "Spread",
    tabEtf: "ETF", tabBond: "Bonds", tabUs: "US", tabAlgo: "Algos", tabPortfolio: "Portfolio", tabCredit: "Credit",
    productHint: "Same ticket and risk gate, filtered by product class.", openChart: "Open chart",
    classQuotes: "Class quotes", posAvail: "sellable", instrumentInfo: "Instrument", quoteDetail: "Book",
    productEmpty: "No instrument in this class", creditTitle: "Margin / credit", creditQuota: "Credit limits",
    creditTicket: "Credit order", creditManual: "Limits come from the broker adapter or manual Risk-page entries for display and front-end hints only; the counter is authoritative.",
    creditHint: "Margin buy, buy-to-cover, and subscribe are buys; the rest are sells. Local credit terms only drive display and front-end quota hints; the counter checks eligibility, quota, and coverage, and the CTP/XTP adapters currently accept only ordinary trades.",
    creditRiskHint: "Manual entries are written to credit.conf for display and pre-order quota hints in the credit product class only; the local RMS does not enforce finance/short quota or coverage, and actual eligibility and quota are checked by the counter.",
    biz: "business", bizMarginBuy: "margin buy", bizShortSell: "short sell", bizCover: "buy to cover",
    bizRepay: "sell to repay", bizSubscribe: "subscribe", bizRedeem: "redeem",
    creditAsset: "assets", creditDebt: "debt", creditRatio: "coverage", creditFinance: "finance",
    creditShort: "short", creditLongShort: "long / short", noCredit: "no credit account",
    creditNoFacility: "This account has no credit terms, or the instrument is outside the eligible list; margin buy, short sell, buy-to-cover, and sell-to-repay should not be sent here.",
    creditQuotaShort: "not enough short quota",
    creditSrc0: "not linked", creditSrc1: "counter", creditSrc2: "manual", refresh: "refresh",
    tickSize: "tick", multiplier: "multiplier", shortFlag: "short",
    category: "class", gateway: "gateway", creditSrc: "source", contracts: "contracts",
    optExecTitle: "Option exercise", optExercise: "Exercise", optAbandon: "Abandon",
    optExecLog: "Exercise / abandon log", optAction: "Action", optDetail: "Message", time: "Time",
    optUnderlying: "Underlying", optStrike: "Strike", optExpiry: "Expiry", optType: "Option type",
    optTypeCall: "Call", optTypePut: "Put", optLongQty: "Long position",
    optConfirmExec: "Confirm exercise?", optConfirmAband: "Confirm abandon?",
    optActionExec: "Exercise", optActionAband: "Abandon",
    optStateSubmitted: "Submitted", optStateWorking: "Accepted", optStateDone: "Done", optStateRejected: "Rejected",
    optOnlyOption: "Selected instrument is not an option"
  }
};
Object.assign(I18N.zh, {
  tabFollow: "跟随",
  dqQuality: "数据质量检查", dqPath: "行情 CSV 路径", dqJump: "跳变阈值 ppm", dqSpread: "价差阈值 ppm",
  dqZero: "零量检查", dqCheck: "检查", dqClean: "清洗导出", dqMinbar: "分钟线与滚动统计",
  dqTickPath: "逐笔 CSV 路径", dqPrevClose: "昨收", dqUp: "涨停", dqDown: "跌停",
  dqStartMin: "起始分钟", dqEndMin: "结束分钟", dqBuild: "生成分钟线",
  dqKind: "类型", dqSession: "会场时段", dqComplete: "完整度",
  dqScore: "日频质量分与多源融合", dqSrcPath: "源日频 CSV", dqRefPath: "参照日频 CSV",
  dqFusePaths: "多源路径", dqThresh: "阈值 ppm", dqScoreRun: "打分", dqFuseRun: "融合",
  dqChecks: "数据文件新鲜度检查", dqChecksPath: "检查配置路径", dqRunChecks: "运行检查",
  dqName: "名称", dqFile: "文件", dqOk: "结果", dqAge: "文件年龄", dqRows: "行数", dqWhy: "原因",
  minute: "分钟", volume: "成交量", dqFilled: "补全方式", tradable: "可买/卖",
  dqFillReal: "真实", dqFillHead: "补头", dqFillTail: "补尾", dqFillSusp: "停牌", dqFillInterior: "补空洞",
  ctTitle: "清算任务", ctMode: "模式", ctDaily: "日终", ctReal: "实时订阅", ctSteps: "步骤",
  ctFrom: "开始日期", ctTo: "结束日期", ctSymbols: "合约过滤", ctStatement: "明细对账单",
  ctStart: "启动任务", ctRefresh: "刷新任务", ctState: "状态", ctBreaks: "差异",
  ctRun: "执行", ctCancel: "取消",
  ftTitle: "清算终表", ftWarning: "预警净值 ppm", ftStop: "止损净值 ppm", ftInitial: "初始净值 ppm",
  ftLoad: "加载终表", ftExport: "导出 CSV", ftDate: "日期", ftUnitNav: "单位净值", ftCumNav: "累计净值",
  ftNavChange: "净值变化", ftYtd: "年初至今", ftPnlSettle: "当日盈亏结算", ftPnlClose: "当日盈亏平仓",
  ftCumPnl: "累计盈亏", ftScale: "产品规模", ftDd: "回撤", ftMaxDd: "历史最大回撤",
  ftWarnGap: "距预警线", ftStopGap: "距止损线",
  sdTitle: "券商明细对账 / 托管估值", sdPath: "明细对账单", sdCustody: "托管估值表",
  sdFeeTol: "费用容差(分)", sdAmtTol: "金额容差(分)", sdRun: "解析并对账",
  etfTitle: "ETF 申赎展开", etfPath: "申赎清单", etfSide: "方向", etfUnits: "份额",
  etfApply: "入账现金", etfRun: "展开",
  feeTitle: "账户日费用拆分", feeTotal: "账户日总费用(分)", feeRun: "拆分",
  flTitle: "策略跟随", flConf: "配置文件", flBack: "回测净值 CSV", flLive: "实盘净值 CSV",
  flOut: "导出路径", flLoad: "加载", flEval: "评估", flExport: "导出 CSV",
  flMark: "估值价", flNmin: "分钟数", flBars: "分钟线 CSV", flSource: "来源", flScale: "规模",
  flTrades: "交易记录明细", flPreQty: "昨仓", flAvgBuy: "买入均价", flAvgSell: "卖出均价",
  flHolding: "持有盈亏", flBuyPnl: "买入盈亏", flSellPnl: "卖出盈亏", flCost: "成本",
  flFloat: "浮动盈亏", flLocal: "本币盈亏", flRate: "收益率 ppm", flReport: "模型/实盘净值报告",
  flMonths: "月度收益", flMonth: "月份", flBackRet: "回测收益", flLiveRet: "实盘收益", flDiff: "差异",
  flDaily: "每日净值与回撤", flBackDay: "回测日净值", flBackSum: "回测累计", flLiveDay: "实盘日净值",
  flLiveSum: "实盘累计", flDiffDay: "日差", flDiffSum: "累计差", flMonthNav: "月内净值",
  flPosName: "合约", flPosQty: "持仓", flMult: "乘数",
  evtEmpty: "暂无操作日志"
});
Object.assign(I18N.en, {
  tabFollow: "Following",
  dqQuality: "Data quality", dqPath: "Quote CSV path", dqJump: "Jump threshold ppm",
  dqSpread: "Spread threshold ppm",   dqZero: "Zero-volume check", dqCheck: "Check", dqClean: "Clean & export",
  dqMinbar: "Minute bars and rolling stats", dqTickPath: "Tick CSV path", dqPrevClose: "Prev close",
  dqUp: "Limit up", dqDown: "Limit down", dqStartMin: "Start minute", dqEndMin: "End minute",
  dqBuild: "Build bars", dqKind: "Kind", dqSession: "Session window", dqComplete: "Completeness",
  dqScore: "Daily score and multi-source fuse", dqSrcPath: "Source daily CSV", dqRefPath: "Reference daily CSV",
  dqFusePaths: "Source paths", dqThresh: "Threshold ppm", dqScoreRun: "Score", dqFuseRun: "Fuse",
  dqChecks: "Data file freshness checks", dqChecksPath: "Check config path",
  dqRunChecks: "Run checks", dqName: "Name", dqFile: "File", dqOk: "Result", dqAge: "File age",
  dqRows: "Rows", dqWhy: "Reasons", minute: "Minute", volume: "Volume", dqFilled: "Fill", tradable: "Buy/Sell",
  dqFillReal: "real", dqFillHead: "head fill", dqFillTail: "tail fill", dqFillSusp: "suspended", dqFillInterior: "interior fill",
  ctTitle: "Clearing tasks", ctMode: "Mode", ctDaily: "Daily", ctReal: "Real-time", ctSteps: "Steps",
  ctFrom: "From date", ctTo: "To date", ctSymbols: "Symbol filter", ctStatement: "Detail statement",
  ctStart: "Start task", ctRefresh: "Refresh tasks", ctState: "State", ctBreaks: "Breaks",
  ctRun: "Run", ctCancel: "Cancel",
  ftTitle: "Final clearing table", ftWarning: "Warning NAV ppm", ftStop: "Stop NAV ppm",
  ftInitial: "Initial NAV ppm", ftLoad: "Load table", ftExport: "Export CSV", ftDate: "Date",
  ftUnitNav: "Unit NAV", ftCumNav: "Cum NAV", ftNavChange: "NAV change", ftYtd: "YTD",
  ftPnlSettle: "Day PnL (settle)", ftPnlClose: "Day PnL (close)", ftCumPnl: "Cum PnL",
  ftScale: "Scale", ftDd: "Drawdown", ftMaxDd: "Max drawdown", ftWarnGap: "To warning",
  ftStopGap: "To stop",
  sdTitle: "Broker detail / custody reconciliation", sdPath: "Settlement detail", sdCustody: "Custody valuation",
  sdFeeTol: "Fee tolerance (cents)", sdAmtTol: "Amount tolerance (cents)", sdRun: "Parse & reconcile",
  etfTitle: "ETF create / redeem expansion", etfPath: "Basket file", etfSide: "Side", etfUnits: "Units",
  etfApply: "Book cash", etfRun: "Expand",
  feeTitle: "Account-day fee split", feeTotal: "Account-day fee total (cents)", feeRun: "Split",
  flTitle: "Strategy following", flConf: "Config file", flBack: "Model NAV CSV", flLive: "Live NAV CSV",
  flOut: "Export path", flLoad: "Load", flEval: "Evaluate", flExport: "Export CSV",
  flMark: "Mark", flNmin: "Minutes", flBars: "Minute-bar CSV", flSource: "Source", flScale: "Scale",
  flTrades: "Trade-record detail", flPreQty: "Prev qty", flAvgBuy: "Avg buy", flAvgSell: "Avg sell",
  flHolding: "Holding PnL", flBuyPnl: "Buy PnL", flSellPnl: "Sell PnL", flCost: "Cost",
  flFloat: "Floating PnL", flLocal: "Local PnL", flRate: "Rate ppm", flReport: "Model / live NAV report",
  flMonths: "Monthly returns", flMonth: "Month", flBackRet: "Model return", flLiveRet: "Live return",
  flDiff: "Diff", flDaily: "Daily NAV and drawdown", flBackDay: "Model day", flBackSum: "Model cum",
  flLiveDay: "Live day", flLiveSum: "Live cum", flDiffDay: "Day diff", flDiffSum: "Cum diff",
  flMonthNav: "Month NAV", flPosName: "Instrument", flPosQty: "Position", flMult: "Mult",
  evtEmpty: "No operator events yet"
});
let lang = localStorage.getItem("pitlane_lang") || "zh";
const t = (k) => (I18N[lang] && I18N[lang][k]) || I18N.zh[k] || k;

const STATE = ["init", "running", "paused", "halted", "stopping"];
const PHASE = ["", "staged", "working", "partial", "pending", "filled", "cancelled", "rejected"];
const ACTION = { pause: "pause", resume: "resume", halt: "halt", resume_risk: "resumeRisk",
                 cancel_all: "cancelAll", reload: "reload", stop: "stop" };
// Held only for this page; the HttpOnly cookie carries the session across reloads.
let token = "";
let me = null;
let tab = "systems";
let fedSystems = [];
let fedLocal = { env: "live" };
let activeSystem = EMBED_SYS || sessionStorage.getItem("pitlane_system") || "local";
let lastFedAt = 0;

function apiBase(path) {
  if (activeSystem && activeSystem !== "local" && path.startsWith("/api/") &&
      !path.startsWith("/api/login") && !path.startsWith("/api/logout") && !path.startsWith("/api/me") &&
      !path.startsWith("/api/federation/") && !path.startsWith("/api/remote/")) {
    return "/api/remote/" + encodeURIComponent(activeSystem) + path;
  }
  return path;
}

async function fedLocalFetch(path, opt) {
  const o = Object.assign({ cache: "no-store" }, opt || {});
  o.headers = Object.assign({}, o.headers);
  if (token) o.headers["Authorization"] = "Bearer " + token;
  if (o.body) o.headers["Content-Type"] = "application/json";
  return fetch(path, o);
}
/* ---------- unified multi-system layer ----------
   one page for the whole desk: every endpoint is either merged across all
   federated systems or routed to the system that owns the account/product/
   counter on the request. Entity ids are remapped to globally unique synthetic
   ids so one form / one blotter can span systems without name clashes. */
const UNIFIED = EMBED && QS.get("unified") === "1";
const UNI = {
  sys: [], inst: [], instMeta: {}, instByKey: {}, acct: [], acctMeta: {},
  acctByKey: {}, acctByNum: {}, acctIdUsed: {}, gid: 0, dataSys: "local",
  cond: {}, chase: {}, algo: {}, strat: {}, condMap: {}, chaseMap: {}, algoMap: {},
  stratMap: {}, alarmMap: {}, pkgMap: {}, gwSys: {}, appSys: {}, acctName: {}, cluster: {}
};
let CLUSTER_INFO = { clustered: 0, nodes: 1, node: 0 };
function clusterOf(sysId) {
  return (UNI.cluster && UNI.cluster[sysId]) || CLUSTER_INFO || { clustered: 0, nodes: 1, node: 0 };
}
function uniLocal(sys) { return !sys || sys === "local"; }
function uniBase(sys) { return uniLocal(sys) ? "" : "/api/remote/" + encodeURIComponent(sys); }
function uniNext() { return ++UNI.gid; }
function uniSysName(sys) {
  const s = UNI.sys.find((x) => x.id === sys);
  return s ? (s.name || s.id) : (sys || "local");
}
function uniHasMulti() { return UNI.sys.length > 1; }
function uniRaw(sys, path, opt) {
  const o = Object.assign({ cache: "no-store" }, opt || {});
  o.headers = Object.assign({}, o.headers);
  if (token) o.headers["Authorization"] = "Bearer " + token;
  if (o.body && !o.headers["Content-Type"]) o.headers["Content-Type"] = "application/json";
  return fetch(uniBase(sys) + path, o);
}
async function uniJson(sys, path, opt) {
  try {
    const r = await uniRaw(sys, path, opt);
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    return { status: r.status, ok: r.ok, j };
  } catch (e) {
    return { status: 0, ok: false, j: { code: 1, msg: String(e) } };
  }
}
function uniResp(status, obj) {
  const text = JSON.stringify(obj === undefined ? {} : obj);
  return { ok: status >= 200 && status < 300, status, json: async () => JSON.parse(text),
           text: async () => text };
}
function uniSysList() {
  return UNI.sys.length ? UNI.sys : [{ id: "local", name: t("sysFedLocal"), local: true }];
}
async function uniLoadSystems() {
  try {
    const r = await fedLocalFetch("/api/federation/systems");
    if (r.ok) {
      const j = await r.json();
      fedSystems = Array.isArray(j.systems) ? j.systems : [];
      fedLocal = j.local || fedLocal;
    }
  } catch (e) { fedSystems = []; }
  const mode = (me && me.mode) || fedLocal.env || "test";
  fedSystems = fedSystems.filter((x) => !x.env || x.env === mode);
  UNI.sys = [{ id: "local", name: (fedLocal && fedLocal.name) || t("sysFedLocal"), env: fedLocal.env || mode, local: true }]
    .concat(fedSystems.map((x) => ({ id: x.id, name: x.name || x.id, env: x.env || "live", url: x.url })));
}
async function uniLoadClusterInfo() {
  const list = uniSysList();
  await Promise.all(list.map(async (s) => {
    const r = await uniJson(s.id, "/api/cluster");
    if (r.ok && r.j && r.j.code === 0) UNI.cluster[s.id] = r.j;
  }));
  fillClusterSelects();
}
async function loadClusterInfo() {
  if (UNIFIED) { await uniLoadClusterInfo(); return; }
  try {
    const r = await api("/api/cluster");
    if (r.ok) CLUSTER_INFO = await r.json();
  } catch (e) { /* older backend */ }
  fillClusterSelects();
}
function uniInstFor(sys, native, code) {
  const key = sys + "|" + native;
  if (UNI.instByKey[key]) return UNI.instByKey[key];
  const uid = uniNext();
  UNI.instByKey[key] = uid;
  UNI.instMeta[uid] = { sys, native: Number(native), code: code || ("#" + native) };
  UNI.inst.push({ name: uid, code: code || ("#" + native), class: "other", ccy: "CNY",
    tick: 1, mult: 1, margin_ppm: 0, fee_ppm: 0, tif: 39, _sys: sys, _sysName: uniSysName(sys) });
  return uid;
}
function uniInstUid(sys, native, code) {
  const key = sys + "|" + native;
  if (UNI.instByKey[key]) return UNI.instByKey[key];
  return uniInstFor(sys, native, code);
}
function uniInstTarget(uid) {
  const m = UNI.instMeta[Number(uid)];
  return m || null;
}
function uniAcctFor(sys, nativeNum, id, name) {
  const key = sys + "|" + nativeNum;
  if (UNI.acctByKey[key]) return UNI.acctByKey[key];
  const uid = uniNext();
  let gid = id || ("acct" + nativeNum);
  if (UNI.acctIdUsed[gid]) gid = sys + ":" + gid;
  UNI.acctIdUsed[gid] = true;
  UNI.acctByKey[key] = uid;
  UNI.acctByNum[uid] = { sys, nativeNum: Number(nativeNum), nativeId: id || String(nativeNum), uid, gid };
  UNI.acctMeta[uid] = UNI.acctByNum[uid];
  UNI.acct.push({ num: uid, id: gid, name: name || id || ("#" + nativeNum), class: "astock", ccy: "CNY",
    cash: 0, env: "live", gateways: [], td_running: 0, _sys: sys, _sysName: uniSysName(sys),
    _nativeNum: Number(nativeNum), _nativeId: id || String(nativeNum) });
  return uid;
}
function uniAcctByToken(tok) {
  if (tok === undefined || tok === null || tok === "") return null;
  for (const a of UNI.acct) if (a.id === String(tok)) return UNI.acctMeta[a.num] || null;
  const n = Number(tok);
  if (n > 0 && UNI.acctByNum[n]) return UNI.acctByNum[n];
  for (const a of UNI.acct) if (String(a._nativeId) === String(tok)) return UNI.acctMeta[a.num] || null;
  return null;
}
async function uniLoadCatalog() {
  UNI.inst = []; UNI.instMeta = {}; UNI.instByKey = {};
  UNI.acct = []; UNI.acctMeta = {}; UNI.acctByKey = {}; UNI.acctByNum = {}; UNI.acctIdUsed = {};
  const list = uniSysList();
  const data = await Promise.all(list.map(async (s) => {
    const [ri, ra] = await Promise.all([uniJson(s.id, "/api/instruments"), uniJson(s.id, "/api/accounts")]);
    return { s, insts: (ri.j && ri.j.instruments) || [], accts: (ra.j && ra.j.accounts) || [] };
  }));
  for (const d of data) {
    for (const it of d.insts) {
      const uid = uniNext();
      UNI.instByKey[d.s.id + "|" + it.name] = uid;
      UNI.instMeta[uid] = { sys: d.s.id, native: Number(it.name), code: it.code || ("#" + it.name) };
      UNI.inst.push(Object.assign({}, it, { name: uid, _sys: d.s.id, _sysName: d.s.name || d.s.id,
        _native: Number(it.name) }));
    }
    for (const a of d.accts) {
      const uid = uniAcctFor(d.s.id, a.num, a.id, a.name);
      const row = UNI.acct.find((x) => x.num === uid);
      if (row) Object.assign(row, a, { num: uid, id: UNI.acctByNum[uid].gid, _sys: d.s.id,
        _sysName: d.s.name || d.s.id, _nativeNum: Number(a.num), _nativeId: a.id });
    }
  }
  // Account tokens may be unique but numeric ids collide across systems; both maps are filled.
  UNI.fedLocal = fedLocal;
  return { instruments: UNI.inst, accounts: UNI.acct };
}
function uniTag(sys) {
  if (!uniHasMulti() || !sys) return "";
  return ' <span class="hint sys-tag">[' + esc(uniSysName(sys)) + ']</span>';
}
function codeOf(name) {
  const i = instrMap[String(name)];
  return i && i.code ? i.code : String(name);
}
function uniDataSys() {
  return UNI.dataSys || "local";
}
function uniSetDataSys(sys) {
  UNI.dataSys = sys || "local";
}
function uniAccountIdBody(body) {
  const a = uniAcctByToken(body.acct);
  if (!a) return null;
  return a;
}

/* ---- merged GET handlers ---- */
async function uniGet(path) {
  const q = path.indexOf("?");
  const p0 = q >= 0 ? path.slice(0, q) : path;
  const query = new URLSearchParams(q >= 0 ? path.slice(q + 1) : "");
  const list = uniSysList();
  const all = async (sub) => {
    const arr = await Promise.all(list.map(async (s) => {
      const r = await uniJson(s.id, sub);
      return { sys: s.id, status: r.status, ok: r.ok, j: r.j || {} };
    }));
    return arr;
  };
  const localOnly = async () => {
    const r = await uniJson("local", path);
    return uniResp(r.status, r.j);
  };
  if (p0 === "/api/me" || p0 === "/api/login" || p0 === "/api/logout" || p0.startsWith("/api/federation/") ||
      p0.startsWith("/api/remote/") || p0 === "/api/users") return localOnly();
  if (p0 === "/api/instruments") return uniResp(200, { instruments: UNI.inst });
  if (p0 === "/api/accounts") return uniResp(200, { accounts: UNI.acct });
  if (p0 === "/api/symbols") return uniResp(200, { symbols: UNI.inst.map((i) => ({ name: i.name, code: i.code })) });
  if (p0 === "/api/quotes") {
    const nm = Number(query.get("name") || 0);
    if (nm > 0) {
      const tgt = uniInstTarget(nm);
      if (tgt) {
        query.set("name", String(tgt.native));
        const r = await uniJson(tgt.sys, "/api/quotes?" + query.toString());
        const rows = ((r.j && r.j.quotes) || []).map((x) =>
          Object.assign({}, x, { name: nm, _sys: tgt.sys, _sysName: uniSysName(tgt.sys) }));
        return uniResp(r.status, { quotes: rows });
      }
    }
    const res = await all(nm > 0 ? "/api/quotes?name=" + nm : "/api/quotes");
    let rows = [];
    for (const r of res) {
      for (const x of (r.j.quotes || [])) {
        const id = uniInstUid(r.sys, x.name, x.code);
        rows.push(Object.assign({}, x, { name: id, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { quotes: rows });
  }
  if (p0 === "/api/system") {
    const res = await all("/api/system");
    const okRows = res.filter((r) => r.ok && r.j && r.j.code === 0);
    if (!okRows.length) return localOnly();
    const base = okRows[0].j;
    const out = Object.assign({}, base);
    const gw = { total: 0, running: 0, failed: 0 };
    const st = { total: 0, running: 0 };
    const alarm = { critical: 0, warn: 0 };
    let anyHalted = false, anyDown = false, allMd = true, allTd = true;
    let quotes = 0, equity = 0, drawdown = 0, uptime = 0;
    let research = null, backtest = null;
    for (const r of okRows) {
      const j = r.j;
      gw.total += Number((j.gateways || {}).total) || 0;
      gw.running += Number((j.gateways || {}).running) || 0;
      gw.failed += Number((j.gateways || {}).failed) || 0;
      st.total += Number((j.strategies || {}).total) || 0;
      st.running += Number((j.strategies || {}).running) || 0;
      alarm.critical += Number((j.alarms || {}).critical) || 0;
      alarm.warn += Number((j.alarms || {}).warn) || 0;
      if (Number(j.halted)) anyHalted = true;
      if (Number(j.state) !== 1) { if (Number(j.state) === 3) anyHalted = true; else anyDown = true; }
      if (!Number(j.md_up)) allMd = false;
      if (!Number(j.td_up)) allTd = false;
      quotes += Number(j.quotes) || 0;
      equity += Number(j.equity) || 0;
      drawdown += Number(j.drawdown) || 0;
      uptime = Math.max(uptime, Number(j.uptime_us) || 0);
      const rs = j.research || {};
      if (["queued", "running"].includes(String(rs.state))) research = rs;
      const bt = j.backtest || {};
      if (["queued", "running"].includes(String(bt.state))) backtest = bt;
    }
    out.state = anyHalted ? 3 : anyDown ? 2 : 1;
    out.halted = anyHalted ? 1 : 0;
    out.md_up = allMd ? 1 : 0;
    out.td_up = allTd ? 1 : 0;
    out.quotes = quotes;
    out.equity = equity;
    out.drawdown = drawdown;
    out.uptime_us = uptime;
    out.gateways = gw;
    out.strategies = st;
    out.alarms = alarm;
    out.research = research || base.research;
    out.backtest = backtest || base.backtest;
    return uniResp(200, out);
  }
  if (p0 === "/api/status") {
    const res = await all("/api/status");
    const okRows = res.filter((r) => r.ok);
    if (!okRows.length) return uniResp(res[0] ? res[0].status : 503, res[0] ? res[0].j : {});
    const base = okRows[0].j;
    const out = Object.assign({}, base);
    out.orders = [];
    out.pos = [];
    const c = Object.assign({}, base.counters || {});
    for (const k of Object.keys(c)) c[k] = 0;
    let anyHalted = false, anyDown = false, allMd = true, allTd = true;
    let equity = 0, realized = 0, unrealized = 0, turnover = 0, fees = 0, netQty = 0, peak = 0, dd = 0;
    for (const r of okRows) {
      const j = r.j;
      for (const k of Object.keys(c)) c[k] += Number((j.counters || {})[k]) || 0;
      if (Number(j.halted)) anyHalted = true;
      if (Number(j.state) !== 1) { if (Number(j.state) === 3) anyHalted = true; else anyDown = true; }
      if (!Number(j.md_up)) allMd = false;
      if (!Number(j.td_up)) allTd = false;
      const rk = j.risk || {};
      equity += Number(rk.equity) || 0; realized += Number(rk.realized) || 0;
      unrealized += Number(rk.unrealized) || 0; turnover += Number(rk.turnover) || 0;
      fees += Number(rk.fees) || 0; netQty += Number(rk.net_qty) || 0;
      peak += Number(rk.peak) || 0; dd += Number(rk.drawdown) || 0;
      for (const o of (j.orders || [])) {
        const nm = uniInstUid(r.sys, o.name, o.code || "");
        const a = uniAcctFor(r.sys, o.acct);
        out.orders.push(Object.assign({}, o, { name: nm, acct: a, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
      for (const p of (j.pos || [])) {
        const nm = uniInstUid(r.sys, p.name, p.code || "");
        const a = uniAcctFor(r.sys, p.acct);
        out.pos.push(Object.assign({}, p, { name: nm, acct: a, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    out.counters = c;
    out.halted = anyHalted ? 1 : 0;
    out.state = anyHalted ? 3 : anyDown ? 2 : 1;
    out.md_up = allMd ? 1 : 0;
    out.td_up = allTd ? 1 : 0;
    out.risk = Object.assign({}, base.risk || {}, { equity, realized, unrealized, turnover, fees,
      net_qty: netQty, peak, drawdown: dd });
    out.orders.sort((a, b) => (Number(a.ts) || 0) - (Number(b.ts) || 0));
    (out.orders || []).forEach((o) => {
      if (o.ts !== undefined) { /* keep */ }
    });
    return uniResp(200, out);
  }
  if (p0 === "/api/session" || p0 === "/api/series" || p0 === "/api/depth" || p0 === "/api/market/book") {
    const nm = Number(query.get("name") || 0);
    const tgt = uniInstTarget(nm);
    if (tgt) {
      query.set("name", String(tgt.native));
      const r = await uniJson(tgt.sys, p0 + "?" + query.toString());
      return uniResp(r.status, r.j);
    }
    return localOnly();
  }
  if (p0 === "/api/ah") {
    const res = await all("/api/ah");
    const out = { code: 0, pairs: [], avg_ppm: 0, chg_ppm: 0, count: 0 };
    for (const r of res) {
      if (!r.ok) continue;
      for (const p of (r.j.pairs || [])) out.pairs.push(p);
      out.avg_ppm += Number(r.j.avg_ppm) || 0;
      out.chg_ppm += Number(r.j.chg_ppm) || 0;
      out.count += Number(r.j.count) || 0;
    }
    if (res.length) { out.avg_ppm /= res.length; out.chg_ppm /= res.length; }
    return uniResp(200, out);
  }
  if (p0 === "/api/strategies") {
    const res = await all("/api/strategies");
    const out = [];
    for (const r of res) {
      for (const s of (r.j.strategies || [])) {
        const gid = r.sys + ":" + s.id;
        UNI.stratMap[gid] = { sys: r.sys, native: s.id };
        const acct = uniAcctFor(r.sys, s.acct);
        const ins = uniInstUid(r.sys, s.instrument, s.code || "");
        const insb = s.instrument_b ? uniInstUid(r.sys, s.instrument_b, "") : 0;
        out.push(Object.assign({}, s, { id: gid, _native_id: s.id, acct: acct, instrument: ins,
          instrument_b: insb, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { strategies: out });
  }
  if (p0 === "/api/strategy/series") {
    const sub = "/api/strategy/series" + (q >= 0 ? "?" + query.toString() : "");
    const res = await all(sub);
    const out = [];
    for (const r of res) {
      for (const s of (r.j.series || [])) {
        out.push(Object.assign({}, s, { _native_id: s.id, id: r.sys + ":" + s.id, _sys: r.sys }));
      }
    }
    return uniResp(200, { code: 0, series: out });
  }
  if (p0 === "/api/cond") {
    const res = await all("/api/cond");
    const out = { cond: [], chase: [] };
    for (const r of res) {
      for (const x of (r.j.cond || [])) {
        const gid = uniNext();
        UNI.condMap[gid] = { sys: r.sys, native: x.id };
        const nm = uniInstUid(r.sys, x.name, x.code || "");
        out.cond.push(Object.assign({}, x, { id: gid, _native_id: x.id, name: nm, _sys: r.sys,
          _sysName: uniSysName(r.sys) }));
      }
      for (const x of (r.j.chase || [])) {
        const gid = uniNext();
        UNI.chaseMap[gid] = { sys: r.sys, native: x.id };
        const nm = uniInstUid(r.sys, x.name, x.code || "");
        out.chase.push(Object.assign({}, x, { id: gid, _native_id: x.id, name: nm, _sys: r.sys,
          _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, out);
  }
  if (p0 === "/api/credit") {
    const res = await all("/api/credit");
    const out = [];
    for (const r of res) {
      for (const a of (r.j.accounts || [])) {
        const uid = uniAcctFor(r.sys, a.acct, a.id);
        const row = UNI.acct.find((x) => x.num === uid);
        out.push(Object.assign({}, a, { acct: uid, id: (row && row.id) || a.id, _sys: r.sys,
          _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { code: 0, accounts: out });
  }
  if (p0 === "/api/clearing") {
    const qs = q >= 0 ? path.slice(q) : "";
    const res = await all("/api/clearing" + qs);
    const out = { code: 0, accounts: [], path: "multi", stamp_us: 0 };
    for (const r of res) {
      if (!r.ok) continue;
      out.stamp_us = Math.max(out.stamp_us, Number(r.j.stamp_us) || 0);
      for (const a of (r.j.accounts || [])) {
        const row = JSON.parse(JSON.stringify(a));
        row._sys = r.sys; row._sysName = uniSysName(r.sys);
        row.rows = (row.rows || []).map((x) => Object.assign(x, { name: codeOf(uniInstUid(r.sys, x.name, "")) }));
        row.recon = (row.recon || []).map((x) => Object.assign(x, { name: codeOf(uniInstUid(r.sys, x.name, "")) }));
        // Keep native account id for routing writes; make duplicate ids unique.
        const arow = uniAcctByToken(row.id);
        if (arow && arow.sys !== r.sys) {
          const hit = UNI.acct.find((x) => x._sys === r.sys && x._nativeId === row.id);
          if (hit) row.id = hit.id;
        }
        out.accounts.push(row);
      }
    }
    return uniResp(200, out);
  }
  if (p0 === "/api/clearing/trades") {
    const res = await all("/api/clearing/trades?since=0");
    const out = [];
    for (const r of res) {
      for (const x of (r.j.trades || [])) {
        const nm = uniInstUid(r.sys, x.name, "") ;
        out.push(Object.assign({}, x, { name: codeOf(nm), _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    out.sort((a, b) => Number(a.ts) - Number(b.ts));
    return uniResp(200, { trades: out });
  }
  if (p0 === "/api/clearing/pipeline") {
    const qs = q >= 0 ? path.slice(q) : "";
    const res = await all("/api/clearing/pipeline" + qs);
    const out = { code: 0, accounts: [], path: "multi" };
    for (const r of res) {
      if (!r.ok) continue;
      for (const a of (r.j.accounts || [])) {
        const row = JSON.parse(JSON.stringify(a));
        row._sys = r.sys; row._sysName = uniSysName(r.sys);
        row.diffs = (row.diffs || []).map((d) => Object.assign(d, { name: codeOf(uniInstUid(r.sys, d.name, "")) }));
        out.accounts.push(row);
      }
    }
    return uniResp(200, out);
  }
  if (p0 === "/api/ledger") {
    const res = await all("/api/ledger");
    const out = { version: 0, stamp_us: 0, assets: [], positions: [] };
    for (const r of res) {
      if (!r.ok) continue;
      out.version = Math.max(out.version, Number(r.j.version) || 0);
      out.stamp_us = Math.max(out.stamp_us, Number(r.j.stamp_us) || 0);
      for (const a of (r.j.assets || [])) {
        const uid = uniAcctFor(r.sys, a.acct);
        out.assets.push(Object.assign({}, a, { acct: uid, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
      for (const p of (r.j.positions || [])) {
        const uid = uniAcctFor(r.sys, p.acct);
        const nm = uniInstUid(r.sys, p.name, p.code || "");
        out.positions.push(Object.assign({}, p, { acct: uid, name: nm, _sys: r.sys,
          _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, out);
  }
  if (p0 === "/api/alarms") {
    const res = await all("/api/alarms?since=0");
    const out = [];
    for (const r of res) {
      for (const a of (r.j.alarms || [])) {
        const gid = uniNext();
        UNI.alarmMap[gid] = { sys: r.sys, native: a.seq };
        out.push(Object.assign({}, a, { seq: gid, _native_seq: a.seq, _sys: r.sys,
          _sysName: uniSysName(r.sys), msg: (uniHasMulti() ? "[" + uniSysName(r.sys) + "] " : "") + (a.msg || "") }));
      }
    }
    out.sort((a, b) => (Number(a.ts_us || a.stamp_us) || 0) - (Number(b.ts_us || b.stamp_us) || 0));
    return uniResp(200, { alarms: out, cursor: out.length });
  }
  if (p0 === "/api/gateways") {
    const res = await all("/api/gateways");
    const out = [];
    for (const r of res) {
      for (const g of (r.j.gateways || [])) {
        UNI.gwSys[r.sys + ":" + g.id] = r.sys;
        out.push(Object.assign({}, g, { _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { gateways: out });
  }
  if (p0 === "/api/apps") {
    const res = await all("/api/apps");
    const out = [];
    let running = 0, down = 0, missing = 0, loaded = 0;
    for (const r of res) {
      if (!r.ok) continue;
      loaded += Number(r.j.loaded) || 0;
      running += Number(r.j.running) || 0; down += Number(r.j.not_running) || 0;
      missing += Number(r.j.missing) || 0;
      for (const a of (r.j.apps || [])) {
        UNI.appSys[r.sys + ":" + a.name] = r.sys;
        if (!UNI.appSys[a.name]) UNI.appSys[a.name] = r.sys;
        out.push(Object.assign({}, a, { _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { loaded, running, not_running: down, missing, apps: out });
  }
  if (p0 === "/api/pair") {
    const res = await all("/api/pair");
    const out = { pairs: [], packages: [] };
    for (const r of res) {
      for (const p of (r.j.pairs || [])) {
        const row = Object.assign({}, p, { _sys: r.sys, _sysName: uniSysName(r.sys),
          _series_id: r.sys + ":" + p.id });
        row.name_a = uniInstUid(r.sys, p.name_a, ""); row.name_b = uniInstUid(r.sys, p.name_b, "");
        out.pairs.push(row);
      }
      for (const p of (r.j.packages || [])) {
        const gid = uniNext();
        UNI.pkgMap[gid] = { sys: r.sys, native: p.id };
        const row = Object.assign({}, p, { id: gid, _native_id: p.id, _sys: r.sys, _sysName: uniSysName(r.sys) });
        row.name_a = uniInstUid(r.sys, p.name_a, ""); row.name_b = uniInstUid(r.sys, p.name_b, "");
        out.packages.push(row);
      }
    }
    return uniResp(200, out);
  }
  if (p0 === "/api/risk/acct") {
    const res = await all("/api/risk/acct");
    let base = { path: "", rows: 0, global: {}, accounts: [] };
    const rows = [];
    for (const r of res) {
      if (!r.ok) continue;
      if (!base.path) base = Object.assign({}, r.j);
      for (const a of (r.j.accounts || [])) {
        const uid = uniAcctFor(r.sys, a.acct, a.id);
        rows.push(Object.assign({}, a, { acct: uid, id: (UNI.acct.find((x) => x.num === uid) || {}).id || a.id,
          counter_id: a.counter_id, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    base.accounts = rows;
    return uniResp(200, base);
  }
  if (p0 === "/api/tape/meta" || p0 === "/api/tape/rows" || p0 === "/api/tape/describe" ||
      p0 === "/api/research" || p0 === "/api/research/factors" || p0 === "/api/jobs/history" ||
      p0 === "/api/backtest" || p0.startsWith("/api/data/") || p0 === "/api/following") {
    const sys = query.get("sys") || uniDataSys();
    const r = await uniJson(sys, path);
    return uniResp(r.status, r.j);
  }
  if (p0 === "/api/clearing/task" || p0 === "/api/clearing/report") return localOnly();
  if (p0 === "/api/app/config") {
    const sys = query.get("sys") || "local";
    const r = await uniJson(sys, "/api/app/config?name=" + encodeURIComponent(query.get("name") || ""));
    return uniResp(r.status, r.j);
  }
  if (p0 === "/api/monitor/conf" || p0.startsWith("/api/table/") || p0 === "/api/roles" ||
      p0 === "/api/monitor" || p0 === "/api/sites" || p0 === "/api/groups" || p0 === "/api/site" ||
      p0 === "/api/host/health" || p0 === "/api/ops/seats" || p0 === "/api/file-order" ||
      p0.startsWith("/api/perf/") || p0 === "/api/canary" || p0 === "/api/replay" || p0.startsWith("/api/logs/") ||
      p0 === "/api/events" || p0 === "/api/risk/limits" || p0 === "/api/risk/breaker" ||
      p0 === "/api/risk/history" || p0 === "/api/risk/precheck" || p0 === "/api/market/book" ||
      p0 === "/api/clearing/pipeline") return localOnly();
  if (p0 === "/api/instruments/search") {
    const qv = query.get("q") || "";
    const res = await all("/api/instruments/search?q=" + encodeURIComponent(qv) + "&limit=20");
    const out = [];
    for (const r of res) {
      for (const c of (r.j.matches || r.j.candidates || r.j.instruments || [])) {
        const row = Object.assign({}, c, { _sys: r.sys, _native: Number(c.name) || 0 });
        if (Number(c.name) > 0) row.name = uniInstUid(r.sys, Number(c.name), c.code || "");
        out.push(row);
      }
    }
    return uniResp(200, { matches: out, candidates: out, ready: 1 });
  }
  if (p0 === "/api/exercise") {
    const res = await all("/api/exercise");
    const rows = [];
    for (const r of res) {
      for (const x of (r.j.rows || [])) {
        const code = uniInstCode(r.sys, x.name);
        const nm = x.name > 0 ? uniInstUid(r.sys, Number(x.name), code) : x.name;
        const acct = uniAcctFor(r.sys, x.acct || 0);
        rows.push(Object.assign({}, x, { name: nm, acct, _sys: r.sys, _sysName: uniSysName(r.sys) }));
      }
    }
    return uniResp(200, { rows });
  }
  return localOnly();
}

/* ---- request routing ---- */
function uniResolveTarget(path, body) {
  const p0 = path.split("?")[0];
  if (body && body.sys) return body.sys;
  if (p0 === "/api/gateway") return "local";
  if (p0 === "/api/app" || p0 === "/api/app/config") {
    const qs = new URLSearchParams(path.split("?")[1] || "");
    if (qs.get("sys")) return qs.get("sys");
    if (body && body.name && UNI.appSys[body.name]) return UNI.appSys[body.name];
    const qn = qs.get("name");
    if (qn && UNI.appSys[qn]) return UNI.appSys[qn];
    return "local";
  }
  if (body) {
    const a = uniAcctByToken(body.acct);
    if (a) return a.sys;
    const ti = uniInstTarget(body.name);
    if (ti) return ti.sys;
  }
  return "local";
}
function uniMapInst(v) {
  const tgt = uniInstTarget(v);
  return tgt ? tgt.native : v;
}
function uniMapBody(path, body, sys) {
  const p0 = path.split("?")[0];
  const b = Object.assign({}, body || {});
  const amap = (tok) => {
    const a = uniAcctByToken(tok);
    return a && a.sys === sys ? a : null;
  };
  if (b.acct !== undefined && typeof b.acct === "string") {
    const a = amap(b.acct);
    if (a) b.acct = a.nativeId;
  }
  if (b.name !== undefined) b.name = uniMapInst(b.name);
  if (b.instrument !== undefined) b.instrument = uniMapInst(b.instrument);
  if (b.instrument_b !== undefined) b.instrument_b = uniMapInst(b.instrument_b);
  if (b.name_a !== undefined) b.name_a = uniMapInst(b.name_a);
  if (b.name_b !== undefined) b.name_b = uniMapInst(b.name_b);
  if (b.a_name !== undefined) b.a_name = uniMapInst(b.a_name);
  if (b.b_name !== undefined) b.b_name = uniMapInst(b.b_name);
  if (Array.isArray(b.legs)) b.legs = b.legs.map((l) => Object.assign({}, l, { name: uniMapInst(l.name) }));
  if (Array.isArray(b.rows)) b.rows = b.rows.map((r) => {
    const a = uniAcctByToken(r.acct);
    return Object.assign({}, r, { name: uniMapInst(r.name), acct: a && a.sys === sys ? a.nativeNum : r.acct });
  });
  if (p0 === "/api/credit" || p0 === "/api/risk/acct") {
    const a = uniAcctByToken(b.acct);
    if (a && a.sys === sys) b.acct = a.nativeNum;
  }
  if (b.id !== undefined) {
    if (UNI.stratMap[String(b.id)]) { const m = UNI.stratMap[String(b.id)]; b.id = m.native; }
    else if (UNI.condMap[Number(b.id)]) { const m = UNI.condMap[Number(b.id)]; b.id = m.native; }
    else if (UNI.chaseMap[Number(b.id)]) { const m = UNI.chaseMap[Number(b.id)]; b.id = m.native; }
    else if (UNI.pkgMap[Number(b.id)]) { const m = UNI.pkgMap[Number(b.id)]; b.id = m.native; }
  }
  if (p0 === "/api/cond" && b.action && b.id !== undefined) {
    const gid = Number((body || {}).id);
    const m = UNI.condMap[gid] || UNI.chaseMap[gid];
    if (m) b.id = m.native;
  }
  if (p0 === "/api/chase" && b.action && b.id !== undefined) {
    const m = UNI.chaseMap[Number((body || {}).id)];
    if (m) b.id = m.native;
  }
  if (p0 === "/api/pair" && b.action && b.id !== undefined) {
    const m = UNI.pkgMap[Number((body || {}).id)];
    if (m) b.id = m.native;
  }
  if (p0 === "/api/alarms/confirm" && b.seq !== undefined) {
    const m = UNI.alarmMap[Number(b.seq)];
    if (m) b.seq = m.native;
  }
  return b;
}
async function uniPost(path, body, opt) {
  const p0 = path.split("?")[0];
  // Global configuration writes fan out to every system so the console owns one
  // unified reference/monitor/risk configuration surface.
  const fanout = (p0 === "/api/table/" || p0.startsWith("/api/table/")) || p0 === "/api/monitor/conf" ||
                 p0 === "/api/roles" || p0 === "/api/risk/limits" || p0 === "/api/risk/breaker" || p0 === "/api/user" ||
                 p0 === "/api/control";
  if (fanout) {
    const list = uniSysList();
    const results = await Promise.all(list.map((s) => uniJson(s.id, path, {
      method: "POST", body: JSON.stringify(body || {})
    })));
    const bad = results.find((r) => !r.ok || (r.j && r.j.code !== 0 && r.j.code !== undefined));
    const out = bad ? bad.j : (results[0].j || { code: 0, msg: "ok" });
    return { status: bad ? bad.status : 200, j: Object.assign({}, out, { multi: list.length }) };
  }
  let sys = uniResolveTarget(path, body);
  let payload = uniMapBody(path, body || {}, sys);
  // Actions keyed by a merged entity may belong to a different system than acct.
  if (["/api/strategy", "/api/cond", "/api/chase", "/api/algo", "/api/pair"].includes(p0) && body && body.action &&
      body.action !== "add" && body.action !== "create" && body.id !== undefined) {
    const gid = body.id;
    const m = UNI.stratMap[String(gid)] || UNI.condMap[Number(gid)] || UNI.chaseMap[Number(gid)] ||
              UNI.pkgMap[Number(gid)] || UNI.stratMap[String(gid)];
    if (m) sys = m.sys;
  }
  if (p0 === "/api/gateway") {
    const gs = body && body.sys ? body.sys : (body && body.id && UNI.gwSys[body.id] ? UNI.gwSys[body.id] : "local");
    sys = gs;
    if (payload.sys !== undefined) delete payload.sys;
  }
  if (p0 === "/api/app" || p0 === "/api/app/config") {
    if (body && body.sys) { sys = body.sys; delete payload.sys; }
    else if (body && body.name && UNI.appSys[body.name]) sys = UNI.appSys[body.name];
    else if (p0 === "/api/app/config") {
      const qn = new URLSearchParams(path.split("?")[1] || "").get("name");
      if (qn && UNI.appSys[qn]) sys = UNI.appSys[qn];
    }
  }
  if (p0 === "/api/file-order" || p0.startsWith("/api/tape/") || p0 === "/api/research" || p0 === "/api/research/apply" ||
      p0 === "/api/backtest" || p0 === "/api/md-export" || p0 === "/api/data/clean" || p0 === "/api/following") {
    if (body && body.sys) { sys = body.sys; delete payload.sys; }
    else if (UNI.dataSys) sys = UNI.dataSys;
  }
  if (p0 === "/api/clearing/task" || p0 === "/api/clearing/statement" ||
      p0 === "/api/clearing/etf" || p0 === "/api/clearing/fee-split") {
    const r = await uniJson("local", path, { method: "POST", body: JSON.stringify(payload) });
    return { status: r.status, j: r.j };
  }
  if (p0 === "/api/order") {
    const a = uniAcctByToken(body && body.acct);
    const ti = uniInstTarget(body && body.name);
    if (a && ti && a.sys !== ti.sys) {
      return { status: 400, j: { code: 1, msg: lang === "zh" ? "账户与产品属于不同系统" : "account and instrument belong to different systems" } };
    }
    if (a) sys = a.sys; else if (ti) sys = ti.sys;
    payload = uniMapBody(path, body || {}, sys);
  }
  const r = await uniJson(sys, path, Object.assign({ method: "POST", body: JSON.stringify(payload) }, opt || {}));
  return { status: r.status, j: r.j };
}
async function uniRoute(method, path, bodyObj) {
  if (method === "GET" || !method) {
    const r = await uniGet(path);
    const j = await r.json();
    return { status: r.status, j };
  }
  return uniPost(path, bodyObj || {});
}
function uniBootSourceSelectors() {
  // Research / backtest / data are desk-wide tools: one page with an inline data
  // source selector instead of one duplicated panel per system.
  const specs = [["p-research", "loadResearch"], ["p-backtest", "loadBacktest"], ["p-data", "loadTape"]];
  for (const [secId, reload] of specs) {
    const sec = $(secId);
    if (!sec) continue;
    const card = sec.querySelector(".card") || sec;
    if (sec.querySelector(".uni-sys-pick")) continue;
    const box = document.createElement("div");
    box.className = "toolbar uni-sys-pick";
    box.innerHTML = '<label><span>' + (lang === "zh" ? "数据源系统" : "Data source") +
      '</span><select id="uni_sys_sel_' + secId + '">' +
      uniSysList().map((s) => '<option value="' + esc(s.id) + '"' + (s.id === UNI.dataSys ? " selected" : "") + '>' +
        esc(s.name || s.id) + '</option>').join("") + '</select></label>';
    card.insertBefore(box, card.firstChild);
    const sel = box.querySelector("select");
    sel.onchange = () => {
      uniSetDataSys(sel.value);
      document.querySelectorAll(".uni-sys-pick select").forEach((x) => { if (x !== sel) x.value = sel.value; });
      if (window[reload]) window[reload]();
    };
    const syncSel = () => {
      document.querySelectorAll(".uni-sys-pick select").forEach((x) => { x.value = UNI.dataSys || "local"; });
    };
    syncSel();
  }
}

let cursor = 0;
let symbols = [];
let instruments = [];
let instrMap = {};
let accounts = [];
// Cached gateway rows, so a form can offer the counters this deployment actually has
// instead of a free-text field that can name a venue nobody runs.
let gateways = [];
// Cached process rows, so the configuration pane offers the same list.
let lastApps = [];
let alarms = [];
let alarmCursor = 0;
// Existing critical alarms are shown on page load without ringing forever; only
// a newly arriving critical alarm after the first poll triggers the audible cue.
let alarmSoundSeq = 0;
let alarmSoundInit = false;
let latestAlarm = null;
let lastClearing = null;
let lastClearPipe = null;
let lastClearAt = 0;
let sys = null;
let basketMaxLegs = 32;
let strategies = [];
let research = null;
let backtest = null;
let lastSysAt = 0;
let lastOpsAt = 0;
let lastAutoAt = 0;
let researchTimer = 0;
let backtestTimer = 0;
let researchJobId = 0;
let backtestJobId = 0;
let tapeMeta = null;
let tapeTicks = [];
let tapeOffset = 0;
let tapeTotal = 0;
let lastTapeAt = 0;
let lastLedgerAt = 0;
let quotes = [];
let lastQuotesAt = 0;
let lastClockAt = 0;
let helpOpen = false;
let lastStatus = null;
const equityHist = [];
let lastDepth = null;
const PRODUCT_TABS = ["product"];
const PRODUCT_CLASSES = ["future", "astock", "hkstock", "option", "etf", "bond", "usstock", "credit"];
let productClass = localStorage.getItem("pitlane_product_class") || "";
let lastPrDepth = null;
let book3d = localStorage.getItem("pitlane_book3d") === "1";
let prDepthBlocked = 0;
let creditAccounts = [];
let lastExecs = [];
let lastExecAt = 0;

const fmt = (n) => (n === undefined || n === null) ? "-" : Number(n).toLocaleString("en-US");
const money = (n) => (n === undefined || n === null) ? "-" : (Number(n) / 1e6).toFixed(2);
// Ledger, clearing and risk snapshots publish whole currency units; the account
// spec keeps its configured cash in 1e-6 units.
const yuan = (n) => (n === undefined || n === null) ? "-" : Number(n).toFixed(2);
const cnyAxis = (n) => {
  const v = Number(n);
  if (!Number.isFinite(v)) return "-";
  const a = Math.abs(v);
  if (lang === "zh") {
    if (a >= 1e8) return (v / 1e8).toFixed(2) + "亿";
    if (a >= 1e4) return (v / 1e4).toFixed(2) + "万";
  } else {
    if (a >= 1e9) return (v / 1e9).toFixed(2) + "B";
    if (a >= 1e6) return (v / 1e6).toFixed(2) + "M";
    if (a >= 1e3) return (v / 1e3).toFixed(2) + "k";
  }
  return v.toFixed(2);
};
// Engine prices use a 1e-4 fixed point (spec: 1000000 means 100.00), so the
// divisor is 1e4. The historical name is kept for all existing call sites.
const px6 = (n) => (n === undefined || n === null) ? "-" : (Number(n) / 1e4).toFixed(4);
const has = (bit) => !!(me && (me.perms & bit));
const esc = (s) => String(s === undefined || s === null ? "" : s)
  .replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const CLS = ["astock", "hkstock", "future", "option", "usstock", "etf", "bond", "other"];
const CLS_KEY = { astock:"clsAstock", hkstock:"clsHkstock", future:"clsFuture", option:"clsOption",
                  usstock:"clsUsstock", etf:"clsEtf", bond:"clsBond", other:"clsOther" };
const clsName = (c) => t(CLS_KEY[c] || "clsOther");
const hhmmss = (us) => {
  const n = Number(us || 0);
  if (n > 1e15) return new Date(Math.round(n / 1000)).toLocaleTimeString();
  return "T+" + Math.max(0, Math.round(n / 1e6)) + "s";
};
const isLive = () => (((me && me.mode) || localStorage.getItem("pitlane_mode") || "test") === "live");
const acctLabel = (n) => {
  if (n === undefined || n === null) return "-";
  const a = accounts.find((x) => Number(x.num) === Number(n));
  return a ? a.id : String(n);
};
const kpi = (l, v) => '<div class="kpi"><div class="l">' + esc(l) + '</div><div class="v">' + v + '</div></div>';
const pctPpm = (n, d) => (n === undefined || n === null) ? "-" :
  (Number(n) / 1e4).toFixed(d === undefined ? 2 : d) + "%";
const r6 = (n, d) => (n === undefined || n === null) ? "-" : (Number(n) / 1e6).toFixed(d === undefined ? 4 : d);
const m3 = (n, d) => (n === undefined || n === null) ? "-" : (Number(n) / 1e3).toFixed(d === undefined ? 3 : d);
let pairData = { pairs: [] };
const KIND_KEY = { 1:"kindReturn", 2:"kindMomentum", 3:"kindVolatility", 4:"kindZScore",
                   5:"kindEma", 6:"kindRsi", 7:"kindOfi", 8:"kindImbalance", 9:"kindPair",
                   10:"kindAutocorr", 11:"kindRangePos", 12:"kindIlliquidity", 13:"kindFlowPressure" };
const FACTOR_KIND_KEY = { 1:"kindReturn", 2:"kindMomentum", 3:"kindVolatility", 4:"kindZScore",
                          5:"kindEma", 6:"kindRsi", 7:"kindOfi", 8:"kindImbalance", 10:"kindAutocorr",
                          11:"kindRangePos", 12:"kindIlliquidity", 13:"kindFlowPressure" };
const JOB_KEY = { idle:"stIdle", queued:"stQueued", running:"running", done:"stDone", failed:"failed" };
const MOVE_KEY = { deposit:"dep", withdraw:"wd", dividend:"dividend", fee:"fee", interest:"interest",
                   subscribe:"subscribe", redeem:"redeem" };
const STRAT_KEY = { idle:"stIdle", running:"running", paused:"paused", stopped:"stStopped", failed:"failed" };
const kindName = (k) => (KIND_KEY[Number(k)] ? t(KIND_KEY[Number(k)]) : fmt(k));
const factorName = (k) => (FACTOR_KIND_KEY[Number(k)] ? t(FACTOR_KIND_KEY[Number(k)]) : fmt(k));
const jobName = (s) => (JOB_KEY[s] ? t(JOB_KEY[s]) : String(s === undefined || s === null ? "idle" : s));
const stratName = (s) => (STRAT_KEY[s.state_name] ? t(STRAT_KEY[s.state_name]) : String(s.state_name || "-"));
const signName = (v) => (Number(v) < 0 ? "-1" : "+1");
function setPill(id, state, text) {
  const el = $(id);
  if (!el) return;
  el.textContent = text === undefined ? jobName(state) : text;
  const cls = state === "done" ? "on" : state === "failed" ? "off"
    : (state === "queued" || state === "running") ? "warn" : "";
  el.className = "pill" + (cls ? " " + cls : "");
}

function applyLang() {
  document.documentElement.lang = lang === "zh" ? "zh-CN" : "en";
  document.title = t("title");
  document.querySelectorAll("[data-t]").forEach((el) => { el.textContent = t(el.dataset.t); });
  $("langBtn").textContent = lang === "zh" ? "EN" : "中文";
  if ($("d_find")) $("d_find").placeholder = t("dSearchHint");
  if ($("pr_find")) $("pr_find").placeholder = t("dSearchHint");
  if ($("cr_find")) $("cr_find").placeholder = t("dSearchHint");
  localStorage.setItem("pitlane_lang", lang);
  renderMode();
  renderAlarms();
  renderAlarmBanner();
  renderClearing();
  renderSystem();
  renderStrategies();
  renderResearch();
  renderBacktest();
  renderSites(null);
  renderGroups(null);
  renderBands();
  renderBreakerConf(lastBreakerConf, false);
  renderMonDetail();
  renderTapeChips();
  renderTapeRows(tapeTicks, tapeOffset, tapeTotal);
  renderAh();
  renderClearPipeline();
  renderTradeQuotes();
  renderAcctKpis();
  estTicket();
  updateClock();
  if (isProductTab(tab)) renderProductAll();
  if (me) renderTabs();
  syncMonWarnBtn();
}
function toggleLang() { lang = lang === "zh" ? "en" : "zh"; applyLang(); tick(); }

function renderMode() {
  const el = $("mode");
  if (!el) return;
  const live = isLive();
  el.textContent = live ? t("modeLive") : t("modeTest");
  el.className = "pill " + (live ? "mode-live" : "mode-test");
}

function toast(text, ok) {
  const d = document.createElement("div");
  d.className = "msg " + (ok ? "ok" : "err");
  d.textContent = text;
  $("toasts").appendChild(d);
  setTimeout(() => d.remove(), 4200);
}

async function api(path, opt) {
  if (UNIFIED) {
    const method = (opt && opt.method) || "GET";
    let body = null;
    if (opt && opt.body) {
      try { body = typeof opt.body === "string" ? JSON.parse(opt.body) : opt.body; } catch (e) { body = {}; }
    }
    const r = await uniRoute(method, path, body);
    if (r.status === 401) { showLogin(); throw new Error("401"); }
    return uniResp(r.status, r.j);
  }
  const o = Object.assign({ cache: "no-store" }, opt || {});
  o.headers = Object.assign({}, o.headers);
  if (token) o.headers["Authorization"] = "Bearer " + token;
  if (o.body) o.headers["Content-Type"] = "application/json";
  const r = await fetch(apiBase(path), o);
  if (r.status === 401) { showLogin(); throw new Error("401"); }
  return r;
}

// POST helper: every mutating action goes through here so successes and
// failures (including 409 mode mismatches) always surface as a toast.
async function call(path, body, label) {
  if (UNIFIED) {
    try {
      const res = await uniPost(path, body || {});
      const j = res.j || {};
      if (res.status === 401 || res.status === 403) {
        if (res.status === 401) showLogin();
        toast(label + ": " + (j.msg || ("HTTP " + res.status)), false);
        return { ok: false, j, r: uniResp(res.status, j) };
      }
      const ok = res.status >= 200 && res.status < 300 && j.code === 0;
      let text = label + ": " + (j.msg || ("HTTP " + res.status));
      if (j.pending) text += t("pending2");
      if (j.multi && j.multi > 1) text += " ×" + j.multi;
      toast(text, ok);
      return { ok, j, r: uniResp(res.status, j) };
    } catch (e) {
      toast(label + ": " + (e && e.message === "401" ? t("sessionExpired") : t("requestFailed") + " " + e), false);
      return { ok: false, j: {}, r: null };
    }
  }
  try {
    const opt = { method: "POST" };
    if (body !== undefined) opt.body = JSON.stringify(body);
    const r = await api(path, opt);
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    if (!r.ok) {
      toast(label + ": " + (j.msg || ("HTTP " + r.status)), false);
      return { ok: false, j, r };
    }
    const ok = j.code === 0;
    let text = label + ": " + (j.msg || ("HTTP " + r.status));
    if (j.pending) text += t("pending2");
    toast(text, ok);
    return { ok, j, r };
  } catch (e) {
    toast(label + ": " + (e && e.message === "401" ? t("sessionExpired") : t("requestFailed") + " " + e), false);
    return { ok: false, j: {}, r: null };
  }
}

function showLogin() {
  token = ""; me = null;
  document.documentElement.classList.remove("has-session");
  $("login").classList.remove("hidden");
}
function hideLogin() {
  document.documentElement.classList.add("has-session");
  $("login").classList.add("hidden");
}

async function doLogin(ev) {
  ev.preventDefault();
  $("l_err").textContent = "";
  const mode = $("l_mode").value || "test";
  localStorage.setItem("pitlane_mode", mode);
  try {
    const r = await fetch("/api/login", { method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ user: $("l_user").value, password: $("l_pass").value, mode }) });
    const j = await r.json().catch(() => ({}));
    if (!r.ok || j.code !== 0) { $("l_err").textContent = j.msg || t("loginFailed"); return false; }
    token = j.token;
    localStorage.setItem("pitlane_mode", j.mode || mode);
    $("l_pass").value = "";
    if (j.must_change) {
      const ask = lang === "zh" ? "请设置新密码（至少 6 位）" : "Set a new password (at least 6 characters)";
      const np = window.prompt(ask);
      if (!np || np.length < 6) { $("l_err").textContent = t("loginFailed"); return false; }
      const res = await call("/api/user", { action: "password", user: j.user, password: np }, "password");
      if (!res.ok) return false;
      // Changing the password drops every session for that user, so log in
      // once more with the new secret before entering the console.
      const lr = await fetch("/api/login", { method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ user: j.user, password: np, mode }) });
      const lj = await lr.json().catch(() => ({}));
      if (!lr.ok || lj.code !== 0) { $("l_err").textContent = lj.msg || t("loginFailed"); return false; }
      token = lj.token;
    }
    localStorage.setItem("pitlane_session", "1");
    document.documentElement.classList.add("has-session");
    await boot();
    return false;
  } catch (e) { $("l_err").textContent = String(e); return false; }
}

async function logout() {
  try { await api("/api/logout", { method: "POST" }); } catch (e) { /* ignore */ }
  try { localStorage.removeItem("pitlane_session"); } catch (e) { /* ignore */ }
  showLogin();
}

function renderTabs() {
  const show = { systems: has(P.MARKET), ah: has(P.MARKET), strategies: has(P.MARKET), research: has(P.MARKET),
                 backtest: has(P.MARKET), follow: has(P.MARKET), data: has(P.MARKET), trade: has(P.TRADE), risk: has(P.RISKVIEW),
                 ops: has(P.OPSVIEW), clear: has(P.CLEAR), account: has(P.USERS) };
  PRODUCT_TABS.forEach((k) => { show[k] = has(P.TRADE); });
  show.algo = has(P.TRADE);
  show.portfolio = has(P.TRADE);
  const order = ["systems", "ah", "strategies", "research", "backtest", "follow", "data", "trade"]
    .concat(PRODUCT_TABS, ["algo", "portfolio", "risk", "ops", "clear", "account"]);
  document.querySelectorAll("#tabs button").forEach((b) => {
    b.classList.toggle("hidden", !show[b.dataset.tab]);
    b.classList.toggle("active", b.dataset.tab === tab);
  });
  if (!show[tab]) tab = order.find((k) => show[k]) || "systems";
  document.querySelectorAll("#tabs button").forEach((b) => b.classList.toggle("active", b.dataset.tab === tab));
  document.querySelectorAll("main section").forEach((sec) => sec.classList.add("hidden"));
  const secId = isProductTab(tab) ? "p-product" : "p-" + tab;
  if (show[tab] && $(secId)) $(secId).classList.remove("hidden");
  $("ctl_card").classList.toggle("hidden", !has(P.RISKCTL));
  $("rms_form").classList.toggle("hidden", !has(P.RISKCTL));
  if ($("brk_form")) $("brk_form").classList.toggle("hidden", !has(P.RISKCTL));
  $("who").textContent = me ? (me.user + " · " + me.role) : "-";
  const sb = $("btn_stop");
  if (sb) { sb.disabled = !isLive(); sb.title = isLive() ? "" : t("liveOnly"); }
  renderMode();
}
function showTab(k) {
  tab = k;
  if (!EMBED) localStorage.setItem("pitlane_tab", k);
  if (k === "systems") { loadFederationSystems(); lastFedAt = 0; loadFederationOverview(); }
  if (k === "risk" || k === "trade") resetAlarms();
  if (k === "trade") { loadAccounts(); fillDirectName(); loadPair(); lastDepthAt = 0; loadDepth(); lastAutoAt = 0; loadAuto(); lastQuotesAt = 0; loadQuotes(); renderTradeQuotes(); renderAcctKpis(); estTicket(); }
  if (k === "ah") { lastAhAt = 0; loadAh(); }
  if (isProductTab(k)) { openProduct(productClass); loadQuotes(); }
  if (k === "algo") { lastAutoAt = 0; loadAuto(); }
  if (k === "portfolio") { loadPair(); loadAccounts(); loadFileOrder(); }
  if (k === "risk") { loadCredit(); loadBorrow(); lastBrkAt = Date.now(); loadBreakerConf(true); }
  if (k === "strategies") { loadStrategies(); fillStratAcct(); loadPair(); }
  if (k === "research") loadResearch();
  if (k === "backtest") loadBacktest();
  if (k === "follow") flLoad();
  if (k === "data") { loadTape(); dqCatalog(); }
  if (k === "ops") {
    // One page now: the monitoring surface and the operational panels are panes of
    // the same dock, so opening the tab loads both sets.
    opsDockReady();
    loadSites(); loadGroups(); loadMonitorConf(); loadAcctLimits(); loadRefTable();
    loadIndicatorNames(); loadMonitor();
    loadGateways(); loadApps(); loadRoles();
    loadGatewayBook(); loadHops(); loadProcs(); loadSeats(); loadCanary(); loadReplay(); loadBaseline();
  }
  if (k === "clear") { lastClearAt = 0; loadClearing(); }
  if (k === "account") { lastLedgerAt = 0; loadLedger(); }
  renderTabs();
  if (k === "risk") drawEquityCurve();
  tick();
}

async function loadFederationSystems() {
  try {
    const r = await fedLocalFetch("/api/federation/systems");
    if (!r.ok) return;
    const j = await r.json();
    fedSystems = Array.isArray(j.systems) ? j.systems : [];
    fedLocal = j.local || fedLocal;
  } catch (e) { fedSystems = []; }
  if (activeSystem !== "local" && !fedSystems.some((x) => x.id === activeSystem)) {
    activeSystem = "local";
    sessionStorage.setItem("pitlane_system", "local");
  }
  const sel = $("sys_select");
  if (sel) {
    const list = [{ id: "local", name: t("sysFedLocal"), env: fedLocal.env || "live" }].concat(fedSystems);
    sel.innerHTML = list.map((x) => {
      const label = (x.name || x.id) + (activeSystem === x.id ? " · " + t("sysFedCurrent") : "");
      return '<option value="' + esc(x.id) + '"' + (activeSystem === x.id ? " selected" : "") + '>' + esc(label) + '</option>';
    }).join("");
  }
}

function switchSystem(id) {
  if (!id) return;
  sessionStorage.setItem("pitlane_system", id);
  activeSystem = id;
  window.location.reload();
}

async function loadFederationOverview() {
  if (!$("sys_fed_rows")) return;
  lastFedAt = Date.now();
  const list = [{ id: "local", name: t("sysFedLocal"), env: fedLocal.env || "live", local: true }].concat(fedSystems);
  const rows = [];
  let online = 0;
  for (const sys of list) {
    const base = sys.local ? "" : "/api/remote/" + encodeURIComponent(sys.id);
    let st = {}, stErr = "";
    let gws = [], al = [];
    try {
      const r = await fedLocalFetch(base + "/api/status");
      if (r.ok) st = await r.json(); else stErr = t("sysFedError") + " " + r.status;
    } catch (e) { stErr = t("sysFedOffline"); }
    if (!stErr) {
      try {
        const r2 = await fedLocalFetch(base + "/api/gateways");
        if (r2.ok) { const j2 = await r2.json(); gws = j2.gateways || []; }
      } catch (e) { /* optional */ }
      try {
        const r3 = await fedLocalFetch(base + "/api/alarms?since=0");
        if (r3.ok) { const j3 = await r3.json(); al = j3.alarms || []; }
      } catch (e) { /* optional */ }
    }
    const up = !stErr;
    if (up) ++online;
    const running = gws.filter((g) => g.state === "running").length;
    const critical = al.filter((a) => a.sev === "critical").length;
    const state = up ? (Number(st.halted) ? t("halted") : t("running")) : t("sysFedOffline");
    const mdtd = up ? (Number(st.md_up) ? "up" : "down") + " / " + (Number(st.td_up) ? "up" : "down") : "-";
    const action = sys.local || activeSystem === sys.id
      ? '<span class="pill">' + esc(sys.local ? t("sysFedLocal") : t("sysFedCurrent")) + '</span>'
      : '<button class="sm" onclick="switchSystem(\'' + esc(sys.id) + '\')">' + esc(t("sysFedSwitch")) + '</button>';
    rows.push('<tr><td><b>' + esc(sys.name || sys.id) + '</b><div class="hint">' + esc(sys.url || "-") + '</div></td>' +
      '<td>' + esc(sys.env || "-") + '</td>' +
      '<td>' + (up ? '<span class="pill">' + esc(state) + '</span>' : '<span class="pill bad">' + esc(stErr || state) + '</span>') + '</td>' +
      '<td>' + esc(mdtd) + '</td><td>' + fmt(running) + ' / ' + fmt(gws.length) + '</td>' +
      '<td>' + (critical ? '<span class="pill bad">' + fmt(critical) + '</span>' : '0') + '</td><td>' + action + '</td></tr>');
  }
  $("sys_fed_rows").innerHTML = rows.join("");
  if ($("sys_fed_meta")) $("sys_fed_meta").textContent = list.length + " · " + t("sysFedOnline") + " " + online;
}

async function federationReload() {
  await call("/api/federation/reload", {}, t("sysFedReload"));
  await loadFederationSystems();
  lastFedAt = 0;
  loadFederationOverview();
}

async function boot() {
  try {
    const r = await api("/api/me");
    if (!r.ok) { showLogin(); return; }
    me = await r.json();
  } catch (e) { showLogin(); return; }
  hideLogin();
  if (UNIFIED) {
    await uniLoadSystems();
    activeSystem = "local";
    await Promise.all([uniLoadCatalog(), uniLoadClusterInfo()]);
  } else if (EMBED) activeSystem = EMBED_SYS || "local";
  else await loadFederationSystems();
  if (has(P.MARKET)) {
    await loadInstruments();
    loadAccounts();
    loadQuotes();
  }
  let savedTab = EMBED ? (EMBED_TAB || "systems") : localStorage.getItem("pitlane_tab");
  if (savedTab === "credit") {
    productClass = "credit";
    localStorage.setItem("pitlane_product_class", productClass);
    savedTab = "product";
  }
  if (PRODUCT_CLASSES.indexOf(savedTab) >= 0) { productClass = savedTab; savedTab = "product"; }
  if (savedTab) tab = savedTab;
  opsDockReady();
  applyLang();
  if (UNIFIED) uniBootSourceSelectors();
  if (!UNIFIED) await loadClusterInfo();
  syncBtMode();
  showTab(tab);
  if (has(P.OPSVIEW) || has(P.GATEWAY)) loadGateways();
  if (has(P.USERS)) loadUsers();
}

async function loadSymbols() {
  try {
    const r = await api("/api/symbols");
    if (!r.ok) return;
    const j = await r.json();
    symbols = j.symbols || [];
  } catch (e) { /* keep */ }
}
// Refreshes the unified instrument catalog without renumbering existing
// synthetic ids. Used after an operator subscribes a counter-only instrument
// (for example a CTP option discovered through catalog search).
async function uniRefreshInstruments() {
  const list = uniSysList();
  const data = await Promise.all(list.map(async (s) => {
    const r = await uniJson(s.id, "/api/instruments");
    return { s, insts: (r.j && r.j.instruments) || [] };
  }));
  for (const d of data) {
    for (const it of d.insts) {
      const key = d.s.id + "|" + it.name;
      let uid = UNI.instByKey[key];
      if (!uid) uid = uniInstUid(d.s.id, Number(it.name), it.code || ("#" + it.name));
      if (!UNI.instMeta[uid]) UNI.instMeta[uid] = { sys: d.s.id, native: Number(it.name), code: it.code || "" };
      else if (it.code) UNI.instMeta[uid].code = it.code;
      const row = Object.assign({}, it, { name: uid, _sys: d.s.id, _sysName: d.s.name || d.s.id,
        _native: Number(it.name) });
      const idx = UNI.inst.findIndex((x) => Number(x.name) === Number(uid));
      if (idx >= 0) UNI.inst[idx] = row;
      else UNI.inst.push(row);
    }
  }
  return UNI.inst;
}
function uniInstCode(sys, native) {
  for (const it of UNI.inst) {
    if (it._sys === sys && Number(it._native) === Number(native)) return it.code || "";
  }
  return "";
}
async function loadInstruments() {
  if (!has(P.MARKET)) return;
  try {
    if (UNIFIED) await uniRefreshInstruments();
    const r = await api("/api/instruments");
    if (!r.ok) { await loadSymbols(); return; }
    const j = await r.json();
    instruments = j.instruments || [];
    instrMap = {};
    instruments.forEach((i) => { instrMap[String(i.name)] = i; });
    if (!instruments.length) await loadSymbols();
    else { fillDirectName(); }
    if (isProductTab(tab)) { fillProductSelectors(); renderProductAll(); loadProductDepth(); }
  } catch (e) { await loadSymbols(); }
}
function instLabel(i) { return i && i.code ? i.code : ("#" + (i ? i.name : "")); }

/* ---------- quotes, lookup, ticket helpers ---------- */
function quoteOf(name) {
  const n = Number(name);
  return quotes.find((q) => Number(q.name) === n) || null;
}
function focusedQuoteName() {
  if (isProductTab(tab)) {
    if (productClass === "credit") return num("cr_name");
    const i = productSelected();
    return i ? Number(i.name) || 0 : 0;
  }
  return Number((($("d_name") || {}).value) || 0);
}
function upsertQuote(row) {
  if (!row) return;
  const n = Number(row.name);
  const i = quotes.findIndex((q) => Number(q.name) === n);
  if (i >= 0) quotes[i] = row;
  else quotes.push(row);
}
function quoteLagText(q) {
  const lag = q ? Number(q.lag_us) || 0 : 0;
  if (!(lag > 0)) return "-";
  return (lag / 1000).toFixed(0) + " ms";
}
function quoteStatCells(q) {
  const hasQ = q && Number(q.has) !== 0;
  const chg = q ? Number(q.change_ppm) || 0 : 0;
  const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
  const lag = q ? Number(q.lag_us) || 0 : 0;
  const lagCls = lag > 3000000 ? "down" : "";
  const cell = (l, v, c) => '<div class="st"><div class="l">' + esc(l) + '</div><div class="v ' +
    (c || "") + '">' + v + "</div></div>";
  return cell(t("last"), hasQ ? px6(q.last) : "-", cls) +
    cell(t("changePpm"), hasQ ? (chg / 1e4).toFixed(2) + "%" : "-", cls) +
    cell(t("prevClose"), hasQ && Number(q.prev_close) > 0 ? px6(q.prev_close) : "-") +
    cell(t("dtBid"), hasQ ? px6(q.bid) : "-") +
    cell(t("dtAsk"), hasQ ? px6(q.ask) : "-") +
    cell(t("openPx"), hasQ ? px6(q.open) : "-") +
    cell(t("highPx"), hasQ ? px6(q.high) : "-") +
    cell(t("lowPx"), hasQ ? px6(q.low) : "-") +
    cell(t("quoteLag"), hasQ ? quoteLagText(q) : "-", lagCls) +
    cell(t("tickCount"), hasQ ? fmt(q.ticks) : "-");
}
function depthTableHtml(d, dest) {
  const f = (x) => (x / 1e4).toFixed(4);
  const asks = tenRungs(d.asks), bids = tenRungs(d.bids);
  let html = '<table><thead><tr><th>' + t("offset") + '</th><th>' + t("px") + '</th><th>' +
    t("qty") + '</th></tr></thead><tbody>';
  for (let i = asks.length - 1; i >= 0; --i) {
    const px = Number(asks[i][0]) || 0;
    html += '<tr class="sell' + (px > 0 ? " qrow" : "") + '"' +
      (px > 0 ? ' onclick="pickBookPrice(' + px + ',1,\'' + dest + '\')"' : "") +
      '><td>' + t("sell") + (i + 1) + '</td><td>' + f(asks[i][0]) +
      '</td><td>' + asks[i][1] + '</td></tr>';
  }
  html += '<tr class="mid"><td colspan="3">' + f(d.last) + '</td></tr>';
  for (let i = 0; i < bids.length; ++i) {
    const px = Number(bids[i][0]) || 0;
    html += '<tr class="buy' + (px > 0 ? " qrow" : "") + '"' +
      (px > 0 ? ' onclick="pickBookPrice(' + px + ',2,\'' + dest + '\')"' : "") +
      '><td>' + t("buy") + (i + 1) + '</td><td>' + f(bids[i][0]) +
      '</td><td>' + bids[i][1] + '</td></tr>';
  }
  return html + '</tbody></table>';
}
function pickBookPrice(px, side, dest) {
  const n = Number(px) || 0;
  if (!(n > 0)) return;
  const yuan = (n / 1e4).toFixed(4);
  if (dest === "product") {
    if ($("pr_px")) $("pr_px").value = yuan;
    if ($("pr_side")) $("pr_side").value = String(side);
    prEstTicket();
  } else if (dest === "credit") {
    if ($("cr_px")) $("cr_px").value = yuan;
  } else {
    if ($("d_px")) $("d_px").value = yuan;
    if ($("d_side")) $("d_side").value = String(side);
    estTicket();
  }
}
function ticketRiskHints(name, pxYuan) {
  const hints = [];
  const q = quoteOf(name);
  if (q && Number(q.lag_us) > 3000000) hints.push(t("quoteStale"));
  const px = Number(pxYuan) || 0;
  const depth = (lastDepth && Number(lastDepth.name) === Number(name)) ? lastDepth
    : (lastPrDepth && Number(lastPrDepth.name) === Number(name) ? lastPrDepth : null);
  const last = q && Number(q.has) !== 0 ? Number(q.last) / 1e4 : 0;
  const use = px > 0 ? px : last;
  if (depth && use > 0) {
    const up = Number(depth.upper) / 1e4, lo = Number(depth.lower) / 1e4;
    if (up > 0 && use >= up * 0.99) hints.push(t("nearLimit"));
    else if (lo > 0 && use <= lo * 1.01) hints.push(t("nearLimit"));
  }
  return hints;
}
function cachedDepth(name) {
  if (lastDepth && Number(lastDepth.name) === Number(name)) return lastDepth;
  if (lastPrDepth && Number(lastPrDepth.name) === Number(name)) return lastPrDepth;
  return null;
}
async function depthLimits(name) {
  const hit = cachedDepth(name);
  if (hit && (Number(hit.upper) > 0 || Number(hit.lower) > 0)) return hit;
  if (!has(P.MARKET) || !(Number(name) > 0)) return hit;
  try {
    const r = await api("/api/depth?name=" + name);
    if (!r.ok) return hit;
    const d = await r.json();
    return Number(d.name) === Number(name) ? d : hit;
  } catch (e) { return hit; }
}
function ticketCheckPx(name, side, pxYuan, pxMode) {
  const mode = Number(pxMode) || 0;
  const px = Number(pxYuan) || 0;
  if (mode === 0 && px > 0) return Math.round(px * 1e4);
  const q = quoteOf(name);
  if (!q || Number(q.has) === 0) return px > 0 ? Math.round(px * 1e4) : 0;
  const own = mode === 3;
  const raw = Number(side) === 1 ? (own ? q.bid : q.ask) : (own ? q.ask : q.bid);
  if (Number(raw) > 0) return Number(raw);
  return Number(q.last) > 0 ? Number(q.last) : 0;
}
async function refuseBeyondLimit(name, side, pxYuan, pxMode) {
  const d = await depthLimits(name);
  if (!d) return "";
  const px = ticketCheckPx(name, side, pxYuan, pxMode);
  if (!(px > 0)) return "";
  const up = Number(d.upper) || 0, lo = Number(d.lower) || 0;
  if (up > 0 && px > up) return t("pxAboveUpper") + " " + (up / 1e4).toFixed(4);
  if (lo > 0 && px < lo) return t("pxBelowLower") + " " + (lo / 1e4).toFixed(4);
  return "";
}
function confirmTicket(name, side, qty, pxYuan, extra) {
  const inst = instrMap[String(name)] || { name: name };
  const q = quoteOf(name);
  const px = Number(pxYuan) > 0 ? Number(pxYuan).toFixed(4) : t("pxOpp");
  let msg = t("confirmOrderSnap") + "\n" + instLabel(inst) +
    (q && q.label ? " " + q.label : "") + "\n" +
    (Number(side) === 1 ? t("buy") : t("sell")) + " " + qty + " @ " + px;
  if (q && Number(q.has) !== 0) {
    msg += "\n" + t("last") + " " + px6(q.last) + "  " + t("prevClose") + " " +
      (Number(q.prev_close) > 0 ? px6(q.prev_close) : "-") + "  " + t("quoteLag") + " " + quoteLagText(q);
  }
  const hints = ticketRiskHints(name, pxYuan);
  if (hints.length) msg += "\n" + hints.join("；");
  if (extra) msg += "\n" + extra;
  return confirm(msg);
}
function orderLive(o) {
  const p = Number(o && o.phase) || 0;
  return p >= 1 && p <= 4;
}
function cancelOne(tag) {
  const n = Number(tag) || 0;
  if (!(n > 0)) return;
  if (!confirm(t("cancelOne") + " #" + n + "?")) return;
  call("/api/order", { action: "cancel", tag: n }, t("cancelOne") + " #" + n);
}
function cancelBtn(o) {
  if (!has(P.TRADE) || !orderLive(o)) return "";
  return '<button class="sm" onclick="cancelOne(' + o.tag + ')">' + t("cancelOne") + "</button>";
}
async function loadQuotes() {
  if (!has(P.MARKET)) return;
  if (Date.now() - lastQuotesAt < 500) return;
  lastQuotesAt = Date.now();
  try {
    const sel = focusedQuoteName();
    if (!(sel > 0)) {
      renderTradeQuotes();
      if (isProductTab(tab)) { renderProductQuotes(); renderProductBook(); renderCreditQuote(); }
      estTicket();
      return;
    }
    const r = await api("/api/quotes?name=" + sel);
    if (!r.ok) return;
    const j = await r.json();
    const row = (j.quotes || []).find((q) => Number(q.name) === sel) || (j.quotes || [])[0] || null;
    if (row) upsertQuote(Object.assign({}, row, { name: sel }));
    renderTradeQuotes();
    if (isProductTab(tab)) { renderProductQuotes(); renderProductBook(); renderCreditQuote(); }
    estTicket();
  } catch (e) { /* keep polling */ }
}

/* ---------- cross-market premium ---------- */
let ahRows = [], ahAvg = 0, ahChg = 0, ahCount = 0, lastAhAt = 0;
async function loadAh() {
  if (!has(P.MARKET)) return;
  if (Date.now() - lastAhAt < 1500) return;
  lastAhAt = Date.now();
  try {
    const r = await api("/api/ah");
    if (!r.ok) return;
    const j = await r.json();
    ahRows = j.pairs || [];
    ahAvg = Number(j.avg_ppm) || 0;
    ahChg = Number(j.chg_ppm) || 0;
    ahCount = Number(j.count) || 0;
    renderAh();
  } catch (e) { /* keep polling */ }
}
function ahLabel(n) {
  const i = instrMap[String(n)];
  return i ? instLabel(i) : ("#" + n);
}
function ahPct(v) {
  if (!v) return "-";
  return (v / 10000).toFixed(2) + "%";
}
function renderAh() {
  const meta = $("ah_meta");
  if (!meta) return;
  meta.textContent = ahCount ? (ahCount + " " + t("ahPairs")) : t("ahEmpty");
  const stats = $("ah_stats");
  if (stats) {
    const cell = (l, v, c) => '<div class="st"><div class="l">' + esc(l) + '</div><div class="v ' +
      (c || "") + '">' + v + "</div></div>";
    const cls = ahAvg >= 0 ? "chg-up" : "chg-down";
    const cchg = ahChg > 0 ? "chg-up" : ahChg < 0 ? "chg-down" : "";
    stats.innerHTML = cell(t("ahAvg"), ahPct(ahAvg), cls) + cell(t("ahPairs"), fmt(ahCount)) +
      cell(t("ahChange"), ahPct(ahChg), cchg);
  }
  const rows = $("ah_rows");
  if (!rows) return;
  if (!ahRows.length) {
    rows.innerHTML = '<tr><td colspan="8" class="hint">' + esc(t("ahEmpty")) + "</td></tr>";
    return;
  }
  rows.innerHTML = ahRows.map((p) => {
    const chg = Number(p.premium_ppm) || 0;
    const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
    return "<tr>" +
      "<td>" + esc(ahLabel(p.a)) + "</td>" +
      "<td>" + esc(ahLabel(p.h)) + "</td>" +
      "<td>" + px6(p.a_px) + "</td>" +
      "<td>" + px6(p.h_px) + "</td>" +
      "<td>" + (Number(p.fx_ppm) ? (Number(p.fx_ppm) / 1e6).toFixed(4) : "-") + "</td>" +
      "<td>" + px6(p.a_adj) + "</td>" +
      '<td class="' + cls + '">' + (p.has ? ahPct(chg) : "-") + "</td>" +
      '<td class="' + (Number(p.chg_ppm) > 0 ? "chg-up" : Number(p.chg_ppm) < 0 ? "chg-down" : "") + '">' +
        (p.has ? ahPct(Number(p.chg_ppm) || 0) : "-") + "</td>" +
      "</tr>";
  }).join("");
}

function drawEquityCurve() {
  const cv = $("r_curve");
  if (!cv || !equityHist.length) return;
  const w = Math.max(220, Math.round(cv.getBoundingClientRect().width || 420)), h = 120;
  const dpr = window.devicePixelRatio || 1;
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
  }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  const css = getComputedStyle(document.documentElement);
  const ok = css.getPropertyValue("--ok").trim() || "#3fb950";
  const line = css.getPropertyValue("--line").trim() || "#2a3545";
  const muted = "#8b98a9";
  g.clearRect(0, 0, w, h);
  let lo = equityHist[0], hi = equityHist[0];
  for (let i = 1; i < equityHist.length; ++i) {
    if (equityHist[i] < lo) lo = equityHist[i];
    if (equityHist[i] > hi) hi = equityHist[i];
  }
  // Keep at least a 1-yuan window so a flat paper equity curve still has
  // distinct axis labels instead of repeating the same number three times.
  const minSpan = Math.max(1, Math.abs(hi) * 1e-4);
  if (hi - lo < minSpan) {
    const mid = (hi + lo) / 2;
    lo = mid - minSpan / 2;
    hi = mid + minSpan / 2;
  }
  const padL = 8, padR = 8, padT = 10, padB = 16;
  const x = (i) => padL + (i * (w - padL - padR)) / Math.max(1, equityHist.length - 1);
  const y = (v) => padT + (1 - (v - lo) / (hi - lo)) * (h - padT - padB);
  g.strokeStyle = line;
  g.globalAlpha = 0.35;
  for (let k = 0; k <= 2; ++k) {
    const yy = padT + (k * (h - padT - padB)) / 2;
    g.beginPath();
    g.moveTo(padL, yy);
    g.lineTo(w - padR, yy);
    g.stroke();
  }
  g.globalAlpha = 1;
  g.beginPath();
  g.moveTo(x(0), h - padB);
  for (let i = 0; i < equityHist.length; ++i) g.lineTo(x(i), y(equityHist[i]));
  g.lineTo(x(equityHist.length - 1), h - padB);
  g.closePath();
  g.globalAlpha = 0.16;
  g.fillStyle = ok;
  g.fill();
  g.globalAlpha = 1;
  g.beginPath();
  for (let i = 0; i < equityHist.length; ++i) {
    if (i) g.lineTo(x(i), y(equityHist[i]));
    else g.moveTo(x(i), y(equityHist[i]));
  }
  g.strokeStyle = ok;
  g.lineWidth = 1.6;
  g.stroke();
  g.font = "11px 'IBM Plex Sans', sans-serif";
  g.fillStyle = "#e7ecf3";
  g.textAlign = "right";
  g.fillText(cnyAxis(equityHist[equityHist.length - 1]), w - padR, padT + 8);
  g.fillStyle = muted;
  g.textAlign = "left";
  g.fillText(cnyAxis(lo), padL, h - 4);
  g.textAlign = "right";
  g.fillText(cnyAxis(hi), w - padR, h - 4);
}
function renderTradeQuotes() {
  const box = $("tq_stats");
  const picked = $("d_picked");
  const n = Number((($("d_name") || {}).value) || 0);
  const inst = n > 0 ? (instrMap[String(n)] || { name: n, code: (($("d_name") && $("d_name").selectedOptions[0]) || {}).textContent }) : null;
  if (picked) picked.textContent = n > 0 ? instLabel(inst) : "-";
  if (!box) return;
  if (!(n > 0)) {
    box.innerHTML = '<div class="empty">' + t("quoteNeedPick") + "</div>";
    if ($("tq_meta")) $("tq_meta").textContent = "";
    return;
  }
  const q = quoteOf(n);
  box.innerHTML = quoteStatCells(q);
  if ($("tq_meta")) {
    $("tq_meta").textContent = instLabel(inst) + (q && q.label ? " · " + q.label : "") +
      (q && Number(q.has) !== 0 ? "" : " · " + t("noQuote")) +
      (q && Number(q.lag_us) > 3000000 ? " · " + t("quoteStale") : "") +
      (uniHasMulti() && q && q._sysName ? " · " + q._sysName : "");
  }
}
function selectTradeInstrument(name) {
  const n = Number(name) || 0;
  if (!(n > 0)) return;
  localStorage.setItem("pitlane_symbol", String(n));
  if ($("d_find")) $("d_find").value = "";
  hideSymbolHits("d_hits");
  fillDirectName();
  const dn = $("d_name");
  if (dn && [...dn.options].some((o) => o.value === String(n))) dn.value = String(n);
  renderTradeQuotes();
  lastQuotesAt = 0;
  loadQuotes();
  lastDepthAt = 0;
  loadDepth();
  estTicket();
}
// Venue session model. The console does not guess trading hours from the
// browser clock: /api/session publishes one ladder per session profile, and
// this module only reads it. That way the header pill, the ticket banner, and
// the send button agree with the server, including holidays, half days, the
// night tail after midnight, and the call auctions.
const PHASE_KEY = { pre_open: "phPreOpen", auction: "phAuction", auction_nocancel: "phAuctionNoCancel",
                    auction_match: "phAuctionMatch", continuous: "phContinuous", break: "phBreak",
                    close_auction: "phCloseAuction", after_hours: "phAfterHours", closed: "phClosed" };
let sessionDoc = null;
let lastSessionAt = 0;
let sessionFocus = 0;
const phName = (k) => t(PHASE_KEY[k] || "phClosed");
const isAuction = (k) => k === "auction" || k === "auction_nocancel" || k === "close_auction" ||
  k === "after_hours";
// A ladder-less product (an unmodelled class, a US name) is never blocked.
// When the server disables the session gate (ops.conf session_gate = 0), the
// console follows the same rule and leaves order submission to the venue: the
// ladder is still displayed for reference, but it never disables a ticket.
const phaseGated = (p) => !(sessionDoc && Number(sessionDoc.gate) === 0) && !!(p && p.modelled);
const phaseAllowsOrder = (p) => !phaseGated(p) || (p.known && p.order);
const hhmmssOf = (sec) => {
  if (!(sec >= 0)) return "-";
  const pad = (n) => String(n).padStart(2, "0");
  return pad(Math.floor(sec / 3600)) + ":" + pad(Math.floor(sec / 60) % 60) + ":" + pad(sec % 60);
};
function sessionRowOf(id) {
  const rows = (sessionDoc && sessionDoc.rows) || [];
  return rows.find((r) => r.id === id) || null;
}
async function loadSession(name) {
  if (!me) return;
  try {
    const r = await api("/api/session" + (name > 0 ? "?name=" + name : ""));
    if (!r.ok) return;
    sessionDoc = await r.json();
    lastSessionAt = Date.now();
    updateClock();
    renderSessionBanners();
  } catch (e) { /* keep the last frame */ }
}
// The phase of one instrument, from the last frame. `name` may be a product id.
function phaseOf(name) {
  if (!sessionDoc) return null;
  const n = Number(name) || 0;
  if (n > 0 && sessionDoc.phase && Number(sessionDoc.phase.name) === n) return sessionDoc.phase;
  const inst = instrMap[String(n)];
  if (!inst || !inst.session) return null;
  const row = sessionRowOf(inst.session);
  if (!row) return null;
  // A profile with no ladder (US stocks) carries session=1 and no spans; it is
  // never gated. A holiday carries session=0 and must stay gated below.
  if (!row.spans.length && !(row.prev_spans && row.prev_spans.length) && Number(row.session) !== 0) return null;
  const sec = sessionDoc.sec;
  for (const s of row.spans) {
    const hit = s.b < s.e ? (sec >= s.b && sec < s.e) : (sec >= s.b);
    if (hit) {
      return { name: n, session: inst.session, kind: s.kind, order: s.order, cancel: s.cancel,
               known: 1, modelled: 1, next_begin_sec: -1, span_end_sec: s.e };
    }
  }
  // A night session that began yesterday evening still owns the small hours;
  // only its overnight spans can cover this second, exactly as on the server.
  for (const s of (row.prev_spans || [])) {
    if (s.b >= s.e && sec < s.e) {
      return { name: n, session: inst.session, kind: s.kind, order: s.order, cancel: s.cancel,
               known: 1, modelled: 1, next_begin_sec: -1, span_end_sec: s.e };
    }
  }
  const next = row.spans.map((s) => s.b).filter((b) => b > sec).sort((a, b) => a - b)[0];
  return { name: n, session: inst.session, kind: "closed", order: 0, cancel: 0, known: 0, modelled: 1,
           next_begin_sec: next === undefined ? -1 : next, span_end_sec: -1 };
}
function updateClock() {
  if (Date.now() - lastClockAt < 900) return;
  lastClockAt = Date.now();
  const now = new Date();
  const pad = (n) => String(n).padStart(2, "0");
  const el = $("clk");
  if (el) el.textContent = pad(now.getHours()) + ":" + pad(now.getMinutes()) + ":" + pad(now.getSeconds());
  const s = $("sess");
  if (!s) return;
  if (!sessionDoc) {
    s.textContent = t("sessionClosed");
    s.className = "pill";
    return;
  }
  // Header pill: the phase of the instrument the operator is working, falling
  // back to the focused symbol so the header is never blank.
  const focus = num("d_name") || sessionFocus;
  const p = phaseOf(focus);
  if (!p || !phaseGated(p)) {
    s.textContent = t("sessionNoGate");
    s.className = "pill";
    s.title = "";
    return;
  }
  s.textContent = phName(p.kind);
  s.className = "pill" + (p.kind === "continuous" ? " on" : p.order || p.cancel ? " warn" : "");
  const parts = [p.session];
  if (p.known) {
    parts.push(t("phUntil") + " " + hhmmssOf(p.span_end_sec));
  } else if (p.next_begin_sec >= 0) {
    parts.push(t("phNext") + " " + hhmmssOf(p.next_begin_sec));
  } else {
    parts.push(t("phNoMore"));
  }
  s.title = parts.join(" · ");
}
// A banner above the ticket: shows why the venue would refuse the order, and
// when it opens next. Hidden while continuous trading is open.
function renderSessionBanners() {
  const body = (name, prefix) => {
    const p = phaseOf(name);
    const el = $(prefix + "_sess");
    if (!el) return;
    if (!p || !phaseGated(p) || p.kind === "continuous") {
      el.classList.add("hidden");
      return;
    }
    const bits = [phName(p.kind)];
    if (p.known && p.span_end_sec >= 0) bits.push(t("phUntil") + " " + hhmmssOf(p.span_end_sec));
    else if (p.next_begin_sec >= 0) bits.push(t("phNext") + " " + hhmmssOf(p.next_begin_sec));
    bits.push(p.session);
    el.textContent = bits.join(" · ");
    el.className = "sessbar" + (p.order ? " warn" : " off");
  };
  body(num("d_name"), "d");
  const pi = productSelected ? productSelected() : null;
  if (pi) body(pi.name, "pr");
  if ($("cr_name")) body(num("cr_name"), "cr");
}
// True when this phase refuses a market order: a call auction and the
// fixed-price tail print one price, so the ticket has to carry a limit. A price
// of 0 still works there because the server turns it into a limit at the touch.
function needsLimitPrice(name, pxMode) {
  const p = phaseOf(name);
  if (!p || !phaseGated(p)) return false;
  return isAuction(p.kind) && Number(pxMode) !== 0 && !!(sessionDoc && sessionDoc.auction_price);
}
function sessionRefusal(name) {
  const p = phaseOf(name);
  if (!p || !phaseGated(p)) return "";
  if (p.kind === "continuous") return "";
  if (isAuction(p.kind)) return "";
  const bits = [phName(p.kind)];
  if (p.next_begin_sec >= 0) bits.push(t("phNext") + " " + hhmmssOf(p.next_begin_sec));
  return bits.join(" · ");
}
function renderAcctKpis() {
  const box = $("acct_kpis");
  if (!box) return;
  const sel = $("d_acct");
  const a = accounts.find((x) => sel && x.id === sel.value) || accounts[0];
  if (!a) { box.innerHTML = kpi(t("acctCash"), "-"); return; }
  box.innerHTML =
    kpi(t("acct"), esc(a.id) + ' <span class="hint">' + esc(a.name || "") + "</span>") +
    kpi(t("acctCash"), esc(a.ccy) + " " + money(a.cash)) +
    kpi(t("acctGws"), fmt((a.gateways || []).length)) +
    kpi(t("acctTd"), Number(a.td_running) > 0 ? '<span class="ok-ink">' + fmt(a.td_running) + "</span>" :
      '<span class="bad-ink">0</span>') +
    kpi(t("env"), esc(a.env || ""));
}
function positionQty(name, acct) {
  if (acct === undefined) acct = $("d_acct") ? $("d_acct").value : "";
  let q = 0;
  ((lastStatus && lastStatus.pos) || []).forEach((p) => {
    if (Number(p.name) !== Number(name)) return;
    if (acct && acctLabel(p.acct) !== acct) return;
    q += Number(p.today || 0) + Number(p.yday || 0);
  });
  return q;
}
// Quantity a sell may use today on a T+1 market. A product whose snapshot
// reports sellable = -1 settles intraday, so the whole position is sellable.
function sellableQty(name, acct) {
  if (acct === undefined) acct = $("d_acct") ? $("d_acct").value : "";
  let q = 0;
  ((lastStatus && lastStatus.pos) || []).forEach((p) => {
    if (Number(p.name) !== Number(name)) return;
    if (acct && acctLabel(p.acct) !== acct) return;
    const s = Number(p.sellable);
    if (s >= 0) { q += s; return; }
    q += Number(p.today || 0) + Number(p.yday || 0);
  });
  return q;
}
function bumpQty(d) {
  const el = $("d_qty");
  if (!el) return;
  el.value = String(Math.max(1, Number(el.value || 1) + d));
  estTicket();
}
function setQty(v) {
  const el = $("d_qty");
  if (!el) return;
  if (v < 0) {
    const q = Math.abs(sellableQty(num("d_name")));
    if (!q) { toast(t("sellableHint"), false); return; }
    el.value = String(q);
  } else {
    el.value = String(v);
  }
  estTicket();
}
function quickPrice(mode) {
  const el = $("d_px");
  if (!el) return;
  if (mode === "opp") { el.value = "0"; estTicket(); return; }
  const q = quoteOf(num("d_name"));
  let px = 0;
  if (q && Number(q.has) !== 0) {
    px = mode === "bid" ? q.bid : mode === "ask" ? q.ask : mode === "last" ? q.last
      : mode === "upper" ? (lastDepth && lastDepth.upper) : mode === "lower" ? (lastDepth && lastDepth.lower) : 0;
  }
  if (!(px > 0)) { toast(t("noQuote"), false); return; }
  el.value = (Number(px) / 1e4).toFixed(4);
  estTicket();
}
function estTicket() {
  const out = $("d_est"), fill = $("d_fill");
  if (!out) return;
  const name = num("d_name");
  const q = quoteOf(name);
  const i = instrMap[String(name)];
  const qty = num("d_qty");
  let px = num("d_px") * 1e4;
  if (!(px > 0) && q && Number(q.has) !== 0) px = Number($("d_side").value) === 1 ? q.ask : q.bid;
  const mult = i ? Number(i.mult) || 1 : 1;
  const notional = qty * (px / 1e4) * mult;
  const margin = notional * (i ? Number(i.margin_ppm) || 0 : 0) / 1e6;
  out.textContent = t("estNotional") + " " + notional.toFixed(2) + " · " + t("estMargin") + " " + margin.toFixed(2);
  if (fill) fill.textContent = q && Number(q.has) !== 0
    ? t("dtBid") + " " + px6(q.bid) + " / " + t("dtAsk") + " " + px6(q.ask) : "";
  applyTifChoices($("d_tif"), name);
  applyTicketPhase("d", name, num("d_px"), num("d_pxmode"));
}
// Reflects the venue phase on a ticket: disables the send button while the
// venue is shut, and warns when this phase demands a real limit price.
// A counter that only honours day orders must not be sent an IOC or FOK: the
// counter would take it as a day order while the ticket claimed otherwise, and
// an operator would wait for a fill that cannot happen the way it was asked for.
// `tif` in the instrument row is a bit mask (1 IOC, 2 FOK, 4 day, 32 until cancel).
function tifMaskOf(name) {
  const i = instrMap[String(name)];
  const m = i ? Number(i.tif) : NaN;
  return Number.isFinite(m) && m > 0 ? m : 39;
}
function applyTifChoices(sel, name) {
  if (!sel) return;
  // Call auctions and the fixed-price tail take only a day order: hide IOC/FOK
  // so the ticket matches what the venue will actually accept.
  const p = phaseOf(name);
  const mask = (p && phaseGated(p) && isAuction(p.kind)) ? (1 << 2) : tifMaskOf(name);
  let firstOk = "";
  [...sel.options].forEach((o) => {
    const bit = 1 << Number(o.value);
    const ok = (mask & bit) !== 0;
    o.disabled = !ok;
    o.hidden = !ok;
    if (ok && !firstOk) firstOk = o.value;
  });
  const cur = Number(sel.value);
  if ((mask & (1 << cur)) === 0) sel.value = firstOk >= 0 ? firstOk : "2";
}
function applyTicketPhase(prefix, name, px, pxMode) {
  const send = $(prefix + "_send");
  if (!send) return;
  const p = phaseOf(name);
  const shut = !phaseAllowsOrder(p);
  const needPx = needsLimitPrice(name, pxMode);
  send.disabled = shut;
  send.title = shut ? t("sessNoOrder") : needPx ? t("sessNeedPx") : "";
}
function closePos(name, acct, qty, side) {
  if (!confirm(t("flatConfirm"))) return;
  const body = { name: Number(name), side: side === 1 ? 2 : 1, off: 1, qty: Number(qty), px: 0, tif: 0 };
  if (acct) body.acct = acct;
  call("/api/order", body, t("posClose") + " #" + name);
}
async function reversePos(name, acct, qty, side) {
  if (!confirm(t("revConfirm"))) return;
  const closeSide = side === 1 ? 2 : 1;
  const base = { name: Number(name), qty: Number(qty), px: 0, tif: 0 };
  if (acct) base.acct = acct;
  const r = await call("/api/order", Object.assign({}, base, { side: closeSide, off: 1 }), t("posReverse") + " #" + name);
  if (r.ok) await call("/api/order", Object.assign({}, base, { side: closeSide, off: 0 }), t("posReverse") + " #" + name);
}
function toggleHelp() {
  helpOpen = !helpOpen;
  const el = $("help");
  if (el) el.classList.toggle("hidden", !helpOpen);
}
function visibleTabs() {
  return [...document.querySelectorAll("#tabs button")].filter((b) => !b.classList.contains("hidden"))
    .map((b) => b.dataset.tab);
}
function installKeys() {
  document.addEventListener("keydown", (e) => {
    const tag = ((e.target && e.target.tagName) || "").toLowerCase();
    const typing = tag === "input" || tag === "select" || tag === "textarea";
    if (e.altKey && /^[0-9]$/.test(e.key)) {
      const order = visibleTabs();
      const idx = e.key === "0" ? order.length - 1 : Number(e.key) - 1;
      if (order[idx]) { e.preventDefault(); showTab(order[idx]); }
      return;
    }
    if (e.key === "Escape") { if (helpOpen) { toggleHelp(); e.preventDefault(); } return; }
    if (typing || e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.key === "?") { toggleHelp(); e.preventDefault(); return; }
    const k = e.key.toLowerCase();
    if (k === "b" || k === "s") {
      if (tab !== "trade") return;
      e.preventDefault();
      $("d_side").value = k === "b" ? "1" : "2";
      $("d_qty").focus();
      estTicket();
    } else if (k === "f" && tab === "trade") {
      e.preventDefault();
      if ($("d_find")) $("d_find").focus();
    } else if (k === "r" && me) {
      e.preventDefault();
      refreshTab();
    }
  });
}
function refreshTab() {
  if (tab === "ah") { lastAhAt = 0; loadAh(); }
  else if (tab === "trade") { lastQuotesAt = 0; loadQuotes(); lastDepthAt = 0; loadDepth(); lastAutoAt = 0; loadAuto(); }
  else if (isProductTab(tab)) {
    lastQuotesAt = 0;
    loadQuotes();
    loadProductDepth();
    if (productClass === "credit") loadCreditPage();
    loadBorrow();
  }
  else if (tab === "algo") { lastAutoAt = 0; loadAuto(); }
  else if (tab === "portfolio") loadPair();
  else if (tab === "ops") { loadGatewayBook(); loadHops(); loadProcs(); loadSeats(); loadCanary(); loadReplay(); loadBaseline(); }
  else if (tab === "account") { lastLedgerAt = 0; loadLedger(); loadUsers(); }
  else showTab(tab);
}
function saveAcct() {
  const s = $("d_acct");
  if (s) localStorage.setItem("pitlane_acct", s.value);
  renderAcctKpis();
  estTicket();
}

/* ---------- product workspace: futures, stocks, HK, options, ETF, bonds, US ---------- */
function isProductTab(k) { return PRODUCT_TABS.indexOf(k) >= 0; }
function productInstruments() {
  return productClass ? instruments.filter((i) => i.class === productClass) : instruments.slice();
}
function productSavedKey() {
  return "pitlane_product_" + (productClass || "all");
}
function productTitleKey(cls) {
  if (!cls) return "tabProduct";
  return { future: "tabFuture", astock: "tabStock", hkstock: "tabHk", option: "tabOption",
           etf: "tabEtf", bond: "tabBond", usstock: "tabUs", credit: "creditTitle" }[cls] || "classQuotes";
}
function applyProductMode() {
  const creditMode = productClass === "credit";
  document.querySelectorAll("#p-product .pr-std").forEach((el) => el.classList.toggle("hidden", creditMode));
  document.querySelectorAll("#p-product .pr-credit").forEach((el) => el.classList.toggle("hidden", !creditMode));
}
function acctOptionsHtml() {
  return accounts.length ? accounts.map((a) =>
    '<option value="' + esc(a.id) + '">' + esc(a.id) + " · " + esc(a.name || "") + " · " + esc(a.ccy) +
    " " + money(a.cash) + "</option>").join("") : '<option value="">-</option>';
}
function fillAcctSelect(sel, savedKey) {
  if (!sel) return;
  const cur = sel.value;
  sel.innerHTML = acctOptionsHtml();
  const saved = localStorage.getItem(savedKey);
  if (saved && accounts.some((a) => a.id === saved)) sel.value = saved;
  else if (cur && accounts.some((a) => a.id === cur)) sel.value = cur;
}
function updateProductTitle() {
  const el = $("pr_title");
  if (el) el.textContent = t(productTitleKey(productClass));
  if ($("pr_class")) $("pr_class").value = productClass;
}
function fillProductSelectors() {
  const sel = $("pr_name");
  if (!sel) return;
  const cur = sel.value;
  const list = productInstruments();
  sel.innerHTML = list.length ? list.map((i) =>
    '<option value="' + i.name + '">' + esc(instLabel(i)) + " · " + esc(clsName(i.class)) + "</option>").join("")
    : '<option value="">-</option>';
  const saved = localStorage.getItem(productSavedKey());
  if (cur && [...sel.options].some((o) => o.value === cur)) sel.value = cur;
  else if (saved && [...sel.options].some((o) => o.value === saved)) sel.value = saved;
  fillAcctSelect($("pr_acct"), "pitlane_acct");
}
function selectProductClass(cls) {
  productClass = cls || "";
  localStorage.setItem("pitlane_product_class", productClass);
  lastPrDepth = null;
  prDepthBlocked = 0;
  updateProductTitle();
  fillProductSelectors();
  renderProductAll();
  if (productClass === "credit") loadCreditPage();
  else loadProductDepth();
  loadBorrow();
}
function openProduct(cls) {
  productClass = cls || "";
  localStorage.setItem("pitlane_product_class", productClass);
  lastPrDepth = null;
  prDepthBlocked = 0;
  updateProductTitle();
  fillProductSelectors();
  renderProductAll();
  if (productClass === "credit") loadCreditPage();
  else loadProductDepth();
  loadBorrow();
}
// Small inline phase chip for a quote row: nothing while continuous trading is
// open, so the list stays quiet on a normal day.
function phaseChip(name) {
  const p = phaseOf(name);
  if (!p || !phaseGated(p) || p.kind === "continuous") return "";
  const cls = p.order ? "ph warn" : "ph off";
  return ' <span class="' + cls + '">' + esc(phName(p.kind)) + '</span>';
}
function renderProductAll() {
  updateProductTitle();
  applyProductMode();
  if (productClass === "credit") {
    renderCreditPage();
    if ($("pr_meta") && creditAccounts) $("pr_meta").textContent = creditAccounts.length + " " + t("acct");
    return;
  }
  fillProductSelectors();
  renderProductQuotes();
  renderProductStatus();
  renderProductTicket();
}
function renderProductQuotes() {
  if (productClass === "credit") return;
  const i = productSelected();
  const stats = $("pr_stats");
  if (!i) {
    if (stats) stats.innerHTML = '<div class="empty">' + t("quoteNeedPick") + "</div>";
    if ($("pr_qmeta")) $("pr_qmeta").textContent = "";
    if ($("pr_meta")) $("pr_meta").textContent = productInstruments().length + " " + t("symbol");
    return;
  }
  const q = quoteOf(i.name);
  if (stats) stats.innerHTML = quoteStatCells(q);
  if ($("pr_qmeta")) $("pr_qmeta").innerHTML = esc(instLabel(i)) + phaseChip(i.name);
  if ($("pr_meta")) $("pr_meta").textContent = instLabel(i);
}
function selectProductInstrument(name) {
  const sel = $("pr_name");
  if (!sel) return;
  const n = String(Number(name));
  if (!(Number(n) > 0)) return;
  if ($("pr_find")) $("pr_find").value = "";
  hideSymbolHits("pr_hits");
  fillProductSelectors();
  if ([...sel.options].some((o) => o.value === n)) sel.value = n;
  else {
    const opt = document.createElement("option");
    opt.value = n;
    const inst = instrMap[n];
    opt.textContent = inst ? instLabel(inst) : ("#" + n);
    sel.appendChild(opt);
    sel.value = n;
  }
  localStorage.setItem(productSavedKey(), n);
  lastPrDepth = null;
  prDepthBlocked = 0;
  lastQuotesAt = 0;
  loadQuotes();
  renderProductQuotes();
  renderProductTicket();
  loadProductDepth();
}
function savePrAcct() {
  if ($("pr_acct")) localStorage.setItem("pitlane_acct", $("pr_acct").value);
  renderProductQuotes();
  renderProductStatus();
  prEstTicket();
}
function productSelected() {
  const sel = $("pr_name");
  if (!sel || !sel.value) return null;
  const n = Number(sel.value);
  if (!(n > 0)) return null;
  if (instrMap[String(n)]) return instrMap[String(n)];
  const opt = sel.selectedOptions && sel.selectedOptions[0];
  return { name: n, code: opt ? String(opt.textContent || "").split(" · ")[0] : ("#" + n),
           class: productClass || "other", ccy: "", tick: 1, mult: 1, margin_ppm: 0, fee_ppm: 0, short: 0, gw: "" };
}
function renderProductTicket() {
  if (productClass === "credit") return;
  const i = productSelected();
  const info = $("pr_info");
  if (!i) {
    if (info) info.innerHTML = '<div class="empty">' + t("productEmpty") + "</div>";
    if ($("pr_book")) $("pr_book").innerHTML = "";
    if ($("pr_est")) $("pr_est").textContent = "";
    renderOptionMeta(null);
    return;
  }
  if (info) {
    const rows = [
      [t("instrument"), esc(instLabel(i))], [t("category"), esc(clsName(i.class))],
      [t("clearCcy"), esc(i.ccy)], [t("tickSize"), px6(i.tick)], [t("multiplier"), fmt(i.mult)],
      [t("margin"), ((Number(i.margin_ppm) || 0) / 1e4).toFixed(2) + "%"],
      [t("fee"), ((Number(i.fee_ppm) || 0) / 1e4).toFixed(2) + "%"],
      [t("shortFlag"), Number(i.short) > 0 ? t("on") : t("off")], [t("gateway"), esc(i.gw || "-")]
    ];
    if (i.class === "option" || Number(i.exercise) === 1) {
      rows.push([t("optUnderlying"), esc(i.underlying || "-")]);
      rows.push([t("optStrike"), Number(i.strike) > 0 ? px6(i.strike) : "-"]);
      rows.push([t("optExpiry"), esc(i.expiry || "-")]);
      const ot = String(i.opt_type || "");
      rows.push([t("optType"), ot === "call" ? t("optTypeCall") : ot === "put" ? t("optTypePut") : "-"]);
    }
    info.innerHTML = "<table><tbody>" + rows.map((r) =>
      "<tr><td>" + r[0] + "</td><td>" + r[1] + "</td></tr>").join("") + "</tbody></table>";
  }
  if ($("pr_hedge_row")) $("pr_hedge_row").style.display = (i.class === "future" || i.class === "option") ? "" : "none";
  renderOptionMeta(i);
  renderProductBook();
  prEstTicket();
}
function renderOptionMeta(i) {
  const box = $("pr_opt");
  if (!box) return;
  const isOpt = i && (i.class === "option" || Number(i.exercise) === 1);
  box.classList.toggle("hidden", !isOpt);
  if (!isOpt) return;
  const typ = String(i.opt_type || "");
  const typName = typ === "call" ? t("optTypeCall") : typ === "put" ? t("optTypePut") : (typ || "-");
  const parts = [];
  if (i.underlying) parts.push(t("optUnderlying") + " " + i.underlying);
  if (Number(i.strike) > 0) parts.push(t("optStrike") + " " + px6(i.strike));
  if (i.expiry) parts.push(t("optExpiry") + " " + i.expiry);
  parts.push(t("optType") + " " + typName);
  const acctId = $("pr_acct") ? $("pr_acct").value : "";
  let longQty = 0;
  for (const p of ((lastStatus && lastStatus.pos) || [])) {
    if (Number(p.name) !== Number(i.name)) continue;
    if (acctId && acctLabel(p.acct) !== acctId) continue;
    const q = (Number(p.today) || 0) + (Number(p.yday) || 0);
    if (q > 0) longQty += q;
  }
  parts.push(t("optLongQty") + " " + fmt(longQty));
  if ($("pr_opt_meta")) $("pr_opt_meta").textContent = parts.join(" · ");
}
function hasRung(rows) {
  const src = rows || [];
  for (let i = 0; i < src.length; ++i) {
    if ((Number(src[i][0]) || 0) > 0 || (Number(src[i][1]) || 0) > 0) return true;
  }
  return false;
}
function tenRungs(rows) {
  const src = rows || [];
  const out = [];
  for (let i = 0; i < 10; ++i) out.push(src[i] || [0, 0]);
  return out;
}
function renderProductBook() {
  if (productClass === "credit") return;
  const box = $("pr_book");
  if (!box) return;
  const i = productSelected();
  const f = (x) => (x / 1e4).toFixed(4);
  const d = lastPrDepth && i && Number(lastPrDepth.name) === Number(i.name) ? lastPrDepth : null;
  if (d && (hasRung(d.bids) || hasRung(d.asks))) {
      box.innerHTML = depthTableHtml(d, "product");
    applyBook3D();
    return;
  }
  const q = i ? quoteOf(i.name) : null;
  box.innerHTML = q && Number(q.has) !== 0
    ? '<table><tbody><tr class="buy qrow" onclick="pickBookPrice(' + Number(q.bid) + ',2,\'product\')"><td>' +
      t("bid1") + '</td><td>' + f(q.bid) + '</td><td>' + fmt(q.bid_qty) +
      '</td></tr><tr class="sell qrow" onclick="pickBookPrice(' + Number(q.ask) + ',1,\'product\')"><td>' +
      t("ask1") + '</td><td>' + f(q.ask) + '</td><td>' + fmt(q.ask_qty) +
      '</td></tr></tbody></table>'
    : '<div class="empty">' + t("noQuote") + "</div>";
  applyBook3D();
}
function toggleBook3D() {
  book3d = !book3d;
  localStorage.setItem("pitlane_book3d", book3d ? "1" : "0");
  applyBook3D();
}
function applyBook3D() {
  const cv = $("pr_book3d"), btn = $("pr_3d_btn");
  if (cv) cv.classList.toggle("hidden", !book3d);
  if (btn) btn.classList.toggle("active", book3d);
  if (book3d) drawBook3D();
}
// Cumulative depth chart: bids and asks step outward from the spread, so both the
// price range and the resting size are readable without a 3D projection.
function drawBook3D() {
  const cv = $("pr_book3d");
  if (!cv || !book3d) return;
  const i = productSelected();
  const d = lastPrDepth && i && Number(lastPrDepth.name) === Number(i.name) ? lastPrDepth : null;
  const w = Math.max(220, Math.round(cv.getBoundingClientRect().width || 300)), h = 180;
  const dpr = window.devicePixelRatio || 1;
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
  }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  const css = getComputedStyle(document.documentElement);
  const ok = css.getPropertyValue("--ok").trim() || "#3fb950";
  const bad = css.getPropertyValue("--bad").trim() || "#f85149";
  const line = css.getPropertyValue("--line").trim() || "#2a3545";
  const muted = "#8b98a9";
  g.fillStyle = "#0e141b";
  g.fillRect(0, 0, w, h);
  g.strokeStyle = line;
  g.globalAlpha = 0.5;
  for (let k = 1; k < 4; ++k) {
    const y = h - (k * h) / 5;
    g.beginPath();
    g.moveTo(12, y);
    g.lineTo(w - 12, y);
    g.stroke();
  }
  g.globalAlpha = 1;
  const q = i ? quoteOf(i.name) : null;
  let rawB = [], rawA = [];
  if (d && d.bids) rawB = d.bids.slice(0, 24);
  if (d && d.asks) rawA = d.asks.slice(0, 24);
  if (!rawB.length && !rawA.length && q && Number(q.has) !== 0) {
    rawB = [[Number(q.bid) || 0, Number(q.bid_qty) || 0]];
    rawA = [[Number(q.ask) || 0, Number(q.ask_qty) || 0]];
  }
  const cumulate = (rows) => {
    let c = 0;
    const out = [];
    for (let k = 0; k < rows.length; ++k) {
      const px = Number(rows[k][0]) || 0;
      if (px <= 0) continue;
      c += Math.max(0, Number(rows[k][1]) || 0);
      out.push({ px, cum: c });
    }
    return out;
  };
  const bids = cumulate(rawB), asks = cumulate(rawA);
  if (!bids.length && !asks.length) {
    g.fillStyle = muted;
    g.font = "12px 'IBM Plex Sans', sans-serif";
    g.textAlign = "center";
    g.fillText(t("noQuote"), w / 2, h / 2);
    return;
  }
  // A paper book often publishes only the best bid and ask. Two bars show the
  // sizes and the spread instead of leaving a cumulative chart almost empty.
  if (bids.length <= 1 && asks.length <= 1) {
    const padL = 36, padR = 10, padT = 14, padB = 20;
    const base = h - padB, plotH = base - padT, plotW = w - padL - padR;
    const maxQ = Math.max(bids.length ? bids[0].cum : 0, asks.length ? asks[0].cum : 0, 1);
    const bw = Math.min(72, plotW * 0.22);
    const last = d ? Number(d.last) : (q ? Number(q.last) : 0);
    const bar = (cx, row, color) => {
      const bh = Math.max(3, (row.cum / maxQ) * plotH * 0.82);
      const x = cx - bw / 2;
      g.fillStyle = color;
      g.globalAlpha = 0.28;
      g.fillRect(x, base - bh, bw, bh);
      g.globalAlpha = 1;
      g.strokeStyle = color;
      g.lineWidth = 1.2;
      g.strokeRect(x, base - bh, bw, bh);
      g.fillStyle = "#e7ecf3";
      g.font = "10px sans-serif";
      g.textAlign = "center";
      g.fillText(Math.round(row.cum) + " @ " + (row.px / 1e4).toFixed(4), cx, base - bh - 5);
    };
    if (bids.length) bar(padL + plotW * 0.28, bids[0], ok);
    if (asks.length) bar(padL + plotW * 0.72, asks[0], bad);
    if (bids.length && asks.length && asks[0].px > bids[0].px) {
      g.fillStyle = "#c9d3df";
      g.font = "10px sans-serif";
      g.textAlign = "center";
      g.fillText(t("spreadLabel") + " " + ((asks[0].px - bids[0].px) / 1e4).toFixed(4),
                 padL + plotW / 2, padT - 3);
    }
    g.textAlign = "left";
    g.fillStyle = ok;
    g.fillText(t("bid1"), 8, padT + 2);
    g.textAlign = "right";
    g.fillStyle = bad;
    g.fillText(t("ask1"), w - 8, padT + 2);
    g.fillStyle = "#e7ecf3";
    g.font = "12px 'IBM Plex Sans', sans-serif";
    g.textAlign = "center";
    g.fillText((i ? instLabel(i) : "") + (last ? "  " + (last / 1e4).toFixed(4) : ""), w / 2, h - 6);
    return;
  }
  let loPx, hiPx;
  if (bids.length && asks.length) {
    loPx = bids[bids.length - 1].px;
    hiPx = asks[asks.length - 1].px;
  } else if (bids.length) {
    loPx = bids[bids.length - 1].px;
    hiPx = bids[0].px;
  } else {
    loPx = asks[0].px;
    hiPx = asks[asks.length - 1].px;
  }
  if (hiPx <= loPx) hiPx = loPx + 1;
  const bestB = bids.length ? bids[0].px : 0;
  const bestA = asks.length ? asks[0].px : 0;
  let maxCum = 1;
  for (let k = 0; k < bids.length; ++k) if (bids[k].cum > maxCum) maxCum = bids[k].cum;
  for (let k = 0; k < asks.length; ++k) if (asks[k].cum > maxCum) maxCum = asks[k].cum;
  const padL = 36, padR = 10, padT = 14, padB = 20;
  const base = h - padB, plotH = base - padT, plotW = w - padL - padR;
  const xOf = (px) => padL + ((px - loPx) / (hiPx - loPx)) * plotW;
  const yOf = (c) => base - (c / maxCum) * plotH;
  g.strokeStyle = line;
  g.fillStyle = muted;
  g.font = "10px sans-serif";
  g.textAlign = "right";
  for (let k = 0; k <= 2; ++k) {
    const c = (maxCum * k) / 2, yy = yOf(c);
    g.globalAlpha = 0.4;
    g.beginPath();
    g.moveTo(padL, yy);
    g.lineTo(w - padR, yy);
    g.stroke();
    g.globalAlpha = 1;
    g.fillText(String(Math.round(c)), padL - 6, yy + 3);
  }
  if (bids.length && asks.length && bestA > bestB) {
    g.fillStyle = "#18202b";
    g.fillRect(xOf(bestB), padT, Math.max(1, xOf(bestA) - xOf(bestB)), plotH);
    g.strokeStyle = line;
    g.setLineDash([3, 3]);
    g.beginPath();
    g.moveTo(xOf(bestB), padT);
    g.lineTo(xOf(bestB), base);
    g.moveTo(xOf(bestA), padT);
    g.lineTo(xOf(bestA), base);
    g.stroke();
    g.setLineDash([]);
  }
  const sideArea = (rows, color) => {
    if (!rows.length) return;
    g.beginPath();
    g.moveTo(xOf(rows[0].px), base);
    for (let k = 0; k < rows.length; ++k) {
      const x = xOf(rows[k].px), y = yOf(rows[k].cum);
      g.lineTo(x, y);
      if (k + 1 < rows.length) g.lineTo(xOf(rows[k + 1].px), y);
    }
    g.lineTo(xOf(rows[rows.length - 1].px), base);
    g.closePath();
    g.globalAlpha = 0.22;
    g.fillStyle = color;
    g.fill();
    g.globalAlpha = 1;
    g.strokeStyle = color;
    g.lineWidth = 1.5;
    g.stroke();
  };
  sideArea(bids, ok);
  sideArea(asks, bad);
  const last = d ? Number(d.last) : (q ? Number(q.last) : 0);
  g.fillStyle = "#e7ecf3";
  g.font = "12px 'IBM Plex Sans', sans-serif";
  g.textAlign = "center";
  g.fillText((i ? instLabel(i) : "") + (last ? "  " + (last / 1e4).toFixed(4) : ""), w / 2, h - 6);
  g.font = "10px sans-serif";
  g.fillStyle = muted;
  g.textAlign = "left";
  g.fillText((loPx / 1e4).toFixed(4), padL, base + 14);
  g.textAlign = "right";
  g.fillText((hiPx / 1e4).toFixed(4), w - padR, base + 14);
  if (bids.length && asks.length && bestA > bestB) {
    g.fillStyle = "#c9d3df";
    g.textAlign = "center";
    g.fillText(t("spreadLabel") + " " + ((bestA - bestB) / 1e4).toFixed(4),
               (xOf(bestB) + xOf(bestA)) / 2, padT - 3);
  }
  g.textAlign = "left";
  g.fillStyle = ok;
  g.fillText(t("bid1"), 8, padT + 2);
  g.textAlign = "right";
  g.fillStyle = bad;
  g.fillText(t("ask1"), w - 8, padT + 2);
}
window.addEventListener("resize", () => { if (book3d) drawBook3D(); drawEquityCurve(); });
async function loadProductDepth() {
  if (!has(P.MARKET) || productClass === "credit") return;
  const i = productSelected();
  if (!i) { lastPrDepth = null; renderProductBook(); return; }
  if (Date.now() < prDepthBlocked) return;
  try {
    const r = await api("/api/depth?name=" + i.name);
    if (r.ok) {
      const d = await r.json();
      lastPrDepth = Number(d.name) === Number(i.name) ? d : null;
    } else {
      lastPrDepth = null;
      prDepthBlocked = Date.now() + 30000;
    }
  } catch (e) { lastPrDepth = null; prDepthBlocked = Date.now() + 30000; }
  renderProductBook();
}
function renderProductStatus() {
  if (productClass === "credit") return;
  const list = productInstruments();
  const names = new Set(list.map((i) => Number(i.name)));
  const pos = ((lastStatus && lastStatus.pos) || []).filter((p) => names.has(Number(p.name)));
  if ($("pr_pos")) {
    let sumU = 0;
    const rows = pos.map((p) => {
      const today = Number(p.today) || 0, yday = Number(p.yday) || 0;
      const net = today + yday, side = net >= 0 ? 1 : 2, qty = Math.abs(net);
      const acctId = acctLabel(p.acct);
      sumU += Number(p.unrealized) || 0;
      const act = has(P.TRADE) && qty > 0
        ? '<div class="pos-act"><button class="sm" onclick="event.stopPropagation();closePos(' + p.name + ',\'' + esc(acctId) + '\',' + qty + ',' + side +
          ')">' + t("posClose") + '</button><button class="sm" onclick="event.stopPropagation();reversePos(' + p.name + ',\'' + esc(acctId) + '\',' + qty +
          ',' + side + ')">' + t("posReverse") + '</button></div>' : "";
      const sellable = Number(p.sellable);
      return '<tr class="qrow" onclick="selectProductInstrument(' + p.name + ')"><td>' +
        esc(instLabel(instrMap[String(p.name)] || { name: p.name })) + "</td><td>" + esc(acctId) +
        "</td><td>" + fmt(today) + "</td><td>" + fmt(yday) + "</td><td>" +
        (sellable >= 0 ? fmt(sellable) : "-") + "</td><td>" + px6(p.avg_px) + '</td><td class="' +
        (Number(p.unrealized) < 0 ? "down" : Number(p.unrealized) > 0 ? "up" : "") + '">' + yuan(p.unrealized) +
        "</td><td>" + act + "</td></tr>";
    });
    $("pr_pos").innerHTML = rows.length ? rows.join("") : '<tr><td colspan="7" class="empty">' + t("flat") + "</td></tr>";
    if ($("pr_pos_foot")) $("pr_pos_foot").innerHTML = rows.length
      ? '<tr><th>' + t("posTotal") + '</th><td></td><td></td><td></td><td></td><td></td><td class="' +
        (sumU < 0 ? "down" : sumU > 0 ? "up" : "") + '">' + money(sumU) + "</td><td></td></tr>" : "";
    if ($("pr_posmeta")) $("pr_posmeta").textContent = rows.length + " " + t("contracts");
  }
  if ($("pr_orders")) {
    const rows = ((lastStatus && lastStatus.orders) || []).filter((o) => names.has(Number(o.name))).slice().reverse();
    $("pr_orders").innerHTML = rows.length ? rows.map((o) => {
      const qty = Number(o.qty) || 0, filled = Number(o.filled) || 0;
      const pct = qty > 0 ? Math.max(0, Math.min(100, Math.round(filled * 100 / qty))) : 0;
      const sideCls = o.side === 1 ? "up" : o.side === 2 ? "down" : "";
      return "<tr><td>" + o.tag + "</td><td>" + o.name + '</td><td class="' + sideCls + '">' +
        (o.side === 1 ? t("buy") : o.side === 2 ? t("sell") : o.side) + "</td><td>" +
        (PHASE[o.phase] ? t(PHASE[o.phase]) : o.phase) +
        (Number(o.src) === 1 ? ' <span class="pill">AUTO</span>' : "") + "</td><td>" + fmt(qty) + "</td><td>" + fmt(filled) +
        '</td><td><div class="fillbar"><i class="' + (pct >= 100 ? "full" : "") + '" style="width:' + pct +
        '%"></i></div></td><td>' + px6(o.px) + "</td><td>" + cancelBtn(o) + "</td></tr>";
    }).join("") : '<tr><td colspan="9" class="empty">' + t("noOrders") + "</td></tr>";
    if ($("pr_ordmeta")) $("pr_ordmeta").textContent = rows.length + " " + t("contracts");
  }
  const cur = productSelected();
  if (cur) renderOptionMeta(cur);
}
async function loadExerciseLog() {
  if (!has(P.MARKET)) return;
  if (Date.now() - lastExecAt < 800) return;
  lastExecAt = Date.now();
  try {
    const r = await api("/api/exercise");
    if (!r.ok) return;
    const j = await r.json();
    lastExecs = j.rows || [];
    renderExerciseLog();
  } catch (e) { /* keep the last log */ }
}
function renderExerciseLog() {
  if (!$("pr_exec")) return;
  const rows = lastExecs.slice().reverse().slice(0, 30);
  const ST = { 1: "optStateSubmitted", 2: "optStateWorking", 3: "optStateDone", 4: "optStateRejected" };
  $("pr_exec").innerHTML = rows.length ? rows.map((x) => {
    const inst = instrMap[String(x.name)] || { name: x.name, code: "#" + x.name };
    const cls = Number(x.phase) === 3 ? "up" : Number(x.phase) === 4 ? "down" : "";
    return "<tr><td>" + x.tag + "</td><td>" + esc(instLabel(inst)) + "</td><td>" +
      (Number(x.kind) === 2 ? t("optActionAband") : t("optActionExec")) + "</td><td>" + fmt(x.qty) +
      '</td><td class="' + cls + '">' + t(ST[Number(x.phase)] || "optStateSubmitted") +
      "</td><td>" + esc(x.msg || "") + "</td><td>" + hhmmss(x.ts) + "</td></tr>";
  }).join("") : '<tr><td colspan="7" class="empty">-</td></tr>';
  if ($("pr_execmeta")) $("pr_execmeta").textContent = rows.length + " " + t("contracts");
}
async function sendExercise(action) {
  const i = productSelected();
  if (!i) { toast(t("noInstrument"), false); return; }
  if (!(i.class === "option" || Number(i.exercise) === 1)) { toast(t("optOnlyOption"), false); return; }
  const isAb = action === "abandon";
  const qty = Math.max(1, Math.floor(num("pr_qty") || 1));
  if (!confirm((isAb ? t("optConfirmAband") : t("optConfirmExec")) + "\n" + instLabel(i) + " × " + qty)) return;
  const body = { name: Number(i.name), qty, action: isAb ? "abandon" : "exercise", hedge: num("pr_hedge") || 0 };
  const acct = $("pr_acct") ? $("pr_acct").value : "";
  if (acct) body.acct = acct;
  const r = await call("/api/exercise", body, isAb ? t("optAbandon") : t("optExercise"));
  if ($("pr_exer_msg")) {
    $("pr_exer_msg").textContent = r && r.ok
      ? ((isAb ? t("optAbandon") : t("optExercise")) + " #" + ((r.j && r.j.seq) || ""))
      : ((r && r.j && r.j.msg) || "");
  }
  setTimeout(loadExerciseLog, 250);
}
function prBumpQty(d) {
  const el = $("pr_qty");
  if (!el) return;
  el.value = String(Math.max(1, Number(el.value || 1) + d));
  prEstTicket();
}
function prSetQty(v) {
  const el = $("pr_qty");
  if (!el) return;
  if (v < 0) {
    const i = productSelected();
    const q = i ? Math.abs(sellableQty(i.name, $("pr_acct") ? $("pr_acct").value : "")) : 0;
    if (!q) { toast(t("sellableHint"), false); return; }
    el.value = String(q);
  } else {
    el.value = String(v);
  }
  prEstTicket();
}
function prQuickPrice(mode) {
  const el = $("pr_px");
  const i = productSelected();
  if (!el || !i) return;
  if (mode === "opp") { el.value = "0"; prEstTicket(); return; }
  const q = quoteOf(i.name);
  let px = 0;
  if (q && Number(q.has) !== 0) {
    px = mode === "bid" ? q.bid : mode === "ask" ? q.ask : mode === "last" ? q.last
      : mode === "upper" ? (lastPrDepth && lastPrDepth.upper) : mode === "lower" ? (lastPrDepth && lastPrDepth.lower) : 0;
  }
  if (!(px > 0)) { toast(t("noQuote"), false); return; }
  el.value = (Number(px) / 1e4).toFixed(4);
  prEstTicket();
}
function prEstTicket() {
  const out = $("pr_est");
  if (!out) return;
  const i = productSelected();
  if (!i) { out.textContent = ""; return; }
  const q = quoteOf(i.name);
  const qty = num("pr_qty");
  let px = num("pr_px") * 1e4;
  if (!(px > 0) && q && Number(q.has) !== 0) px = Number($("pr_side").value) === 1 ? q.ask : q.bid;
  const mult = Number(i.mult) || 1;
  const notional = qty * (px / 1e4) * mult;
  const margin = notional * (Number(i.margin_ppm) || 0) / 1e6;
  out.textContent = t("estNotional") + " " + notional.toFixed(2) + " · " + t("estMargin") + " " + margin.toFixed(2);
  applyTifChoices($("pr_tif"), i.name);
  applyTicketPhase("pr", i.name, num("pr_px"), num("pr_pxmode"));
}
async function sendProductOrder(ev) {
  ev.preventDefault();
  const i = productSelected();
  const qty = num("pr_qty");
  if (!i) { toast(t("noInstrument"), false); return false; }
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  const raw = num("pr_px");
  const shut = sessionRefusal(i.name);
  if (shut) { toast(t("sessNoOrder") + " · " + shut, false); return false; }
  if (needsLimitPrice(i.name, num("pr_pxmode"))) { toast(t("sessNeedPx"), false); return false; }
  const beyond = await refuseBeyondLimit(i.name, num("pr_side"), raw, num("pr_pxmode"));
  if (beyond) { toast(beyond, false); return false; }
  if (!$("pr_confirm") || $("pr_confirm").checked) {
    if (!confirmTicket(i.name, num("pr_side"), qty, raw, "")) return false;
  }
  const body = { name: Number(i.name), side: num("pr_side"), off: num("pr_off"), qty,
    px: raw > 0 ? Math.round(raw * 1e4) : 0, hedge: num("pr_hedge"), px_mode: num("pr_pxmode"), tif: num("pr_tif") };
  const acct = $("pr_acct") ? $("pr_acct").value : "";
  if (acct) body.acct = acct;
  call("/api/order", body, t("order"));
  return false;
}
/* ---------- margin trading and securities credit ---------- */
async function loadCreditPage() {
  try {
    const r = await api("/api/credit");
    if (!r.ok) return;
    const j = await r.json();
    creditAccounts = j.accounts || [];
    renderCreditPage();
  } catch (e) { /* keep the last view */ }
}
function renderCreditPage() {
  fillAcctSelect($("cr_acct"), "pitlane_credit_acct");
  const id = $("cr_acct") ? $("cr_acct").value : "";
  const list = creditAccounts.length ? creditAccounts : [];
  const c = list.find((x) => x.id === id) || list[0];
  const kbox = $("cr_kpis");
  if (kbox) {
    kbox.innerHTML = c
      ? kpi(t("creditAsset"), esc(c.ccy) + " " + fmt(c.asset_balance)) +
        kpi(t("creditDebt"), fmt(c.total_debt)) +
        kpi(t("creditRatio"), (Number(c.assure_ratio_ppm) / 1e4).toFixed(2) + "%") +
        kpi(t("creditFinance"), fmt(c.finance_left) + " / " + fmt(c.finance_quota)) +
        kpi(t("creditShort"), fmt(c.shortsell_left) + " / " + fmt(c.shortsell_quota)) +
        kpi(t("creditLongShort"), fmt(c.long_qty) + " / " + fmt(c.short_qty))
      : kpi(t("creditTitle"), t("noCredit"));
  }
  const box = $("cr_cards");
  if (box) {
    box.innerHTML = list.length ? '<table><thead><tr><th>' + t("acct") + "</th><th>" + t("creditSrc") +
      "</th><th>" + t("creditAsset") + "</th><th>" + t("creditDebt") + "</th><th>" + t("creditRatio") +
      "</th><th>" + t("creditFinance") + "</th><th>" + t("creditShort") + "</th><th>" + t("creditLongShort") +
      "</th></tr></thead><tbody>" + list.map((x) =>
        "<tr><td>" + esc(x.id) + " <span class=\"hint\">" + esc(x.class || "") + "</span></td><td>" +
        esc(creditSourceName(x.source)) + "</td><td>" + fmt(x.asset_balance) + "</td><td>" + fmt(x.total_debt) +
        "</td><td>" + (Number(x.assure_ratio_ppm) / 1e4).toFixed(2) + "%</td><td>" + fmt(x.finance_left) + " / " +
        fmt(x.finance_quota) + "</td><td>" + fmt(x.shortsell_left) + " / " + fmt(x.shortsell_quota) + "</td><td>" +
        fmt(x.long_qty) + " / " + fmt(x.short_qty) + "</td></tr>").join("") + "</tbody></table>"
      : '<div class="empty">' + t("noCredit") + "</div>";
    if ($("cr_meta")) $("cr_meta").textContent = list.length + " " + t("acct");
  }
  if (tab === "product" && productClass === "credit" && $("pr_meta"))
    $("pr_meta").textContent = list.length + " " + t("acct");
  renderCreditTicket();
}
// The credit account the ticket is working, and whether it has any terms at
// all. A missing row means the counter never reported credit or an operator
// never entered it, so the ticket must not pretend the business is available.
function creditTermsOf() {
  const id = $("cr_acct") ? $("cr_acct").value : "";
  const list = creditAccounts.length ? creditAccounts : [];
  return list.find((x) => x.id === id) || list[0] || {};
}
function creditReady() {
  const t = creditTermsOf();
  return !!t.id && Number(t.source) !== 0;
}
function creditInstruments() {
  const stocks = instruments.filter((i) => i.class === "astock" || !i.class);
  return stocks.length ? stocks : instruments;
}
function fillCreditNames() {
  const sel = $("cr_name");
  if (!sel) return;
  const cur = sel.value;
  if (sel.options.length && sel.options[0].value &&
      [...sel.options].some((o) => instruments.some((i) => String(i.name) === o.value))) {
    return;
  }
  const list = creditInstruments();
  sel.innerHTML = list.length ? list.map((i) =>
    '<option value="' + i.name + '">' + esc(instLabel(i)) + " · " + esc(clsName(i.class)) + "</option>").join("")
    : '<option value="">-</option>';
  const saved = localStorage.getItem("pitlane_credit_symbol");
  if (cur && [...sel.options].some((o) => o.value === cur)) sel.value = cur;
  else if (saved && [...sel.options].some((o) => o.value === saved)) sel.value = saved;
}
function renderCreditQuote() {
  const box = $("cr_quote");
  if (!box) return;
  const n = num("cr_name");
  if (!(n > 0)) {
    box.innerHTML = '<div class="empty">' + t("quoteNeedPick") + "</div>";
    return;
  }
  box.innerHTML = quoteStatCells(quoteOf(n));
}
function selectCreditInstrument(name) {
  const n = String(Number(name) || 0);
  if (!(Number(n) > 0)) return;
  if ($("cr_find")) $("cr_find").value = "";
  hideSymbolHits("cr_hits");
  fillCreditNames();
  const sel = $("cr_name");
  if (sel && [...sel.options].some((o) => o.value === n)) sel.value = n;
  localStorage.setItem("pitlane_credit_symbol", n);
  lastQuotesAt = 0;
  loadQuotes();
  renderCreditQuote();
  renderCreditTicket();
}
function renderCreditTicket() {
  fillCreditNames();
  renderCreditQuote();
  const biz = num("cr_biz");
  const side = (biz === 1 || biz === 3 || biz === 5) ? 1 : 2;
  if ($("cr_side")) $("cr_side").value = side === 1 ? t("buy") : t("sell");
  if ($("cr_acct")) localStorage.setItem("pitlane_credit_acct", $("cr_acct").value);
}
async function sendCreditOrder(ev) {
  ev.preventDefault();
  const qty = num("cr_qty");
  const name = num("cr_name");
  // Credit business needs an eligible account and, for a short sell, the share
  // available to borrow. Without either the counter would refuse the order, so
  // the ticket says why instead of letting it through.
  if (!creditReady()) { toast(t("creditNoFacility"), false); return false; }
  const biz = num("cr_biz");
  if (biz === 2 && creditTermsOf().shortsell_left < qty) {
    toast(t("creditQuotaShort") + " (" + fmt(creditTermsOf().shortsell_left) + ")", false);
    return false;
  }
  if (biz === 2) {
    const acctNum = creditAcctNum();
    const bq = borrowQty(acctNum, name);
    if (borrowRows.length && bq < qty) {
      toast(t("borrowQty") + " (" + fmt(bq) + ")", false);
      return false;
    }
  }
  if (!(name > 0)) { toast(t("noInstrument"), false); return false; }
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  const shut = sessionRefusal(name);
  if (shut) { toast(t("sessNoOrder") + " · " + shut, false); return false; }
  const side = (biz === 1 || biz === 3 || biz === 5) ? 1 : 2;
  const beyond = await refuseBeyondLimit(name, side, num("cr_px"), 0);
  if (beyond) { toast(beyond, false); return false; }
  // Credit offsets are fixed by the business, not chosen on the ticket: a
  // financing buy or a buy-to-cover opens, while a short sell or a sell-to-repay
  // reduces. Sending off=0 for all four would make the counter treat a repayment
  // as a fresh short.
  const off = biz === 1 || biz === 2 ? 0 : 1;
  const raw = num("cr_px");
  const body = { name, side, off, qty, biz, px: raw > 0 ? Math.round(raw * 1e4) : 0, px_mode: 0, tif: 2 };
  const acct = $("cr_acct") ? $("cr_acct").value : "";
  if (acct) body.acct = acct;
  if (!$("cr_confirm") || $("cr_confirm").checked) {
    if (!confirmTicket(name, side, qty, raw, biz === 2 ? t("creditShort") : "")) return false;
  }
  call("/api/order", body, t("creditTicket"));
  return false;
}

// The ticket searches the counter catalog (fetched by the trading gateway) and
// falls back to the configured names when the catalog is unavailable. An empty
// or purely numeric query stays local; anything else is a fuzzy server search,
// so typing "au 2612" or "黄金" lists the matching candidates. Quotes are not
// loaded until one instrument is picked.
let findTimer = 0;
let findSeq = 0;
let findTarget = "trade";
function searchClassOf(kind) {
  if (kind === "credit") return "astock";
  if (kind === "product") return productClass === "credit" ? "astock" : (productClass || "");
  return "";
}
function hideSymbolHits(id) {
  if ($(id)) { $(id).classList.add("hidden"); $(id).innerHTML = ""; }
}
function renderSymbolHits(id, list, kind) {
  const box = $(id);
  if (!box) return;
  if (!list.length) { hideSymbolHits(id); return; }
  box.classList.remove("hidden");
  box.innerHTML = list.slice(0, 20).map((m, idx) => {
    const value = m.name > 0 ? String(m.name) : ("sub:" + (m.code || ""));
    const bits = [];
    if (m.code) bits.push(m.code); else if (m.name) bits.push("#" + m.name);
    if (m.label && m.label !== m.code) bits.push(m.label);
    if (m.exchange) bits.push(m.exchange);
    if (m.class) bits.push(clsName(m.class));
    return '<button type="button" class="' + (idx === 0 ? "on" : "") +
      '" onclick="pickSymbolHit(\'' + kind + '\',\'' + String(value).replace(/'/g, "") + '\')">' +
      esc(bits.join(" · ")) + (m.name > 0 ? "" : " · " + esc(t("subscribeHint"))) + "</button>";
  }).join("");
}
function pickSymbolHit(kind, value) {
  if (String(value).indexOf("sub:") === 0) {
    subscribeInstrument(String(value).slice(4), kind);
    return;
  }
  const n = Number(value) || 0;
  if (kind === "product") selectProductInstrument(n);
  else if (kind === "credit") selectCreditInstrument(n);
  else selectTradeInstrument(n);
}
function fillDirectName() {
  findTarget = "trade";
  const q = (($("d_find") && $("d_find").value) || "").trim();
  if (!q || /^\d+$/.test(q)) {
    clearTimeout(findTimer);
    renderLocalNames();
    return;
  }
  clearTimeout(findTimer);
  findTimer = setTimeout(() => searchInstruments(q, "trade"), 180);
}
function fillProductFind() {
  findTarget = "product";
  const q = (($("pr_find") && $("pr_find").value) || "").trim();
  if (!q || /^\d+$/.test(q)) {
    clearTimeout(findTimer);
    fillProductSelectors();
    renderProductHitsLocal();
    return;
  }
  clearTimeout(findTimer);
  findTimer = setTimeout(() => searchInstruments(q, "product"), 180);
}
function fillCreditFind() {
  findTarget = "credit";
  const q = (($("cr_find") && $("cr_find").value) || "").trim();
  if (!q || /^\d+$/.test(q)) {
    clearTimeout(findTimer);
    fillCreditNames();
    renderCreditHitsLocal();
    return;
  }
  clearTimeout(findTimer);
  findTimer = setTimeout(() => searchInstruments(q, "credit"), 180);
}
function localMatchList(q, klass) {
  const needle = String(q || "").trim().toLowerCase();
  return instruments.filter((i) => (!klass || i.class === klass) &&
    (!needle || String(i.name) === needle || (i.code || "").toLowerCase().indexOf(needle) >= 0));
}
function renderProductHitsLocal() {
  const q = (($("pr_find") && $("pr_find").value) || "").trim();
  if (!q) { hideSymbolHits("pr_hits"); return; }
  renderSymbolHits("pr_hits", localMatchList(q, searchClassOf("product")), "product");
}
function renderCreditHitsLocal() {
  const q = (($("cr_find") && $("cr_find").value) || "").trim();
  if (!q) { hideSymbolHits("cr_hits"); return; }
  renderSymbolHits("cr_hits", localMatchList(q, "astock"), "credit");
}
function renderLocalNames() {
  const sel = $("d_name");
  if (!sel) return;
  if (!instruments.length) {
    sel.innerHTML = symbols.length
      ? symbols.map((s) => '<option value="' + s.name + '">' + esc(s.code || s.name) + " · #" + s.name +
          '</option>').join("")
      : '<option value="1">#1</option>';
    hideSymbolHits("d_hits");
    return;
  }
  const cur = sel.value || localStorage.getItem("pitlane_symbol") || "";
  const q = (($("d_find") && $("d_find").value) || "").trim().toLowerCase();
  sel.innerHTML = instruments.map((i) =>
    '<option value="' + i.name + '">' + (i.code ? esc(i.code) + " · #" + i.name : "#" + i.name) +
    '</option>').join("");
  if (cur && instruments.some((i) => String(i.name) === cur)) sel.value = cur;
  else sel.value = String(instruments[0].name);
  if (q) renderSymbolHits("d_hits", localMatchList(q, ""), "trade");
  else hideSymbolHits("d_hits");
}
async function searchInstruments(q, kind) {
  const seq = ++findSeq;
  const dest = kind || findTarget || "trade";
  try {
    const r = await api("/api/instruments/search?q=" + encodeURIComponent(q) + "&limit=20");
    if (!r.ok) { fallbackLocalSearch(dest); return; }
    const j = await r.json();
    if (seq !== findSeq) return;
    // Paper mode has no counter catalog; keep filtering the configured names.
    if (!j.ready) { fallbackLocalSearch(dest); return; }
    const klass = searchClassOf(dest);
    const matches = (j.matches || []).filter((m) => !klass || !m.class || m.class === klass);
    renderCandidates(matches, dest);
  } catch (e) { fallbackLocalSearch(dest); }
}
function fallbackLocalSearch(kind) {
  if (kind === "product") { fillProductSelectors(); renderProductHitsLocal(); }
  else if (kind === "credit") { fillCreditNames(); renderCreditHitsLocal(); }
  else renderLocalNames();
}
function renderCandidates(list, kind) {
  const dest = kind || "trade";
  const sel = dest === "product" ? $("pr_name") : dest === "credit" ? $("cr_name") : $("d_name");
  const hits = dest === "product" ? "pr_hits" : dest === "credit" ? "cr_hits" : "d_hits";
  if (!sel) return;
  if (!list.length) { hideSymbolHits(hits); return; }
  // Keep the working instrument on the ticket; search only fills the hit list.
  // Unsubscribed catalog hits stay pickable and subscribe on selection.
  for (const m of list) {
    const value = m.name > 0 ? String(m.name) : ("sub:" + m.code);
    if (![...sel.options].some((o) => o.value === value)) {
      const opt = document.createElement("option");
      opt.value = value;
      const bits = [];
      if (m.code) bits.push(m.code); else if (m.name) bits.push("#" + m.name);
      if (m.label && m.label !== m.code) bits.push(m.label);
      opt.textContent = bits.join(" · ") + (m.name > 0 ? "" : " · " + t("subscribeHint"));
      sel.appendChild(opt);
    }
  }
  renderSymbolHits(hits, list, dest);
}

let subPollSeq = 0;
async function subscribeInstrument(code, kind) {
  const dest = kind || "trade";
  const seq = ++subPollSeq;
  toast(t("subscribing") + " " + code, true);
  try {
    const r = await api("/api/instruments/subscribe", { method: "POST", body: JSON.stringify({ code }) });
    if (!r.ok) throw new Error("subscribe");
  } catch (e) {
    toast(t("subscribeFailed"), false);
    return;
  }
  for (let i = 0; i < 25; ++i) {
    await new Promise((res) => setTimeout(res, 300));
    if (seq !== subPollSeq) return;
    try {
      const r = await api("/api/instruments/search?q=" + encodeURIComponent(code) + "&limit=20");
      if (!r.ok) continue;
      const j = await r.json();
      const hit = (j.matches || []).find((m) => m.code === code && m.name > 0);
      if (!hit) continue;
      await loadInstruments();
      const chosen = instruments.find((x) => (x.code || "") === code);
      const target = chosen ? chosen.name : hit.name;
      if (dest === "product") selectProductInstrument(target);
      else if (dest === "credit") selectCreditInstrument(target);
      else selectTradeInstrument(target);
      return;
    } catch (e) { /* keep polling */ }
  }
  if (seq === subPollSeq) toast(t("subscribeFailed"), false);
}

// Releases one seat. The feed hides it immediately and recycles the row after
// a short grace, so a long scanning session does not exhaust the 1024 seats.
async function unsubscribeInstrument() {
  const name = Number(($("d_name") || {}).value || 0);
  if (!name) { toast(t("subscribeFailed"), false); return; }
  try {
    const r = await api("/api/instruments/unsubscribe", { method: "POST", body: JSON.stringify({ name }) });
    if (!r.ok) throw new Error("unsubscribe");
    toast(t("unsubscribed"), true);
    lastDepthAt = 0;
    loadDepth();
  } catch (e) {
    toast(t("unsubscribeFailed"), false);
  }
}

let lastDepthAt = 0;
function renderDepth(d) {
  lastDepth = d;
  const box = $("d_depth");
  if (!box) return;
  const f = (x) => (x / 1e4).toFixed(4);
  if (!d || (!hasRung(d.bids) && !hasRung(d.asks))) {
    box.innerHTML = '<div class="empty">' + t("depthEmpty") + "</div>";
    if ($("d_depth_meta")) $("d_depth_meta").textContent = "-";
    return;
  }
  box.innerHTML = depthTableHtml(d, "trade");
  if ($("d_depth_meta")) {
    const parts = [instLabel({ name: d.name, code: d.code })];
    if (d.status) parts.push(d.status);
    if ((d.prev_close || 0) > 0) parts.push(t("prevClose") + " " + f(d.prev_close));
    if ((d.upper || 0) > 0 || (d.lower || 0) > 0) {
      parts.push(t("upper") + " " + f(d.upper) + " / " + t("lower") + " " + f(d.lower));
    }
    parts.push(t("clickBookHint"));
    $("d_depth_meta").textContent = parts.join(" · ");
  }
}
// Paper mode has no gateway depth book, so show the best bid/ask from the quote
// ring instead of an empty depth panel.
function quoteDepth(n) {
  const q = quoteOf(n);
  if (!q || Number(q.has) === 0) return null;
  return { name: n, code: q.code, status: "", last: q.last, upper: 0, lower: 0,
           bids: Number(q.bid) > 0 ? [[q.bid, q.bid_qty]] : [],
           asks: Number(q.ask) > 0 ? [[q.ask, q.ask_qty]] : [] };
}
async function loadDepth() {
  if (!has(P.MARKET)) return;
  if (Date.now() - lastDepthAt < 500) return;
  lastDepthAt = Date.now();
  const n = $("d_name") ? Number($("d_name").value || 0) : 0;
  if (!(n > 0)) { renderDepth(null); return; }
  try {
    const r = await api("/api/depth?name=" + n);
    if (!r.ok) { renderDepth(quoteDepth(n)); return; }
    renderDepth(await r.json());
  } catch (e) { renderDepth(quoteDepth(n)); }
}

async function loadAccounts() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/accounts");
    if (!r.ok) return;
    const j = await r.json();
    accounts = j.accounts || [];
    fillAccounts();
  } catch (e) { /* keep */ }
}
function fillAccounts() {
  fillStratAcct();
  const sel = $("d_acct");
  if (!sel) return;
  const cur = sel.value;
  sel.innerHTML = accounts.length
    ? accounts.map((a) => '<option value="' + esc(a.id) + '">' + esc(a.id) + " · " + esc(a.name) +
        " · " + esc(a.ccy) + " " + money(a.cash) + (uniHasMulti() && a._sysName ? " · " + esc(a._sysName) : "") + '</option>').join("")
    : '<option value="">-</option>';
  if (cur && accounts.some((a) => a.id === cur)) sel.value = cur;
  const saved = localStorage.getItem("pitlane_acct");
  if (saved && accounts.some((a) => a.id === saved)) sel.value = saved;
  renderAcctKpis();
  fillAcctSelect($("pr_acct"), "pitlane_acct");
  fillAcctSelect($("cr_acct"), "pitlane_credit_acct");
  if (isProductTab(tab)) {
    if (productClass === "credit") renderCreditPage();
    else { renderProductQuotes(); renderProductStatus(); prEstTicket(); }
  }
}

/* ---------- charts ---------- */
function prep(cv) {
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 600, h = cv.clientHeight || 300;
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
  }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  g.font = "10px ui-monospace,monospace";
  return { g, w, h };
}

/* ---------- status ---------- */
function renderStatus(j) {
  lastStatus = j;
  $("st").textContent = t(STATE[j.state] || "init");
  $("st").className = "pill " + (j.state === 1 ? "on" : j.state === 3 ? "off" : "warn");
  if (!has(P.RISKVIEW)) return;
  const r = j.risk, c = j.counters, h = j.host;
  if (Number.isFinite(Number(r.equity))) {
    equityHist.push(Number(r.equity));
    if (equityHist.length > 240) equityHist.shift();
    drawEquityCurve();
  }
  $("k_equity").textContent = yuan(r.equity);
  $("k_net").textContent = fmt(r.net_qty);
  $("k_real").textContent = yuan(r.realized);
  $("k_unreal").textContent = yuan(r.unrealized);
  $("k_dd").textContent = yuan(r.drawdown);
  $("k_dd").className = "v" + (r.drawdown > 0 ? " bad" : "");
  $("k_turn").textContent = yuan(r.turnover);
  $("k_fill").textContent = fmt(c.fills) + " / " + fmt(c.rejects);
  $("k_rate").textContent = fmt(c.orders_1s);
  $("k_rej").textContent = fmt(c.reject_ppm);
  $("k_quotes").textContent = fmt(c.quotes);
  $("k_peak").textContent = yuan(r.peak);
  $("k_fees").textContent = yuan(r.fees);
  $("r_note").textContent = j.note || "";
  $("risk").innerHTML =
    '<tr><td>' + t("netQty") + '</td><td>' + fmt(r.net_qty) + '</td></tr>' +
    '<tr><td>' + t("parents") + '</td><td>' + fmt(c.parents) + '</td></tr>' +
    '<tr><td>' + t("children") + '</td><td>' + fmt(c.children) + '</td></tr>' +
    '<tr><td>' + t("cancels") + '</td><td>' + fmt(c.cancels) + '</td></tr>' +
    '<tr><td>' + t("tAck") + '</td><td>' + fmt(c.ack_timeouts) + '</td></tr>' +
    '<tr><td>' + t("tLife") + '</td><td>' + fmt(c.life_timeouts) + '</td></tr>' +
    '<tr><td>' + t("tPull") + '</td><td>' + fmt(c.pull_timeouts) + '</td></tr>' +
    '<tr><td>' + t("order") + '</td><td>' + fmt(c.orders_1s) + '</td></tr>';

  const rms = j.rms || {};
  const flag = (v) => v ? '<span class="ok-ink">' + t("on") + '</span>' : '<span class="bad-ink">' + t("off") + '</span>';
  if ($("rms_rows")) {
    $("rms_rows").innerHTML =
      '<tr><td>' + fmt(rms.max_order_qty) + '</td><td>' + fmt(rms.max_order_notional) + '</td><td>' +
      fmt(rms.max_pos_long) + '</td><td>' + fmt(rms.max_pos_short) + '</td><td>' + fmt(rms.max_daily_notional) +
      '</td><td>' + fmt(rms.max_orders_per_sec) + '</td><td>' + fmt(rms.max_live_orders) + '</td><td>' +
      fmt(rms.price_band_ppm) + '</td><td>' + fmt(rms.tick_size) + '</td><td>' + fmt(rms.lot_size) +
      '</td><td>' + flag(rms.halted) + '</td><td>' + flag(rms.precheck) + '</td></tr>';
    const setv = (id, v) => {
      const el = $(id);
      if (el && document.activeElement !== el) el.value = String(v == null ? 0 : v);
    };
    setv("rl_qty", rms.max_order_qty);
    setv("rl_notional", rms.max_order_notional);
    setv("rl_long", rms.max_pos_long);
    setv("rl_short", rms.max_pos_short);
    setv("rl_daily", rms.max_daily_notional);
    setv("rl_rate", rms.max_orders_per_sec);
    setv("rl_live", rms.max_live_orders);
    setv("rl_band", rms.price_band_ppm);
    setv("rl_tick", rms.tick_size);
    setv("rl_lot", rms.lot_size);
  }

  const pos = j.pos || [];
  let sumToday = 0, sumYday = 0, sumReal = 0, sumUnreal = 0;
  const posRows = pos.map((p) => {
    const today = Number(p.today) || 0, yday = Number(p.yday) || 0;
    const net = today + yday;
    const side = net >= 0 ? 1 : 2;
    const qty = Math.abs(net);
    const acctId = acctLabel(p.acct);
    sumToday += today; sumYday += yday;
    sumReal += Number(p.realized) || 0; sumUnreal += Number(p.unrealized) || 0;
    const act = has(P.TRADE) && qty > 0
      ? '<div class="pos-act"><button class="sm" onclick="closePos(' + p.name + ',\'' + esc(acctId) + '\',' + qty + ',' + side +
        ')" title="' + t("posClose") + '">' + t("posClose") + '</button><button class="sm" onclick="reversePos(' + p.name +
        ',\'' + esc(acctId) + '\',' + qty + ',' + side + ')" title="' + t("posReverse") + '">' + t("posReverse") + '</button></div>'
      : "";
    return '<tr><td>' + esc(codeOf(p.name)) + uniTag(p._sys) + '</td><td>' + esc(acctId) + '</td><td>' + fmt(today) + '</td><td>' + fmt(yday) +
      '</td><td>' + px6(p.avg_px) + '</td><td>' + yuan(p.realized) + '</td><td class="' +
      (Number(p.unrealized) < 0 ? "down" : Number(p.unrealized) > 0 ? "up" : "") + '">' + yuan(p.unrealized) +
      '</td><td>' + act + '</td></tr>';
  });
  $("pos").innerHTML = posRows.length ? posRows.join("") : '<tr><td colspan="8" class="empty">' + t("flat") + '</td></tr>';
  const foot = $("pos_foot");
  if (foot) foot.innerHTML = posRows.length
    ? '<tr><th>' + t("posTotal") + '</th><td></td><td>' + fmt(sumToday) + '</td><td>' + fmt(sumYday) +
      '</td><td></td><td>' + yuan(sumReal) + '</td><td class="' + (sumUnreal < 0 ? "down" : sumUnreal > 0 ? "up" : "") +
      '">' + yuan(sumUnreal) + '</td><td></td></tr>' : "";

  const rows = (j.orders || []).slice().reverse();
  const opened = rows.filter((o) => o.phase !== 5 && o.phase !== 6 && o.phase !== 7).length;
  if ($("ord_meta")) $("ord_meta").textContent = rows.length + " · " + t("working") + " " + opened;
  if ($("ord_cancel_all")) $("ord_cancel_all").disabled = !has(P.RISKCTL) || !rows.length;
  $("orders").innerHTML = rows.length ? rows.map((o) => {
    const qty = Number(o.qty) || 0, filled = Number(o.filled) || 0;
    const pct = qty > 0 ? Math.max(0, Math.min(100, Math.round(filled * 100 / qty))) : 0;
    const sideCls = o.side === 1 ? "up" : o.side === 2 ? "down" : "";
    return '<tr><td>' + o.tag + '</td><td>' + esc(codeOf(o.name)) + uniTag(o._sys) + '</td><td class="' + sideCls + '">' +
      (o.side === 1 ? t("buy") : o.side === 2 ? t("sell") : o.side) + '</td><td>' +
      (PHASE[o.phase] ? t(PHASE[o.phase]) : o.phase) +
      (Number(o.src) === 1 ? ' <span class="pill">AUTO</span>' : '') + '</td><td>' + fmt(qty) + '</td><td>' + fmt(filled) +
      '</td><td><div class="fillbar"><i class="' + (pct >= 100 ? "full" : "") + '" style="width:' + pct +
      '%"></i></div></td><td>' + px6(o.px) + '</td><td>' + Math.round(o.ts / 1000) + '</td><td>' +
      cancelBtn(o) + '</td></tr>';
  }).join("") : '<tr><td colspan="10" class="empty">' + t("noOrders") + '</td></tr>';

  const tpos = $("d_pos");
  if (tpos) {
    const rowsP = (j.pos || []).map((p) => {
      const today = Number(p.today) || 0, yday = Number(p.yday) || 0;
      const net = today + yday, side = net >= 0 ? 1 : 2, qty = Math.abs(net);
      const acctId = acctLabel(p.acct);
      const act = has(P.TRADE) && qty > 0
        ? '<div class="pos-act"><button class="sm" onclick="event.stopPropagation();closePos(' + p.name + ',\'' +
          esc(acctId) + '\',' + qty + ',' + side + ')">' + t("posClose") +
          '</button><button class="sm" onclick="event.stopPropagation();reversePos(' + p.name + ',\'' +
          esc(acctId) + '\',' + qty + ',' + side + ')">' + t("posReverse") + "</button></div>"
        : "";
      return '<tr class="qrow" onclick="selectTradeInstrument(' + p.name + ')"><td>' +
        esc(codeOf(p.name)) + uniTag(p._sys) + "</td><td>" + esc(acctId) + "</td><td>" + fmt(today) +
        "</td><td>" + fmt(yday) + "</td><td>" + px6(p.avg_px) + "</td><td class=\"" +
        (Number(p.unrealized) < 0 ? "down" : Number(p.unrealized) > 0 ? "up" : "") + '">' + yuan(p.unrealized) +
        "</td><td>" + act + "</td></tr>";
    });
    tpos.innerHTML = rowsP.length ? rowsP.join("") : '<tr><td colspan="7" class="empty">' + t("flat") + "</td></tr>";
  }

  if (isProductTab(tab)) renderProductStatus();

  $("o_cpu").textContent = (h.cpu_ppm / 1e4).toFixed(1) + "% / " + (h.mem_ppm / 1e4).toFixed(1) + "%";
  $("o_load").textContent = (h.load_ppm / 1e6).toFixed(2) + " / " + h.threads;
  $("o_up").textContent = Math.round(j.uptime_us / 1e6) + (lang === "zh" ? " 秒" : "s");
  $("o_ver").textContent = String(j.version);
  $("o_mdtd").textContent = (j.md_up ? "MD ✓" : "MD ✗") + " / " + (j.td_up ? "TD ✓" : "TD ✗");
}

async function loadHealth() {
  if (!has(P.RISKVIEW)) return;
  try {
    const r = await api("/api/host/health");
    if (!r.ok) return;
    const j = await r.json();
    const lv = Number(j.level) || 0;
    const lvEl = $("h_level");
    if (lvEl) {
      lvEl.textContent = lv >= 2 ? t("healthCrit") : lv === 1 ? t("healthWarn") : t("healthOk");
      lvEl.className = "v" + (lv >= 2 ? " bad" : lv === 1 ? " warn" : " ok");
    }
    const BITS = [[1, "cpu"], [2, "mem"], [4, "disk"], [8, "fds"], [16, "beat"], [32, "iowait"]];
    const bits = BITS.filter((b) => (Number(j.bits) & b[0]) !== 0).map((b) => b[1]);
    if ($("h_bits")) $("h_bits").textContent = bits.length ? bits.join(",") : "-";
    if ($("h_fds")) $("h_fds").textContent = fmt(j.fds);
    if ($("h_disk")) $("h_disk").textContent = (Number(j.disk_used_ppm) / 1e4).toFixed(1) + "%";
    if ($("h_net")) $("h_net").textContent = rate(j.rx_bps) + " / " + rate(j.tx_bps);
    if ($("h_beat")) $("h_beat").textContent = (Number(j.heartbeat_us) / 1000).toFixed(0) + " ms";
    // Iowait comes out of the detail block: it is the share of the box blocked on
    // its disk, which is what a WAL or tape writer stalls on, and reporting it as
    // idle would make the worst case look like the best one.
    if ($("h_iow")) {
      const d = j.detail || {};
      $("h_iow").textContent = d.cpu_iowait_ppm === undefined ? "-" : (Number(d.cpu_iowait_ppm) / 1e4).toFixed(1) + "%";
    }
    if ($("h_up")) $("h_up").textContent = Math.round(Number(j.uptime_s) / 3600) + " h";
    renderHostBlocks(j);
  } catch (e) { /* keep polling */ }
  loadMonitor();
}

// The operator indicator board: each row carries its own warn/critical band and a
// tripped level, so a nearly-breaching metric is visible before it alarms. Risk
// rows name the aggregation axis and the bucket they belong to.
let monRows = [];
let monSort = "level";
function loadMonitor() {
  if (!has(P.OPSVIEW)) return;
  loadRiskTrend();
  api("/api/monitor").then((r) => (r.ok ? r.json() : null)).then((j) => {
    if (!j) return;
    const was = monTripped;
    monRows = j.indicators || [];
    monTripped = Number(j.tripped) || 0;
    // Beep only on a new trip, not on every poll while it stays tripped.
    if (monTripped > was && Number(j.level) >= 2 && monWarnOn && Date.now() - lastBeepAt > 5000) {
      lastBeepAt = Date.now();
      beep("critical");
    }
    monStamp = Number(j.stamp_us) || monStamp;
    renderMonitor(j);
  }).catch(() => { /* keep the last board */ });
}
let monTripped = 0;
const MON_VAL = (v) => {
  const n = Number(v);
  if (!Number.isFinite(n)) return "-";
  if (Math.abs(n) >= 1e9) return (n / 1e9).toFixed(2) + "G";
  if (Math.abs(n) >= 1e6) return (n / 1e6).toFixed(2) + "M";
  return fmt(n);
};
// Amount indicators arrive in 1e-4 currency units, the same fixed point used by
// the desk. Scale them to whole currency before choosing a unit; otherwise a
// billion-yuan book prints as "22310.05G" and reads like a bug.
const MON_MONEY = new Set(["order_notional", "total_place_amount", "total_cancel_amount", "place_amount_1m"]);
function monVal(name, v) {
  const n = Number(v);
  if (!Number.isFinite(n)) return "-";
  const x = MON_MONEY.has(String(name)) ? n / 1e4 : n;
  const a = Math.abs(x);
  if (lang === "zh") {
    if (a >= 1e8) return (x / 1e8).toFixed(2) + "亿";
    if (a >= 1e4) return (x / 1e4).toFixed(2) + "万";
  } else {
    if (a >= 1e9) return (x / 1e9).toFixed(2) + "B";
    if (a >= 1e6) return (x / 1e6).toFixed(2) + "M";
    if (a >= 1e3) return (x / 1e3).toFixed(2) + "k";
  }
  return Number.isInteger(x) ? fmt(x) : x.toLocaleString("en-US", { maximumFractionDigits: 2 });
}
// The board is rendered once and then split across the panes: the per-indicator
// table aggregates by axis, exactly like a pivot over the same rows, so a value in
// "账户指标汇总" and the same row in "指标明细" can never disagree.
const MON_AXES = [
  ["product", "mon_rows_product"],
  ["account", "mon_rows_account"],
  ["strategy", "mon_rows_strategy"],
  ["product&strategy", "mon_rows_product_strategy"],
  ["account&strategy", "mon_rows_account_strategy"],
  ["account&market", "mon_rows_account_market"]
];
const MON_LV = ["", "monWarnLv", "monCritLv"];

function monRowCls(lv) {
  return lv >= 2 ? "bad" : lv === 1 ? "warn" : "";
}
function monLevelCell(lv) {
  const cls = lv >= 2 ? "down" : lv === 1 ? "warn-ink" : "";
  return '<td class="' + cls + '">' + (lv ? t(MON_LV[lv]) : t("monOk")) + "</td>";
}

// One row per (bucket, indicator) for a single axis, ordered so a trip floats up.
// A bucket key is `k=v` pairs, for example `acct=1;mkt=1` or `prod=future;strat=mm`.
// The reference pivot shows each part as its own column, so the key is split into
// named fields here rather than rendered as one opaque string: an operator reading
// "账户 1 / 市场 1" can scan the column, while "acct=1;mkt=1" has to be decoded.
function monKeyParts(key) {
  const out = {};
  String(key || "").split(";").forEach((pair) => {
    const eq = pair.indexOf("=");
    if (eq <= 0) return;
    out[pair.slice(0, eq).trim()] = pair.slice(eq + 1).trim();
  });
  return out;
}

// Which key each column of an axis reads, in the order the markup declares them.
const MON_AXIS_COLS = {
  "product": ["prod"],
  "account": ["acct"],
  "strategy": ["strat"],
  "product&strategy": ["prod", "strat"],
  "account&strategy": ["acct", "strat"],
  "account&market": ["acct", "mkt"]
};

function monAxisRows(axis) {
  // A host signal (cpu, disk, fds) is published with the default axis, so it must
  // be excluded by its missing bucket key: it has no product or account to belong
  // to, and belongs on the overview card instead.
  return monRows.filter((r) => String(r.axis) === axis && r.key)
    .sort((a, b) => {
      const d = (Number(b.level) || 0) - (Number(a.level) || 0);
      if (d) return d;
      const k = String(a.key).localeCompare(String(b.key));
      return k || String(a.name).localeCompare(String(b.name));
    });
}

// The "指标汇总" pane folds every bucket into one row per risk indicator. Two rules
// keep it from lying:
//
//   * only risk rows are folded; a host gauge (cpu, disk) is not a risk bucket and
//     belongs on the overview card, not here;
//   * the aggregate reports the WORST level of its parts rather than re-deriving a
//     level from the summed value. A band is stated per bucket, so comparing a sum
//     across buckets against one bucket's ceiling would invent a breach.
function monTotalRows() {
  // Each risk indicator appears on several axes (product, account, strategy,
  // ...), so summing across every axis would double or triple every order.
  // Additive indicators fold over ONE canonical axis (account first, then
  // product); level-like values keep the worst value across all buckets.
  const byName = {};
  monRows.forEach((r) => {
    if (!r.key) return;                       // host signal, not a risk bucket
    const name = String(r.name);
    (byName[name] || (byName[name] = [])).push(r);
  });
  const axisOrder = (name) => (/notional|qty/.test(name)
    ? ["product", "account", "account&market", "account&strategy", "product&strategy", "strategy"]
    : ["account", "product", "account&market", "account&strategy", "product&strategy", "strategy"]);
  const out = [];
  Object.keys(byName).forEach((name) => {
    const rows = byName[name];
    const isMax = /ratio|notional|qty|_ppm$/.test(name);
    let picked = rows;
    if (!isMax) {
      picked = [];
      for (const ax of axisOrder(name)) {
        const sub = rows.filter((r) => String(r.axis) === ax);
        if (!sub.length) continue;
        if (sub.some((r) => Number(r.current) !== 0)) { picked = sub; break; }
        if (!picked.length) picked = sub;
      }
    }
    let current = 0, warn = 0, critical = 0, level = 0;
    picked.forEach((r) => {
      const cur = Number(r.current) || 0;
      if (isMax) {
        if (Math.abs(cur) > Math.abs(current)) current = cur;
      } else {
        current += cur;
      }
      warn = Math.max(warn, Number(r.warn) || 0);
      critical = Math.max(critical, Number(r.critical) || 0);
      level = Math.max(level, Number(r.level) || 0);
    });
    out.push({ name, current, warn, critical, level, buckets: rows.length });
  });
  return out.sort((a, b) => {
    const d = b.level - a.level;
    return d || a.name.localeCompare(b.name);
  });
}

// The indicator dictionary is fetched once on its own, not only when its editor is
// open: the axis panes name every row through it, so it has to be present before the
// first render rather than after an operator happens to pick that table.
async function loadIndicatorNames() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/table/indicators");
    if (!r.ok) return;
    const j = await r.json();
    const map = {};
    (j.items || []).forEach((x) => { if (x.code) map[x.code] = x.label || x.code; });
    monIndicatorNames = map;
    renderMonitor({ rows: monRows.length, tripped: monRows.filter((x) => Number(x.level) > 0).length });
  } catch (e) { /* keep the codes */ }
}

// When the board was last rebuilt. One stamp covers the whole reading, so the time
// column states the age of the row set rather than pretending each indicator was
// sampled on its own.
let monStamp = 0;
function monStampLabel(us) {
  const n = Number(us);
  if (!n) return "-";
  return new Date(Math.round(n / 1000)).toLocaleTimeString();
}

// The dictionary from run/indicators.conf turns a code into a name. A code with no
// row still shows itself, so an unconfigured indicator is visible rather than blank.
let monIndicatorNames = {};
function monIndicatorLabel(code) {
  const c = String(code || "");
  return monIndicatorNames[c] || c;
}

function renderMonitor(j) {
  const LV = MON_LV;
  // 1. the folded total
  const tbT = $("mon_rows_total");
  if (tbT) {
    const rows = monTotalRows();
    tbT.innerHTML = rows.length ? rows.map((e) => {
      const lv = Number(e.level) || 0;
      return "<tr" + (lv ? ' class="' + monRowCls(lv) + '"' : "") + "><td>" + esc(monIndicatorLabel(e.name)) + "</td><td>" +
        monVal(e.name, e.current) + '</td><td class="hint">' + (e.warn > 0 ? monVal(e.name, e.warn) : "-") +
        '</td><td class="hint">' + (e.critical > 0 ? monVal(e.name, e.critical) : "-") + "</td>" +
        monLevelCell(lv) + '<td class="hint">' + esc(monStamp ? monStampLabel(monStamp) : "-") + "</td></tr>";
    }).join("") : '<tr><td colspan="6" class="empty">' + t("monEmpty") + "</td></tr>";
    monSetCount("total", rows.filter((e) => Number(e.level) > 0).length, rows.length);
  }

  // 2. one pane per axis
  MON_AXES.forEach(([axis, id]) => {
    const tb = $(id);
    if (!tb) return;
    const rows = monAxisRows(axis);
    const cols = MON_AXIS_COLS[axis] || [];
    const stamp = monStamp ? monStampLabel(monStamp) : "-";
    tb.innerHTML = rows.length ? rows.map((r) => {
      const lv = Number(r.level) || 0;
      const parts = monKeyParts(r.key);
      // Each declared column reads its own key; a bucket missing one shows "-"
      // rather than an empty cell, so a sparse row is obvious instead of looking
      // like a rendering bug.
      const cells = cols.map((k) => '<td class="hint">' + esc(parts[k] === undefined ? "-" : parts[k]) +
        "</td>").join("");
      return "<tr" + (lv ? ' class="' + monRowCls(lv) + '"' : "") + ">" + cells +
        "<td>" + esc(monIndicatorLabel(r.name)) + "</td><td>" + monVal(r.name, r.current) +
        '</td><td class="hint">' + (Number(r.warn) > 0 ? monVal(r.name, r.warn) : "-") + '</td><td class="hint">' +
        (Number(r.critical) > 0 ? monVal(r.name, r.critical) : "-") + "</td>" + monLevelCell(lv) +
        '<td class="hint">' + esc(stamp) + "</td></tr>";
    }).join("") : '<tr><td colspan="' + (cols.length + 5) + '" class="empty">' + t("monEmpty") + "</td></tr>";
    monSetCount(axis, rows.filter((r) => Number(r.level) > 0).length, rows.length);
  });

  renderMonDetail();
  renderPlaceAmt();
  renderRefTable();
  renderOpsBoard(j);
  if ($("mon_meta")) {
    $("mon_meta").textContent = fmt(j.rows) + " " + t("monRows") + " · " + fmt(j.tripped) + " " + t("monTripped");
  }
}

// The detail pane: every bucket row, filtered by the axis and bucket selectors.
// This is the full table; the axis panes above are the same rows pivoted, so a
// value here and a value there always agree.
function renderMonDetail() {
  const tb = $("mon_axes_rows");
  if (!tb) return;
  const axis = ($("mon_axis") && $("mon_axis").value) || "";
  const bucket = ($("mon_bucket") && $("mon_bucket").value.trim()) || "";
  const rows = monRows.filter((r) => (!axis || String(r.axis) === axis) &&
    (!bucket || String(r.key || "").indexOf(bucket) >= 0))
    .sort((a, b) => {
      const d = (Number(b.level) || 0) - (Number(a.level) || 0);
      if (d) return d;
      const ax = String(a.axis).localeCompare(String(b.axis));
      if (ax) return ax;
      const k = String(a.key).localeCompare(String(b.key));
      return k || String(a.name).localeCompare(String(b.name));
    });
  tb.innerHTML = rows.length ? rows.map((r) => {
    const lv = Number(r.level) || 0;
    const sel = monTrendSlot && monTrendSlot.axis === r.axis && monTrendSlot.bucket === r.key &&
      monTrendSlot.name === r.name;
    return "<tr" + (lv ? ' class="' + monRowCls(lv) + '"' : (sel ? ' class="sel"' : "")) + "><td>" +
      esc(r.axis) + '</td><td class="hint">' + esc(r.key || "-") + "</td><td>" + esc(r.name) + "</td><td>" +
      monVal(r.name, r.current) + '</td><td class="hint">' + (Number(r.warn) > 0 ? monVal(r.name, r.warn) : "-") +
      '</td><td class="hint">' + (Number(r.critical) > 0 ? monVal(r.name, r.critical) : "-") + "</td>" +
      monLevelCell(lv) + '<td><button class="sm" onclick="monTrendPick(\'' + esc(r.axis) + "','" +
      esc(r.key) + "','" + esc(r.name) + '\')">' + t("monSeries") + "</button></td></tr>";
  }).join("") : '<tr><td colspan="8" class="empty">' + t("monNoBucket") + "</td></tr>";
  monSetCount("detail", rows.filter((r) => Number(r.level) > 0).length, rows.length);
  if ($("mon_axes_pill")) {
    const tripped = rows.filter((r) => Number(r.level) > 0).length;
    $("mon_axes_pill").textContent = tripped + " " + t("monTripped");
    $("mon_axes_pill").className = "pill " + (tripped ? "off" : "on");
  }
  if ($("mon_axes_meta")) $("mon_axes_meta").textContent = rows.length + "/" + monRows.length;
}

// The ops page keeps a flat board: every indicator with its bucket spelled out,
// sorted by severity. It is the same row set the panes pivot, so a page that shows
// both cannot disagree with itself.
function renderOpsBoard(j) {
  const tb = $("mon_rows");
  if (!tb) return;
  const sorted = monRows.slice().sort((a, b) => {
    if (monSort === "group") {
      const c = String(a.group).localeCompare(String(b.group));
      return c !== 0 ? c : String(a.name).localeCompare(String(b.name));
    }
    if (monSort === "axis") {
      const c = String(a.axis).localeCompare(String(b.axis));
      return c !== 0 ? c : String(a.key).localeCompare(String(b.key));
    }
    if (monSort && monSort !== "level") return String(a[monSort] || "").localeCompare(String(b[monSort] || ""));
    const d = (Number(b.level) || 0) - (Number(a.level) || 0);
    return d || String(a.name).localeCompare(String(b.name));
  });
  tb.innerHTML = sorted.length ? sorted.map((r) => {
    const lv = Number(r.level) || 0;
    return "<tr" + (lv ? ' class="' + (lv >= 2 ? "row-bad" : "row-warn") + '"' : "") + "><td>" + esc(r.group) +
      "</td><td>" + esc(r.axis) + "</td><td>" + esc(r.name) + '</td><td class="hint">' + esc(r.key || "-") +
      "</td><td>" + monVal(r.name, r.current) + '</td><td class="hint">' + (Number(r.warn) > 0 ? monVal(r.name, r.warn) : "-") +
      '</td><td class="hint">' + (Number(r.critical) > 0 ? monVal(r.name, r.critical) : "-") + "</td>" +
      monLevelCell(lv) + "</tr>";
  }).join("") : '<tr><td colspan="8" class="empty">' + t("monEmpty") + "</td></tr>";
}

// ---- monitor dock -------------------------------------------------------
// The page's layout engine lives in dock.js: a tree of splits and tab groups an
// operator builds by dragging title bars. This module only supplies the pane
// inventory and the per-pane counters the dock paints on each title bar.
let monDock = null;

// Every pane on the ops page, in the order a fresh layout arranges them.
const OPS_PANES = [
  // monitoring: the aggregation axes, then the detail and the trend
  "total", "product", "account", "strategy", "product_strategy",
  "account_strategy", "account_market", "detail", "trend",
  // monitoring: the operational inventory and its editors
  "sites", "members", "groups", "acctlimits", "placeamt", "refdata", "bands", "siteform", "appform", "appconf",
  // ops: the console's own panels
  "ops_overview", "ops_apps", "ops_roles", "ops_gateways", "ops_host",
  "ops_decode", "ops_hops", "ops_perf", "ops_seats", "ops_logs",
  "ops_canary", "ops_replay"
];

function opsDockReady() {
  if (monDock) return monDock;
  if (!document.getElementById("ops_dock")) return null;
  monDock = createDock({
    root: "ops_dock",
    key: "ops",
    model: () => defaultLayout(OPS_PANES)
  });
  return monDock;
}

function monResetLayout() {
  if (opsDockReady()) monDock.reset();
}

// ---- per-account pre-trade limits -------------------------------------------
// One row per account that overrides the global rules. The row is a complete set,
// so what the table shows is exactly what the guard applies: a blank cell is that
// rule off for that account, not "inherited from ops.conf".
let monAcctLimits = { path: "", rows: 0, global: null, accounts: [] };

async function loadAcctLimits() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/risk/acct");
    if (!r.ok) return;
    monAcctLimits = await r.json();
    renderAcctLimits();
  } catch (e) { /* keep the last table */ }
}

function renderAcctLimits() {
  const tb = $("mon_acct_rows");
  if (!tb) return;
  const list = monAcctLimits.accounts || [];
  tb.innerHTML = list.length ? list.map((a) => {
    // The notional column shows the default slot, which is the one a ticket uses;
    // a per-class override is still honoured by the guard and shown on hover.
    const notional = (a.max_notional || [])[0] || 0;
    const ratio = Number(a.max_cancel_ratio_ppm) || 0;
    const lv = ratio > 0 ? 1 : 0;
    const ctr = String(a.counter_id || (a.counter ? "#" + a.counter : "")) || "-";
    return "<tr><td>" + esc(a.id || a.acct) + '</td><td class="hint">' + esc(ctr) + "</td><td>" +
      (notional > 0 ? MON_VAL(notional) : "-") +
      '</td><td class="hint">' + (Number(a.max_orders_1s) > 0 ? fmt(a.max_orders_1s) : "-") +
      '</td><td class="hint">' + (ratio > 0 ? MON_VAL(ratio) : "-") + "</td>" +
      '<td><button class="sm" onclick="monAcctFill(' + a.acct + ',' + (Number(a.counter) || 0) + ')">' +
      t("rmsSet") + "</button></td></tr>";
  }).join("") : '<tr><td colspan="6" class="empty">' + t("monAcctNone") + "</td></tr>";
  monSetCount("acctlimits", list.length, list.length);
  if ($("mon_acct_path")) $("mon_acct_path").textContent = monAcctLimits.path || "-";
  fillAcctSelectors();
}

// The account and counter pickers are built from what the deployment actually has, so
// a rule cannot be written for an account or a gateway that does not exist.
function fillAcctSelectors() {
  const acc = $("acl_acct");
  if (acc && !acc.options.length) {
    acc.innerHTML = accounts.map((a) => '<option value="' + a.num + '">' + esc(a.id) + "</option>").join("");
  }
  const ctr = $("acl_counter");
  if (ctr && !ctr.options.length) {
    // An empty counter means "the account wherever it trades", which is the common case
    // and the row that applies when no venue row exists.
    let html = '<option value="">' + t("monAcctAllCounters") + "</option>";
    html += gateways.filter((g) => g.kind === "td")
      .map((g) => '<option value="' + esc(g.id) + '">' + esc(g.id) + "</option>").join("");
    ctr.innerHTML = html;
  }
}

function monAcctFill(acct, counter) {
  const a = (monAcctLimits.accounts || []).find((x) => Number(x.acct) === Number(acct) &&
    Number(x.counter || 0) === Number(counter || 0));
  if (!a) return;
  fillAcctSelectors();
  if ($("acl_acct")) $("acl_acct").value = String(a.acct);
  if ($("acl_counter")) $("acl_counter").value = a.counter_id || "";
  $("acl_notional").value = (a.max_notional || [])[0] || 0;
  $("acl_o1").value = Number(a.max_orders_1s) || 0;
  $("acl_o10").value = Number(a.max_orders_10s) || 0;
  $("acl_ratio").value = Number(a.max_cancel_ratio_ppm) || 0;
  $("acl_min").value = Number(a.min_orders_for_ratio) || 0;
  if ($("acl_self")) $("acl_self").value = Number(a.self_trade) ? "1" : "0";
}

// Writes one rule set. The guard is re-applied server side, so the next order is gated
// by the new numbers without a restart.
function monAcctSave(ev) {
  if (ev) ev.preventDefault();
  const body = {
    acct: num0("acl_acct", 0),
    counter: ($("acl_counter") && $("acl_counter").value) || "",
    max_notional: $("acl_notional").value.trim() || "0",
    max_orders_1s: num0("acl_o1", 0),
    max_orders_10s: num0("acl_o10", 0),
    max_cancel_ratio_ppm: num0("acl_ratio", 0),
    min_orders_for_ratio: num0("acl_min", 0),
    self_trade: num0("acl_self", 0)
  };
  if (!body.acct) { toast(t("acct") + ": -", false); return false; }
  call("/api/risk/acct", body, t("monAcctSave")).then((res) => { if (res && res.ok) loadAcctLimits(); });
  return false;
}

function monAcctRemove() {
  const acct = num0("acl_acct", 0);
  if (!acct) { toast(t("acct") + ": -", false); return; }
  const counter = ($("acl_counter") && $("acl_counter").value) || "";
  call("/api/risk/acct", { action: "remove", acct, counter }, t("monAcctDel")).then(() => loadAcctLimits());
}

// ---- reference tables -------------------------------------------------------
// Seven tables the desk's original tool kept in a database are files here. They all
// share one editor: a schema says which columns a table has and which one identifies
// a row, so the table below and the form beside it are both derived instead of
// hand-written per table. Editing a row rewrites the file server side, and a restart
// reads what the page showed.

// `key` names the field that identifies a row; `fields` is the row's shape. `pos`
// marks the field the loader reads positionally, which is why it comes first.
const REF_TABLES = {
  products: {
    path: "run/products.conf",
    key: "code",
    fields: [
      ["code", "代码", "text"],
      ["name", "简称", "text"],
      ["full", "全称", "text"],
      ["klass", "分类", "text"],
      ["custodian", "托管人", "text"],
      ["ccy", "币种", "text"],
      ["disabled", "停用", "bool"],
      ["note", "备注", "text"]
    ]
  },
  traders: {
    path: "run/traders.conf",
    key: "id",
    fields: [
      ["id", "ID", "text"],
      ["name", "姓名", "text"],
      ["group", "分组", "text"],
      ["role", "角色", "text"],
      ["macs", "终端", "text"],
      ["disabled", "停用", "bool"],
      ["note", "备注", "text"]
    ]
  },
  rates: {
    path: "run/rates.conf",
    key: "from",
    key2: "to",
    fields: [
      ["from", "从", "text"],
      ["to", "到", "text"],
      ["ppm", "汇率 ppm", "num"],
      ["note", "备注", "text"]
    ]
  },
  indicators: {
    path: "run/indicators.conf",
    key: "code",
    fields: [
      ["code", "指标", "text"],
      ["label", "名称", "text"],
      ["unit", "单位", "text"],
      ["higher_worse", "越大越差", "bool"],
      ["note", "备注", "text"]
    ]
  },
  roles: {
    path: "run/roles.conf",
    key: "id",
    fields: [
      ["id", "ID", "text"],
      ["label", "名称", "text"],
      ["perm_names", "权限", "text"],
      ["perms", "掩码", "ro"]
    ]
  },
  blacklist: {
    path: "run/blacklist.conf",
    key: "name",
    fields: [
      ["name", "合约", "num"],
      ["code", "代码", "ro"],
      ["open", "禁开", "bool"],
      ["close", "禁平", "bool"],
      ["note", "备注", "text"]
    ]
  },
  appversions: {
    path: "run/app-versions.conf",
    key: "sn",
    ro: true,
    fields: [
      ["sn", "序号", "text"],
      ["app", "应用", "text"],
      ["from", "旧版本", "text"],
      ["to", "新版本", "text"],
      ["sub", "子系统", "num"],
      ["ts", "时间", "ro"],
      ["by", "操作员", "ro"],
      ["result", "结果", "ro"],
      ["note", "备注", "text"]
    ]
  }
};

let refData = { table: "", path: "", rows: [] };

function refSchema() {
  const sel = $("rt_table");
  const name = (sel && sel.value) || "products";
  return { name, schema: REF_TABLES[name] || REF_TABLES.products };
}

async function loadRefTable() {
  if (!has(P.OPSVIEW)) return;
  const { name, schema } = refSchema();
  try {
    const r = await api("/api/table/" + name);
    if (!r.ok) return;
    const j = await r.json();
    refData = { table: name, path: j.path, rows: j.items || [] };
    monIndexIndicators();
    renderRefTable();
  } catch (e) { /* keep the last table */ }
}

function monIndexIndicators() {
  if (refData.table !== "indicators") return;
  const map = {};
  refData.rows.forEach((r) => { if (r.code) map[r.code] = r.label || r.code; });
  monIndicatorNames = map;
}

function renderRefTable() {
  const { schema } = refSchema();
  const head = $("rt_head");
  const body = $("rt_rows");
  if (!head || !body) return;
  head.innerHTML = schema.fields.map((f) => "<th>" + esc(f[1]) + "</th>").join("");
  body.innerHTML = refData.rows.length ? refData.rows.map((row) => {
    // A blacklisted instrument gets a tint: it is the one table whose rows change how
    // an order is gated, so it should be visible without reading the columns.
    const bad = refData.table === "blacklist" && (Number(row.open) || Number(row.close));
    return "<tr" + (bad ? ' class="warn"' : "") + ">" + schema.fields.map((f) => {
      const v = row[f[0]];
      if (f[2] === "bool") return "<td>" + (Number(v) ? t("yes") : t("no")) + "</td>";
      return '<td class="hint">' + esc(v === undefined || v === null ? "" : v) + "</td>";
    }).join("") + "</tr>";
  }).join("") : '<tr><td colspan="' + schema.fields.length + '" class="empty">' + t("noData") + "</td></tr>";
  monSetCount("refdata", refData.rows.length, refData.rows.length);
  if ($("rt_meta")) $("rt_meta").textContent = refData.rows.length + " " + t("monRows");
  if ($("rt_path")) $("rt_path").textContent = refData.path || "";
  // The form mirrors the schema, so a table added above needs no form code.
  const form = $("rt_form");
  if (form) {
    form.innerHTML = schema.fields.filter((f) => f[2] !== "ro").map((f) => {
      const id = "rt_f_" + f[0];
      if (f[2] === "bool") {
        return '<label><span>' + esc(f[1]) + '</span><select id="' + id + '">' +
          '<option value="0">' + t("no") + '</option><option value="1">' + t("yes") + "</option></select></label>";
      }
      const type = f[2] === "num" ? "number" : "text";
      return '<label><span>' + esc(f[1]) + '</span><input id="' + id + '" type="' + type + '" autocomplete="off"></label>';
    }).join("");
  }
}

function refTableSave(ev) {
  if (ev) ev.preventDefault();
  const { name, schema } = refSchema();
  if (schema.ro) { toast(t("readOnly"), false); return false; }
  const body = { table: name };
  schema.fields.forEach((f) => {
    if (f[2] === "ro") return;
    const el = $("rt_f_" + f[0]);
    if (!el) return;
    body[f[0]] = el.value;
  });
  call("/api/table/" + name, body, t("save")).then((res) => { if (res && res.ok) loadRefTable(); });
  return false;
}

function refTableRemove() {
  const { schema } = refSchema();
  if (schema.ro) { toast(t("readOnly"), false); return; }
  const keyEl = $("rt_f_" + schema.key);
  if (!keyEl || !keyEl.value) { toast(schema.key + ": -", false); return; }
  const body = { table: refData.table, action: "remove" };
  body[schema.key] = keyEl.value;
  // A rate is identified by a pair, so the second half travels too.
  if (schema.key2) {
    const k2 = $("rt_f_" + schema.key2);
    if (k2) body[schema.key2] = k2.value;
  }
  call("/api/table/" + refData.table, body, t("delete")).then((res) => { if (res && res.ok) loadRefTable(); });
}

// ---- place amount per minute ------------------------------------------------
// Same rows the board publishes, filtered to the per-minute notional indicator, so
// this pane can never disagree with the axis panes above it.
function renderPlaceAmt() {
  const tb = $("mon_placeamt_rows");
  if (!tb) return;
  const rows = monRows.filter((r) => String(r.name) === "place_amount_1m" && String(r.axis) === "account")
    .sort((a, b) => (Number(b.level) || 0) - (Number(a.level) || 0));
  tb.innerHTML = rows.length ? rows.map((r) => {
    const lv = Number(r.level) || 0;
    return "<tr" + (lv ? ' class="' + monRowCls(lv) + '"' : "") + '<td class="hint">' + esc(r.key || "-") +
      "</td><td>" + monVal(r.name, r.current) + '</td><td class="hint">' +
      (Number(r.critical) > 0 ? monVal(r.name, r.critical) : "-") + "</td>" + monLevelCell(lv) + "</tr>";
  }).join("") : '<tr><td colspan="4" class="empty">' + t("monEmpty") + "</td></tr>";
  monSetCount("placeamt", rows.filter((r) => Number(r.level) > 0).length, rows.length);
}

// The dock owns the title bar, so a count is written through its API instead of
// into markup: that way a pane keeps its pill after being moved to another slot.
function monSetCount(id, tripped, total) {
  if (!monDock) return;
  if (!total) {
    monDock.setCount(id, "-", false);
    return;
  }
  monDock.setCount(id, tripped + "/" + total, tripped > 0);
}


// Two series on one axis would be misleading (counts vs ppm), so the bars show
// orders and cancels and the line shows the cancel ratio on its own scale.
let riskTrend = [];
function loadRiskTrend() {
  api("/api/risk/history").then((r) => (r.ok ? r.json() : null)).then((j) => {
    if (!j) return;
    riskTrend = j.points || [];
    drawRiskTrend();
  }).catch(() => { /* keep the last curve */ });
}
function drawRiskTrend() {
  const cv = $("risk_trend");
  if (!cv || !riskTrend.length) return;
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 600, hgt = 92;
  cv.width = w * dpr; cv.height = hgt * dpr;
  cv.style.height = hgt + "px";
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, hgt);
  const pts = riskTrend.slice(-120);
  const padL = 8, padR = 8, padT = 8, base = hgt - 16;
  const plotW = Math.max(1, w - padL - padR);
  const maxC = Math.max(1, ...pts.map((p) => Math.max(Number(p.place) || 0, Number(p.cancel) || 0)));
  const maxR = Math.max(1, ...pts.map((p) => Number(p.count_ppm) || 0));
  const bw = Math.max(1, plotW / pts.length);
  pts.forEach((p, i) => {
    const x = padL + i * bw;
    const hp = (Number(p.place) || 0) / maxC * (base - padT);
    const hc = (Number(p.cancel) || 0) / maxC * (base - padT);
    g.fillStyle = "rgba(63,185,80,.55)";
    g.fillRect(x, base - hp, Math.max(1, bw * 0.45), hp);
    g.fillStyle = "rgba(248,81,73,.55)";
    g.fillRect(x + bw * 0.45, base - hc, Math.max(1, bw * 0.45), hc);
  });
  g.strokeStyle = "#d29922";
  g.beginPath();
  pts.forEach((p, i) => {
    const x = padL + i * bw + bw / 2;
    const y = base - (Number(p.count_ppm) || 0) / maxR * (base - padT);
    if (i === 0) g.moveTo(x, y); else g.lineTo(x, y);
  });
  g.stroke();
  const last = pts[pts.length - 1];
  g.fillStyle = "#9aa7b8";
  g.font = "10px ui-monospace,monospace";
  g.fillText(t("trendPlace") + " " + (last.place || 0) + "  " + t("trendCancel") + " " + (last.cancel || 0) +
    "  " + t("trendRatio") + " " + ((Number(last.count_ppm) || 0) / 1e4).toFixed(2) + "%", padL, hgt - 4);
}
function sortMonitor(k) {
  // Kept for the ops board's sortable headers; the monitor panes keep their own
  // order (trips first), so this only re-renders that board.
  monSort = monSort === k ? "level" : k;
  const tripped = monRows.filter((r) => Number(r.level) > 0).length;
  if ($("mon_rows")) renderOpsBoard({ rows: monRows.length, tripped });
}
function rate(v) {
  const n = Number(v || 0);
  if (n >= 1e6) return (n / 1e6).toFixed(2) + " MB/s";
  if (n >= 1e3) return (n / 1e3).toFixed(1) + " KB/s";
  return n + " B/s";
}

async function tick() {
  if (!me) return;
  updateClock();
  // The session frame is small and drives every phase decision, so it polls
  // faster than the status board. Only the visible instrument is asked for, so
  // the header and the ticket stay in step with the server.
  if (has(P.MARKET) && Date.now() - lastSessionAt >= 1000) {
    const focus = tab === "product"
      ? (productClass === "credit" ? num("cr_name") : (productSelected() || {}).name) : num("d_name");
    sessionFocus = Number(focus) || 0;
    loadSession(sessionFocus);
  }
  try {
    if (Date.now() - lastSysAt >= 2000) {
      lastSysAt = Date.now();
      loadSystem();
      if (tab === "strategies") { loadStrategies(); loadPair(); }
      else if (tab === "trade") loadPair();
      else if (tab === "risk") {
        loadCredit();
        loadBorrow();
        if (Date.now() - lastBrkAt >= 5000) { lastBrkAt = Date.now(); loadBreakerConf(false); }
      }
      else if (isProductTab(tab)) { loadBorrow(); if (productClass === "credit") loadCreditPage(); }
      else if (tab === "research") loadResearch();
      else if (tab === "backtest") loadBacktest();
      else if (tab === "data" && Date.now() - lastTapeAt >= 5000) { lastTapeAt = Date.now(); refreshTapeMeta(); }
    }
    if (has(P.MARKET)) {
      const r = await api("/api/status");
      if (r.ok) renderStatus(await r.json());
      if (tab === "trade" || isProductTab(tab)) loadQuotes();
      if (tab === "ah") loadAh();
      if (isProductTab(tab)) { loadProductDepth(); loadExerciseLog(); }
      if (tab === "trade") {
        loadDepth();
        if (Date.now() - lastAutoAt >= 1000) { lastAutoAt = Date.now(); loadAuto(); }
      }
    }
    if (tab === "systems" && Date.now() - lastFedAt >= 2000) loadFederationOverview();
    if (has(P.RISKVIEW) && (tab === "risk" || tab === "trade")) loadAlarms();
    if (has(P.OPSVIEW) && (tab === "monitor" || tab === "ops")) {
      const e = await api("/api/events?since=" + cursor);
      if (e.ok) renderEvents(await e.json());
    }
    if (has(P.OPSVIEW) && tab === "monitor") {
      loadSites();
      
      loadGroups();
    }
    if (has(P.OPSVIEW) && tab === "ops") {
      loadMonitor();
      loadGateways();
      loadApps();
      loadRoles();
      loadGatewayBook();
      loadHops();
      loadProcs();
      if (Date.now() - lastOpsAt >= 5000) {
        lastOpsAt = Date.now();
        loadSeats();
        loadCanary();
        loadReplay();
        loadBaseline();
      }
    }
    if (has(P.RISKVIEW) && tab === "ops") loadHealth();
    if (has(P.USERS) && tab === "account") loadUsers();
    if (has(P.RISKVIEW) && tab === "account" && Date.now() - lastLedgerAt >= 5000) {
      lastLedgerAt = Date.now();
      loadLedger();
    }
    if (has(P.CLEAR) && tab === "clear" && Date.now() - lastClearAt >= 2000) {
      lastClearAt = Date.now();
      loadClearing();
    }
  } catch (err) { /* keep polling */ }
}

function renderEvents(j) {
  const tb = $("events");
  if (!tb) return;
  const ev = (j && j.events) || [];
  if (typeof j.cursor === "number") cursor = Math.max(cursor, j.cursor);
  // Polling returns an empty delta when nothing happened since the last cursor;
  // keep the rows already on screen and only show the empty hint before the
  // first batch arrives.
  if (!ev.length) {
    if (!tb.innerHTML.trim()) tb.innerHTML = '<tr><td colspan="6" class="empty">' + esc(t("evtEmpty")) + "</td></tr>";
    return;
  }
  // Column order matches the header: seq, kind, request, result, operator, time.
  const head = ev.slice().reverse().slice(0, 20);
  tb.innerHTML = head.map((e) => {
    const bad = Number(e.code) !== 0;
    return '<tr' + (bad ? ' class="row-warn"' : "") + "><td>" + esc(e.seq) + "</td><td>" +
      esc(e.kind || "-") + '</td><td class="hint">' + esc(e.req || "-") + '</td><td class="' + (bad ? "down" : "") +
      '">' + esc(e.rsp || e.msg || "-") + '</td><td class="hint">' + esc(e.user || "-") + "</td><td>" +
      hhmmss(e.ts) + "</td></tr>";
  }).join("");
}

/* ---------- alarms ---------- */
function resetAlarms() {
  alarms = [];
  latestAlarm = null;
  alarmCursor = 0;
  alarmSoundSeq = 0;
  alarmSoundInit = false;
  renderAlarms();
  renderAlarmBanner();
}
async function loadAlarms() {
  if (!has(P.RISKVIEW)) return;
  try {
    const r = await api("/api/alarms?since=" + alarmCursor);
    if (!r.ok) return;
    const j = await r.json();
    const list = j.alarms || [];
    if (typeof j.cursor === "number") alarmCursor = j.cursor;
    if (typeof j.cleared_upto === "number") {
      alarms = alarms.filter((a) => Number(a.seq) > Number(j.cleared_upto));
      if (latestAlarm && Number(latestAlarm.seq) <= Number(j.cleared_upto)) latestAlarm = null;
    }
    let criticalSeq = 0;
    for (const a of list) {
      if (a.sev === "critical" && Number(a.seq) > criticalSeq) criticalSeq = Number(a.seq);
    }
    if (criticalSeq > alarmSoundSeq) {
      if (alarmSoundInit && monWarnOn && Date.now() - lastBeepAt > 5000) {
        lastBeepAt = Date.now();
        beep("critical");
      }
      alarmSoundSeq = criticalSeq;
    }
    if (!alarmSoundInit) alarmSoundInit = true;
    if (!list.length) { renderAlarms(); renderAlarmBanner(); return; }
    latestAlarm = list[list.length - 1];
    alarms = list.slice().reverse().concat(alarms).slice(0, 20);
    renderAlarms();
    renderAlarmBanner();
  } catch (e) { /* keep polling */ }
}
// Confirming an alarm clears it on the board, and dropping it locally keeps it
// from flashing back before the next poll catches the new cleared_upto.
async function confirmAlarm(seq) {
  if (!(seq > 0)) return;
  const r = await call("/api/alarms/confirm", { seq }, t("alarmConfirm"));
  if (!r.ok) return;
  alarms = alarms.filter((a) => Number(a.seq) !== Number(seq));
  if (latestAlarm && Number(latestAlarm.seq) === Number(seq)) {
    latestAlarm = alarms.length ? alarms[0] : null;
  }
  renderAlarms();
  renderAlarmBanner();
}
async function clearAlarms() {
  const r = await call("/api/alarms/confirm", {}, t("alarmClearAll"));
  if (!r.ok) return;
  alarms = [];
  latestAlarm = null;
  renderAlarms();
  renderAlarmBanner();
}
function renderAlarms() {
  const tb = $("alarms");
  if (!tb) return;
  tb.innerHTML = alarms.length ? alarms.slice(0, 20).map((a) =>
    '<tr><td>' + hhmmss(a.ts) + '</td><td class="sev-' + esc(a.sev) + '">' + esc(a.sev) + '</td><td>' + esc(a.kind) +
    '</td><td>' + esc(a.env) + '</td><td class="txt">' + esc(a.text) + '</td><td>' +
    (has(P.RISKCTL) ? '<button class="sm" onclick="confirmAlarm(' + Number(a.seq) + ')">' + t("alarmConfirm") + '</button>' : "-") +
    '</td></tr>').join("")
    : '<tr><td colspan="6" class="empty">' + t("noAlarms") + '</td></tr>';
}
function renderAlarmBanner() {
  const el = $("alarm_banner");
  if (!el) return;
  if (!latestAlarm) { el.className = "card span12 alarm hidden"; el.textContent = ""; return; }
  const a = latestAlarm;
  el.className = "card span12 alarm " + (a.sev === "critical" ? "critical" : a.sev === "warn" ? "warn" : "info");
  el.textContent = hhmmss(a.ts) + " · " + a.kind + " · " + a.text;
}

// An audible cue for a critical alarm. The desk's monitor plays a wav on the
// same transition; here a short oscillator avoids shipping an audio asset. The
// browser blocks audio until the operator has interacted with the page, so the
// first call resumes the context and stays silent, which is the intended
// behaviour rather than an error to surface.
let beepCtx = null;
let lastBeepAt = 0;
function beep(sev) {
  if (EMBED) return;  // the multi-system shell owns the audible cue globally
  try {
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return;
    if (!beepCtx) beepCtx = new AC();
    if (beepCtx.state === "suspended") { beepCtx.resume(); return; }
    const t0 = beepCtx.currentTime;
    const tones = sev === "critical" ? [880, 660, 880] : [660];
    tones.forEach((hz, i) => {
      const o = beepCtx.createOscillator();
      const g = beepCtx.createGain();
      o.type = "square";
      o.frequency.value = hz;
      const at = t0 + i * 0.18;
      g.gain.setValueAtTime(0.0001, at);
      g.gain.exponentialRampToValueAtTime(0.12, at + 0.02);
      g.gain.exponentialRampToValueAtTime(0.0001, at + 0.15);
      o.connect(g);
      g.connect(beepCtx.destination);
      o.start(at);
      o.stop(at + 0.16);
    });
  } catch (e) { /* audio is optional */ }
}

/* ---------- clearing ---------- */
async function loadClearing() {
  if (!has(P.CLEAR)) return;
  try {
    const r = await api("/api/clearing");
    if (!r.ok) return;
    lastClearing = await r.json();
    renderClearing();
    await loadClearTrades();
    await loadClearPipeline();
  } catch (e) { /* keep polling */ }
}
async function loadClearTrades() {
  try {
    const r = await api("/api/clearing/trades?since=0");
    if (!r.ok) return;
    const j = await r.json();
    const rows = (j.trades || []).slice(-30).reverse();
    const body = $("clear_trades");
    if (!body) return;
    body.innerHTML = rows.length ? rows.map((x) =>
      '<tr><td>' + hhmmss(x.ts) + '</td><td>' + esc(x.id) + '</td><td>' + x.name + '</td><td>' +
      (x.side == 1 ? t("buy") : t("sell")) + '</td><td>' + fmt(x.qty) + '</td><td>' + px6(x.px) +
      '</td><td>' + yuan(x.fee) + '</td><td>' + yuan(x.realized) + '</td></tr>').join("")
      : '<tr><td colspan="8" class="empty">' + t("noData") + '</td></tr>';
  } catch (e) { /* keep polling */ }
}
async function settleClearing() {
  try {
    const r = await api("/api/clearing?settle=1");
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    if (r.ok && j.code === 0) {
      toast(t("settleClearing") + ": " + (j.path || j.msg || ""), true);
      loadClearing();
    } else {
      toast(t("settleClearing") + ": " + (j.msg || ("HTTP " + r.status)), false);
    }
  } catch (e) { toast(t("settleClearing") + ": " + e, false); }
}
function renderClearing() {
  const box = $("clear_cards");
  if (!box) return;
  const accs = (lastClearing && lastClearing.accounts) || [];
  fillAccts(accs);
  if (!accs.length) {
    box.innerHTML = '<div class="card"><div class="empty">' + t("clearNone") + '</div></div>';
    return;
  }
  box.innerHTML = accs.map((a) => {
    const rows = a.rows || [];
    const recon = (a.recon || []).filter((r) => Number(r.diff) !== 0);
    const qty = (n, tq, yq) =>
      fmt(n) + ' <span class="hint">(' + fmt(tq) + '/' + fmt(yq) + ')</span>';
    const rowHtml = rows.length ? rows.map((r) =>
      '<tr><td>' + r.name + (r.ccy ? ' <span class="hint">' + esc(r.ccy) + '</span>' : '') + '</td><td>' +
      qty(r.long, r.long_today, r.long_yday) + '</td><td>' + qty(r.short, r.short_today, r.short_yday) +
      '</td><td>' + px6(r.avg_long) + '</td><td>' + px6(r.avg_short) + '</td><td>' + yuan(r.realized) +
      '</td><td>' + yuan(r.unrealized) + '</td><td>' + yuan(r.realized_settle) + '</td><td>' +
      yuan(r.unrealized_settle) + '</td><td>' + yuan(r.commission) + '</td><td>' + yuan(r.stamp) +
      '</td><td>' + yuan(r.fees) + '</td><td>' + yuan(r.margin) + '</td><td>' + yuan(r.mv) +
      '</td><td>' + px6(r.mark) + '</td><td>' + px6(r.settle_mark) + '</td></tr>').join("")
      : '<tr><td colspan="16" class="empty">' + t("noData") + '</td></tr>';
    const reconHtml = recon.length
      ? '<div class="sub bad-ink">' + t("clearRecon") + '</div><table><thead><tr><th>' + t("name") + '</th><th>' +
        t("clearQtyClr") + '</th><th>' + t("clearQtyPms") + '</th><th>' + t("clearDiff") + '</th></tr></thead><tbody>' +
        recon.map((r) => '<tr><td>' + r.name + '</td><td>' + fmt(r.clr) + '</td><td>' + fmt(r.pms) +
          '</td><td class="bad-ink">' + fmt(r.diff) + '</td></tr>').join("") + '</tbody></table>'
      : "";
    const days = a.days || [];
    const dayHtml = '<div class="sub">' + t("clearDays") + '</div>' + (days.length
      ? '<table><thead><tr><th>' + t("clearDay") + '</th><th>' + t("ts") + '</th><th>' + t("clearDayEquity") +
        '</th><th>' + t("clearCashBal") + '</th><th>' + t("clearNav") + '</th><th>' + t("clearRealized") +
        '</th><th>' + t("clearDaySettled") + '</th><th>' + t("fees") + '</th></tr></thead><tbody>' +
        days.map((d) => '<tr><td>' + fmt(d.day) + '</td><td>' + hhmmss(d.settle_us) + '</td><td>' +
          yuan(d.equity) + '</td><td>' + yuan(d.cash_balance) + '</td><td>' +
          (d.unit_nav ? (Number(d.unit_nav) / 1e6).toFixed(4) : "-") + '</td><td>' + yuan(d.realized) +
          '</td><td>' + yuan(d.settled) + '</td><td>' + yuan(d.fees) + '</td></tr>').join("") + '</tbody></table>'
      : '<div class="empty">' + t("clearNoDays") + '</div>');
    const cash = a.cash || [];
    const cashHtml = '<div class="sub">' + t("clearCash") + '</div>' + (cash.length
      ? '<table><thead><tr><th>' + t("ts") + '</th><th>' + t("kind") + '</th><th>' + t("clearCcy") +
        '</th><th>' + t("amount") + '</th><th>' + t("clearCashBal") + '</th></tr></thead><tbody>' +
        cash.map((m) => '<tr><td>' + hhmmss(m.ts) + '</td><td>' +
          t(MOVE_KEY[m.kind] || "kind") + '</td><td>' + esc(m.ccy || "") + '</td><td>' +
          yuan(m.amount) + '</td><td>' + yuan(m.base) + '</td></tr>').join("") + '</tbody></table>'
      : '<div class="empty">' + t("clearNoCash") + '</div>');
    const nav = a.unit_nav ? (Number(a.unit_nav) / 1e6).toFixed(4) : "-";
    const peak = a.peak_nav
      ? (Number(a.peak_nav) / 1e6).toFixed(4) + ' / ' + fmt(a.drawdown_ppm) + 'ppm'
      : "-";
    return '<div class="card"><h2>' + t("acct") + ' ' + esc(a.id) + uniTag(a._sys) +
      ' <span class="hint">' + esc(a.base_ccy || "") + '</span></h2>' +
      '<div class="kpis">' +
        kpi(t("clearCashIn"), yuan(a.cash_in)) +
        kpi(t("clearDeposits"), yuan(a.deposits)) +
        kpi(t("clearWithdrawals"), yuan(a.withdrawals)) +
        kpi(t("clearCashBal"), yuan(a.cash_balance)) +
        kpi(t("clearRealized"), yuan(a.realized)) +
        kpi(t("clearUnrealized"), yuan(a.unrealized)) +
        kpi(t("clearSettleFloat"), yuan(a.unrealized_settle)) +
        kpi(t("fees"), yuan(a.fees)) +
        kpi(t("clearMargin"), yuan(a.margin)) +
        kpi(t("clearMv"), yuan(a.market_value)) +
        kpi(t("clearEquity"), yuan(a.equity)) +
        kpi(t("clearSettleEquity"), yuan(a.equity_settle)) +
        kpi(t("clearAvailable"), yuan(a.available)) +
        kpi(t("clearTodayPnl"), yuan(a.today_pnl)) +
        kpi(t("clearTotalPnl"), yuan(a.total_pnl)) +
        kpi(t("clearNav"), nav) +
        kpi(t("clearCumNav"), a.cumulative_nav ? (Number(a.cumulative_nav) / 1e6).toFixed(4) : "-") +
        kpi(t("clearShares"), fmt(a.shares)) +
        kpi(t("clearPeakNav"), peak) +
        '<div class="kpi"><div class="l">' + t("clearReconDiff") + '</div><div class="v' +
          (Number(a.recon_diff) > 0 ? " bad" : "") + '">' + fmt(a.recon_diff) + '</div></div>' +
      '</div>' +
      '<div class="sub">' + t("clearIncome") + ' ' + yuan(a.income) + ' | ' + t("clearExpense") + ' ' +
        yuan(a.expense) + ' | ' + t("clearNetFlow") + ' ' + yuan(a.net_flow) + ' | ' +
        t("clearSharesIn") + ' ' + fmt(a.shares_in) + ' | ' + t("clearSharesOut") + ' ' + fmt(a.shares_out) +
        ' | ' + t("clearFeeSplit") + ' ' + yuan(a.mgmt_fee) + '/' + yuan(a.custody_fee) + '/' +
        yuan(a.sales_fee) + '/' + yuan(a.fin_interest) + '</div>' +
      '<div class="sub">' + t("clearDay") + ': ' + fmt(a.day_seq) + ' | ' + t("clearTrades") + ' ' + fmt(a.trades) +
        ' | ' + t("clearDayFees") + ' ' + yuan(a.day_fees) + ' | ' + t("clearDayRealized") + ' ' + yuan(a.day_realized) +
        ' | ' + t("clearDaySettled") + ' ' + yuan(a.day_settled) + '</div>' +
      '<div class="sub">' + t("clearing") + ' (' + t("clearTodayQty") + '/' + t("clearYdayQty") + ')</div>' +
      '<table><thead><tr><th>' + t("name") + '</th><th>' + t("clearLong") + '</th><th>' + t("clearShort") + '</th><th>' +
        t("clearAvgLong") + '</th><th>' + t("clearAvgShort") + '</th><th>' + t("realized") + '</th><th>' +
        t("clearFloat") + '</th><th>' + t("clearRealized") + ' S</th><th>' + t("clearUnrealized") + ' S</th><th>' +
        t("clearCommission") + '</th><th>' + t("clearStamp") + '</th><th>' + t("fees") + '</th><th>' +
        t("clearMargin") + '</th><th>' + t("clearMv") + '</th><th>' + t("clearMark") + '</th><th>' +
        t("clearSettleMark") + '</th></tr></thead><tbody>' +
        rowHtml + '</tbody></table>' + reconHtml + dayHtml + cashHtml + '</div>';
  }).join("");
}
const PIPE_STEP = ["pipeImport", "pipeClear", "pipeEval", "pipeVerify", "pipeReport"];
const PIPE_STATE = ["pipeIdle", "pipePending", "pipeRunning", "pipeOk", "pipeFailed", "pipeSkipped", "pipeBlocked"];
function renderClearPipeline() {
  const box = $("clear_pipe");
  if (!box) return;
  const accs = (lastClearPipe && lastClearPipe.accounts) || [];
  const note = $("pipe_note");
  if (note) note.textContent = lastClearPipe && lastClearPipe.path ? lastClearPipe.path : "";
  if (!accs.length) {
    box.innerHTML = '<div class="empty">' + t("pipeNoAcct") + "</div>";
    return;
  }
  box.innerHTML = accs.map((a) => {
    const steps = (a.steps || []).map((s) => {
      const st = Number(s.state) || 0;
      const cls = st === 3 ? "on" : st === 4 || st === 6 ? "off" : st === 5 ? "warn" : "";
      return '<span class="pill ' + cls + '" title="code ' + (Number(s.code) || 0) + '">' +
        esc(t(PIPE_STEP[s.i] || "pipeImport")) + " · " + esc(t(PIPE_STATE[st] || "pipeIdle")) + "</span>";
    }).join(" ");
    const rows = a.diffs || [];
    const summary = t("pipeChecked") + " " + fmt(a.checked) + " · " + t("pipeBad") + " " + fmt(a.bad) +
      " · " + t("pipeMissing") + " " + fmt(a.missing) + " · " + t("pipeWorst") + " " + fmt(a.worst);
    const table = rows.length
      ? '<table><thead><tr><th>' + t("name") + '</th><th>' + t("side") + '</th><th>' + t("clearQtyClr") +
        '</th><th>' + t("clearQtyPms") + '</th><th>' + t("clearDiff") + '</th></tr></thead><tbody>' +
        rows.map((d) => '<tr><td>' + d.name + '</td><td>' +
          (Number(d.dir) === 2 ? t("clearShort") : Number(d.dir) === 3 ? t("clearNet") : t("clearLong")) + '</td><td>' + fmt(d.clr) +
          '</td><td>' + (Number(d.has_pms) ? fmt(d.pms) : "-") + '</td><td class="bad-ink">' +
          fmt(d.diff) + '</td></tr>').join("") + '</tbody></table>'
      : '<div class="hint">' + t("pipeNoDiff") + "</div>";
    return '<div class="sub">' + esc(a.id) + ' ' + steps + '</div><div class="hint">' + summary + '</div>' + table;
  }).join("");
}
async function loadClearPipeline() {
  if (!has(P.CLEAR)) return;
  try {
    const r = await api("/api/clearing/pipeline");
    if (!r.ok) return;
    lastClearPipe = await r.json();
    renderClearPipeline();
  } catch (e) { /* keep polling */ }
}
async function runClearPipeline() {
  try {
    const r = await api("/api/clearing/pipeline?run=1");
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    if (!r.ok) { toast(t("clearPipeRun") + ": HTTP " + r.status, false); return; }
    lastClearPipe = j;
    renderClearPipeline();
    toast(t("clearPipeRun") + ": " + (j.path || t("pipeRunOk")), true);
    loadClearing();
  } catch (e) { toast(t("clearPipeRun") + ": " + e, false); }
}
function fillAccts(accs) {
  ["c_acct", "k_acct", "e_acct", "s_acct", "r_acct"].forEach((id) => {
    const sel = $(id);
    if (!sel) return;
    const want = sel.value;
    sel.innerHTML = accs.map((a) => '<option value="' + esc(a.id) + '">' + esc(a.id) + '</option>').join("");
    if (want) sel.value = want;
  });
}
async function submitCorp(ev) {
  ev.preventDefault();
  const body = {
    acct: $("k_acct").value, name: Number($("k_name").value || 0),
    event_id: Number($("k_event").value || 0), kind: Number($("k_kind").value || 1),
    per10_cash: Number($("k_cash").value || 0), per10_stock: Number($("k_stock").value || 0),
    num: Number($("k_num").value || 1), den: Number($("k_den").value || 1),
    tax_ppm: Number($("k_tax").value || 0)
  };
  if (!(body.name > 0) || !(body.event_id > 0)) { toast(t("name") + " / " + t("eventId"), false); return false; }
  await call("/api/clearing/corp", body, t("corpAction"));
  setTimeout(loadClearing, 1500);
  return false;
}
async function submitExpense(ev) {
  ev.preventDefault();
  const amount = Math.round(Number($("e_amount").value || 0));
  if (!amount) { toast(t("amount"), false); return false; }
  await call("/api/clearing/expense", { acct: $("e_acct").value, action: $("e_kind").value, amount }, t("feeAction"));
  setTimeout(loadClearing, 1500);
  return false;
}
async function submitShares(ev) {
  ev.preventDefault();
  const shares = Math.round(Number($("s_shares").value || 0));
  if (!(shares > 0)) { toast(t("shares"), false); return false; }
  await call("/api/clearing/shares", { acct: $("s_acct").value, action: $("s_kind").value, shares }, t("shareAction"));
  setTimeout(loadClearing, 1500);
  return false;
}
function mv(x) {
  return (x === null || x === undefined || Number(x) < -9e18) ? "-" : fmt(x);
}
function renderRecon(j) {
  const box = $("recon_result");
  if (!box) return;
  const rows = j.rows || [];
  const flags = (r) => (r.qty_bad ? '<span class="bad-ink">Q</span> ' : "") +
    (r.money_bad ? '<span class="bad-ink">M</span>' : (r.qty_bad ? "" : '<span class="ok-ink">ok</span>'));
  box.innerHTML = '<div class="sub">' + (j.path ? esc(j.path) : t("noData")) + ' | ' +
    t("qtyBreaks") + ' ' + fmt(j.qty_breaks) + ' | ' + t("moneyBreaks") + ' ' + fmt(j.money_breaks) + '</div>' +
    '<table><thead><tr><th>' + t("name") + '</th><th>' + t("present") + '</th><th>' +
      t("clearQtyPms") + '/' + t("stmtA") + '/' + t("stmtB") + '</th><th>' + t("clearDiff") +
      ' ia / ib / ab</th><th>' + t("clearEquity") + ' i/a/b</th><th>' + t("result") +
      '</th></tr></thead><tbody>' + (rows.length ? rows.map((r) =>
      '<tr><td>' + r.name + '</td><td>' + r.present + '</td><td>' +
      mv(r.qty[0]) + ' / ' + mv(r.qty[1]) + ' / ' + mv(r.qty[2]) + '</td><td>' +
      mv(r.dqty[0]) + ' / ' + mv(r.dqty[1]) + ' / ' + mv(r.dqty[2]) + '</td><td>' +
      mv(r.equity[0]) + ' / ' + mv(r.equity[1]) + ' / ' + mv(r.equity[2]) + '</td><td>' +
      flags(r) + '</td></tr>').join("")
      : '<tr><td colspan="6" class="empty">' + t("noData") + '</td></tr>') + '</tbody></table>';
}
async function submitRecon(ev) {
  ev.preventDefault();
  const a = ($("r_a").value || "").trim();
  if (!a) { toast(t("stmtA"), false); return false; }
  const body = {
    acct: $("r_acct").value, statement_a: a, statement_b: ($("r_b").value || "").trim(),
    qty_tol: Number($("r_qtol").value || 0), money_tol: Number($("r_mtol").value || 0)
  };
  const res = await call("/api/clearing/reconcile", body, t("reconAction"));
  if (res.ok && res.j && Array.isArray(res.j.rows)) renderRecon(res.j);
  return false;
}
async function submitCash(ev) {
  ev.preventDefault();
  const acct = $("c_acct").value;
  const action = $("c_kind").value;
  const amount = Math.round(Number($("c_amount").value || 0));
  const ccy = ($("c_ccy").value || "").trim();
  if (!(amount > 0)) { toast(t("amount"), false); return false; }
  await call("/api/clearing/cash", { acct, action, amount, ccy }, t("cashAction"));
  // The trading thread applies the request on its next beat.
  setTimeout(loadClearing, 1500);
  return false;
}
async function runClearing() {
  try {
    const r = await api("/api/clearing?run=1");
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    if (r.ok && j.code === 0) {
      toast(t("runClearing") + ": " + (j.path || j.msg || ""), true);
      const n = $("clr_note");
      if (n) n.textContent = j.path || "";
      loadClearing();
    } else {
      toast(t("runClearing") + ": " + (j.msg || ("HTTP " + r.status)), false);
    }
  } catch (e) { toast(t("runClearing") + ": " + e, false); }
}

/* ---------- system strip / strategies / research / backtest ---------- */
function drawCurve(cv, pts, key, color) {
  if (!cv) return;
  const { g, w, h } = prep(cv);
  const padL = 6, padR = 64, padT = 8, padB = 18;
  if (!pts || !pts.length) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("noData"), 10, 20);
    return;
  }
  let lo = Infinity, hi = -Infinity;
  pts.forEach((p) => {
    const v = Number(p[key]);
    if (isFinite(v)) { lo = Math.min(lo, v); hi = Math.max(hi, v); }
  });
  if (!isFinite(lo) || !isFinite(hi)) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("noData"), 10, 20);
    return;
  }
  if (hi === lo) { hi += 1; lo -= 1; }
  const iw = w - padL - padR, ih = h - padT - padB;
  const x = (i) => padL + iw * i / Math.max(1, pts.length - 1);
  const y = (v) => padT + ih * (1 - (v - lo) / (hi - lo));
  const lab = (v) => key === "dd" ? (v / 1e4).toFixed(2) + "%" : (v / 1e6).toFixed(2);
  const baseV = Math.max(lo, Math.min(hi, 0));

  g.strokeStyle = "#1e252e"; g.fillStyle = "#5b6875";
  for (let k = 0; k <= 3; ++k) {
    const v = lo + (hi - lo) * k / 3;
    const yy = Math.round(y(v)) + 0.5;
    g.beginPath(); g.moveTo(padL, yy); g.lineTo(w - padR, yy); g.stroke();
    g.fillText(lab(v), w - padR + 6, yy + 3);
  }

  g.beginPath();
  g.moveTo(x(0), y(baseV));
  pts.forEach((p, i) => g.lineTo(x(i), y(Number(p[key]))));
  g.lineTo(x(pts.length - 1), y(baseV));
  g.closePath();
  g.save();
  g.globalAlpha = 0.16;
  g.fillStyle = color;
  g.fill();
  g.restore();

  if (0 >= lo && 0 <= hi) {
    const zy = Math.round(y(0)) + 0.5;
    g.save();
    g.strokeStyle = "#8b98a7"; g.setLineDash([3, 3]);
    g.beginPath(); g.moveTo(padL, zy); g.lineTo(w - padR, zy); g.stroke();
    g.restore();
    g.fillStyle = "#8b98a7";
    g.fillText("0", w - padR + 6, zy + 3);
  }

  g.strokeStyle = color; g.lineWidth = 1.2;
  g.beginPath();
  pts.forEach((p, i) => { const yy = y(Number(p[key])); i ? g.lineTo(x(i), yy) : g.moveTo(x(i), yy); });
  g.stroke();
  g.lineWidth = 1;

  const tm = (us) => new Date(Math.round(Number(us || 0) / 1000)).toLocaleTimeString();
  g.fillStyle = "#5b6875";
  g.fillText(tm(pts[0].t), padL, h - 5);
  g.fillText(tm(pts[pts.length - 1].t), Math.max(padL, w - padR - 58), h - 5);
}

async function loadSystem() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/system");
    if (!r.ok) return;
    sys = await r.json();
    lastSysAt = Date.now();
    renderSystem();
  } catch (e) { /* keep polling */ }
}
function renderSystem() {
  if (!sys) return;
  const caps = sys.caps || {};
  if (Number(caps.basket_legs) > 0) basketMaxLegs = Number(caps.basket_legs);
  updateBasketLegHint();
  // System status lives in its precise places: the header pills, the systems
  // wall, the ops panes and this risk form. A repeated aggregate strip above
  // every tab was noise, so only the pre-trade rules block is refreshed here.
  renderPre(sys.pre);
}

function renderPre(p) {
  const box = $("pre_rules");
  if (!box) return;
  if (!p) { box.textContent = "-"; return; }
  const on = (v) => Number(v || 0) ? fmt(v) : t("off");
  const caps = (p.notional || []).map((v, i) => (i ? "C" + i : "D") + "=" + (Number(v) ? fmt(v) : "∞")).join(" ");
  const accts = (p.accts || []).map((a) => a.acct + ": 1s=" + fmt(a.o1) + " 10s=" + fmt(a.o10) +
    " c10=" + fmt(a.c10) + " n10=" + fmt(a.n10) + " r=" + fmt(a.ratio) + "ppm").join(" | ");
  box.innerHTML = '<div>1s ' + on(p.orders_1s) + " · 10s " + on(p.orders_10s) + " · mkt " + on(p.market_1s) +
    " · cancel " + on(p.cancel_ratio_ppm) + "ppm · cancel amt " + on(p.cancel_amount_ppm) + "ppm · self " +
    (Number(p.self_trade) ? t("on") : t("off")) + " · lists " + fmt(p.open_list) + "/" + fmt(p.close_list) +
    " · active " + fmt(p.active) + "</div>" +
    '<div class="sub">' + esc(t("px")) + " cap</div><div>" + esc(caps) + "</div>" +
    '<div class="sub">flow</div><div>' + esc(accts || "-") + "</div>" +
    exemptLine(p);
}

// The exemption list and how many orders have skipped the gate, so an
// unguarded strategy is visible rather than merely absent from the reject count.
function exemptLine(p) {
  const list = (p && p.exempt) ? String(p.exempt) : "";
  const n = Number(p && p.bypassed) || 0;
  if (!list && n === 0) return "";
  const ids = list ? list.split(/[,\s]+/).filter(Boolean).map(esc).join(", ") : t("rmsExemptNone");
  return '<div class="sub">' + esc(t("rmsExempt")) + '</div><div class="exempt">' + ids +
    ' <span class="hint">· ' + esc(t("rmsBypassed")) + " " + fmt(n) + "</span></div>" +
    '<div class="hint">' + esc(t("rmsExemptHint")) + "</div>";
}

let stratSeries = {};
let stratSelected = "";
let stratHidden = new Set();
const STRAT_COLORS = ["#58a6ff", "#3fb950", "#d29922", "#f85149", "#bc8cff",
                      "#39c5cf", "#ff7b72", "#79c0ff", "#56d364", "#e3b341"];
const SP_FIELD = { pnl: 1, realized: 2, unrealized: 3, position: 4, factor: 5, orders: 6, fill_qty: 7, rejects: 8 };

function stratMult(s) {
  if (!s) return 1;
  const i = instrMap[String(s.instrument)];
  const m = Number(i && i.mult);
  return Number.isFinite(m) && m > 0 ? m : 1;
}
function stratRawPnl(s) {
  if (!s) return 0;
  if (s.pnl !== undefined && s.pnl !== null) return Number(s.pnl) || 0;
  return (Number(s.realized) || 0) + (Number(s.unrealized) || 0);
}
function stratToYuan(v, s) {
  return (Number(v) || 0) * stratMult(s) / 1e4;
}
// 1e-4 price units times quantity times contract multiplier -> CNY.
function stratPnl(s) { return stratToYuan(stratRawPnl(s), s); }
function stratReturnPpm(s) {
  const turnover = Number(s && s.turnover) || 0;
  if (turnover <= 0) return null;
  return stratRawPnl(s) / turnover * 1e6;
}
function spMoney(v) {
  const n = Number(v);
  if (!Number.isFinite(n)) return "-";
  return n.toLocaleString("en-US", { minimumFractionDigits: 2, maximumFractionDigits: 2 });
}
function spMoneyAxis(v) {
  const n = Number(v);
  if (!Number.isFinite(n)) return "-";
  const a = Math.abs(n);
  if (a >= 1e6) return (n / 1e6).toFixed(2) + "M";
  if (a >= 1e4) return (n / 1e3).toFixed(1) + "k";
  return n.toFixed(2);
}
function spPointValue(p, field, s) {
  const raw = Number(p[field]) || 0;
  return field <= 3 ? stratToYuan(raw, s) : raw;
}
function stratOriginLabel(s) {
  return String(s && s.origin) === "seat" ? t("spOriginSeat") + " #" + (Number(s && s.seat) || 0)
                                          : t("spOriginInline");
}
function spCompact(v) {
  const n = Number(v);
  if (!Number.isFinite(n)) return "-";
  const a = Math.abs(n);
  if (a >= 1e9) return (n / 1e9).toFixed(2) + "G";
  if (a >= 1e6) return (n / 1e6).toFixed(2) + "M";
  if (a >= 1e4) return (n / 1e3).toFixed(1) + "k";
  return Number.isInteger(n) ? String(n) : n.toFixed(2);
}
function stratSpark(seriesId, key) {
  const pts = stratSeries[String(seriesId)] || [];
  if (pts.length < 2) return '<span class="hint">-</span>';
  const field = SP_FIELD[key] || 1;
  const vals = pts.slice(-60).map((p) => Number(p[field]) || 0);
  let lo = vals[0], hi = vals[0];
  vals.forEach((v) => { if (v < lo) lo = v; if (v > hi) hi = v; });
  const span = hi - lo || 1;
  const w = 64, hgt = 20, p = 1;
  let d = "";
  vals.forEach((v, i) => {
    const x = p + (i * (w - 2 * p)) / (vals.length - 1);
    const y = hgt - p - ((v - lo) / span) * (hgt - 2 * p);
    d += (i ? " L" : "M") + x.toFixed(1) + " " + y.toFixed(1);
  });
  const up = vals[vals.length - 1] >= vals[0];
  return '<svg class="spark" viewBox="0 0 ' + w + " " + hgt + '" preserveAspectRatio="none"><path d="' +
    d + '" fill="none" stroke="' + (up ? "var(--ok)" : "var(--bad)") + '" stroke-width="1.2"/></svg>';
}
async function loadStrategies() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/strategies");
    if (!r.ok) return;
    const j = await r.json();
    strategies = j.strategies || [];
    if (stratSelected && !strategies.some((s) => String(s.id) === String(stratSelected))) stratSelected = "";
    if (!stratSelected && strategies.length) stratSelected = String(strategies[0].id);
    renderStrategies();
    renderStrategyPerf();
    loadStrategySeries();
  } catch (e) { /* keep polling */ }
}
async function loadStrategySeries() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/strategy/series?limit=160");
    if (!r.ok) return;
    const j = await r.json();
    const next = {};
    (j.series || []).forEach((s) => { next[String(s.id)] = s.points || []; });
    stratSeries = next;
    renderStrategies();
    renderStrategyPerf();
  } catch (e) { /* keep the last curves */ }
}
function clearStratCanvas(cv, msg) {
  if (!cv) return;
  const { g } = prep(cv);
  g.fillStyle = "#8b98a7";
  g.fillText(String(msg || ""), 10, 20);
}
function drawStratCompare(cv, rows, metric, mode) {
  if (!cv) return;
  const field = SP_FIELD[metric] || SP_FIELD.pnl;
  const active = [];
  rows.forEach((s, i) => {
    if (stratHidden.has(String(s.id))) return;
    const pts = stratSeries[String(s._series_id || s.id)] || [];
    if (!pts.length) return;
    const vals = pts.map((p) => spPointValue(p, field, s));
    active.push({ s, pts, color: STRAT_COLORS[i % STRAT_COLORS.length], vals });
  });
  const { g, w, h: hgt } = prep(cv);
  if (!active.length) {
    g.fillStyle = "#8b98a7";
    g.fillText(rows.length ? t("spAllHidden") : t("spNoSeries"), 10, 20);
    return;
  }
  const norm = mode === "norm";
  if (norm) {
    active.forEach((it) => {
      const base = it.vals.find((v) => Number.isFinite(v)) || 0;
      let maxAbs = 0;
      const deltas = it.vals.map((v) => {
        const d = Number.isFinite(v) ? v - base : 0;
        if (Math.abs(d) > maxAbs) maxAbs = Math.abs(d);
        return d;
      });
      const denom = maxAbs > 0 ? maxAbs : 1;
      it.plot = deltas.map((d) => d / denom * 100);
    });
  } else {
    active.forEach((it) => { it.plot = it.vals.map((v) => Number.isFinite(v) ? v : 0); });
  }
  let minT = Infinity, maxT = -Infinity, lo = Infinity, hi = -Infinity;
  active.forEach(({ pts, plot }) => pts.forEach((p, k) => {
    const tt = Number(p[0]) || 0, v = plot[k];
    if (!Number.isFinite(v)) return;
    if (tt < minT) minT = tt;
    if (tt > maxT) maxT = tt;
    if (v < lo) lo = v;
    if (v > hi) hi = v;
  }));
  if (!Number.isFinite(lo) || !Number.isFinite(hi)) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("spNoSeries"), 10, 20);
    return;
  }
  if (minT === maxT) { minT -= 500000; maxT += 500000; }
  if (hi === lo) {
    const pad = norm ? 10 : Math.max(1, Math.abs(hi) * 0.001);
    lo -= pad;
    hi += pad;
  }
  const padL = 8, padR = 76, padT = 10, padB = 20;
  const x = (t) => padL + (w - padL - padR) * ((t - minT) / (maxT - minT || 1));
  const y = (v) => padT + (hgt - padT - padB) * (1 - (v - lo) / (hi - lo));
  const axis = norm ? (v) => v.toFixed(0) + "%" : (field <= 3 ? spMoneyAxis : spCompact);
  g.strokeStyle = "#1e252e";
  g.fillStyle = "#5b6875";
  for (let k = 0; k <= 3; ++k) {
    const v = lo + (hi - lo) * k / 3;
    const yy = Math.round(y(v)) + 0.5;
    g.beginPath(); g.moveTo(padL, yy); g.lineTo(w - padR, yy); g.stroke();
    g.fillText(axis(v), w - padR + 4, yy + 3);
  }
  if (lo < 0 && hi > 0) {
    const zy = Math.round(y(0)) + 0.5;
    g.save();
    g.strokeStyle = "#8b98a7";
    g.setLineDash([3, 3]);
    g.beginPath(); g.moveTo(padL, zy); g.lineTo(w - padR, zy); g.stroke();
    g.restore();
  }
  active.forEach(({ s, pts, color, plot }) => {
    g.strokeStyle = color;
    g.lineWidth = String(s.id) === String(stratSelected) ? 2 : 1.2;
    g.beginPath();
    let started = false;
    pts.forEach((p, k) => {
      const t = Number(p[0]) || 0, v = plot[k];
      if (!Number.isFinite(v)) return;
      const xx = x(t), yy = y(v);
      if (!started) { g.moveTo(xx, yy); started = true; } else g.lineTo(xx, yy);
    });
    g.stroke();
    g.lineWidth = 1;
  });
  g.fillStyle = "#5b6875";
  const tm = (us) => new Date(Math.round(Number(us || 0) / 1000)).toLocaleTimeString();
  g.fillText(tm(minT), padL, hgt - 5);
  g.fillText(tm(maxT), Math.max(padL, w - padR - 58), hgt - 5);
}
function drawStratDetail(cv, pts, sel) {
  if (!cv) return;
  const { g, w, h: hgt } = prep(cv);
  if (!pts || !pts.length) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("spNoSeries"), 10, 20);
    return;
  }
  const lines = [
    { field: 2, color: "#58a6ff", key: "spRealized" },
    { field: 3, color: "#d29922", key: "spUnrealized" },
    { field: 1, color: "#3fb950", key: "spPnl" }
  ];
  const vals = lines.map((ln) => pts.map((p) => spPointValue(p, ln.field, sel)));
  let minT = Infinity, maxT = -Infinity, lo = Infinity, hi = -Infinity;
  pts.forEach((p, k) => {
    const tt = Number(p[0]) || 0;
    if (tt < minT) minT = tt;
    if (tt > maxT) maxT = tt;
    vals.forEach((arr) => {
      const v = arr[k];
      if (!Number.isFinite(v)) return;
      if (v < lo) lo = v;
      if (v > hi) hi = v;
    });
  });
  if (!Number.isFinite(lo) || !Number.isFinite(hi)) { g.fillStyle = "#8b98a7"; g.fillText(t("spNoSeries"), 10, 20); return; }
  if (minT === maxT) { minT -= 500000; maxT += 500000; }
  if (hi === lo) { const pad = Math.max(1, Math.abs(hi) * 0.001); lo -= pad; hi += pad; }
  const padL = 8, padR = 72, padT = 46, padB = 18;
  const x = (t) => padL + (w - padL - padR) * ((t - minT) / (maxT - minT || 1));
  const y = (v) => padT + (hgt - padT - padB) * (1 - (v - lo) / (hi - lo));
  const lastK = pts.length - 1;
  lines.forEach((ln, k) => {
    g.fillStyle = ln.color;
    g.fillText(t(ln.key) + " " + spMoney(vals[k][lastK]), padL + 2, 12 + k * 11);
  });
  g.strokeStyle = "#1e252e";
  g.fillStyle = "#5b6875";
  for (let k = 0; k <= 3; ++k) {
    const v = lo + (hi - lo) * k / 3;
    const yy = Math.round(y(v)) + 0.5;
    g.beginPath(); g.moveTo(padL, yy); g.lineTo(w - padR, yy); g.stroke();
    g.fillText(spMoneyAxis(v), w - padR + 4, yy + 3);
  }
  if (lo < 0 && hi > 0) {
    const zy = Math.round(y(0)) + 0.5;
    g.save();
    g.strokeStyle = "#8b98a7";
    g.setLineDash([3, 3]);
    g.beginPath(); g.moveTo(padL, zy); g.lineTo(w - padR, zy); g.stroke();
    g.restore();
  }
  lines.forEach((ln, idx) => {
    g.strokeStyle = ln.color;
    g.lineWidth = ln.field === 1 ? 1.8 : 1.1;
    g.beginPath();
    let started = false;
    pts.forEach((p, k) => {
      const t = Number(p[0]) || 0, v = vals[idx][k];
      if (!Number.isFinite(v)) return;
      const xx = x(t), yy = y(v);
      if (!started) { g.moveTo(xx, yy); started = true; } else g.lineTo(xx, yy);
    });
    g.stroke();
    g.lineWidth = 1;
  });
  g.fillStyle = "#5b6875";
  const tm = (us) => new Date(Math.round(Number(us || 0) / 1000)).toLocaleTimeString();
  g.fillText(tm(minT), padL, hgt - 5);
  g.fillText(tm(maxT), Math.max(padL, w - padR - 58), hgt - 5);
}
function renderStrategyPerf() {
  const rows = strategies || [];
  const meta = $("sp_meta"), kpis = $("sp_kpis"), legend = $("sp_legend");
  if (!rows.length) {
    if (meta) meta.textContent = t("spNoStrat");
    if (kpis) kpis.innerHTML = "";
    if (legend) legend.innerHTML = "";
    if ($("sp_sel_meta")) $("sp_sel_meta").textContent = "";
    if ($("sp_sel_kpis")) $("sp_sel_kpis").innerHTML = "";
    clearStratCanvas($("sp_chart"), t("spNoStrat"));
    clearStratCanvas($("sp_detail"), t("spNoSeries"));
    return;
  }
  const running = rows.filter((s) => Number(s.state) === 1).length;
  const sum = (k) => rows.reduce((a, s) => a + (Number(s[k]) || 0), 0);
  const totalPnl = rows.reduce((a, s) => a + stratPnl(s), 0);
  if (meta) meta.textContent = fmt(rows.length) + " · " + fmt(running) + " " + t("running");
  if (kpis) {
    kpis.innerHTML = kpi(t("tabStrategies"), fmt(rows.length)) + kpi(t("running"), fmt(running)) +
      kpi(t("spPnl"), spMoney(totalPnl)) + kpi(t("spFills"), fmt(sum("fill_qty"))) +
      kpi(t("rejects"), fmt(sum("rejects")));
  }
  if (!stratSelected || !rows.some((s) => String(s.id) === String(stratSelected))) {
    stratSelected = String(rows[0].id);
  }
  const sel = rows.find((s) => String(s.id) === String(stratSelected)) || rows[0];
  if (legend) {
    legend.innerHTML = rows.map((s, i) => {
      const color = STRAT_COLORS[i % STRAT_COLORS.length];
      const pnl = stratPnl(s);
      const hidden = stratHidden.has(String(s.id));
      return '<span class="sp-leg"><input type="checkbox" data-sp-vis="' + esc(String(s.id)) + '"' +
        (hidden ? '' : ' checked') + ' title="' + esc(t("spHidden")) + '">' +
        '<button class="sm" data-sp-id="' + esc(String(s.id)) + '" style="border-color:' + color +
        ';' + (String(s.id) === String(sel.id) ? 'background:#17212c;' : '') + '">' +
        '<span style="color:' + color + '">●</span> ' + esc(s._native_id || s.id) + uniTag(s._sys) +
        ' <span class="' + (pnl < 0 ? 'bad-ink' : '') + '">' + spMoney(pnl) + '</span></button></span>';
    }).join(" ");
    legend.querySelectorAll("button[data-sp-id]").forEach((b) => {
      b.onclick = () => stratSelect(b.dataset.spId);
    });
    legend.querySelectorAll("input[data-sp-vis]").forEach((cb) => {
      cb.onchange = () => {
        const id = String(cb.dataset.spVis);
        if (cb.checked) stratHidden.delete(id);
        else stratHidden.add(id);
        renderStrategyPerf();
      };
    });
  }
  if ($("sp_sel_meta")) {
    $("sp_sel_meta").textContent = (sel._native_id || sel.id) + " · " + stratOriginLabel(sel) + " · " + stratName(sel);
  }
  if ($("sp_sel_kpis")) {
    const pnl = stratPnl(sel);
    const ret = stratReturnPpm(sel);
    $("sp_sel_kpis").innerHTML =
      kpi(t("spPnl"), '<span class="' + (pnl < 0 ? 'bad-ink' : '') + '">' + spMoney(pnl) + "</span>") +
      kpi(t("spReturn"), ret === null ? "-" : Math.round(ret).toLocaleString("en-US") + " ppm") +
      kpi(t("spRealized"), spMoney(stratToYuan(sel.realized, sel))) +
      kpi(t("spUnrealized"), spMoney(stratToYuan(sel.unrealized, sel))) +
      kpi(t("position"), fmt(sel.position)) +
      kpi(t("factor"), fmt(sel.factor)) +
      kpi(t("spFills") + " / " + t("rejects"), fmt(sel.fill_qty) + " / " + fmt(sel.rejects));
  }
  const metric = ($("sp_metric") && $("sp_metric").value) || "pnl";
  const mode = ($("sp_mode") && $("sp_mode").value) || "raw";
  drawStratCompare($("sp_chart"), rows, metric, mode);
  drawStratDetail($("sp_detail"), stratSeries[String(sel._series_id || sel.id)] || [], sel);
}
function stratSelect(id) {
  stratSelected = String(id);
  renderStrategies();
  renderStrategyPerf();
}
function fillStratAcct() {
  const box = $("st_acct_box");
  if (!box) return;
  const cur = $("st_acct") ? $("st_acct").value : "default";
  if (accounts.length) {
    box.innerHTML = '<select id="st_acct">' + accounts.map((a) =>
      '<option value="' + esc(a.id) + '">' + esc(a.id) + '</option>').join("") + '</select>';
    if (cur && accounts.some((a) => a.id === cur)) $("st_acct").value = cur;
  } else {
    box.innerHTML = '<input id="st_acct" value="' + esc(cur || "default") + '">';
  }
}
function renderStrategies() {
  const tb = $("strat_rows");
  if (!tb) return;
  if (!strategies.length) {
    tb.innerHTML = '<tr><td colspan="19" class="empty">' + t("noData") + '</td></tr>';
    return;
  }
  tb.innerHTML = strategies.map((s) => {
    const isSeat = String(s.origin) === "seat";
    const act = (a, key, cls) => '<button class="sm' + (cls ? " " + cls : "") + '" data-act="' + a +
      '" data-id="' + esc(s.id) + '">' + t(key) + '</button>';
    const apt = (a, key, cls) => '<button class="sm' + (cls ? " " + cls : "") + '" data-app-act="' + a +
      '" data-app-name="' + esc(s.app) + '" data-app-sys="' + esc(s._sys || "") + '">' + t(key) + '</button>';
    const btns = [];
    if (isSeat) {
      if (s.app) {
        if (Number(s.state) === 1) btns.push(apt("stop", "appStop", "bad"));
        else btns.push(apt("start", "appStart"));
      }
    } else {
      if (s.state !== 1) btns.push(act("start", "start"));
      if (s.state === 1) btns.push(act("pause", "pause"));
      if (s.state === 2) btns.push(act("resume", "resume"));
      if (s.state !== 3) btns.push(act("stop", "stop"));
      btns.push(act("remove", "delete", "bad"));
    }
    const pnl = stratPnl(s);
    const ret = stratReturnPpm(s);
    const sid = String(s._series_id || s.id);
    const pnlCell = '<td' + (pnl < 0 ? ' class="bad-ink"' : pnl > 0 ? ' class="ok-ink"' : '') + '>' + spMoney(pnl) +
      (ret === null ? '' : '<div class="hint">' + Math.round(ret).toLocaleString("en-US") + ' ppm</div>') + '</td>';
    return '<tr data-sp-row="' + esc(String(s.id)) + '"' +
      (String(s.id) === String(stratSelected) ? ' class="sel"' : '') +
      ' style="cursor:pointer" title="' + esc(t("spDetail")) + '"><td>' + esc(s._native_id || s.id) + uniTag(s._sys) +
      '</td><td class="txt">' + esc(stratOriginLabel(s)) + '</td><td>' + esc(stratName(s)) + '</td><td>' + esc(kindName(s.kind)) +
      '</td><td>' + fmt(s.window) + '</td><td>' + esc(signName(s.sign)) + '</td><td title="' +
      esc(s.threshold_ppm) + '">' + pctPpm(s.threshold_ppm, 4) + '</td><td>' + esc(acctLabel(s.acct)) +
      '</td><td>' + (Number(s.kind) === 9 ? esc(codeOf(s.instrument)) + "/" + esc(codeOf(s.instrument_b)) : esc(codeOf(s.instrument))) +
      '</td><td>' + fmt(s.factor) + '</td><td>' + fmt(s.position) +
      '</td>' + pnlCell + '<td>' + fmt(s.signals) + '</td><td>' + fmt(s.orders) +
      '</td><td title="' + esc(t("spFills") + " " + fmt(s.fills)) + '">' + fmt(Number(s.fill_qty) || Number(s.fills) || 0) +
      '</td><td' + (Number(s.rejects) ? ' class="bad-ink"' : '') + '>' + fmt(s.rejects) +
      '</td><td>' + stratSpark(sid, "pnl") + '</td><td class="txt">' +
      esc(s.note || "") + '</td><td>' + btns.join(" ") + '</td></tr>';
  }).join("");
  tb.querySelectorAll("button[data-act]").forEach((b) => {
    b.onclick = (ev) => {
      if (ev) ev.stopPropagation();
      strategyAction(b.dataset.act, b.dataset.id, b);
    };
  });
  tb.querySelectorAll("button[data-app-act]").forEach((b) => {
    b.onclick = (ev) => {
      if (ev) ev.stopPropagation();
      seatAppAction(b.dataset.appAct, b.dataset.appName, b.dataset.appSys, b);
    };
  });
  tb.querySelectorAll("tr[data-sp-row]").forEach((tr) => {
    tr.onclick = () => stratSelect(tr.dataset.spRow);
  });
}
async function loadPair() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/pair");
    if (!r.ok) return;
    pairData = await r.json();
    renderPair();
    renderPackages();
  } catch (e) { /* keep polling */ }
}
function renderPair() {
  const tb = $("pair_rows");
  if (!tb) return;
  const rows = (pairData && pairData.pairs) || [];
  if (!rows.length) {
    tb.innerHTML = '<tr><td colspan="12" class="empty">' + t("noData") + '</td></tr>';
    return;
  }
  tb.innerHTML = rows.map((p) => {
    const sid = String(p._series_id || p.id);
    const ma = Number((instrMap[String(p.name_a)] || {}).mult) || 1;
    const realized = (Number(p.realized) || 0) * ma / 1e4;
    return '<tr data-sp-row="' + esc(sid) + '" style="cursor:pointer"><td>' + esc(p.id) + '</td>' +
      '<td class="txt">' + esc(t("spOriginInline")) + '</td><td>' + esc(p.state_name) + uniTag(p._sys) + '</td><td>' +
      esc(codeOf(p.name_a)) + '/' + esc(codeOf(p.name_b)) + '</td><td>' + fmt(p.z_ppm) + '</td><td>' +
      fmt(p.spread) + '</td><td>' + fmt(p.pos_a) + '/' + fmt(p.pos_b) + '</td><td>' + fmt(p.rounds) +
      '</td><td>' + fmt(p.wins) + '/' + fmt(p.losses) + '</td><td' +
      (realized < 0 ? ' class="bad-ink"' : '') + '>' + spMoney(realized) + '</td><td>' +
      fmt(p.timeouts) + '/' + fmt(p.stop_hits) + '</td><td>' + stratSpark(sid, "pnl") + '</td></tr>';
  }).join("");
  tb.querySelectorAll("tr[data-sp-row]").forEach((tr) => {
    tr.onclick = () => {
      if (strategies.some((s) => String(s.id) === tr.dataset.spRow)) stratSelect(tr.dataset.spRow);
    };
  });
}
// Manual pair packages: the operator keeps two legs together as one unit.
const PKG_STATE_KEY = { open: "pkgOpen", closed: "pkgClosed", cancelled: "pkgCancelled" };
function renderPackages() {
  const tb = $("pkg_rows");
  if (!tb) return;
  const rows = (pairData && pairData.packages) || [];
  if (!rows.length) {
    tb.innerHTML = '<tr><td colspan="8" class="empty">' + t("pkgNone") + '</td></tr>';
    return;
  }
  tb.innerHTML = rows.map((p) => {
    const open = p.state_name === "open";
    const act = open
      ? '<button onclick="pkgAction(\'fill\',' + p.id + ',1,1)">' + t("pkgFillA") + '</button> ' +
        '<button onclick="pkgAction(\'fill\',' + p.id + ',1,2)">' + t("pkgFillB") + '</button> ' +
        '<button onclick="pkgAction(\'close\',' + p.id + ')">' + t("pkgClose") + '</button> ' +
        '<button class="bad" onclick="pkgAction(\'cancel\',' + p.id + ')">' + t("pkgCancel") + '</button>'
      : "";
    return '<tr><td>' + fmt(p._native_id || p.id) + uniTag(p._sys) + '</td><td>' + esc(t(PKG_STATE_KEY[p.state_name] || "pkgState")) + '</td><td>' +
      esc(codeOf(p.name_a)) + '/' + esc(codeOf(p.name_b)) + '</td><td>' + fmt(p.qty_a) + '/' + fmt(p.qty_b) + '</td><td>' +
      fmt(p.filled_a) + '/' + fmt(p.filled_b) + '</td><td>' + fmt(p.remain_a) + '/' + fmt(p.remain_b) +
      '</td><td>' + esc(p.note || "") + '</td><td>' + act + '</td></tr>';
  }).join("");
}
async function createPkg(ev) {
  ev.preventDefault();
  const res = await call("/api/pair", {
    action: "create",
    name_a: num("pk_an"),
    name_b: num("pk_bn"),
    qty_a: num("pk_q"),
    ratio_ppm: num("pk_ratio"),
    fx_ppm: num("pk_fx"),
    note: ($("pk_note").value || "").trim()
  }, t("pkgCreate"));
  if (res.ok) { $("pk_note").value = ""; loadPair(); }
  return false;
}
async function pkgAction(action, id, qty, leg) {
  const body = { action, id };
  if (qty !== undefined) body.qty = qty;
  if (leg !== undefined) body.leg = leg;
  const key = "pkg" + action.charAt(0).toUpperCase() + action.slice(1);
  const res = await call("/api/pair", body, t(action === "fill" ? (leg === 1 ? "pkgFillA" : "pkgFillB") : key));
  if (res.ok) loadPair();
}

// Credit terms per account. Source tells who wrote the row: a counter asset
// query, an operator, or nobody (zeros).
let creditData = { accounts: [] };
function creditSourceName(s) {
  return Number(s) === 1 ? t("srcCounter") : Number(s) === 2 ? t("srcManual") : t("srcNone");
}
async function loadCredit() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/credit");
    if (!r.ok) return;
    creditData = await r.json();
    renderCredit();
  } catch (e) { /* keep polling */ }
}
function renderCredit() {
  const tb = $("credit_rows");
  if (!tb) return;
  const rows = (creditData && creditData.accounts) || [];
  tb.innerHTML = rows.length
    ? rows.map((a) =>
      '<tr><td>' + esc(a.id) + '</td><td>' + esc(creditSourceName(a.source)) + '</td><td>' + fmt(a.asset_balance) +
      '</td><td>' + fmt(a.total_debt) + '</td><td>' + fmt(a.fund_debt) + '</td><td>' + fmt(a.stock_debt) +
      '</td><td>' + fmt(a.assure_ratio_ppm) + '</td><td>' + fmt(a.finance_quota) + '</td><td>' +
      fmt(a.finance_left) + '</td><td>' + fmt(a.shortsell_quota) + '</td><td>' + fmt(a.shortsell_left) +
      '</td><td>' + fmt(a.long_qty) + '</td><td>' + fmt(a.short_qty) + '</td><td>' +
      fmt(a.special_short) + '</td></tr>').join("")
    : '<tr><td colspan="14" class="empty">' + t("noData") + '</td></tr>';
  const fill = (sel) => {
    if (!sel) return;
    const want = sel.value;
    sel.innerHTML = rows.map((a) => '<option value="' + a.acct + '">' + esc(a.id) + '</option>').join("");
    if (want) sel.value = want;
  };
  fill($("cr_acct"));
  fill($("cr_set_acct"));
}
async function setCredit(ev) {
  ev.preventDefault();
  const acctSel = $("cr_set_acct") || $("cr_acct");
  const res = await call("/api/credit", {
    action: "set",
    acct: Number((acctSel && acctSel.value) || 0),
    asset_balance: num("cr_asset"),
    total_debt: num("cr_debt"),
    fund_debt: num("cr_fund"),
    stock_debt: num("cr_stock"),
    finance_quota: num("cr_fin"),
    shortsell_quota: num("cr_short"),
    assure_ratio_ppm: num("cr_assure")
  }, t("creditSet"));
  if (res.ok) loadCredit();
  return false;
}
async function clearCredit() {
  const sel = $("cr_set_acct") || $("cr_acct");
  const acct = Number((sel && sel.value) || 0);
  if (!acct) return;
  const res = await call("/api/credit", { action: "clear", acct }, t("creditClear"));
  if (res.ok) loadCredit();
}
let borrowRows = [];
function creditAcctNum() {
  const id = $("cr_acct") ? $("cr_acct").value : "";
  const a = accounts.find((x) => x.id === id);
  return a ? Number(a.num) : 0;
}
function borrowQty(acct, name) {
  const row = borrowRows.find((r) => Number(r.acct) === Number(acct) && Number(r.name) === Number(name));
  return row ? Number(row.qty) || 0 : 0;
}
async function loadBorrow() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/borrow");
    if (r.ok) { const j = await r.json(); borrowRows = j.rows || []; renderBorrow(); }
  } catch (e) { /* keep */ }
}
function renderBorrow() {
  const tb = $("borrow_rows");
  if (tb) {
    tb.innerHTML = borrowRows.length ? borrowRows.map((r) =>
      "<tr><td>" + fmt(r.acct) + "</td><td>" + esc(r.code || r.name) + "</td><td>" + fmt(r.qty) +
      "</td><td>" + esc(creditSourceName(r.source)) +
      '</td><td><button class="sm" onclick="clearBorrow(' + r.acct + "," + r.name + ')">' +
      t("borrowClear") + "</button></td></tr>").join("")
      : '<tr><td colspan="5" class="empty">' + t("noData") + "</td></tr>";
  }
  const cb = $("cr_borrow");
  if (cb) {
    cb.innerHTML = borrowRows.length ? borrowRows.map((r) =>
      "<tr><td>" + fmt(r.acct) + "</td><td>" + esc(r.code || r.name) + "</td><td>" + fmt(r.qty) + "</td></tr>").join("")
      : '<tr><td colspan="3" class="empty">' + t("noData") + "</td></tr>";
  }
}
async function setBorrow(ev) {
  ev.preventDefault();
  const res = await call("/api/borrow", {
    action: "set", acct: num("bw_acct"), name: num("bw_name"), qty: num("bw_qty")
  }, t("borrowSet"));
  if (res.ok) loadBorrow();
  return false;
}
async function clearBorrow(acct, name) {
  const res = await call("/api/borrow", { action: "clear", acct: Number(acct), name: Number(name) }, t("borrowClear"));
  if (res.ok) loadBorrow();
}
async function setRiskLimits(ev) {
  ev.preventDefault();
  await call("/api/risk/limits", {
    max_order_qty: num("rl_qty"),
    max_order_notional: num("rl_notional"),
    max_pos_long: num("rl_long"),
    max_pos_short: num("rl_short"),
    max_daily_notional: num("rl_daily"),
    max_orders_per_sec: num("rl_rate"),
    max_live_orders: num("rl_live"),
    price_band_ppm: num("rl_band"),
    tick_size: num("rl_tick"),
    lot_size: num("rl_lot")
  }, t("rmsSet"));
  return false;
}

let lastBreakerConf = null;
let lastBrkAt = 0;
let brkFormSynced = false;
function renderBreakerConf(j, syncForm) {
  if (!j) return;
  lastBreakerConf = j;
  if ($("brk_path")) $("brk_path").textContent = j.path || "-";
  const flag = (v) => Number(v) ? t("on") : t("off");
  if ($("brk_rows")) {
    $("brk_rows").innerHTML =
      '<tr><td>' + esc(t("brkRiskGuard")) + '</td><td>' + flag(j.risk_guard) + '</td></tr>' +
      '<tr><td>' + esc(t("brkDailyLoss")) + '</td><td>' + fmt(j.max_daily_loss) + '</td></tr>' +
      '<tr><td>' + esc(t("brkDrawdown")) + '</td><td>' + fmt(j.max_drawdown_ppm) + '</td></tr>' +
      '<tr><td>' + esc(t("brkRejectPpm")) + '</td><td>' + fmt(j.max_reject_ppm) + '</td></tr>' +
      '<tr><td>' + esc(t("brkStaleUs")) + '</td><td>' + fmt(j.stale_tick_us) + '</td></tr>' +
      '<tr><td>' + esc(t("brkStrat")) + '</td><td>' + flag(j.strategy_breaker) + '</td></tr>' +
      '<tr><td>' + esc(t("brkRejLimit")) + '</td><td>' + fmt(j.strategy_reject_limit) + '</td></tr>' +
      '<tr><td>' + esc(t("brkPauseUs")) + '</td><td>' + fmt(j.strategy_pause_us) + '</td></tr>';
  }
  if (!syncForm && brkFormSynced) return;
  const setNum = (id, v) => {
    const el = $(id);
    if (el && document.activeElement !== el) el.value = String(v == null ? 0 : v);
  };
  const setFlag = (id, v) => {
    const el = $(id);
    if (el && document.activeElement !== el) el.value = Number(v) ? "1" : "0";
  };
  setFlag("brk_risk_guard", j.risk_guard);
  setNum("brk_daily_loss", j.max_daily_loss);
  setNum("brk_drawdown_ppm", j.max_drawdown_ppm);
  setNum("brk_reject_ppm", j.max_reject_ppm);
  setNum("brk_stale_tick_us", j.stale_tick_us);
  setFlag("brk_strategy_breaker", j.strategy_breaker);
  setNum("brk_strategy_reject_limit", j.strategy_reject_limit);
  setNum("brk_strategy_pause_us", j.strategy_pause_us);
  brkFormSynced = true;
}
async function loadBreakerConf(force) {
  if (!has(P.RISKVIEW)) return;
  try {
    const r = await api("/api/risk/breaker");
    if (!r.ok) return;
    const j = await r.json();
    if (j && j.code === 0) renderBreakerConf(j, !!force);
  } catch (e) { /* keep the last values */ }
}
async function setBreakerConf(ev) {
  ev.preventDefault();
  const res = await call("/api/risk/breaker", {
    risk_guard: num("brk_risk_guard"),
    max_daily_loss: num("brk_daily_loss"),
    max_drawdown_ppm: num("brk_drawdown_ppm"),
    max_reject_ppm: num("brk_reject_ppm"),
    stale_tick_us: num("brk_stale_tick_us"),
    strategy_breaker: num("brk_strategy_breaker"),
    strategy_reject_limit: num("brk_strategy_reject_limit"),
    strategy_pause_us: num("brk_strategy_pause_us")
  }, t("brkSave"));
  if (res && res.ok) loadBreakerConf(true);
  return false;
}

async function seatAppAction(action, app, sys, btn) {
  if (!app) return;
  if (btn) btn.disabled = true;
  try {
    const label = action === "stop" ? t("appStop") : action === "start" ? t("appStart") : t("appRestart");
    const body = { action, name: app };
    if (sys) body.sys = sys;
    const res = await call("/api/app", body, label + " " + app);
    if (res.ok) setTimeout(() => { loadStrategies(); }, 500);
  } finally {
    if (btn) btn.disabled = false;
  }
}

async function strategyAction(action, id, btn) {
  if (btn) btn.disabled = true;
  try {
    const label = { start: "start", stop: "stop", pause: "pause", resume: "resume", remove: "delete" }[action] || action;
    const res = await call("/api/strategy", { action, id }, t(label) + " " + id);
    if (res.ok) loadStrategies();
  } finally {
    if (btn) btn.disabled = false;
  }
}
async function addStrategy(ev) {
  ev.preventDefault();
  const btn = ev.target.querySelector('button[type="submit"]');
  if (btn) btn.disabled = true;
  try {
    const acctEl = $("st_acct");
    const res = await call("/api/strategy", {
      action: "add",
      id: ($("st_id").value || "").trim(),
      acct: acctEl ? (acctEl.value || "").trim() : "",
      instrument: num("st_instrument"),
      instrument_b: num("st_instrument_b"),
      kind: num("st_kind"),
      window: num("st_window"),
      sign: num("st_sign"),
      threshold_ppm: num("st_threshold"),
      qty: num("st_qty"),
      cooldown_ms: num("st_cooldown"),
      ratio_ppm: num("st_ratio")
    }, t("stratAdd"));
    if (res.ok) { loadStrategies(); loadPair(); }
  } finally {
    if (btn) btn.disabled = false;
  }
  return false;
}

async function loadResearch() {
  if (!has(P.MARKET)) return null;
  try {
    const r = await api("/api/research");
    if (!r.ok) return null;
    research = await r.json();
    renderResearch();
    loadJobHistory("rs_hist");
    return research;
  } catch (e) { return null; }
}
function renderResearch() {
  const box = $("rs_best"), tb = $("rs_rows");
  if (!box || !tb) return;
  const j = research || {}, b = j.best || {};
  const hasBest = !!j.best && Number(b.n) > 0;
  const card = (k, val) => kpi(t(k), hasBest ? val : "-");
  box.innerHTML =
    card("kind", esc(factorName(b.kind))) +
    card("window", fmt(b.window)) +
    card("horizon", fmt(b.horizon)) +
    card("sign", esc(signName(b.sign))) +
    card("threshold", '<span title="' + esc(b.threshold_ppm) + '">' + pctPpm(b.threshold_ppm, 4) + "</span>") +
    card("samples", fmt(b.n)) +
    card("ic", r6(b.ic, 4)) +
    card("rankIC", r6(b.rank_ic, 4)) +
    card("hit", pctPpm(b.hit, 2)) +
    card("rsTurnover", r6(b.turnover, 4)) +
    card("score", r6(b.score, 4)) +
    card("rsOos", Number(b.oos_n) > 0 ? fmt(b.oos_n) + " / " + r6(b.oos_rank_ic, 4) + " / " + r6(b.oos_score, 4) : "-") +
    card("sameFills", Number(j.same_fills) >= 0 ? fmt(j.same_fills) : "-");
  setPill("rs_status", j.state || "idle");
  const pill = $("rs_status");
  if (pill) pill.title = j.note || "";
  const note = $("rs_note");
  if (note) note.textContent = j.note || "";
  const rows = (j.rows || []).slice(0, 20);
  tb.innerHTML = rows.length ? rows.map((r) =>
    '<tr><td>' + esc(factorName(r.kind)) + '</td><td>' + fmt(r.window) + '</td><td>' + fmt(r.horizon) +
    '</td><td>' + fmt(r.n) + '</td><td>' + r6(r.ic, 4) + '</td><td>' + r6(r.rank_ic, 4) + '</td><td>' +
    pctPpm(r.hit, 2) + '</td><td>' + r6(r.turnover, 4) + '</td><td>' + m3(r.icir, 3) + '</td><td>' +
    r6(r.score, 4) + '</td></tr>').join("")
    : '<tr><td colspan="10" class="empty">' + t("noData") + '</td></tr>';
}
async function runResearch() {
  const btn = $("rs_run");
  if (btn) btn.disabled = true;
  try {
    const res = await call("/api/research",
      { tape: ($("rs_tape").value || "").trim(), name: num("rs_name") }, t("researchRun"));
    if (res.ok) {
      researchJobId = Number(res.j.id || 0);
      if (res.j.state) setPill("rs_status", res.j.state);
      pollResearch();
    }
  } finally {
    if (btn) btn.disabled = false;
  }
}
function researchIntoBacktest() {
  const j = research || {}, b = j.best || {};
  if (!Number(b.n)) return;
  if ($("bt_kind")) $("bt_kind").value = String(b.kind || 2);
  if ($("bt_window")) $("bt_window").value = String(b.window || 16);
  if ($("bt_sign")) $("bt_sign").value = String(Number(b.sign) < 0 ? -1 : 1);
  if ($("bt_threshold")) $("bt_threshold").value = String(Number(b.threshold_ppm) > 0 ? b.threshold_ppm : 1);
  if ($("bt_tape") && $("rs_tape")) $("bt_tape").value = $("rs_tape").value;
  if ($("bt_name") && $("rs_name")) $("bt_name").value = $("rs_name").value;
  showTab("backtest");
}
async function applyResearch() {
  const btn = $("rs_apply");
  if (btn) btn.disabled = true;
  try {
    const res = await call("/api/research/apply", {}, t("researchApply"));
    if (res.ok) {
      const pill = $("rs_status");
      if (pill) pill.title = res.j.path || "";
    }
  } finally {
    if (btn) btn.disabled = false;
  }
}
function pollResearch() {
  clearTimeout(researchTimer);
  researchTimer = setTimeout(async () => {
    const j = await loadResearch();
    if (!j) return;
    const finished = j.state === "done" || j.state === "failed";
    if (finished && (!researchJobId || Number(j.id || 0) >= researchJobId)) return;
    pollResearch();
  }, 700);
}

async function loadBacktest() {
  if (!has(P.MARKET)) return null;
  try {
    const r = await api("/api/backtest");
    if (!r.ok) return null;
    backtest = await r.json();
    renderBacktest();
    loadJobHistory("bt_hist");
    return backtest;
  } catch (e) { return null; }
}
async function loadJobHistory(tbId) {
  const tb = $(tbId);
  if (!tb) return;
  try {
    const r = await api("/api/jobs/history", { cache: "no-store" });
    if (!r.ok) return;
    const j = await r.json();
    let rows = j.items || [];
    rows = rows.filter((x) => tbId === "rs_hist" ? Number(x.kind) === 1 : Number(x.kind) >= 2);
    const kindLbl = (x) => {
      const k = Number(x.kind);
      return k === 1 ? "research" : k === 2 ? "factor" : k === 3 ? "maker" : "portfolio";
    };
    const params = (x) => {
      let s = "";
      if (Number(x.kind) !== 1) {
        s += "k" + x.factor_kind + " w" + x.window + " s" + x.sign + " th" + x.threshold_ppm + " fee" + x.fee_ppm;
      } else {
        s += "-";
      }
      if (Number(x.kind) === 4) {
        s += " em" + x.exec_mode + " eb" + x.exec_bars + " rb" + x.rebalance_bars + " b" + x.buckets +
             " rt" + x.rebalance_threshold_ppm;
      }
      return s;
    };
    const result = (x) => {
      if (Number(x.kind) === 1) return fmt(x.rows_n) + " rows";
      return pctPpm(x.return_ppm, 4) + " / ex " + pctPpm(x.excess_ppm, 4) + " / tr " + fmt(x.trades) +
             " / fee " + (Number(x.fees || 0) / 1e6).toFixed(2);
    };
    tb.innerHTML = rows.length ? rows.slice(0, 12).map((x) =>
      '<tr><td>' + fmt(x.id) + '</td><td>' + esc(kindLbl(x)) + '</td><td>' + esc(jobName(x.state)) +
      '</td><td>' + esc(params(x)) + '</td><td>' + esc(result(x)) + '</td><td>' +
      esc((Number(x.param_hash) >>> 0).toString(16)) + '</td><td>' + esc(x.tape || "") + '</td><td>' +
      esc(x.note || "") + '</td></tr>').join("")
      : '<tr><td colspan="8" class="empty">' + t("noData") + '</td></tr>';
  } catch (e) { /* ignore */ }
}
function renderBacktest() {
  const box = $("bt_kpis");
  if (!box) return;
  const j = backtest || {};
  const has = (k) => j[k] !== undefined && j[k] !== null;
  const metric = (k, f) => has(k) ? f(j[k]) : "-";
  const tint = (v) => Number(v) < 0 ? "bad-ink" : Number(v) > 0 ? "ok-ink" : "";
  box.innerHTML =
    kpi(t("btReturn"), '<span class="' + tint(j.return_ppm) + '">' + metric("return_ppm", (v) => pctPpm(v, 4)) + "</span>") +
    kpi(t("btAnnual"), '<span class="' + tint(j.annual_ppm) + '">' + metric("annual_ppm", (v) => pctPpm(v, 4)) + "</span>") +
    kpi(t("btSharpe"), metric("sharpe_ppm", (v) => r6(v, 2))) +
    kpi(t("btSortino"), metric("sortino_ppm", (v) => r6(v, 2))) +
    kpi(t("btCalmar"), metric("calmar_ppm", (v) => r6(v, 2))) +
    kpi(t("btMaxDd"), metric("max_dd_ppm", (v) => pctPpm(v, 4))) +
    kpi(t("btBenchmark"), metric("benchmark_return_ppm", (v) => pctPpm(v, 4))) +
    kpi(t("btExcess"), '<span class="' + tint(j.excess_ppm) + '">' + metric("excess_ppm", (v) => pctPpm(v, 4)) + "</span>") +
    kpi(t("btInfoRatio"), metric("info_ratio_milli", (v) => m3(v, 2))) +
    kpi(t("btWin"), metric("win_ppm", (v) => pctPpm(v, 2))) +
    kpi(t("turnover"), metric("turnover", money)) +
    kpi(t("fees"), metric("fees", money)) +
    kpi(t("btNetPnl"), '<span class="' + tint(j.net_pnl) + '">' + metric("net_pnl", money) + "</span>") +
    kpi(t("btTrades"), metric("trades", fmt)) +
    (has("reprices") ? kpi(t("btReprice"), metric("reprices", fmt)) + kpi(t("btCancel"), metric("cancels", fmt)) +
                           kpi(t("btAhead"), metric("max_ahead", fmt))
                     : "") +
    (Number(j.rebalances) > 0 ? kpi(t("btRebalances"), fmt(j.rebalances)) + kpi(t("btBlocked"), fmt(j.blocked)) +
                               kpi(t("btThresholdSkips"), fmt(j.threshold_skips)) : "");
  setPill("bt_status", j.state || "idle");
  const pill = $("bt_status");
  if (pill) pill.title = j.note || "";
  const note = $("bt_note");
  if (note) note.textContent = j.note || "";
  const curve = j.curve || [];
  drawCurve($("bt_equity"), curve, "eq", "#58a6ff");
  drawCurve($("bt_dd"), curve, "dd", "#f85149");
  const yrows = j.years || [];
  if ($("bt_year_rows")) {
    $("bt_year_rows").innerHTML = yrows.length ? yrows.map((r) =>
      '<tr><td>' + esc(String(r.y)) + '</td><td>' + pctPpm(r.ret, 4) + '</td></tr>').join("")
      : '<tr><td colspan="2" class="empty">' + t("noData") + '</td></tr>';
  }
  const mrows = j.months || [];
  if ($("bt_month_rows")) {
    $("bt_month_rows").innerHTML = mrows.length ? mrows.map((r) =>
      '<tr><td>' + esc(String(r.y) + "-" + String(r.m).padStart(2, "0")) + '</td><td>' + pctPpm(r.ret, 4) +
      '</td></tr>').join("") : '<tr><td colspan="2" class="empty">' + t("noData") + '</td></tr>';
  }
  const dds = j.dd || [];
  if ($("bt_dd_rows")) {
    $("bt_dd_rows").innerHTML = dds.length ? dds.map((r, i) =>
      '<tr><td>' + (i + 1) + '</td><td>' + fmt(r.peak) + '</td><td>' + fmt(r.trough) + '</td><td>' +
      (Number(r.recover) >= 0 ? fmt(r.recover) : esc(t("btUnrecovered"))) + '</td><td>' + pctPpm(r.depth, 3) +
      '</td><td>' + fmt(r.length) + '</td><td>' + fmt(r.to_trough) + '</td><td>' +
      (Number(r.recovery) >= 0 ? fmt(r.recovery) : "-") + '</td></tr>').join("")
      : '<tr><td colspan="8" class="empty">' + t("noData") + '</td></tr>';
  }
}
// Hide mode-specific inputs so the form matches the request.
function syncBtMode() {
  const mode = num("bt_mode");
  const maker = mode === 1;
  const port = mode === 2;
  for (const id of ["bt_kind", "bt_window", "bt_sign", "bt_threshold"]) {
    const el = $(id);
    if (!el) continue;
    const lab = el.closest("label");
    if (lab) lab.style.display = maker ? "none" : "";
  }
  for (const el of document.querySelectorAll("label.bt-port")) {
    el.style.display = port ? "" : "none";
  }
  const mc = $("bt_maker_cooldown");
  if (mc) {
    const lab = mc.closest("label");
    if (lab) lab.style.display = maker ? "" : "none";
  }
}
async function runBacktest(ev) {
  ev.preventDefault();
  const btn = ev.target.querySelector('button[type="submit"]');
  if (btn) btn.disabled = true;
  try {
    const cash = Number($("bt_cash").value || 0);
    const mode = num("bt_mode");
    const body = {
      tape: ($("bt_tape").value || "").trim(),
      mode,
      name: num("bt_name"),
      kind: num("bt_kind"),
      window: num("bt_window"),
      sign: num("bt_sign"),
      threshold_ppm: num("bt_threshold"),
      qty: num("bt_qty"),
      maker_cooldown_us: num("bt_maker_cooldown"),
      fee_ppm: num("bt_fee"),
      cash: Math.round(cash * 1e6)
    };
    if (mode === 2) {
      body.exec_mode = num("bt_exec_mode");
      body.exec_bars = num("bt_exec_bars");
      body.rebalance_bars = num("bt_rebalance_bars");
      body.buckets = num("bt_buckets");
      body.rebalance_threshold_ppm = num("bt_reb_thresh");
      body.max_spread_ppm = num("bt_max_spread");
      body.min_top_qty = num("bt_min_top_qty");
      body.slippage_ppm = num("bt_slippage");
      body.allow_short = num("bt_allow_short");
      body.skip_locked = num("bt_skip_locked");
    }
    const res = await call("/api/backtest", body, t("backtestRun"));
    if (res.ok) {
      backtestJobId = Number(res.j.id || 0);
      if (res.j.state) setPill("bt_status", res.j.state);
      pollBacktest();
    }
  } finally {
    if (btn) btn.disabled = false;
  }
  return false;
}
function pollBacktest() {
  clearTimeout(backtestTimer);
  backtestTimer = setTimeout(async () => {
    const j = await loadBacktest();
    if (!j) return;
    const finished = j.state === "done" || j.state === "failed";
    if (finished && (!backtestJobId || Number(j.id || 0) >= backtestJobId)) return;
    pollBacktest();
  }, 700);
}

/* ---------- tape data ---------- */
const qpath = (p) => encodeURIComponent(p).replace(/%2F/g, "/");
const tapePath = () => ($("dt_path").value || "").trim();
const tapeEmptyKey = () => (tapeMeta && tapeMeta.kind && tapeMeta.kind !== "block" && tapeMeta.kind !== "mbo") ? "dtNeedBlock" : "noData";
const tapeIsMbo = () => !!tapeMeta && tapeMeta.kind === "mbo";

async function exportMd() {
  const btn = $("md_export");
  if (btn) btn.disabled = true;
  try {
    const res = await call("/api/md-export",
      { src: ($("md_src").value || "").trim(), out: ($("md_out").value || "").trim() }, t("mdExport"));
    if (!res.ok) return;
    const j = res.j || {};
    setPill("md_status", "rows " + fmt(j.rows) + " · prints " + fmt(j.prints));
    const out = j.out || "";
    if (/\.csv$/i.test(out)) {
      if ($("rs_tape")) $("rs_tape").value = out;
      if ($("bt_tape")) $("bt_tape").value = out;
      if ($("dt_path")) $("dt_path").value = out;
    }
  } finally {
    if (btn) btn.disabled = false;
  }
}

async function loadTape(showErr) {
  if (!has(P.MARKET)) return;
  const path = tapePath();
  if (!path) {
    if ($("dt_err")) $("dt_err").textContent = showErr ? t("dtNoPath") : "";
    return;
  }
  const btn = $("dt_load");
  if (btn) btn.disabled = true;
  lastTapeAt = Date.now();
  try {
    const r = await api("/api/tape/meta?path=" + qpath(path));
    const j = await r.json().catch(() => ({}));
    if (!r.ok) {
      tapeMeta = null;
      tapeTicks = [];
      tapeOffset = 0;
      tapeTotal = 0;
      $("dt_err").textContent = j.msg || ("HTTP " + r.status);
      renderTapeChips();
      fillTapeVersions();
      renderTapeRows([], 0, 0);
      renderTapeCols([]);
      return;
    }
    tapeMeta = j;
    $("dt_err").textContent = "";
    renderTapeChips();
    fillTapeVersions();
    tapeOffset = 0;
    tapeTicks = [];
    tapeTotal = Number(j.rows || 0);
    await loadTapeRows(0);
    await loadTapeDescribe();
  } catch (e) {
    $("dt_err").textContent = t("requestFailed");
  } finally {
    if (btn) btn.disabled = false;
  }
}

async function refreshTapeMeta() {
  if (!has(P.MARKET) || !tapePath()) return;
  try {
    const r = await api("/api/tape/meta?path=" + qpath(tapePath()));
    if (!r.ok) return;
    const j = await r.json();
    const changed = !tapeMeta || tapeMeta.kind !== j.kind ||
      Number(tapeMeta.versions || 0) !== Number(j.versions || 0);
    tapeMeta = j;
    renderTapeChips();
    if (changed) fillTapeVersions();
  } catch (e) { /* keep polling */ }
}

function renderTapeChips() {
  const box = $("dt_chips");
  if (!box) return;
  const j = tapeMeta || {};
  box.innerHTML =
    kpi(t("dtKind"), esc(j.kind || "-")) +
    kpi(t("dtVersions"), fmt(j.versions)) +
    kpi(t("dtRows"), fmt(j.rows)) +
    kpi(t("dtBlocks"), fmt(j.blocks)) +
    kpi(t("dtBytes"), fmt(j.bytes)) +
    kpi(t("dtFirst"), fmt(j.first_ts)) +
    kpi(t("dtLastTs"), fmt(j.last_ts)) +
    kpi(t("dtSymbol"), fmt(j.symbol));
}

function fillTapeVersions() {
  const sel = $("dt_version");
  if (!sel) return;
  const v = Number((tapeMeta && tapeMeta.versions) || 0);
  let html = '<option value="0">0 · ' + esc(t("dtLatest")) + "</option>";
  for (let i = 1; i <= v; ++i) html += '<option value="' + i + '">' + i + "</option>";
  sel.innerHTML = html;
  sel.value = "0";
}

async function loadTapeRows(offset) {
  if (!has(P.MARKET)) return;
  if (!tapeMeta || (tapeMeta.kind !== "block" && tapeMeta.kind !== "mbo")) {
    tapeTicks = [];
    tapeOffset = 0;
    tapeTotal = Number((tapeMeta && tapeMeta.rows) || 0);
    renderTapeRows([], 0, tapeTotal);
    return;
  }
  const off = Math.max(0, Number(offset) || 0);
  const ver = $("dt_version").value || "0";
  const lim = Number($("dt_limit").value || 50);
  let url = "/api/tape/rows?path=" + qpath(tapePath()) + "&version=" + ver + "&offset=" + off + "&limit=" + lim;
  const since = ($("dt_since").value || "").trim();
  const until = ($("dt_until").value || "").trim();
  if (since) url += "&since=" + encodeURIComponent(since);
  if (until) url += "&until=" + encodeURIComponent(until);
  try {
    const r = await api(url);
    const j = await r.json().catch(() => ({}));
    if (!r.ok) { $("dt_err").textContent = j.msg || ("HTTP " + r.status); return; }
    $("dt_err").textContent = "";
    tapeOffset = off;
    tapeTotal = Number(j.total || 0);
    tapeTicks = j.ticks || [];
    renderTapeRows(tapeTicks, tapeOffset, tapeTotal);
  } catch (e) { $("dt_err").textContent = t("requestFailed"); }
}

const TAPE_ACT = ["-", "add", "mod", "cancel", "trade"];
const TAPE_SIDE = ["-", "B", "S"];
function renderTapeHead(mbo) {
  const h = $("dt_head");
  if (!h) return;
  h.innerHTML = mbo
    ? "<tr><th>" + t("ts") + "</th><th>" + t("dtEvent") + "</th><th>" + t("dtInst") + "</th><th>" + t("dtSide") +
      "</th><th>px</th><th>qty</th><th>seq</th></tr>"
    : "<tr><th>" + t("ts") + "</th><th>" + t("dtBid") + "</th><th>" + t("dtAsk") + "</th><th>" + t("dtLast") +
      "</th><th>" + t("dtBidQty") + "</th><th>" + t("dtAskQty") + "</th></tr>";
}
function renderTapeRows(ticks, start, total) {
  const tb = $("dt_rows");
  if (!tb) return;
  const rows = ticks || [];
  const mbo = tapeIsMbo();
  renderTapeHead(mbo);
  tb.innerHTML = rows.length ? rows.map((k) => mbo
    ? "<tr><td>" + fmt(k.ts) + "</td><td>" + esc(k.kind || "-") + "</td><td>" + fmt(k.name) + "</td><td>" +
      (TAPE_SIDE[Number(k.side) || 0] || "-") +
      (Number(k.act) ? " " + (TAPE_ACT[Number(k.act)] || "") : "") +
      "</td><td>" + fmt(k.px) + "</td><td>" + fmt(k.qty) + "</td><td>" + fmt(k.seq) + "</td></tr>"
    : "<tr><td>" + fmt(k.ts) + "</td><td>" + px6(k.bid) + "</td><td>" + px6(k.ask) + "</td><td>" + px6(k.last) +
      "</td><td>" + fmt(k.bid_qty) + "</td><td>" + fmt(k.ask_qty) + "</td></tr>").join("")
    : '<tr><td colspan="' + (mbo ? 7 : 6) + '" class="empty">' + t(tapeEmptyKey()) + "</td></tr>";
  const range = $("dt_range");
  if (range) {
    range.textContent = rows.length
      ? t("dtRows") + " " + (start + 1) + "-" + (start + rows.length) + " / " + fmt(total)
      : t("dtRows") + " 0 / " + fmt(total);
  }
  const prev = $("dt_prev"), next = $("dt_next");
  if (prev) prev.disabled = !rows.length || start <= 0;
  if (next) next.disabled = !rows.length || !total || start + rows.length >= total;
}

function tapePage(dir) {
  const lim = Number($("dt_limit").value || 50);
  const next = tapeOffset + dir * lim;
  if (next < 0 || (tapeTotal && next >= tapeTotal)) return;
  loadTapeRows(next);
}

async function loadTapeDescribe() {
  if (!has(P.MARKET) || !tapeMeta || (tapeMeta.kind !== "block" && tapeMeta.kind !== "mbo")) { renderTapeCols([]); return; }
  try {
    const ver = $("dt_version").value || "0";
    const r = await api("/api/tape/describe?path=" + qpath(tapePath()) + "&version=" + ver);
    if (!r.ok) return;
    const j = await r.json();
    renderTapeCols(j.cols || []);
  } catch (e) { /* keep */ }
}

function renderTapeCols(cols) {
  const tb = $("dt_cols");
  if (!tb) return;
  tb.innerHTML = cols.length ? cols.map((c) =>
    "<tr><td>" + esc(c.name) + "</td><td>" + fmt(c.min) + "</td><td>" + fmt(c.max) + "</td><td>" +
    Number(c.mean || 0).toFixed(3) + "</td><td>" + fmt(c.last) + "</td></tr>").join("")
    : '<tr><td colspan="5" class="empty">' + t(tapeEmptyKey()) + "</td></tr>";
}

async function loadApps() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/apps");
    if (!r.ok) return;
    renderApps(await r.json());
  } catch (e) { /* keep the last list */ }
}
const hhmmOf = (m) => String(Math.floor(m / 60)).padStart(2, "0") + ":" + String(m % 60).padStart(2, "0");
const APP_HEALTH = { running: "appsRunning", stopped: "appsStopped", failed: "appsFailed",
  missing: "appsMissing", disabled: "appsDisabled", unknown: "appsUnknown", "off-hours": "monSiteOffHours" };
const APP_TINT = { running: "", stopped: "row-warn", failed: "row-bad", missing: "row-bad", disabled: "hint", unknown: "" };
function appHealthCell(a) {
  const k = String(a.health || "unknown");
  const cls = APP_TINT[k] === "row-warn" ? "ph warn" : (APP_TINT[k] === "row-bad" ? "ph off" : "ph");
  return '<span class="' + cls + '">' + t(APP_HEALTH[k] || "appsUnknown") + "</span>";
}
// One small button, so the process actions and the gateway actions read the same.
function btn(labelKey, action, cls, name, sys, control) {
  return '<button class="sm' + (cls ? " " + cls : "") + '" onclick="appAct(\'' + action + '\',\'' +
    esc(name) + '\',\'' + esc(sys || 'local') + '\',\'' + esc(control || '') + '\')">' + t(labelKey) + "</button>";
}

// Sends a process command. The server queues it on the board the local agent reads, so
// this returns before the process has actually moved; the next poll shows the new state.
async function appAct(action, name, sys, control) {
  const label = action === "start" ? t("appStart") : action === "stop" ? t("appStop") : t("appRestart");
  const isGw = control === "gateway";
  const body = isGw ? { action, id: name } : { action, name };
  if (sys) body.sys = sys;
  await call(isGw ? "/api/gateway" : "/api/app", body, label + " " + name);
  loadApps();
  if (isGw) loadGateways();
}

function renderApps(j) {
  const tb = $("apps_rows");
  if (!tb) return;
  const list = (j && j.apps) || [];
  lastApps = list;
  const can = has(P.GATEWAY);
  tb.innerHTML = list.length ? list.map((a) => {
    const win = (Number(a.begin_min) || Number(a.end_min)) ? hhmmOf(a.begin_min) + "-" + hhmmOf(a.end_min) : "-";
    const k = String(a.health || "unknown");
    const row = APP_TINT[k] === "hint" ? ' class="hint"' : (Number(a.enabled) ? "" : ' class="hint"');
    // A managed row is one the local agent or the supervisor owns, so it gets
    // process controls. An unmanaged row says so instead of showing buttons
    // that could only ever fail.
    const pid = Number(a.pid) || 0;
    const drift = Number(a.drift) ? ' <span class="ph warn" title="' + t("appDrift") + '">!</span>' : "";
    const act = !can ? "-"
      : k === "disabled" ? '<span class="hint">' + t("appsDisabled") + "</span>"
      : a.control === "gateway"
        ? (k === "running"
            ? btn("appStop", "stop", "bad", a.name, a._sys, "gateway") + " " +
              btn("appRestart", "restart", "", a.name, a._sys, "gateway")
            : btn("appStart", "start", "", a.name, a._sys, "gateway"))
        : Number(a.managed)
          ? (pid > 0
              ? btn("appStop", "stop", "bad", a.name, a._sys) + " " + btn("appRestart", "restart", "", a.name, a._sys)
              : btn("appStart", "start", "", a.name, a._sys))
          : '<span class="hint">' + t(a.builtin ? "appsBuiltin" : "appUnmanaged") + "</span>";
    const conf = a.config
      ? '<button class="sm" title="' + esc(a.config) + '" onclick="appConfOpen(\'' + esc(a.name) + '\',\'' + esc(a._sys || 'local') + '\')">' +
        t("appConf") + "</button>"
      : "-";
    return "<tr" + row + "><td>" + fmt(a.order) + "</td><td>" + esc(a.name) + uniTag(a._sys) + "</td><td>" + esc(a.role) +
      "</td><td class=\"hint\">" + esc(a.site || "-") + "</td><td class=\"hint\">" + esc(a.depends || "-") +
      "</td><td>" + esc(win) + "</td><td>" +
      (Number(a.python) ? t("appsOn") : t("appsOff")) + "</td><td>" + appHealthCell(a) + drift +
      '</td><td class="hint">' + (pid > 0 ? fmt(pid) : "-") +
      (a.node !== undefined && Number(a.local_node) !== undefined && Number(clusterOf(a._sys || "local").clustered)
        ? ' <span class="pill">n' + fmt(a.node) + "</span>" : "") +
      "</td><td>" + act + "</td><td>" + conf + "</td></tr>";
  }).join("") : '<tr><td colspan="11" class="empty">' + t("appsEmpty") + "</td></tr>";
  if ($("apps_meta")) {
    const up = Number(j && j.running) || 0;
    const down = Number(j && j.not_running) || 0;
    const miss = Number(j && j.missing) || 0;
    const active = up + down + miss;
    $("apps_meta").textContent = active
      ? t("appsRunning") + " " + up + "/" + active + " · " + t("appsStopped") + " " + down +
        " · " + t("appsMissing") + " " + miss
      : "";
  }
  appConfFillSelect();
}

// ---- per-process configuration ---------------------------------------------
// The inventory carries the config path a process actually reads. A supervisor
// role publishes the system conf it was launched with, so this pane edits what
// is in effect rather than a guess from apps.conf.
let appConfCur = null;

function appConfFillSelect() {
  const sel = $("pc_app");
  if (!sel) return;
  const multi = (typeof uniSysList === "function") && uniSysList().length > 1;
  const cur = appConfCur ? appConfCur.name : sel.value;
  const curSys = appConfCur ? appConfCur._sys : ((sel.selectedOptions && sel.selectedOptions[0]) ? sel.selectedOptions[0].dataset.sys : "");
  sel.innerHTML = lastApps.filter((a) => a.config)
    .map((a) => '<option value="' + esc(a.name) + '" data-sys="' + esc(a._sys || "local") + '">' +
      (multi ? esc(a._sysName || a._sys || "") + " · " : "") + esc(a.name) + " · " + esc(a.role) + "</option>").join("");
  if (cur) {
    const idx = [...sel.options].findIndex((o) => o.value === cur && (!curSys || o.dataset.sys === curSys));
    if (idx >= 0) sel.selectedIndex = idx;
  }
}
function appConfPick(sel) {
  if (!sel || sel.selectedIndex < 0) return;
  const o = sel.options[sel.selectedIndex];
  appConfLoad(o.value, o.dataset.sys || "");
}

async function appConfOpen(name, sys) {
  if (!name) return false;
  // A gateway the hub owns may have no separate config file. Refuse here rather
  // than opening a pane that can only fail with "app not found".
  const row = (lastApps || []).find((a) => a.name === name && (!sys || a._sys === sys));
  if (row && !row.config) {
    toast(t("appConfNone"), false);
    return false;
  }
  const sel = $("pc_app");
  if (sel) {
    const idx = [...sel.options].findIndex((o) => o.value === name && (!sys || !o.dataset.sys || o.dataset.sys === sys));
    if (idx >= 0) sel.selectedIndex = idx;
  }
  // Load data and bring the pane forward: a config button that only fills a
  // hidden tab makes the operator hunt for the result.
  if (monDock) monDock.show("appconf");
  await appConfLoad(name, sys);
}

async function appConfLoad(name, sys) {
  if (!name) return;
  try {
    const qs = "name=" + encodeURIComponent(name) + (sys && sys !== 'local' ? "&sys=" + encodeURIComponent(sys) : "");
    const r = await api("/api/app/config?" + qs);
    if (!r.ok) {
      const j = await r.json().catch(() => ({}));
      toast(t("appConf") + ": " + (j.msg || ("HTTP " + r.status)), false);
      return;
    }
    appConfCur = await r.json();
  } catch (e) {
    toast(t("appConf") + ": " + e, false);
    return;
  }
  const c = appConfCur;
  if (sys) c._sys = sys;
  const main = (c.files || []).find((f) => f.key === "main");
  const extra = (c.files || []).find((f) => f.key === "extra");
  const remote = Number(c.remote) === 1 || (Number(c.node) > 0 && Number(c.node) !== Number(c.local_node));
  const cut = (main && Number(main.truncated)) || (extra && Number(extra.truncated));
  if ($("pc_meta")) {
    $("pc_meta").textContent = c.name + " · " + c.role + " · " + t("appPid") + " " +
      (Number(c.pid) > 0 ? fmt(c.pid) : "-") + " · " + t("appNode") + " " +
      (Number(c.node) > 0 || remote ? fmt(c.node) : "-") + " · " + t("appConfPath") + " " +
      (main ? main.path : "-");
  }
  const mainEl = $("pc_main");
  if (mainEl) {
    mainEl.value = main ? (main.text || "") : "";
    mainEl.disabled = !main || !!cut;
  }
  const extraEl = $("pc_extra");
  if (extraEl) {
    extraEl.value = extra ? (extra.text || "") : "";
    extraEl.disabled = !extra || !!cut;
    if ($("pc_extra_wrap")) $("pc_extra_wrap").style.display = extra ? "" : "none";
  }
  if ($("pc_hint")) $("pc_hint").textContent = remote ? t("appConfRemote")
    : (cut ? t("appConfTrunc")
      : ((!main && !extra) ? t("appConfNone") : ""));
  const rb = $("pc_restart_btn");
  if (rb) {
    const canRestart = !Number(c.builtin) && (remote || Number(c.managed) === 1);
    rb.disabled = !canRestart;
    rb.title = canRestart ? "" : t("appConfNoRestart");
  }
}

async function appConfSave(restart) {
  if (!appConfCur) { toast(t("appConfPick"), false); return false; }
  const body = { name: appConfCur.name };
  if (appConfCur._sys) body.sys = appConfCur._sys;
  const main = (appConfCur.files || []).find((f) => f.key === "main");
  const extra = (appConfCur.files || []).find((f) => f.key === "extra");
  if ((main && Number(main.truncated)) || (extra && Number(extra.truncated))) {
    toast(t("appConfTrunc"), false);
    return false;
  }
  if (main) body.main = $("pc_main").value;
  if (extra) body.extra = $("pc_extra").value;
  const total = (body.main || "").length + (body.extra || "").length;
  if (total > 40000) { toast(t("appConfTooBig"), false); return false; }
  if (restart) body.restart = 1;
  const r = await api("/api/app/config", { method: "POST", body: JSON.stringify(body) });
  if (!r.ok) {
    const j = await r.json().catch(() => ({}));
    toast(t("appConf") + ": " + (j.msg || ("HTTP " + r.status)), false);
    return false;
  }
  toast(t("appConfSaved") + " " + appConfCur.name, true);
  if (restart) setTimeout(() => { loadApps(); loadGateways(); }, 1200);
  return false;
}


// Role heartbeats from the shared block. A role whose process is alive but stuck
// keeps a valid pid, so the supervisor never sees it; this age is the only read.
async function loadRoles() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/roles");
    if (r.ok) renderRoles(await r.json());
  } catch (e) { /* keep the last table */ }
}
const ROLE_STATE = { live: "roleLive", stale: "roleStale", unknown: "roleUnknown" };
function renderRoles(j) {
  const tb = $("role_rows");
  if (!tb) return;
  const rank = { stale: 0, live: 1, unknown: 2 };
  const list = ((j && j.roles) || []).slice().sort((a, b) => {
    const ra = rank[String(a.state || "unknown")] ?? 3, rb = rank[String(b.state || "unknown")] ?? 3;
    return ra - rb || String(a.name || "").localeCompare(String(b.name || ""));
  });
  tb.innerHTML = list.length ? list.map((x) => {
    const st = String(x.state || "unknown");
    const age = Number(x.age_us) > 0 ? (Number(x.age_us) / 1e6).toFixed(1) + " s" : "-";
    const cls = st === "stale" ? "ph off" : st === "live" ? "ph" : "ph";
    const title = st === "stale" && j && Number(j.stale_us) > 0
      ? t("roleStale") + " > " + (Number(j.stale_us) / 1e6).toFixed(0) + " s" : "";
    return "<tr" + (st === "stale" ? ' class="row-bad"' : "") + (title ? ' title="' + esc(title) + '"' : "") +
      "><td>" + esc(x.name) + "</td>" +
      '<td><span class="' + cls + '">' + t(ROLE_STATE[st] || "roleUnknown") + "</span></td>" +
      '<td class="' + (st === "stale" ? "down" : "hint") + '">' + age + "</td></tr>";
  }).join("") : '<tr><td colspan="3" class="empty">' + t("roleEmpty") + "</td></tr>";
  if ($("role_meta")) {
    $("role_meta").textContent = t("roleLive") + " " + fmt(j.live) + " · " + t("roleStale") + " " + fmt(j.stalled) +
      (j && Number(j.stale_us) > 0 ? " · " + t("roleAge") + " > " + (Number(j.stale_us) / 1e6).toFixed(0) + " s" : "");
  }
}

/* ---------- monitoring page ----------
   Everything on this page reads the same three sources: the site roll-up, the
   per-bucket board, and the file-backed configuration. Edits go back through the
   same endpoints, which rewrite the file, so the page never holds state the
   server does not have. */
let monSites = [];
let monMembers = [];
let monGroups = [];
let monConf = { sites: [], limits: [], groups: [] };
let monTrendSlot = null;
let monTrendPts = [];
let monWarnOn = localStorage.getItem("pitlane_mon_warn") !== "0";
let lastSiteAlert = 0;
let monClock = null;

const SITE_STATE = { "off-week": "monSiteOffWeek", "off-hours": "monSiteOffHours", starting: "monSiteStarting",
                     up: "monSiteUp", stale: "monSiteStale", warn: "monSiteWarn", disabled: "monSiteDisabled" };
const SITE_TINT = { up: "on", stale: "off", warn: "warn", disabled: "" };

function siteCell(s) {
  const k = String(s.state || "disabled");
  const cls = "pill " + (SITE_TINT[k] || "");
  return '<span class="' + cls + '">' + t(SITE_STATE[k] || "monSiteDisabled") + "</span>";
}
function ageText(us) {
  const n = Number(us);
  if (!Number.isFinite(n) || n < 0) return "-";
  if (n < 1000) return Math.round(n) + " µs";
  if (n < 1e6) return Math.round(n / 1000) + " ms";
  return (n / 1e6).toFixed(1) + " s";
}

async function loadSites() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/sites");
    if (!r.ok) return;
    const j = await r.json();
    monSites = j.sites || [];
    // Keep the member pane populated: the first real site is selected on the first
    // load, so the page never shows an empty detail table with no hint why.
    if (!monSites.some((s) => Number(s.__sel) === 1)) {
      const first = monSites.find((s) => s.id) || monSites[0];
      if (first) first.__sel = 1;
    }
    renderSites(j);
    const sel = monSites.find((s) => Number(s.__sel) === 1);
    if (sel) renderMembers(sel);
  } catch (e) { /* keep the last table */ }
}

function renderSites(j) {
  const tb = $("mon_site_rows");
  if (!tb) return;
  if (j && j.weekday) monClock = { weekday: j.weekday, minute: j.minute };
  if ($("mon_clock") && monClock) {
    $("mon_clock").textContent = "W" + monClock.weekday + " " + hhmmOf(Number(monClock.minute) || 0);
  }
  tb.innerHTML = monSites.length ? monSites.map((s, i) => {
    const sel = Number(s.__sel) === 1;
    const week = "W" + s.week_begin + "-W" + s.week_end;
    const win = (Number(s.begin_min) || Number(s.end_min)) ? hhmmOf(s.begin_min) + "-" + hhmmOf(s.end_min) : "24h";
    // `expected` is the apps whose own window is open now; `apps` is everything
    // bound to the site. Showing the expected count keeps a day-only strategy from
    // reading as a missing process every evening.
    const denom = s.expected === undefined ? s.apps : s.expected;
    const counts = fmt(s.running) + "/" + fmt(denom) + (Number(s.down) ? " <span class=\"down\">(" +
      fmt(s.down) + ")</span>" : "");
    // Site-level process control: the whole subsystem's gateways cycle together,
    // which is what "restart the subsystem" means when a site owns several
    // processes. Only gateways this hub owns can be acted on, so a site that names
    // a process another host runs reports it as unmanaged rather than failing.
    const siteAct = !s.id ? ""
      : '<button class="sm" onclick="event.stopPropagation();siteAct(\'start\',\'' + esc(s.id) + '\')">' +
        t("start") + "</button> " +
        '<button class="sm bad" onclick="event.stopPropagation();siteAct(\'stop\',\'' + esc(s.id) + '\')">' +
        t("stopGw") + "</button> " +
        '<button class="sm" onclick="event.stopPropagation();siteAct(\'restart\',\'' + esc(s.id) + '\')">' +
        t("restartGw") + "</button> ";
    return "<tr" + (sel ? ' class="row-sel"' : (Number(s.down) ? ' class="row-warn"' : "")) +
      " onclick=\"pickSite('" + esc(s.id) + "')\"><td>" + esc(s.id || "-") + "</td><td>" + esc(s.name) +
      "</td><td>" + week + "</td><td>" + win + "</td><td>" + counts + "</td><td>" + siteCell(s) +
      "</td><td class=\"hint\">" + ageText(s.report_age_us) + "</td><td>" + siteAct +
      // The synthetic `unbound` row is not in the file, so it has nothing to edit;
      // its button opens the process form instead of pretending to save a site.
      (s.id
        ? '<button class="sm" onclick="event.stopPropagation();monSiteFill(\'' + esc(s.id) + '\')">' + t("monSiteSave") + "</button>"
        : '<button class="sm" onclick="event.stopPropagation();monAppNew()">' + t("monAppAdd") + "</button>") +
      "</td></tr>";
  }).join("") : '<tr><td colspan="8" class="empty">' + t("monSitesNone") + "</td></tr>";
  const alerting = Number(j && j.alerting) || 0;
  const prevAlert = lastSiteAlert;
  if ($("mon_alert_pill")) {
    $("mon_alert_pill").textContent = alerting ? alerting + " " + t("monSiteWarn") : t("monSiteUp");
    $("mon_alert_pill").className = "pill " + (alerting ? "off" : "on");
  }
  if (j && alerting > prevAlert && monWarnOn) beep("critical");
  if (j) lastSiteAlert = alerting;
  monSetCount("sites", alerting, monSites.length);
  if ($("mon_sites_meta")) {
    $("mon_sites_meta").textContent = fmt(monSites.length) + " (" + t("monSiteWarn") + " " + alerting + ")";
  }
  const kbox = $("mon_site_kpis");
  if (kbox) {
    let apps = 0, up = 0, down = 0, off = 0;
    monSites.forEach((s) => {
      apps += Number(s.apps) || 0; up += Number(s.running) || 0; down += Number(s.down) || 0;
      const k = String(s.state);
      if (k === "off-hours" || k === "off-week") ++off;
    });
    kbox.innerHTML = kpi(t("monSites"), fmt(monSites.length)) + kpi(t("monSiteApps"), up + "/" + apps) +
      kpi(t("monSiteWarn"), String(down)) + kpi(t("monSiteOffHours"), String(off));
  }
}

// Cycles every gateway process a site owns. The server orders the set (start order
// for a start or restart, reverse for a stop) and reports each row, so a partial
// failure names the process instead of failing the whole request.
async function siteAct(action, id) {
  const doIt = action === "stop" || action === "restart";
  if (doIt) {
    const msg = (action === "stop" ? t("siteConfirmStop") : t("siteConfirmRestart")) + " " + id + "?";
    if (!window.confirm(msg)) return;
  }
  const label = action === "start" ? t("start") : action === "stop" ? t("stopGw") : t("restartGw");
  await call("/api/site", { action, id }, label + " " + id);
  loadSites();
  loadGateways();
}

function pickSite(id) {
  monSites.forEach((s) => { s.__sel = s.id === id ? 1 : 0; });
  const s = monSites.find((x) => x.id === id);
  renderSites(null);
  if (s) {
    renderMembers(s);
    monSiteFill(s.id);
  }
}

// The processes one site expects, with the app's own window folded in: a
// day-session strategy is off-hours at night rather than missing.
function renderMembers(site) {
  monMembers = (site && site.members) || [];
  const tb = $("mon_member_rows");
  if (tb) {
    tb.innerHTML = monMembers.length ? monMembers.map((m) => {
      const off = m.health === "off-hours";
      const win = m.in_window === undefined || Number(m.in_window) ? t("monSiteUp") : t("monSiteOffHours");
      const cell = '<span class="' + (off ? "ph" : APP_TINT[m.health] === "row-bad" ? "ph off"
        : APP_TINT[m.health] === "row-warn" ? "ph warn" : "ph") + '">' +
        t(APP_HEALTH[m.health] || "appsUnknown") + "</span>";
      const bad = !off && (m.health === "missing" || m.health === "failed" || m.health === "stopped");
      return "<tr" + (bad ? ' class="row-warn"' : (off ? ' class="hint"' : "")) + "><td>" + fmt(m.order) +
        "</td><td>" + esc(m.name) + "</td><td>" + esc(m.role) + '</td><td class="hint">' + esc(win) +
        "</td><td>" + cell + "</td></tr>";
    }).join("") : '<tr><td colspan="5" class="empty">' + t("monSitesNone") + "</td></tr>";
  }
  if ($("mon_member_meta")) $("mon_member_meta").textContent = (site && (site.id || site.name)) || "-";
}

async function loadGroups() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/groups");
    if (!r.ok) return;
    const j = await r.json();
    monGroups = j.groups || [];
    renderGroups(j);
  } catch (e) { /* keep */ }
}

function renderGroups(j) {
  const tb = $("mon_group_rows");
  if (!tb) return;
  tb.innerHTML = monGroups.length ? monGroups.map((g) => {
    const caps = [g.max_gross, g.max_net, g.max_acct].map((v) => Number(v) > 0 ? MON_VAL(v) : "-").join(" / ");
    const hr = [g.gross_headroom, g.net_headroom].map((v) => {
      const n = Number(v);
      if (n === -1) return "0";
      if (n < 0) return "-";
      return MON_VAL(n);
    }).join(" / ");
    const breach = String(g.breach || "ok");
    const cls = breach === "ok" ? "pill on" : (Number(g.halted) ? "pill warn" : "pill off");
    return "<tr" + (breach === "ok" ? "" : ' class="row-bad"') + "><td>" + esc(g.name) + '</td>\n' +
      "<td class=\"hint\">" + esc((g.members || []).join(",") || "-") + "</td><td>" + MON_VAL(g.gross) + "</td><td>" +
      MON_VAL(g.net) + "</td><td>" + MON_VAL(g.largest) + "</td><td class=\"hint\">" + caps +
      "</td><td class=\"hint\">" + hr + '</td><td><span class="' + cls + '">' + esc(breach) + '</span></td><td>' +
      '<button class="sm" onclick="monGroupFill(\'' + esc(g.name) + '\')">' + t("monGroupSave") + "</button></td></tr>";
  }).join("") : '<tr><td colspan="9" class="empty">' + t("monGroupsNone") + "</td></tr>";
  monSetCount("groups", monGroups.filter((g) => String(g.breach || "ok") !== "ok").length, monGroups.length);
  if ($("mon_groups_meta")) $("mon_groups_meta").textContent = fmt(monGroups.length);
}

function monGroupFill(name) {
  const g = monGroups.find((x) => x.name === name);
  if (!g) return;
  $("mg_name").value = g.name || "";
  $("mg_accts").value = (g.members || []).join(",");
  $("mg_gross").value = Number(g.max_gross) || 0;
  $("mg_net").value = Number(g.max_net) || 0;
  $("mg_acct").value = Number(g.max_acct) || 0;
}
function monGroupRemove() {
  const name = $("mg_name").value.trim();
  if (!name) { toast(t("monGroupName") + ": -", false); return; }
  call("/api/monitor/conf", { action: "group_remove", name }, t("monGroupDel")).then(() => loadGroups());
}
// Writes one account group. The caps are optional: a zero leaves that dimension
// unbounded, which is how a group that only exists to be watched is stated.
function monGroupSave(ev) {
  if (ev) ev.preventDefault();
  const name = $("mg_name").value.trim();
  if (!name) { toast(t("monGroupName") + ": -", false); return false; }
  const body = {
    action: "group", name,
    accounts: $("mg_accts").value.trim(),
    max_gross: num0("mg_gross", 0),
    max_net: num0("mg_net", 0),
    max_acct: num0("mg_acct", 0)
  };
  if (!body.accounts) { toast(t("monGroupAccts") + ": -", false); return false; }
  call("/api/monitor/conf", body, t("monGroupSave")).then((res) => { if (res && res.ok) loadGroups(); });
  return false;
}

async function loadMonitorConf() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/monitor/conf");
    if (!r.ok) return;
    monConf = await r.json();
    renderBands();
    if ($("mon_conf_paths")) {
      $("mon_conf_paths").textContent = monConf.path || "-";
    }
    if ($("mon_site_form_meta")) $("mon_site_form_meta").textContent = monConf.apps_path || "-";
  } catch (e) { /* keep */ }
}

function renderBands() {
  const tb = $("mon_band_rows");
  if (!tb) return;
  const rows = monConf.limits || [];
  tb.innerHTML = rows.length ? rows.map((l) => {
    return "<tr><td>" + esc(l.axis) + "</td><td class=\"hint\">" + esc(l.bucket) + "</td><td>" + esc(l.name) +
      "</td><td>" + monVal(l.name, l.warn) + "</td><td>" + monVal(l.name, l.critical) + "</td><td>" +
      '<button class="sm" onclick="monBandFill(\'' + esc(l.axis) + "','" + esc(l.bucket) + "','" + esc(l.name) +
      '\')">' + t("monBandSave") + "</button></td></tr>";
  }).join("") : '<tr><td colspan="6" class="empty">' + t("monBandsNone") + "</td></tr>";
  if ($("mon_bands_meta")) $("mon_bands_meta").textContent = fmt(rows.length);
}
function monBandFill(axis, bucket, name) {
  $("mb_axis").value = axis; $("mb_bucket").value = bucket; $("mb_name").value = name;
  const row = (monConf.limits || []).find((l) => l.axis === axis && l.bucket === bucket && l.name === name);
  $("mb_warn").value = row ? Number(row.warn) || 0 : 0;
  $("mb_crit").value = row ? Number(row.critical) || 0 : 0;
}
function monBandRemove() {
  call("/api/monitor/conf", {
    action: "limit_remove", axis: $("mb_axis").value.trim() || "default",
    bucket: $("mb_bucket").value.trim() || "default", name: $("mb_name").value.trim() || "default"
  }, t("monBandDel")).then(() => loadMonitorConf());
}
// Writes one threshold row. `default` in any field is the fallback for that axis,
// so a desk can state one ceiling and override a single bucket later.
function monBandSave(ev) {
  if (ev) ev.preventDefault();
  const body = {
    action: "limit",
    axis: $("mb_axis").value.trim() || "default",
    bucket: $("mb_bucket").value.trim() || "default",
    name: $("mb_name").value.trim() || "default",
    warn: num0("mb_warn", 0),
    critical: num0("mb_crit", 0)
  };
  if (!body.name) { toast(t("monName") + ": -", false); return false; }
  call("/api/monitor/conf", body, t("monBandSave")).then((res) => {
    if (res && res.ok) { loadMonitorConf(); loadMonitor(); }
  });
  return false;
}

// A date input is a local calendar day. `end` shifts to the end of that day so the
// range is inclusive of the day the operator typed.
function dayToUs(v, end) {
  if (!v) return 0;
  const ms = Date.parse(v + "T00:00:00");
  if (!Number.isFinite(ms)) return 0;
  // Microseconds since the epoch, the unit the samples are stamped in. An end date
  // includes the whole of that day, so it is advanced by 24h and the read is
  // inclusive at the lower edge only.
  const micros = ms * 1000;
  return end ? micros + 86400000000 : micros;
}

function monTrendPick(axis, bucket, name) {
  monTrendSlot = { axis, bucket, name };
  const url = "/api/monitor/history?axis=" + encodeURIComponent(axis) + "&bucket=" + encodeURIComponent(bucket) +
    "&name=" + encodeURIComponent(name) + "&limit=96";
  api(url).then((r) => (r.ok ? r.json() : null)).then((j) => {
    monTrendPts = (j && j.points) || [];
    if ($("mon_trend_pick")) $("mon_trend_pick").textContent = axis + " · " + bucket + " · " + name;
    drawBucketChart(axis, bucket, name);
    renderMonDetail();
  }).catch(() => { /* keep */ });
}

function drawBucketChart(axis, bucket, name) {
  const cv = $("mon_bucket_chart");
  if (!cv) return;
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 600, hgt = 120;
  cv.width = w * dpr; cv.height = hgt * dpr;
  cv.style.height = hgt + "px";
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, hgt);
  const meta = $("mon_trend_meta");
  if (!monTrendPts.length) {
    if (meta) meta.textContent = t("monNoHistory");
    return;
  }
  const padL = 8, padR = 8, padT = 10, base = hgt - 18;
  const plotW = Math.max(1, w - padL - padR);
  const vals = monTrendPts.map((p) => Number(p.current) || 0);
  const bands = monTrendPts.map((p) => Number(p.critical) || 0).concat(monTrendPts.map((p) => Number(p.warn) || 0));
  const maxV = Math.max(1, ...vals, ...bands);
  const step = plotW / Math.max(1, vals.length - 1);
  // Bands first, so the value line reads on top of them.
  const last = monTrendPts[monTrendPts.length - 1];
  const drawBand = (v, colour) => {
    if (!(Number(v) > 0)) return;
    const y = base - (Number(v) / maxV) * (base - padT);
    g.strokeStyle = colour;
    g.setLineDash([4, 4]);
    g.beginPath();
    g.moveTo(padL, y);
    g.lineTo(w - padR, y);
    g.stroke();
    g.setLineDash([]);
  };
  drawBand(last.critical, "rgba(248,81,73,.55)");
  drawBand(last.warn, "rgba(210,153,34,.5)");
  g.strokeStyle = "#58a6ff";
  g.lineWidth = 1.5;
  g.beginPath();
  vals.forEach((v, i) => {
    const x = padL + i * step;
    const y = base - (v / maxV) * (base - padT);
    if (i === 0) g.moveTo(x, y); else g.lineTo(x, y);
  });
  g.stroke();
  g.lineWidth = 1;
  // A dot on any sample at or above the critical band, so a breach inside the
  // window is not hidden by the smoothing of the line.
  vals.forEach((v, i) => {
    const lv = Number(monTrendPts[i].level) || 0;
    if (!lv) return;
    const x = padL + i * step;
    const y = base - (v / maxV) * (base - padT);
    g.fillStyle = lv >= 2 ? "#f85149" : "#d29922";
    g.beginPath();
    g.arc(x, y, 2.5, 0, Math.PI * 2);
    g.fill();
  });
  g.fillStyle = "#9aa7b8";
  g.font = "10px ui-monospace,monospace";
  g.fillText(name + "  " + t("monCurrent") + " " + monVal(name, last.current) +
    "  " + t("monWarn") + " " + (Number(last.warn) > 0 ? MON_VAL(last.warn) : "-") +
    "  " + t("monCrit") + " " + (Number(last.critical) > 0 ? MON_VAL(last.critical) : "-"), padL, hgt - 4);
  if (meta) meta.textContent = axis + " · " + bucket + " · " + monTrendPts.length + " " + t("monSeries");
}

function monTrendFile(ev) {
  ev.preventDefault();
  const path = $("mon_trend_path").value.trim();
  if (!path) { toast(t("monTrendPath") + ": -", false); return false; }
  if (!monTrendSlot) { toast(t("monNeedSeries"), false); return false; }
  // A date range narrows the file read: the export is one long append-only CSV, so
  // an operator reviewing last Tuesday asks for two days rather than the whole file.
  // The stored stamps are microseconds since the epoch, which a date input turns
  // into a local-midnight boundary.
  const from = dayToUs($("mon_trend_from") && $("mon_trend_from").value, 0);
  const to = dayToUs($("mon_trend_to") && $("mon_trend_to").value, 1);
  const url = "/api/monitor/history?axis=" + encodeURIComponent(monTrendSlot.axis) + "&bucket=" +
    encodeURIComponent(monTrendSlot.bucket) + "&name=" + encodeURIComponent(monTrendSlot.name) +
    "&path=" + encodeURIComponent(path) +
    (from > 0 ? "&from=" + from : "") + (to > 0 ? "&to=" + to : "") + "&limit=96";
  api(url).then((r) => (r.ok ? r.json() : null)).then((j) => {
    monTrendPts = (j && j.points) || [];
    drawBucketChart(monTrendSlot.axis, monTrendSlot.bucket, monTrendSlot.name);
  }).catch(() => { /* keep */ });
  return false;
}

function reloadMonitorConf() {
  call("/api/monitor/conf", { action: "reload" }, t("monReload")).then(() => {
    loadMonitorConf(); loadSites(); loadGroups();  loadApps();
  });
}

function monExport() {
  const path = $("mon_trend_path") && $("mon_trend_path").value.trim();
  call("/api/monitor/export", path ? { path } : {}, t("monExport"));
}

function syncMonWarnBtn() {
  const b = $("mon_warn_btn");
  if (!b) return;
  b.textContent = monWarnOn ? t("monWarnPause") : t("monWarnResume");
  b.className = "sm" + (monWarnOn ? "" : " bad");
  b.setAttribute("aria-pressed", monWarnOn ? "false" : "true");
}
function toggleMonWarn() {
  monWarnOn = !monWarnOn;
  localStorage.setItem("pitlane_mon_warn", monWarnOn ? "1" : "0");
  syncMonWarnBtn();
  if (!monWarnOn) { try { if (beepCtx) beepCtx.close(); } catch (e) { /* ignore */ } beepCtx = null; }
}
window.addEventListener("storage", (ev) => {
  if (ev.key !== "pitlane_mon_warn") return;
  monWarnOn = localStorage.getItem("pitlane_mon_warn") !== "0";
  syncMonWarnBtn();
  if (!monWarnOn) { try { if (beepCtx) beepCtx.close(); } catch (e) { /* ignore */ } beepCtx = null; }
});

function monSiteNew() {
  $("ms_id").value = ""; $("ms_name").value = ""; $("ms_machine").value = "";
  $("ms_wb").value = 1; $("ms_we").value = 5; $("ms_begin").value = 0; $("ms_end").value = 0;
  $("ms_enabled").value = "1";
  $("ms_id").focus();
}
function monSiteFill(id) {
  const s = (monConf.sites || []).find((x) => x.id === id);
  if (!s) return;
  $("ms_id").value = s.id || ""; $("ms_name").value = s.name || "";
  $("ms_machine").value = s.machine || "";
  $("ms_wb").value = Number(s.week_begin) || 1; $("ms_we").value = Number(s.week_end) || 7;
  $("ms_begin").value = Number(s.begin_min) || 0; $("ms_end").value = Number(s.end_min) || 0;
  $("ms_enabled").value = String(Number(s.enabled) ? 1 : 0);
}
function monSiteSave(ev) {
  ev.preventDefault();
  const body = {
    action: "site", id: $("ms_id").value.trim(), name: $("ms_name").value.trim(),
    machine: $("ms_machine").value.trim(),
    week_begin: num0("ms_wb", 1), week_end: num0("ms_we", 7),
    begin_min: num0("ms_begin", 0), end_min: num0("ms_end", 0),
    enabled: Number($("ms_enabled").value) ? 1 : 0
  };
  if (!body.id) { toast(t("monSiteId") + ": -", false); return false; }
  call("/api/monitor/conf", body, t("monSiteSave")).then((res) => {
    if (res && res.ok) { loadMonitorConf(); loadSites(); loadApps(); }
  });
  return false;
}
function monSiteRemove() {
  const id = $("ms_id").value.trim();
  if (!id) { toast(t("monSiteId") + ": -", false); return; }
  call("/api/monitor/conf", { action: "site_remove", id }, t("monSiteDel")).then(() => {
    loadMonitorConf(); loadSites(); loadApps();
  });
}

function monAppNew() {
  $("ma_name").value = ""; $("ma_role").value = "engine"; $("ma_order").value = 1;
  $("ma_depends").value = ""; $("ma_site").value = ""; $("ma_path").value = "./run";
  $("ma_config").value = ""; $("ma_python").value = "0"; $("ma_enabled").value = "1";
  $("ma_exec").value = ""; $("ma_args").value = ""; $("ma_params").value = "";
  if ($("ma_gw")) $("ma_gw").value = "";
  fillClusterSelects();
  $("ma_name").focus();
}
function monAppSave(ev) {
  ev.preventDefault();
  const sys = ($("ma_sys") && $("ma_sys").value) || "";
  const body = {
    action: "add", name: $("ma_name").value.trim(), role: $("ma_role").value,
    order: num0("ma_order", 1), depends: $("ma_depends").value.trim(),
    site: $("ma_site").value.trim(), path: $("ma_path").value.trim(),
    config: $("ma_config").value.trim(), python: Number($("ma_python").value) ? 1 : 0,
    enabled: Number($("ma_enabled").value) ? 1 : 0,
    exec: $("ma_exec").value.trim(), args: $("ma_args").value.trim(),
    params: $("ma_params").value.trim()
  };
  if (sys) body.sys = sys;
  if ($("ma_gw") && $("ma_gw").value.trim()) body.gw_id = $("ma_gw").value.trim();
  const nodeSel = $("ma_node");
  const cluster = clusterOf(sys || "local");
  if (nodeSel && cluster && Number(cluster.clustered) && nodeSel.value !== "") body.node = Number(nodeSel.value);
  if (!body.name) { toast(t("appsName") + ": -", false); return false; }
  call("/api/app", body, t("monAppSave")).then((res) => {
    if (res && res.ok) { loadSites(); loadApps(); loadMonitorConf(); }
  });
  return false;
}
function monAppRemove() {
  const name = $("ma_name").value.trim();
  if (!name) { toast(t("appsName") + ": -", false); return; }
  const sys = ($("ma_sys") && $("ma_sys").value) || "";
  const body = { action: "remove", name };
  if (sys) body.sys = sys;
  const nodeSel = $("ma_node");
  const cluster = clusterOf(sys || "local");
  if (nodeSel && cluster && Number(cluster.clustered) && nodeSel.value !== "") body.node = Number(nodeSel.value);
  call("/api/app", body, t("monAppDel")).then(() => {
    loadSites(); loadApps(); loadMonitorConf();
  });
}
function num0(id, dflt) {
  const el = $(id);
  const n = el ? Number(el.value) : NaN;
  return Number.isFinite(n) ? n : dflt;
}

// the bar empty and the value plain, because "no ceiling" is not "zero used".
// Host status blocks. Each block is a titled readout with one ratio bar over it:
// the ratio is the one a limit is stated against, and the grid beside it carries
// the component numbers an operator reads when the bar looks wrong. A zero limit
// leaves the bar empty rather than full, because "unmonitored" is not "zero used".
const GB = (kb) => (Number(kb) / 1048576).toFixed(1) + " GB";
const MBPS = (bps) => {
  const n = Number(bps) || 0;
  if (n >= 1048576) return (n / 1048576).toFixed(2) + " MB/s";
  if (n >= 1024) return (n / 1024).toFixed(1) + " KB/s";
  return n + " B/s";
};

function hostFill(id, cur, cap) {
  const el = $(id);
  if (!el) return;
  const c = Number(cur) || 0;
  const lim = Number(cap) || 0;
  const pct = lim > 0 ? Math.min(100, (c / lim) * 100) : 0;
  el.style.width = pct.toFixed(1) + "%";
  el.className = "hfill" + (lim > 0 && c >= lim ? " bad" : lim > 0 && c >= lim * 0.8 ? " warn" : "");
}
function hostText(id, text) {
  const el = $(id);
  if (el) el.textContent = text;
}

function renderHostBlocks(h) {
  if (!h || !h.limits) return;
  const d = h.detail || {};
  const lim = h.limits || {};
  const pct = (v) => (v === undefined || v === null) ? "-" : pctPpm(v, 1);

  // CPU
  hostFill("bar_cpu", h.cpu_ppm, lim.cpu_ppm);
  hostText("hv_cpu", pct(h.cpu_ppm));
  hostText("hv_cores", d.cpu_count === undefined ? "-" : String(d.cpu_count));
  hostText("hv_cpu_user", pct(d.cpu_user_ppm));
  hostText("hv_cpu_sys", pct(d.cpu_sys_ppm));
  hostText("hv_cpu_idle", pct(d.cpu_idle_ppm));
  hostText("hv_cpu_iow", pct(d.cpu_iowait_ppm));

  // memory: available is derived, because the payload carries total and used
  const memTotal = Number(d.mem_total_kb) || 0;
  const memUsed = Number(d.mem_used_kb) || 0;
  hostFill("bar_mem", h.mem_ppm, lim.mem_ppm);
  hostText("hv_mem_total", memTotal ? GB(memTotal) : "-");
  hostText("hv_mem_avail", memTotal ? GB(Math.max(0, memTotal - memUsed)) : "-");
  hostText("hv_mem_used", memUsed ? GB(memUsed) : "-");
  hostText("hv_mem_shared", "-");
  hostText("hv_mem_cached", d.mem_cached_kb === undefined ? "-" : GB(d.mem_cached_kb));
  hostText("hv_mem_ppm", pct(h.mem_ppm));

  // disk
  const diskTotal = Number(d.disk_total_kb) || 0;
  const diskUsed = Number(d.disk_used_kb) || 0;
  hostFill("bar_disk", h.disk_used_ppm, lim.disk_ppm);
  hostText("hv_disk_total", diskTotal ? GB(diskTotal) : "-");
  hostText("hv_disk_avail", diskTotal ? GB(Math.max(0, diskTotal - diskUsed)) : "-");
  hostText("hv_disk_used", diskUsed ? GB(diskUsed) : "-");
  hostText("hv_disk_ppm", pct(h.disk_used_ppm));
  hostText("hv_fds", fmt(h.fds));
  hostText("hv_limits", pctPpm(lim.disk_ppm, 0));

  // network: the bar is the heartbeat against its own ceiling, which is the only
  // ratio in this block that has a limit; throughput is a rate, not a fraction.
  hostFill("bar_net", h.heartbeat_us, lim.heartbeat_us);
  hostText("hv_tx_rate", MBPS(h.tx_bps));
  hostText("hv_rx_rate", MBPS(h.rx_bps));
  hostText("hv_tx_total", d.tx_total === undefined ? "-" : GB(Number(d.tx_total) / 1024));
  hostText("hv_rx_total", d.rx_total === undefined ? "-" : GB(Number(d.rx_total) / 1024));
  hostText("hv_uptime", Math.round(Number(h.uptime_s) / 3600) + " h");
  hostText("hv_beat", ageText(h.heartbeat_us));
}

async function loadGateways() {
  if (!has(P.OPSVIEW)) return;  try {
    fillGwSysSelect();
    const r = await api("/api/gateways");
    if (!r.ok) return;
    const j = await r.json();
    const gws = j.gateways || [];
    gateways = gws;
    let up = 0;
    gws.forEach((g) => { if (g.state === "running") ++up; });
    $("o_gw").textContent = up + " / " + gws.length;
    const live = isLive();
    const testTxt = live ? "—" : (gws.length ? up + "/" + gws.length + " " + t("gwUp") : "—");
    const liveTxt = live ? (gws.length ? up + "/" + gws.length + " " + t("gwUp") : "—") : "—";
    $("gw_summary").textContent = t("gwTest") + " " + testTxt + "  ·  " + t("gwLive") + " " + liveTxt;
    if (tab !== "ops") return;
    const can = has(P.GATEWAY);
    $("gws").innerHTML = gws.length ? gws.map((g) => {
      const ms = g.since ? Math.max(0, Date.now() - Math.round(g.since / 1000)) : 0;
      // Start when stopped, stop when running, and a restart either way: a
      // gateway that was started before its adapter conf was edited keeps the old
      // venue until it reconnects, and a restart is the only way to pick it up.
      const btn = (label, action, cls, disabled) =>
        '<button class="sm' + (cls ? " " + cls : "") + '" onclick="gw(\'' + action + '\',\'' + g.id + '\',\'' + esc(g._sys || 'local') + '\')"' +
        (disabled ? " disabled" : "") + ">" + label + "</button>";
      const act = !can ? "-"
        : (g.state === "running"
            ? btn(t("stopGw"), "stop", "bad") + " " + btn(t("restartGw"), "restart", "")
            : btn(g.available ? t("start") : t("notAvailable"), "start", "", !g.available));
      return '<tr><td>' + esc(g.id) + uniTag(g._sys) + '</td><td>' + g.kind + '</td><td>' + g.adapter + '</td><td>' + g.acct +
        '</td><td' + (g.env === "live" ? ' class="bad-ink"' : '') + '>' + esc(g.env) + '</td><td>' + g.state +
        (g.note ? ' <span class="hint">(' + g.note + ')</span>' : '') + '</td><td>' +
        (g.auto ? t("yes") : t("no")) + '</td><td>' + Math.round(ms / 1000) + 's</td><td>' + act + '</td></tr>';
    }).join("") : '<tr><td colspan="9" class="empty">' + t("gwNone") + '</td></tr>';
  } catch (e) { /* keep */ }
}

function fillGwSysSelect() {
  const list = (typeof UNI !== "undefined" && UNI.sys && UNI.sys.length) ? UNI.sys
    : [{ id: "local", name: t("sysFedLocal") }];
  for (const id of ["gw_f_sys", "ma_sys"]) {
    const sel = $(id);
    if (!sel) continue;
    const cur = sel.value;
    sel.innerHTML = list.map((x) => '<option value="' + esc(x.id) + '">' + esc(x.name || x.id) + '</option>').join("");
    if (cur && list.some((x) => x.id === cur)) sel.value = cur;
  }
  fillClusterSelects();
}
// Populates the cluster node selectors for the selected system. When a system
// is not clustered the node controls stay hidden and the backend keeps the
// single-host path.
function fillClusterSelects() {
  const fill = (selId, sysId, withAuto) => {
    const sel = $(selId);
    if (!sel) return;
    const c = clusterOf(sysId);
    const clustered = !!(c && Number(c.clustered));
    const wrap = $(selId + "_wrap");
    if (wrap) wrap.style.display = clustered ? "" : "none";
    if (!clustered) { sel.innerHTML = '<option value="">-</option>'; return; }
    const cur = sel.value;
    const n = Math.max(1, Number(c.nodes) || 1);
    const opts = [];
    if (withAuto) opts.push('<option value="">' + (lang === "zh" ? "自动（按现有布局）" : "auto") + "</option>");
    for (let i = 0; i < n; ++i)
      opts.push('<option value="' + i + '">' + (lang === "zh" ? "节点 " : "node ") + i + "</option>");
    sel.innerHTML = opts.join("");
    if (cur !== "" && Number(cur) < n) sel.value = cur;
    else if (!withAuto) sel.value = String(Number(c.node) || 0);
  };
  const gwSys = ($("gw_f_sys") && $("gw_f_sys").value) || "local";
  const appSys = ($("ma_sys") && $("ma_sys").value) || "local";
  fill("gw_f_node", gwSys, true);
  fill("gw_f_md_node", gwSys, true);
  fill("gw_f_td_node", gwSys, true);
  fill("ma_node", appSys, false);
  for (const id of ["gw_f_sys", "ma_sys"]) {
    const sel = $(id);
    if (sel && !sel.dataset.clusterBound) {
      sel.dataset.clusterBound = "1";
      sel.addEventListener("change", () => fillClusterSelects());
    }
  }
}
async function gwCfgAction(action) {
  const val = (id) => (($(id) && $(id).value) || "").trim();
  const sys = val("gw_f_sys") || "local";
  const id = val("gw_f_id");
  const body = { action, sys };
  if (action !== "reload") {
    if (!id) { toast(t("gwId") + ": -", false); return; }
    if (action === "add_pair") {
      body.md_id = id + "-md";
      body.td_id = id + "-td";
    } else {
      body.id = id;
    }
  }
  if (action !== "remove" && action !== "reload") {
    body.adapter = val("gw_f_adapter");
    body.env = val("gw_f_env") || "live";
    body.auto = Number(val("gw_f_auto") || 1);
    const gwNode = val("gw_f_node");
    const mdNode = val("gw_f_md_node");
    const tdNode = val("gw_f_td_node");
    if (action === "add_pair") {
      if (mdNode !== "") body.md_node = Number(mdNode);
      if (tdNode !== "") body.td_node = Number(tdNode);
    } else if (gwNode !== "") {
      body.node = Number(gwNode);
    }
    const conf = val("gw_f_conf");
    if (conf) body.conf = conf;
    const newAcct = val("gw_f_new_acct");
    if (newAcct) {
      body.acct = newAcct;
      body.new_acct = newAcct;
      body.new_acct_name = val("gw_f_new_name") || newAcct;
      body.new_acct_class = "astock";
      body.new_acct_ccy = "CNY";
      body.new_acct_cash = Number(val("gw_f_new_cash") || 500000000000);
      body.new_acct_env = body.env;
    } else {
      body.acct = val("gw_f_acct");
    }
    if (action === "add_pair") {
      const inst = val("gw_f_new_inst");
      if (inst) {
        body.new_inst_code = inst;
        body.new_inst_class = val("gw_f_new_class") || "astock";
        body.new_inst_ccy = "CNY";
        body.new_inst_tick = 100;
        body.new_inst_mult = 1;
        body.new_inst_fee_ppm = 23;
        body.new_inst_lot = Number(val("gw_f_new_lot") || 100);
      }
    } else {
      body.kind = val("gw_f_kind") || "md";
    }
  }
  const msg = $("gw_cfg_msg");
  if (msg) msg.textContent = action + " ...";
  const res = await call("/api/gateway", body, "gateway " + action + " " + (id || ""));
  if (msg) msg.textContent = res.ok ? (action + ": " + (res.j.msg || "ok")) : ("error: " + (res.j.msg || ""));
  setTimeout(loadGateways, 500);
  setTimeout(loadGateways, 1800);
  setTimeout(() => { loadGateways(); loadApps(); loadQuotes(); }, 2600);
}
async function gw(action, id, sys) {
  const label = action === "start" ? t("start") : action === "restart" ? t("restartGw") : t("stopGw");
  const body = { action, id };
  if (sys) body.sys = sys;
  await call("/api/gateway", body, label + " " + id);
  loadGateways();
}

async function loadUsers() {
  if (!has(P.USERS)) return;
  try {
    const r = await api("/api/users");
    if (!r.ok) return;
    const j = await r.json();
    const us = j.users || [];
    $("users").innerHTML = us.map((u) => {
      const roles = ["viewer", "trader", "risk", "ops", "admin"].map((x) =>
        '<option value="' + x + '"' + (x === u.role ? ' selected' : '') + '>' + x + '</option>').join("");
      return '<tr><td>' + u.name + '</td><td><select class="sm" onchange="userAction(\'role\',\'' + u.name +
        '\',this.value)">' + roles + '</select></td><td>' + (u.enabled ? t("yes") : t("no")) + '</td><td>' +
        '<button class="sm" onclick="userAction(\'' + (u.enabled ? "disable" : "enable") + '\',\'' + u.name +
        '\')">' + (u.enabled ? t("disable") : t("enable")) + '</button> ' +
        '<button class="sm bad" onclick="userAction(\'remove\',\'' + u.name + '\')">' + t("delete") + '</button></td></tr>';
    }).join("");
  } catch (e) { /* keep */ }
}

async function userAction(action, user, role) {
  const body = { action, user };
  if (role) body.role = role;
  await call("/api/user", body, user + " " + action);
  loadUsers();
}

function addUser(ev) {
  ev.preventDefault();
  const user = $("u_name").value.trim();
  const password = $("u_pass").value;
  const role = $("u_role").value;
  if (!/^[A-Za-z0-9_.-]{1,31}$/.test(user)) { toast(t("userNameRule"), false); return false; }
  if (password.length < 6 || password.length > 64) { toast(t("passwordRule"), false); return false; }
  const body = { action: "add", user, password, role };
  call("/api/user", body, t("addUser")).then((res) => {
    if (res.ok) { $("u_name").value = ""; $("u_pass").value = ""; loadUsers(); }
  });
  return false;
}

function resetPass(ev) {
  ev.preventDefault();
  const user = $("p_name").value.trim();
  const password = $("p_pass").value;
  if (!user) { toast(t("userNameRule"), false); return false; }
  if (password.length < 6 || password.length > 64) { toast(t("passwordRule"), false); return false; }
  const body = { action: "password", user, password };
  call("/api/user", body, t("resetPass")).then((res) => {
    if (res.ok) { $("p_name").value = ""; $("p_pass").value = ""; }
  });
  return false;
}

/* ---------- counter ledger ---------- */
// The counter snapshot is polled at a slower cadence than the status board
// because the gateway adapter refreshes it every five seconds.
async function loadLedger() {
  if (!has(P.RISKVIEW)) return;
  try {
    const r = await api("/api/ledger");
    if (!r.ok) return;
    renderLedger(await r.json());
  } catch (e) { /* keep polling */ }
}
function renderLedger(j) {
  const ta = $("ledger_assets");
  const tp = $("ledger_positions");
  if (!ta || !tp) return;
  const meta = $("ledger_meta");
  if (meta) {
    meta.textContent = "v" + (j.version || 0) +
      (j.stamp_us ? " · " + t("ledgerAt") + " " + hhmmss(j.stamp_us) : "");
  }
  const tier = (a) => a.tier ? esc(a.tier) : "-";
  const dir = (d) => d === "short" ? t("dirShort") : d === "long" ? t("dirLong") : "-";
  const as = j.assets || [];
  ta.innerHTML = as.length ? as.map((a) =>
    '<tr><td>' + esc(acctLabel(a.acct)) + uniTag(a._sys) + '</td><td>' + tier(a) + '</td><td>' + yuan(a.dynamic_equity) +
    '</td><td>' + yuan(a.available_cash) + '</td><td>' + yuan(a.margin) + '</td><td>' + yuan(a.frozen_cash) +
    '</td><td>' + yuan(a.credit) + '</td><td>' + yuan(a.realized_pnl) + '</td><td>' + yuan(a.unrealized_pnl) +
    '</td><td>' + yuan(a.accumulated_fee) + '</td></tr>').join("")
    : '<tr><td colspan="10" class="empty">' + t("noneLedger") + '</td></tr>';
  const ps = j.positions || [];
  tp.innerHTML = ps.length ? ps.map((p) => {
    const short = p.direction === "short";
    return '<tr><td>' + esc(acctLabel(p.acct)) + '</td><td>' + esc(codeOf(p.name)) + uniTag(p._sys) + '</td><td>' + dir(p.direction) + '</td><td>' +
      fmt(p.total) + '</td><td>' + fmt(short ? p.today_sell : p.today_buy) + '</td><td>' +
      fmt(short ? p.yesterday_sell : p.yesterday_buy) + '</td><td>' + fmt(p.sellable) + '</td><td>' +
      fmtPx(p.avg_open_px) + '</td><td>' + fmtPx(p.last_px) + '</td><td>' + yuan(p.margin) + '</td><td>' +
      yuan(p.unrealized_pnl) + '</td><td>' + yuan(p.realized_pnl) + '</td><td>' + yuan(p.commission) +
      '</td></tr>';
  }).join("")
    : '<tr><td colspan="13" class="empty">' + t("noneLedger") + '</td></tr>';
}

/* ---------- gateway market view / perf / ops extensions ---------- */
function fmtPx(x) { return x ? (x / 10000).toFixed(4) : "-"; }
function fmtNs(x) {
  if (!x) return "0";
  if (x < 1000) return x + "ns";
  if (x < 1000000) return (x / 1000).toFixed(2) + "µs";
  return (x / 1000000).toFixed(2) + "ms";
}
function fmtTs(us) {
  if (!us) return "-";
  const d = new Date(us / 1000);
  return d.toLocaleTimeString() + "." + String(us % 1000000).padStart(6, "0");
}

async function loadGatewayBook() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/market/book");
    if (!r.ok) return;
    const j = await r.json();
    $("ct_decoded").textContent = j.decoded || 0;
    $("ct_err").textContent = j.decode_err || 0;
    $("ct_books").textContent = j.books || 0;
    $("ct_rebuild").textContent = j.rebuilds || 0;
    $("ct_stale").textContent = j.stale || 0;
    $("ct_cross").textContent = j.crossed || 0;
    $("ct_prints").textContent = j.prints || 0;
    $("ct_fans").textContent = j.fan_sinks || 0;
    const books = j.book || [];
    $("ct_book_rows").innerHTML = books.length ? books.map((b) => {
      const bid = b.bid && b.bid[0] ? b.bid[0] : [0, 0];
      const ask = b.ask && b.ask[0] ? b.ask[0] : [0, 0];
      return '<tr><td>' + b.name + '</td><td>' + fmtPx(bid[0]) + ' × ' + bid[1] + '</td><td>' +
        fmtPx(ask[0]) + ' × ' + ask[1] + '</td><td>' + b.levels + '</td><td>' + b.imbalance_ppm +
        '</td><td>' + fmtTs(b.exch_us ? Math.round(b.exch_us) : 0) + '</td><td>' + b.rebuilds +
        '</td><td' + (b.crossed ? ' class="bad-ink"' : '') + '>' + b.crossed + '</td></tr>';
    }).join("") : '<tr><td colspan="8" class="empty">无实时行情</td></tr>';
    const ticks = j.ticks || [];
    $("ct_print_rows").innerHTML = ticks.length ? ticks.map((p) =>
      '<tr><td>' + p.name + '</td><td>' + fmtPx(p.px) + '</td><td>' + p.qty + '</td><td' +
      (p.aggressor === 1 ? ' class="up"' : p.aggressor === 2 ? ' class="down"' : '') + '>' +
      (p.aggressor === 1 ? "买" : p.aggressor === 2 ? "卖" : "-") + '</td><td>' +
      fmtTs(p.exch_us) + '</td></tr>').join("") : '<tr><td colspan="5" class="empty">暂无逐笔</td></tr>';
  } catch (e) { /* keep */ }
}

async function loadHops() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/perf/hops");
    if (!r.ok) return;
    const j = await r.json();
    $("hop_scale").textContent = j.scale_on ? "TSC 已标定" : "TSC 未标定";
    const rows = [];
    ["md", "ops"].forEach((g) => {
      const gd = j[g] || {};
      (gd.stages || []).forEach((s) => rows.push([g, s]));
      if (gd.total) rows.push([g, Object.assign({ stage: "total" }, gd.total)]);
    });
    $("hop_rows").innerHTML = rows.length ? rows.map(([g, s]) =>
      '<tr><td>' + g + '</td><td>' + s.stage + '</td><td>' + s.n + '</td><td>' + fmtNs(s.min_ns) +
      '</td><td>' + fmtNs(s.p50_ns) + '</td><td>' + fmtNs(s.p99_ns) + '</td><td>' + fmtNs(s.max_ns) +
      '</td><td' + (s.over ? ' class="bad-ink"' : '') + '>' + (s.over || 0) + '</td></tr>').join("")
      : '<tr><td colspan="8" class="empty">暂无样本</td></tr>';
  } catch (e) { /* keep */ }
}

async function loadBaseline() {
  if (!has(P.MARKET)) return;
  try {
    const tol = Number(($("pf_tol") || {}).value || 0);
    const r = await api("/api/perf/baseline?tolerance_ppm=" + tol);
    if (!r.ok) return;
    const j = await r.json();
    $("pf_meta").textContent = (j.rev ? "rev " + j.rev : "无基线") + " · 行 " + j.cur_rows +
      " · 回归 " + j.regressed;
    const rows = j.diffs || [];
    $("pf_rows").innerHTML = rows.length ? rows.map((d) =>
      '<tr><td>' + d.name + '</td><td>' + fmtNs(d.base_p99) + '</td><td>' + fmtNs(d.cur_p99) +
      '</td><td>' + d.delta_ppm + '</td><td' + (d.regressed ? ' class="bad-ink"' : '') + '>' +
      (d.missing ? "当前缺失" : d.base_p99 === 0 ? "新增" : d.regressed ? "回归" : "通过") + '</td></tr>').join("")
      : '<tr><td colspan="5" class="empty">尚无基线，先采集一次</td></tr>';
  } catch (e) { /* keep */ }
}

async function captureBaseline() {
  const res = await call("/api/perf/baseline", undefined, "采集基线");
  if (res.ok) loadBaseline();
}

async function loadProcs() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/perf/procs");
    if (!r.ok) return;
    const j = await r.json();
    const procs = j.procs || [];
    const rows = [];
    procs.forEach((p) => {
      const stages = p.stages || [];
      if (!stages.length && !p.total) {
        rows.push('<tr><td>' + esc(p.name) + '</td><td colspan="7" class="empty">暂无样本</td></tr>');
        return;
      }
      stages.forEach((s) => rows.push(
        '<tr><td>' + esc(p.name) + '</td><td>' + s.stage + '</td><td>' + s.n + '</td><td>' +
        fmtNs(s.min_ns) + '</td><td>' + fmtNs(s.p50_ns) + '</td><td>' + fmtNs(s.p99_ns) +
        '</td><td>' + fmtNs(s.max_ns) + '</td><td' + (s.over ? ' class="bad-ink"' : '') + '>' +
        (s.over || 0) + '</td></tr>'));
      if (p.total) {
        const s = p.total;
        rows.push('<tr><td>' + esc(p.name) + '</td><td>total</td><td>' + s.n + '</td><td>' +
          fmtNs(s.min_ns) + '</td><td>' + fmtNs(s.p50_ns) + '</td><td>' + fmtNs(s.p99_ns) +
          '</td><td>' + fmtNs(s.max_ns) + '</td><td' + (s.over ? ' class="bad-ink"' : '') + '>' +
          (s.over || 0) + '</td></tr>');
      }
    });
    $("proc_rows").innerHTML = rows.length ? rows.join("")
      : '<tr><td colspan="8" class="empty">暂无进程采样</td></tr>';
  } catch (e) { /* keep */ }
}

async function loadSeats() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/ops/seats");
    if (!r.ok) return;
    const j = await r.json();
    const seats = j.seats || [];
    $("seat_meta").textContent = seats.length + " 席位 · " + (j.channels || []).length + " 通道";
    $("seat_rows").innerHTML = seats.length ? seats.map((s) =>
      '<tr><td>' + s.id + '</td><td>' + esc(s.name) + '</td><td>' + esc(s.broker) + '</td><td>' +
      esc(s.exchange) + '</td><td>' + esc(s.channel) + '</td><td>' + s.state + '</td><td>' +
      (s.enabled ? "是" : "否") + '</td><td>' + s.orders + '</td><td>' + s.rejects + '</td><td>' +
      s.reconnects + '</td><td>' + s.window + '</td></tr>').join("")
      : '<tr><td colspan="11" class="empty">未配置席位</td></tr>';
  } catch (e) { /* keep */ }
}

async function seatAction(action) {
  const id = Number(($("seat_id") || {}).value || 0);
  const res = await call("/api/ops/seats?action=" + action + "&id=" + id, undefined, "席位 " + action);
  if (res.ok) loadSeats();
}

async function searchLogs() {
  const q = encodeURIComponent(($("lg_q") || {}).value || "");
  const lv = ($("lg_level") || {}).value || "";
  const kd = ($("lg_kind") || {}).value || "";
  try {
    const r = await api("/api/logs/search?q=" + q + "&level=" + lv + "&kind=" + kd + "&limit=100");
    if (!r.ok) return;
    const j = await r.json();
    const lines = j.lines || [];
    $("lg_meta").textContent = lines.length + " 条";
    $("lg_rows").innerHTML = lines.length ? lines.map((l) =>
      '<tr><td>' + l.seq + '</td><td>' + fmtTs(l.ts_us) + '</td><td>' + l.level + '</td><td>' +
      l.kind + '</td><td>' + esc(l.text) + '</td></tr>').join("")
      : '<tr><td colspan="5" class="empty">无匹配日志</td></tr>';
  } catch (e) { /* keep */ }
}

async function loadCanary() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/canary");
    if (!r.ok) return;
    const j = await r.json();
    $("cn_state").textContent = j.state;
    $("cn_gate").textContent = j.gate_ok ? "通过" : "未通过";
    $("cn_routed").textContent = j.routed;
    $("cn_rej").textContent = j.reject_ppm;
  } catch (e) { /* keep */ }
}

async function canaryAction(action) {
  const p = "&pct_ppm=" + Number(($("cn_pct") || {}).value || 0) +
    "&min_samples=" + Number(($("cn_min") || {}).value || 1) +
    "&max_reject_ppm=" + Number(($("cn_rejmax") || {}).value || 0);
  const res = await call("/api/canary?action=" + action + p, undefined, "灰度 " + action);
  if (res.ok) loadCanary();
}

async function loadReplay() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/replay");
    if (!r.ok) return;
    const j = await r.json();
    $("rp_state").textContent = j.state;
    $("rp_cursor").textContent = j.cursor_us ? fmtTs(j.cursor_us) : "-";
    $("rp_prog").textContent = (j.progress_ppm / 10000).toFixed(1) + "%";
    $("rp_speed").textContent = j.speed_ppm;
  } catch (e) { /* keep */ }
}

async function replayAction(action) {
  const extra = action === "load" ? "&speed_ppm=" + Number(($("rp_sp") || {}).value || 1000000)
    : action === "step" ? "&delta_us=" + Number(($("rp_dt") || {}).value || 1000000)
    : action === "speed" ? "&speed_ppm=" + Number(($("rp_sp") || {}).value || 1000000) : "";
  const res = await call("/api/replay?action=" + action + extra, undefined, "回放 " + action);
  if (res.ok) loadReplay();
}

/* ---------- trading ---------- */
async function ctl(action) {
  if (action === "stop" && !isLive()) { toast(t("liveOnly"), false); return; }
  const res = await call("/api/control", { action }, t(ACTION[action] || action));
  if (action === "reload" && res && res.ok) loadBreakerConf(true);
}

function orderBody() {
  const acct = $("d_acct").value;
  return acct ? { acct } : {};
}

async function sendOrder(ev) {
  ev.preventDefault();
  const raw = num("d_px");
  const qty = num("d_qty");
  const name = num("d_name");
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  if (!(name > 0)) { toast(t("noInstrument"), false); return false; }
  const shut = sessionRefusal(name);
  if (shut) { toast(t("sessNoOrder") + " · " + shut, false); return false; }
  if (needsLimitPrice(name, num("d_pxmode"))) { toast(t("sessNeedPx"), false); return false; }
  const side = num("d_side");
  const beyond = await refuseBeyondLimit(name, side, raw, num("d_pxmode"));
  if (beyond) { toast(beyond, false); return false; }
  if (!$("d_confirm") || $("d_confirm").checked) {
    if (!confirmTicket(name, side, qty, raw, "")) return false;
  }
  const body = Object.assign({ name, side, off: num("d_off"), qty,
    px: raw > 0 ? Math.round(raw * 1e4) : 0,
    hedge: num("d_hedge"), px_mode: num("d_pxmode"), tif: num("d_tif") }, orderBody());
  call("/api/order", body, t("order"));
  return false;
}
function updateBasketLegHint() {
  const hint = $("basket_legs_hint");
  if (!hint) return;
  const n = document.querySelectorAll("#legs .leg").length;
  hint.textContent = t("basketLegs") + " " + n + " / " + basketMaxLegs;
}
function renumberBasketLegs() {
  document.querySelectorAll("#legs .leg").forEach((row, i) => {
    const n = row.querySelector(".n");
    if (n) n.textContent = String(i + 1);
  });
  updateBasketLegHint();
}
function appendBasketLeg(name, target) {
  const row = document.createElement("div");
  row.className = "leg";
  const num = document.querySelectorAll("#legs .leg").length + 1;
  row.innerHTML = '<span class="n">' + num + '</span>' +
    '<input class="bname" type="number" min="0" value="' + (name || 0) + '" title="' + t("name") + '">' +
    '<input class="btarget" type="number" value="' + (target || 0) + '" title="' + t("qty") + '">' +
    '<button type="button" class="sm" onclick="removeBasketLeg(this)" data-t="removeLeg">' + t("removeLeg") + '</button>';
  $("legs").appendChild(row);
  updateBasketLegHint();
  return row;
}
function addBasketLeg() {
  const n = document.querySelectorAll("#legs .leg").length;
  if (n >= basketMaxLegs) { toast(t("basketLegLimit") + " (" + basketMaxLegs + ")", false); return false; }
  const row = appendBasketLeg(0, 0);
  const inp = row.querySelector(".bname");
  if (inp) inp.focus();
  return false;
}
function removeBasketLeg(btn) {
  const row = btn && btn.closest ? btn.closest(".leg") : null;
  if (row) row.remove();
  renumberBasketLegs();
  return false;
}
function sendBasket(ev) {
  ev.preventDefault();
  const legs = [];
  document.querySelectorAll("#legs .leg").forEach((row) => {
    const name = Number(row.querySelector(".bname").value || 0);
    const target = Number(row.querySelector(".btarget").value || 0);
    if (name > 0) legs.push({ name, target });
  });
  if (!legs.length) { toast(t("basketNeedsLeg"), false); return false; }
  if (legs.length > basketMaxLegs) { toast(t("basketTooMany") + " (" + basketMaxLegs + ")", false); return false; }
  call("/api/basket", Object.assign({ legs }, orderBody()), t("basket"));
  return false;
}
function algoBody(action) {
  const body = { action };
  const id = num("a_id");
  if (id > 0) body.id = id;
  if (action === "create") {
    Object.assign(body, { name: num("a_name"), side: num("a_side"), qty: num("a_qty"),
      horizon_ms: num("a_h"), slice_ms: num("a_s"), t0: $("a_t0").checked ? 1 : 0,
      style: $("a_style").value, curve: $("a_curve").value.trim(), min_slice: num("a_min") }, orderBody());
  } else if (action === "update") {
    if (num("a_qty") > 0) body.qty = num("a_qty");
    if (num("a_h") > 0) body.horizon_ms = num("a_h");
    if (num("a_s") > 0) body.slice_ms = num("a_s");
  }
  return body;
}
async function sendAlgo(ev) {
  ev.preventDefault();
  const res = await call("/api/algo", algoBody("create"), t("algo"));
  if (res.ok && res.j.id > 0) {
    $("a_id").value = res.j.id;
    $("a_out").textContent = t("algoId") + " " + res.j.id;
  }
  return false;
}
async function algoCtl(action) {
  if (!(num("a_id") > 0)) { toast(t("algoNeedId"), false); return; }
  await call("/api/algo", algoBody(action), t("algo"));
}

/* ---------- conditional and chase orders ---------- */
const AUTO_STATES = { armed: "autoArmed", working: "autoWorking", done: "autoDone",
  rejected: "autoRejected", cancelled: "autoCancelled" };
function autoState(s) { const k = AUTO_STATES[s]; return k ? t(k) : s; }

function condBody() {
  const trigp = num("c_trigpx");
  const px = num("c_px");
  return Object.assign({ name: num("c_name"), side: num("c_side"), off: num("c_off"),
    qty: num("c_qty"), trig: num("c_trig"), tif: num("c_tif"),
    trig_px: trigp > 0 ? Math.round(trigp * 1e4) : 0,
    px: px > 0 ? Math.round(px * 1e4) : 0 }, orderBody());
}
async function sendCond(ev) {
  ev.preventDefault();
  const body = condBody();
  if (!(body.name > 0)) { toast(t("noInstrument"), false); return false; }
  if (!(body.qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  if (!(body.trig_px > 0)) { toast(t("trigPxRequired"), false); return false; }
  if (body.px > 0) {
    const beyond = await refuseBeyondLimit(body.name, body.side, body.px / 1e4, 0);
    if (beyond) { toast(beyond, false); return false; }
  }
  const res = await call("/api/cond", body, t("condOrder"));
  if (res.ok) loadAuto();
  return false;
}
async function cancelCond(id) {
  await call("/api/cond", { action: "cancel", id }, t("condOrder"));
  loadAuto();
}

function chaseBody() {
  const step = num("h_step");
  return Object.assign({ name: num("h_name"), side: num("h_side"), off: num("h_off"),
    qty: num("h_qty"), tif: num("h_tif"), take: $("h_take").checked ? 1 : 0,
    interval_ms: num("h_interval"), step_px: step > 0 ? Math.round(step * 1e4) : 0 }, orderBody());
}
async function sendChase(ev) {
  ev.preventDefault();
  const body = chaseBody();
  if (!(body.name > 0)) { toast(t("noInstrument"), false); return false; }
  if (!(body.qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  const res = await call("/api/chase", body, t("chaseOrder"));
  if (res.ok) loadAuto();
  return false;
}
async function stopChase(id) {
  await call("/api/chase", { action: "stop", id }, t("chaseOrder"));
  loadAuto();
}

function autoRows(rows, kind) {
  const side = (v) => v === 2 ? t("sell") : t("buy");
  return rows.map((x) => {
    const live = x.state === "armed" || x.state === "working";
    let btn = "";
    if (kind === "cond" && x.state === "armed")
      btn = '<button class="sm" onclick="cancelCond(' + x.id + ')">' + t("algoCancel") + '</button>';
    if (kind === "chase" && live)
      btn = '<button class="sm" onclick="stopChase(' + x.id + ')">' + t("chaseStop") + '</button>';
    const mid = kind === "cond"
      ? '<td>' + x.qty + '</td><td>' + fmtPx(x.trig_px) + '</td>'
      : '<td>' + x.qty + '</td><td>' + x.filled + '</td><td>' + fmtPx(x.px) + '</td>';
    return '<tr><td>' + x.id + '</td><td>' + (x.code || x.name) + '</td><td>' + side(x.side) + '</td>' +
      mid + '<td>' + autoState(x.state) + '</td><td>' + btn + '</td></tr>';
  }).join("");
}
async function loadAuto() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/cond");
    if (!r.ok) return;
    const j = await r.json();
    const cb = $("c_body");
    const hb = $("h_body");
    if (cb) cb.innerHTML = autoRows(j.cond || [], "cond");
    if (hb) hb.innerHTML = autoRows(j.chase || [], "chase");
  } catch (e) { /* keep polling */ }
}

async function previewJson(path, body) {
  const r = await api(path, { method: "POST", body: JSON.stringify(body) });
  let j = {};
  try { j = await r.json(); } catch (e) { j = {}; }
  if (!r.ok || j.code !== 0) { toast(j.msg || ("HTTP " + r.status), false); return null; }
  return j;
}

function addNetRow(acct, counter, name, side, qty) {
  const tr = document.createElement("tr");
  tr.innerHTML =
    '<td><input class="nacct" type="number" min="0" value="' + (acct || 0) + '"></td>' +
    '<td><input class="ncounter" type="number" min="0" value="' + (counter || 0) + '"></td>' +
    '<td><input class="nname" type="number" min="1" value="' + (name || 1) + '"></td>' +
    '<td><select class="nside"><option value="1">' + t("buy") + '</option><option value="2">' + t("sell") +
    '</option></select></td>' +
    '<td><input class="nqty" type="number" min="1" value="' + (qty || 1) + '"></td>';
  tr.querySelector(".nside").value = String(side || 1);
  $("net_body").appendChild(tr);
}
function netBody(apply) {
  const rows = [];
  document.querySelectorAll("#net_body tr").forEach((tr) => {
    rows.push({ acct: Number(tr.querySelector(".nacct").value || 0),
      counter: Number(tr.querySelector(".ncounter").value || 0),
      name: Number(tr.querySelector(".nname").value || 0),
      side: Number(tr.querySelector(".nside").value || 1),
      qty: Number(tr.querySelector(".nqty").value || 0) });
  });
  return Object.assign({ scope: num("n_scope"), lot: num("n_lot") || 1, rows, apply: apply ? 1 : 0 },
    orderBody());
}
function netText(j) {
  return t("netGross") + " " + j.gross + " · " + t("netNet") + " " + j.net + " · " + t("netSaved") + " " +
    j.saved + " · " + t("netResidual") + " " + j.residual + " · " + t("sent") + " " + j.sent;
}
async function previewNet() {
  const j = await previewJson("/api/netting", netBody(0));
  if (j) $("net_out").textContent = j.legs.length ? netText(j) : t("netEmpty");
  return false;
}
function applyNet(ev) {
  ev.preventDefault();
  call("/api/netting", netBody(1), t("netTitle"));
  return false;
}

function unlockBody(apply) {
  return Object.assign({ name: num("ul_name"), long_qty: num("u_long"), short_qty: num("u_short"),
    lot: num("u_lot") || 1, clip: num("u_clip"),
    px: num("u_px") > 0 ? Math.round(num("u_px") * 1e6) : 0, apply: apply ? 1 : 0 }, orderBody());
}
function unlockText(j) {
  const legs = (j.legs || []).map((l) => (l.side === 1 ? t("buy") : t("sell")) + " " + l.qty).join(" / ");
  return t("unlockGoal") + " " + j.goal + (legs ? " · " + legs : "") + " · " + t("sent") + " " + j.sent;
}
async function previewUnlock() {
  const j = await previewJson("/api/unlock", unlockBody(0));
  if (j) $("unlock_out").textContent = unlockText(j);
  return false;
}
function applyUnlock(ev) {
  ev.preventDefault();
  call("/api/unlock", unlockBody(1), t("unlockTitle"));
  return false;
}

function pairBody(apply) {
  const px = (id) => (num(id) > 0 ? Math.round(num(id) * 1e6) : 0);
  return Object.assign({ a_name: num("p_an"), a_side: num("p_as"), a_qty: num("p_aq"), a_px: px("p_ap"),
    b_name: num("p_bn"), b_side: num("p_bs"), b_qty: num("p_bq"), b_px: px("p_bp"),
    fx_ppm: num("p_fx"), apply: apply ? 1 : 0 }, orderBody());
}
function pairText(j) {
  return t("pairSpread") + " " + j.spread_ppm + " · " + t("sent") + " " + j.sent;
}
async function previewPair() {
  const j = await previewJson("/api/pair/order", pairBody(0));
  if (j) $("pair_out").textContent = pairText(j);
  return false;
}
function applyPair(ev) {
  ev.preventDefault();
  call("/api/pair/order", pairBody(1), t("pairOrderTitle"));
  return false;
}

function normSide(v) {
  const s = String(v).trim().toLowerCase();
  if (s === "1" || s === "b" || s === "buy" || s === "买") return 1;
  if (s === "2" || s === "s" || s === "sell" || s === "卖") return 2;
  return 0;
}

let basketPairLast = null;

function renderFileOrderStatus(j) {
  const el = $("fo_status");
  if (!el) return;
  if (!j) { el.textContent = "-"; return; }
  const on = Number(j.enabled) ? t("fileOrderOn") : t("fileOrderOff");
  const send = Number(j.auto_send) ? "" : (" · " + t("fileOrderDry"));
  const last = j.last_file
    ? (" · " + t("fileOrderLast") + " " + j.last_file + " rows=" + (j.last_rows || 0) +
       " sent=" + (j.last_sent || 0) + (j.last_err ? (" " + j.last_err) : ""))
    : "";
  el.textContent = on + send + " · " + (j.watch_dir || "-") + last;
}

async function loadFileOrder() {
  try {
    const r = await api("/api/file-order");
    const j = await r.json().catch(() => ({}));
    if (r.ok && (j.code === 0 || j.enabled !== undefined)) renderFileOrderStatus(j);
    else renderFileOrderStatus(null);
  } catch (e) {
    renderFileOrderStatus(null);
  }
}

async function reloadFileOrder() {
  await call("/api/file-order", { action: "reload" }, t("fileOrderReload"));
  loadFileOrder();
}

function parseBasketPairText(text) {
  const rows = [];
  const errors = [];
  const raw = String(text || "").trim();
  if (!raw) return { rows, errors };
  if (raw[0] === "[" || raw[0] === "{") {
    let arr;
    try { arr = JSON.parse(raw); } catch (e) { errors.push("JSON"); return { rows, errors }; }
    if (!Array.isArray(arr)) arr = [arr];
    arr.forEach((o, i) => {
      const name = Number(o.name || 0);
      const side = normSide(o.side);
      const qty = Number(o.qty || 0);
      const acct = Number(o.acct || 0);
      const counter = Number(o.counter || 0);
      if (!name || !side || !(qty > 0)) { errors.push("#" + (i + 1)); return; }
      rows.push({ acct, counter, name, side, qty });
    });
    return { rows, errors };
  }
  raw.split(/\r?\n/).forEach((line, i) => {
    const s = line.trim();
    if (!s || s.startsWith("#")) return;
    if (/^(acct|name|symbol)\b/i.test(s)) return;
    const parts = s.split(/[,\t]+|\s+/).filter(Boolean);
    // acct,counter,name,side,qty  OR  name,side,qty
    let acct = 0, counter = 0, name = 0, side = 0, qty = 0;
    if (parts.length >= 5) {
      acct = Number(parts[0]); counter = Number(parts[1]); name = Number(parts[2]);
      side = normSide(parts[3]); qty = Number(parts[4]);
    } else if (parts.length >= 3) {
      name = Number(parts[0]); side = normSide(parts[1]); qty = Number(parts[2]);
    } else {
      errors.push("#" + (i + 1)); return;
    }
    if (!name || !side || !(qty > 0)) { errors.push("#" + (i + 1)); return; }
    rows.push({ acct, counter, name, side, qty });
  });
  return { rows, errors };
}

async function loadBasketPairFile(ev, which) {
  const f = ev.target.files && ev.target.files[0];
  if (!f) return;
  try {
    $("bp_text_" + which).value = await f.text();
  } catch (e) {
    toast(t("requestFailed"), false);
  }
}

function basketRemainCsv(rows) {
  const lines = ["#acct,counter,name,side,qty"];
  (rows || []).forEach((r) => {
    lines.push([r.acct || 0, r.counter || 0, r.name, r.side === 1 ? "buy" : "sell", r.qty].join(","));
  });
  return lines.join("\n") + "\n";
}

function exportBasketRemain(which) {
  if (!basketPairLast) { toast(t("basketPairEmpty"), false); return; }
  const rows = which === "a" ? basketPairLast.remain_a : basketPairLast.remain_b;
  const blob = new Blob([basketRemainCsv(rows)], { type: "text/csv;charset=utf-8" });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = "basket_" + which + "_remain.csv";
  a.click();
  URL.revokeObjectURL(a.href);
}

async function previewBasketPair() {
  const a = parseBasketPairText($("bp_text_a").value);
  const b = parseBasketPairText($("bp_text_b").value);
  if (a.errors.length || b.errors.length) {
    $("bp_out").textContent = t("basketPairBad") + " A=" + a.errors.length + " B=" + b.errors.length;
    return false;
  }
  if (!a.rows.length && !b.rows.length) {
    $("bp_out").textContent = t("basketPairEmpty");
    return false;
  }
  const j = await previewJson("/api/basket-netting",
    Object.assign({ rows_a: a.rows, rows_b: b.rows }, orderBody()));
  if (!j) return false;
  basketPairLast = j;
  const hits = (j.match_rows || []).length;
  $("bp_out").textContent = hits
    ? (t("basketPairMatched") + " " + j.matched_qty + " · " + t("basketPairRemain") +
       " A=" + (j.remain_a || []).length + " B=" + (j.remain_b || []).length)
    : t("basketPairEmpty");
  return false;
}

function parseOrderInput() {
  const text = $("f_text").value.trim();
  const rows = [];
  const errors = [];
  if (!text) return { rows, errors };
  if (text[0] === "[" || text[0] === "{") {
    let arr;
    try { arr = JSON.parse(text); } catch (e) { errors.push("JSON " + e.message); return { rows, errors }; }
    if (!Array.isArray(arr)) arr = [arr];
    arr.forEach((o, i) => {
      const name = Number(o.name || 0);
      const side = normSide(o.side);
      const qty = Number(o.qty || 0);
      const px = o.px_1e6 !== undefined ? Number(o.px_1e6) : Math.round(Number(o.px || 0) * 1e6);
      if (!name || !side || !(qty > 0) || !(px >= 0)) { errors.push("#" + (i + 1)); return; }
      rows.push({ name, side, qty, px });
    });
    return { rows, errors };
  }
  text.split(/\r?\n/).forEach((line, i) => {
    const s = line.trim();
    if (!s || s.startsWith("#") || /^(name|symbol)\b/i.test(s) || /^合约/.test(s)) return;
    const parts = s.split(/[,\t]+|\s+/).filter(Boolean);
    if (parts.length < 3) { errors.push("#" + (i + 1)); return; }
    const name = Number(parts[0]);
    const side = normSide(parts[1]);
    const qty = Number(parts[2]);
    const px = parts[3] ? Math.round(Number(parts[3]) * 1e6) : 0;
    if (!name || !side || !(qty > 0) || !(px >= 0)) { errors.push("#" + (i + 1)); return; }
    rows.push({ name, side, qty, px });
  });
  return { rows, errors };
}
async function loadOrderFile(ev) {
  const f = ev.target.files && ev.target.files[0];
  if (!f) return;
  try {
    $("f_text").value = await f.text();
    previewImport();
  } catch (e) {
    toast(t("requestFailed"), false);
  }
}
function previewImport(ev) {
  if (ev) ev.preventDefault();
  const p = parseOrderInput();
  $("f_out").textContent = t("importRows") + " " + p.rows.length + " · " + t("importErrors") + " " +
    p.errors.length + (p.errors.length ? " · " + p.errors.slice(0, 6).join(", ") : "");
  return false;
}
async function applyImport(ev) {
  ev.preventDefault();
  const p = parseOrderInput();
  if (!p.rows.length) { toast(t("importNone"), false); return false; }
  let ok = 0;
  let bad = p.errors.length;
  for (const r of p.rows) {
    try {
      if (Number(r.px) > 0) {
        const beyond = await refuseBeyondLimit(r.name, r.side, Number(r.px) / 1e6, 0);
        if (beyond) { ++bad; continue; }
      }
      const resp = await api("/api/order", { method: "POST",
        body: JSON.stringify(Object.assign({ name: r.name, side: r.side, qty: r.qty, px: r.px }, orderBody())) });
      const j = await resp.json().catch(() => ({}));
      if (resp.ok && j.code === 0) ++ok; else ++bad;
    } catch (e) {
      ++bad;
    }
  }
  $("f_out").textContent = t("importRows") + " " + p.rows.length + " · " + t("sent") + " " + ok +
    " · " + t("importErrors") + " " + bad;
  toast(t("importDone") + " " + ok + "/" + p.rows.length, ok > 0);
  return false;
}
const num = (id) => Number($(id).value || 0);

for (let i = 0; i < 3; ++i) appendBasketLeg(i === 0 ? 1 : 0, 0);
updateBasketLegHint();
addNetRow(0, 0, 1, 1, 1);
addNetRow(0, 0, 1, 2, 1);
addNetRow(0, 0, 1, 1, 1);

window.addEventListener("resize", () => {
  if (tab === "backtest" && me) renderBacktest();
});

$("l_mode").value = localStorage.getItem("pitlane_mode") === "live" ? "live" : "test";
if ($("d_find")) $("d_find").addEventListener("input", fillDirectName);
if ($("d_find")) $("d_find").addEventListener("keydown", (e) => {
  if (e.key === "Enter") {
    e.preventDefault();
    const first = $("d_hits") && $("d_hits").querySelector("button");
    if (first) first.click();
    else if ($("d_name") && $("d_name").value) selectTradeInstrument($("d_name").value);
  } else if (e.key === "Escape") hideSymbolHits("d_hits");
});
if ($("pr_find")) $("pr_find").addEventListener("input", fillProductFind);
if ($("pr_find")) $("pr_find").addEventListener("keydown", (e) => {
  if (e.key === "Enter") {
    e.preventDefault();
    const first = $("pr_hits") && $("pr_hits").querySelector("button");
    if (first) first.click();
    else if ($("pr_name") && $("pr_name").value) selectProductInstrument($("pr_name").value);
  } else if (e.key === "Escape") hideSymbolHits("pr_hits");
});
if ($("cr_find")) $("cr_find").addEventListener("input", fillCreditFind);
if ($("cr_find")) $("cr_find").addEventListener("keydown", (e) => {
  if (e.key === "Enter") {
    e.preventDefault();
    const first = $("cr_hits") && $("cr_hits").querySelector("button");
    if (first) first.click();
    else if ($("cr_name") && $("cr_name").value) selectCreditInstrument($("cr_name").value);
  } else if (e.key === "Escape") hideSymbolHits("cr_hits");
});
if ($("d_name")) $("d_name").addEventListener("change", () => {
  const picked = String($("d_name").value || "");
  if (picked.indexOf("sub:") === 0) {
    subscribeInstrument(picked.slice(4), "trade");
    return;
  }
  selectTradeInstrument(picked);
});
if ($("pr_name")) $("pr_name").addEventListener("change", () => {
  const picked = String($("pr_name").value || "");
  if (picked.indexOf("sub:") === 0) {
    subscribeInstrument(picked.slice(4), "product");
    return;
  }
  selectProductInstrument(picked);
});
if ($("cr_name")) $("cr_name").addEventListener("change", () => {
  const picked = String($("cr_name").value || "");
  if (picked.indexOf("sub:") === 0) {
    subscribeInstrument(picked.slice(4), "credit");
    return;
  }
  selectCreditInstrument(picked);
});
if ($("d_side")) $("d_side").addEventListener("change", estTicket);
installKeys();
applyLang();
syncBtMode();
updateClock();
// The session cookie is HttpOnly, so probe the API instead of reading a token.
fetch("/api/status", { cache: "no-store" })
  .then((r) => (r.status === 200 ? boot() : showLogin()))
  .catch(() => showLogin());
setInterval(tick, 1000);


// The console is now an ES module, so its top-level declarations are no
// longer implicit globals. Inline `onclick`/`onchange` attributes and the
// handlers generated into innerHTML still resolve names in the global scope,
// so publish the same function surface a classic script used to expose.
// ---- data quality, minute bars, and file checks -------------------------------

async function dqGetJSON(path) {
  const r = await api(path, { cache: "no-store" });
  let j = {};
  try { j = await r.json(); } catch (e) { j = {}; }
  return { ok: r.ok && j.code === 0, j, status: r.status };
}

const DQ_FILL = ["real", "head", "tail", "susp", "interior"];
const DQ_FILL_KEY = ["dqFillReal", "dqFillHead", "dqFillTail", "dqFillSusp", "dqFillInterior"];

async function dqCatalog() {
  const dir = $("dq_cat_dir");
  if (!dir) return;
  const q = new URLSearchParams({
    dir: (dir.value || "").trim() || "run/data",
    max_age_sec: ($("dq_cat_age") && $("dq_cat_age").value) || "86400"
  });
  const { ok, j, status } = await dqGetJSON("/api/data/catalog?" + q.toString());
  if (!ok) {
    $("dq_cat_meta").textContent = j.msg || ("HTTP " + status);
    $("dq_cat_kpis").innerHTML = "";
    $("dq_cat_rows").innerHTML = "";
    return;
  }
  const items = j.items || [];
  const fresh = items.filter((x) => Number(x.fresh)).length;
  const bad = items.filter((x) => !Number(x.schema_ok)).length;
  $("dq_cat_meta").textContent = j.dir + " · " + items.length + " files";
  $("dq_cat_kpis").innerHTML =
    kpi(t("dqPathCol"), fmt(items.length)) + kpi(t("dqFreshOk"), fmt(fresh)) +
    kpi(t("dqFreshStale"), fmt(items.length - fresh)) + kpi(t("dqSchemaBad"), fmt(bad));
  $("dq_cat_rows").innerHTML = items.length ? items.map((x) =>
    '<tr><td>' + esc(x.path) + '</td><td>' + esc(x.kind) + '</td><td>' + fmt(x.rows) + '</td><td>' +
    fmt(x.bytes) + '</td><td>' + fmt(x.age_sec) + '</td><td>' +
    esc(t(Number(x.fresh) ? "dqFreshOk" : "dqFreshStale")) + '</td><td>' +
    esc(t(Number(x.schema_ok) ? "dqSchemaOk" : "dqSchemaBad")) + '</td><td>' +
    esc(x.columns || x.note || "") + '</td></tr>').join("")
    : '<tr><td colspan="8" class="empty">' + t("dqCatalogEmpty") + '</td></tr>';
}

async function dqQuality() {
  const p = $("dq_q_path").value.trim();
  if (!p) { toast(t("dqPath"), false); return; }
  const q = new URLSearchParams({
    path: p,
    jump_ppm: $("dq_q_jump").value || "0",
    spread_ppm: $("dq_q_spread").value || "0",
    zero_vol: $("dq_q_zero").value || "0",
    kind: $("dq_q_kind").value || "quote"
  });
  const sess = ($("dq_q_session") && $("dq_q_session").value) || ($("dq_m_session") && $("dq_m_session").value);
  if (sess) q.set("session", sess);
  const { ok, j, status } = await dqGetJSON("/api/data/quality?" + q.toString());
  if (!ok) { toast(t("dqCheck") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_q_meta").textContent = j.path + " · " + j.rows + " rows";
  $("dq_q_kpis").innerHTML =
    kpi(t("dqRows"), fmt(j.rows)) + kpi("kept", fmt(j.kept)) + kpi("dropped", fmt(j.dropped)) +
    kpi("gaps", fmt(j.gaps)) + kpi("volume", fmt(j.volume)) +
    kpi("ts", hhmmss(j.first_ts) + " → " + hhmmss(j.last_ts));
  const reasons = (j.reasons || []).filter((x) => x.count > 0)
    .map((x) => esc(x.name) + ": " + fmt(x.count)).join(" · ") || "-";
  const rejRows = (j.rejected || []).map((r) =>
    "<tr><td>" + r.index + "</td><td>" + hhmmss(r.ts_us) + "</td><td>" + px6(r.bid) + "</td><td>" +
    px6(r.ask) + "</td><td>" + px6(r.last) + "</td><td>" + fmt(r.bid_qty) + "/" + fmt(r.ask_qty) +
    "</td><td>" + fmt(r.volume) + "</td><td>" + esc((r.why || []).join(",")) + "</td></tr>").join("");
  $("dq_q_detail").innerHTML =
    '<div class="hint" style="margin:8px 0">' + reasons + "</div>" +
    '<table><thead><tr><th>#</th><th>ts</th><th>bid</th><th>ask</th><th>last</th><th>qty</th><th>vol</th>' +
    "<th>" + esc(t("dqWhy")) + "</th></tr></thead><tbody>" + rejRows + "</tbody></table>";
  toast(t("dqCheck") + ": ok", true);
}

async function dqClean() {
  const p = $("dq_q_path").value.trim();
  if (!p) { toast(t("dqPath"), false); return; }
  const res = await call("/api/data/clean", {
    path: p,
    jump_ppm: Number($("dq_q_jump").value || 0),
    spread_ppm: Number($("dq_q_spread").value || 0),
    zero_vol: Number($("dq_q_zero").value || 0),
    kind: $("dq_q_kind").value || "quote",
    session: ($("dq_q_session") && $("dq_q_session").value) || ""
  }, t("dqClean"));
  if (!res.ok) return;
  const j = res.j;
  $("dq_q_meta").textContent = j.out + " · kept " + j.kept + "/" + j.rows;
  $("dq_q_kpis").innerHTML =
    kpi(t("dqRows"), fmt(j.rows)) + kpi("kept", fmt(j.kept)) + kpi("dropped", fmt(j.dropped)) +
    kpi("gaps", fmt(j.gaps)) + kpi("path", esc(j.out));
  $("dq_q_detail").innerHTML = '<div class="hint">' +
    (j.reasons || []).filter((x) => x.count > 0).map((x) => esc(x.name) + ": " + fmt(x.count)).join(" · ") +
    "</div>";
}

async function dqMinbar() {
  const p = $("dq_m_path").value.trim();
  if (!p) { toast(t("dqTickPath"), false); return; }
  const q = new URLSearchParams({
    path: p,
    prev_close: $("dq_m_prev").value || "0",
    up_limit: $("dq_m_up").value || "0",
    down_limit: $("dq_m_down").value || "0",
    start_min: $("dq_m_start").value || "0",
    end_min: $("dq_m_end").value || "0",
    session: $("dq_m_session").value || "",
    limit: "120"
  });
  const { ok, j, status } = await dqGetJSON("/api/data/minbar?" + q.toString());
  if (!ok) { toast(t("dqBuild") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_m_meta").textContent = j.path + " · ticks " + j.ticks + " · bars " + j.bars +
    " · head+" + j.head_added + " tail+" + j.tail_added;
  $("dq_m_kpis").innerHTML =
    kpi("ticks", fmt(j.ticks)) + kpi("bars", fmt(j.bars)) +
    kpi("head+", fmt(j.head_added)) + kpi("tail+", fmt(j.tail_added)) +
    kpi("windows", (j.windows || []).join("/") + "m");
  $("dq_m_rows").innerHTML = (j.bar || []).map((b) => {
    const d = new Date(b.minute * 60000);
    const hh = String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0");
    const cls = b.suspended ? ' style="color:#b33"' : "";
    return "<tr" + cls + "><td>" + hh + "</td><td>" + px6(b.open) + "</td><td>" + px6(b.high) + "</td><td>" +
      px6(b.low) + "</td><td>" + px6(b.close) + "</td><td>" + fmt(b.volume) + "</td><td>" +
      px6(b.vwap) + "</td><td>" + px6((b.roll_vwap || [])[0]) + "</td><td>" +
      px6((b.roll_vwap || [])[2]) + "</td><td>" + esc(DQ_FILL_KEY[b.filled] ? t(DQ_FILL_KEY[b.filled]) : String(b.filled)) +
      "</td><td>" + (b.buy_ok ? "B" : "-") + "/" + (b.sell_ok ? "S" : "-") + "</td></tr>";
  }).join("");
  toast(t("dqBuild") + ": ok", true);
}

async function dqComplete() {
  const p = $("dq_m_path").value.trim();
  if (!p) { toast(t("dqTickPath"), false); return; }
  const q = new URLSearchParams({
    path: p,
    start_min: $("dq_m_start").value || "0",
    end_min: $("dq_m_end").value || "0",
    session: $("dq_m_session").value || ""
  });
  const { ok, j, status } = await dqGetJSON("/api/data/complete?" + q.toString());
  if (!ok) { toast(t("dqComplete") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_m_meta").textContent = j.path + " · bars " + j.bars + " · expect " + j.expect + " · missing " + j.missing;
  $("dq_m_kpis").innerHTML =
    kpi("ticks", fmt(j.ticks)) + kpi("bars", fmt(j.bars)) +
    kpi("expect", fmt(j.expect)) + kpi("missing", fmt(j.missing));
  $("dq_m_rows").innerHTML = (j.miss || []).map((m) => {
    const d = new Date(m * 60000);
    const hh = String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0");
    return "<tr><td>" + hh + "</td><td colspan=\"10\">missing</td></tr>";
  }).join("");
  toast(t("dqComplete") + ": ok", true);
}

async function dqScore() {
  const p = $("dq_s_path").value.trim();
  const r = $("dq_s_ref").value.trim();
  if (!p || !r) { toast(t("dqSrcPath"), false); return; }
  const q = new URLSearchParams({
    path: p,
    ref: r,
    thresh_ppm: $("dq_s_th").value || "10000"
  });
  const { ok, j, status } = await dqGetJSON("/api/data/score?" + q.toString());
  if (!ok) { toast(t("dqScoreRun") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_s_meta").textContent = j.path + " vs " + j.ref;
  $("dq_s_kpis").innerHTML =
    kpi(t("dqRows"), fmt(j.rows)) + kpi("finite", fmt(j.finite)) + kpi("low", fmt(j.low)) +
    kpi("mean ppm", fmt(j.mean_ppm)) + kpi("low quality", j.low_quality ? "yes" : "no");
  $("dq_s_detail").innerHTML =
    '<table><thead><tr><th>name</th><th>err ppm</th><th>missing</th><th>low</th></tr></thead><tbody>' +
    (j.score || []).map((x) =>
      "<tr><td>" + x.name + "</td><td>" + fmt(x.err_ppm) + "</td><td>" + (x.missing_ref ? "1" : "0") +
      "</td><td>" + (x.low ? "1" : "0") + "</td></tr>").join("") +
    "</tbody></table>";
  toast(t("dqScoreRun") + ": ok", true);
}

async function dqFuse() {
  const paths = $("dq_s_paths").value.trim();
  if (!paths) { toast(t("dqFusePaths"), false); return; }
  const kind = $("dq_s_kind").value || "quote";
  const q = new URLSearchParams({ paths: paths, kind: kind });
  if (kind !== "order") {
    const r = $("dq_s_ref").value.trim();
    if (!r) { toast(t("dqRefPath"), false); return; }
    q.set("ref", r);
  }
  const { ok, j, status } = await dqGetJSON("/api/data/fuse?" + q.toString());
  if (!ok) { toast(t("dqFuseRun") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_s_meta").textContent = (j.kind || "quote") + " · sources " + j.sources + " · rows " + j.rows;
  $("dq_s_kpis").innerHTML = kpi("sources", fmt(j.sources)) + kpi(t("dqRows"), fmt(j.rows));
  $("dq_s_detail").innerHTML =
    '<table><thead><tr><th>name</th><th>source</th><th>err ppm</th></tr></thead><tbody>' +
    (j.pick || []).map((x) =>
      "<tr><td>" + x.name + "</td><td>" + x.source + "</td><td>" + fmt(x.err_ppm) + "</td></tr>").join("") +
    "</tbody></table>";
  toast(t("dqFuseRun") + ": ok", true);
}

async function dqChecks() {
  const p = $("dq_c_path").value.trim();
  const q = new URLSearchParams();
  if (p) q.set("path", p);
  const { ok, j, status } = await dqGetJSON("/api/data/checks" + (q.toString() ? "?" + q.toString() : ""));
  if (!ok) { toast(t("dqRunChecks") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("dq_c_meta").textContent = j.path + (j.loaded ? " · " + (j.rows || []).length + " checks" : " · not found");
  $("dq_c_rows").innerHTML = (j.rows || []).map((r) =>
    "<tr><td>" + r.id + "</td><td>" + esc(r.name) + "</td><td>" + esc(r.path) + "</td><td>" +
    (r.enabled ? (r.ok ? '<span class="pill on">ok</span>' : '<span class="pill off">fail</span>') : "off") +
    "</td><td>" + (r.enabled ? (Number(r.age_us) / 1e6).toFixed(0) + "s" : "-") +
    "</td><td>" + (r.enabled ? fmt(r.rows) : "-") + "</td><td>" +
    esc((r.why || []).join(",") || "-") + "</td></tr>").join("");
  toast(t("dqRunChecks") + ": ok", true);
}

// ---- clearing tasks, final table, detail statements ----------------------------

const CT_STEP = { 0: "-", 1: "·", 2: "…", 3: "ok", 4: "fail", 5: "skip", 6: "block" };

function ctStepsText(s) {
  return (s.step_states || []).filter((x) => x.requested)
    .map((x) => x.name + ":" + (CT_STEP[x.state] || x.state)).join(" ");
}

function ctActionCell(s) {
  let h = "";
  if (s.state === "pending")
    h += '<button class="sm" onclick="ctRun(' + s.id + ')">' + esc(t("ctRun")) + "</button> ";
  if (s.state === "pending" || s.state === "running")
    h += '<button class="sm" onclick="ctCancel(' + s.id + ')">' + esc(t("ctCancel")) + "</button>";
  return h || "-";
}

async function ctLoad() {
  const { ok, j } = await dqGetJSON("/api/clearing/task");
  if (!ok) return;
  $("ct_meta").textContent = (j.tasks || []).length + " tasks";
  $("ct_rows").innerHTML = (j.tasks || []).slice().reverse().map((s) =>
    "<tr><td>" + s.id + "</td><td>" + esc(s.state) + "</td><td>" + esc(s.mode) + "</td><td>" +
    esc(ctStepsText(s)) + "</td><td>" + fmt(s.rows) + "</td><td>" + fmt(s.breaks) +
    "</td><td>" + esc(s.note || "-") + "</td><td>" + ctActionCell(s) + "</td></tr>").join("");
}

async function ctStart(ev) {
  if (ev && ev.preventDefault) ev.preventDefault();
  const body = {
    action: "start",
    mode: $("ct_mode").value,
    step_list: $("ct_steps").value.trim(),
    symbols: $("ct_symbols").value.trim(),
    statement: $("ct_statement").value.trim(),
    run: 1
  };
  const f = Number($("ct_from").value || 0);
  const to = Number($("ct_to").value || 0);
  if (f > 0) body.date_from = f;
  if (to > 0) body.date_to = to;
  const res = await call("/api/clearing/task", body, t("ctStart"));
  if (res.ok) ctLoad();
  return false;
}

async function ctRun(id) {
  const body = { action: "run", id: id };
  const sp = $("ct_statement").value.trim();
  if (sp) body.statement = sp;
  const res = await call("/api/clearing/task", body, t("ctRun"));
  if (res.ok) ctLoad();
}

async function ctCancel(id) {
  const res = await call("/api/clearing/task", { action: "cancel", id: id }, t("ctCancel"));
  if (res.ok) ctLoad();
}

async function ftLoad(exportCsv) {
  const q = new URLSearchParams({
    warning: $("ft_warning").value || "0",
    stop: $("ft_stop").value || "0",
    initial: $("ft_initial").value || "1000000"
  });
  if (exportCsv) q.set("export", "1");
  const { ok, j, status } = await dqGetJSON("/api/clearing/report?" + q.toString());
  if (!ok) { toast(t("ftLoad") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  $("ft_meta").textContent = "acct " + j.acct + " " + (j.id || "") + (j.path ? " · " + j.path : "");
  $("ft_kpis").innerHTML =
    kpi(t("ftUnitNav"), r6(j.last_unit_nav_ppm)) + kpi(t("ftCumNav"), r6(j.last_cum_nav_ppm)) +
    kpi(t("ftCumPnl"), yuan(j.last_cum_pnl)) + kpi(t("ftDd"), pctPpm(j.last_drawdown_ppm)) +
    kpi(t("ftMaxDd"), pctPpm(j.last_max_drawdown_ppm)) +
    kpi(t("ftWarnGap"), pctPpm(j.last_warning_gap_ppm)) + kpi(t("ftStopGap"), pctPpm(j.last_stop_gap_ppm)) +
    kpi(t("fees"), yuan(j.total_fees));
  $("ft_rows").innerHTML = (j.rows || []).map((r) =>
    "<tr><td>" + r.date + "</td><td>" + r6(r.unit_nav_ppm) + "</td><td>" + r6(r.cum_nav_ppm) +
    "</td><td>" + pctPpm(r.nav_change_ppm) + "</td><td>" + pctPpm(r.ytd_ppm) + "</td><td>" +
    yuan(r.pnl_settle) + "</td><td>" + yuan(r.pnl_close) + "</td><td>" + yuan(r.cum_pnl) +
    "</td><td>" + fmt(r.scale) + "</td><td>" + pctPpm(r.drawdown_ppm) + "</td><td>" +
    pctPpm(r.max_drawdown_ppm) + "</td><td>" + pctPpm(r.warning_gap_ppm) + "</td><td>" +
    pctPpm(r.stop_gap_ppm) + "</td><td>" + yuan(r.fees) + "</td><td>" + fmt(r.turnover) +
    "</td></tr>").join("");
  toast(t("ftLoad") + ": ok", true);
}

async function sdRun(ev) {
  if (ev && ev.preventDefault) ev.preventDefault();
  const body = {
    path: $("sd_path").value.trim(),
    custody: $("sd_custody").value.trim(),
    qty_tol: Number($("sd_qtol").value || 0),
    fee_tol: Number($("sd_ftol").value || 0),
    amount_tol: Number($("sd_atol").value || 0),
    csv: 1
  };
  if (!body.path) { toast(t("sdPath"), false); return false; }
  const res = await call("/api/clearing/statement", body, t("sdRun"));
  if (!res.ok) return false;
  const j = res.j;
  const sm = j.summary || {};
  const rc = j.recon || {};
  const co = j.custody || {};
  $("sd_meta").textContent = j.path + " · " + sm.rows + " rows · " + sm.symbols + " symbols";
  $("sd_kpis").innerHTML =
    kpi(t("qty"), fmt(sm.net_qty)) + kpi(t("turnover"), (Number(sm.amount || 0) / 100).toFixed(2)) +
    kpi(t("fees"), (Number(sm.total_fee || 0) / 100).toFixed(2)) +
    kpi("recon", rc.have ? ("qty " + rc.qty_breaks + " fee " + rc.fee_breaks + " amt " + rc.amount_breaks) : "-") +
    kpi("custody", co.have ? (co.loaded ? (co.breaks ? "breaks " + co.breaks : "ok") : "load fail") : "-");
  const symRows = (j.symbols || []).map((a) =>
    "<tr><td>" + esc(a.symbol) + "</td><td>" + a.name + "</td><td>" + fmt(a.buy_qty) + "</td><td>" +
    fmt(a.sell_qty) + "</td><td>" + fmt(a.net_qty) + "</td><td>" + (Number(a.buy_amount) / 100).toFixed(2) +
    "</td><td>" + (Number(a.sell_amount) / 100).toFixed(2) + "</td><td>" +
    (Number(a.total_fee) / 100).toFixed(2) + "</td></tr>").join("");
  const recRows = ((rc.lines) || []).map((l) =>
    '<tr' + ((l.qty_bad || l.fee_bad || l.amount_bad) ? ' style="color:#b33"' : "") + "><td>" +
    esc(l.symbol) + "</td><td>" + l.name + "</td><td>" + fmt(l.clr_qty) + "</td><td>" +
    fmt(l.stmt_qty) + "</td><td>" + fmt(l.dqty) + "</td><td>" + (Number(l.clr_fee) / 100).toFixed(2) +
    "</td><td>" + (Number(l.stmt_fee) / 100).toFixed(2) + "</td><td>" + fmt(l.dfee) + "</td><td>" +
    (Number(l.clr_amount) / 100).toFixed(2) + "</td><td>" + (Number(l.stmt_amount) / 100).toFixed(2) +
    "</td><td>" + fmt(l.damount) + "</td><td>" + (l.qty_bad ? "Q" : "-") + (l.fee_bad ? "F" : "-") +
    (l.amount_bad ? "A" : "-") + "</td></tr>").join("");
  const custRows = ((co.lines) || []).map((l) =>
    '<tr' + (l.bad ? ' style="color:#b33"' : "") + "><td>" + esc(l.symbol) + "</td><td>" + l.name +
    "</td><td>" + fmt(l.clr_qty) + "</td><td>" + fmt(l.custody_qty) + "</td><td>" + fmt(l.dqty) +
    "</td><td>" + (l.bad ? "break" : "ok") + "</td></tr>").join("");
  let html = '<div class="sub">' + esc(t("sdPath")) + "</div><table><thead><tr><th>symbol</th><th>name</th>" +
    "<th>buy</th><th>sell</th><th>net</th><th>buy amt</th><th>sell amt</th><th>fee</th></tr></thead><tbody>" +
    symRows + "</tbody></table>";
  if (rc.have) html += '<div class="sub">recon' + (rc.path ? " · " + esc(rc.path) : "") +
    '</div><table><thead><tr><th>symbol</th><th>name</th><th>clr qty</th><th>stmt qty</th><th>dqty</th>' +
    "<th>clr fee</th><th>stmt fee</th><th>dfee</th><th>clr amt</th><th>stmt amt</th><th>damt</th><th>flags</th>" +
    "</tr></thead><tbody>" + recRows + "</tbody></table>";
  if (co.have && co.loaded) html += '<div class="sub">custody ' + esc(co.product || "") +
    " · A " + fmt(co.class_a_shares) + " / " + r6(co.class_a_nav_ppm) +
    " · B " + fmt(co.class_b_shares) + " / " + r6(co.class_b_nav_ppm) +
    '</div><table><thead><tr><th>symbol</th><th>name</th><th>clr qty</th><th>cust qty</th><th>dqty</th>' +
    "<th>ok</th></tr></thead><tbody>" + custRows + "</tbody></table>";
  $("sd_detail").innerHTML = html;
  return false;
}

async function etfRun(ev) {
  if (ev && ev.preventDefault) ev.preventDefault();
  const path = $("etf_path").value.trim();
  if (!path) { toast(t("etfPath"), false); return false; }
  const body = {
    path: path,
    side: $("etf_side").value || "purchase",
    units: Number($("etf_units").value || 0),
    apply: Number($("etf_apply").value || 0)
  };
  const acct = $("etf_acct").value.trim();
  if (acct) body.acct = acct;
  const res = await call("/api/clearing/etf", body, t("etfRun"));
  if (!res.ok) return false;
  const j = res.j;
  $("etf_meta").textContent = j.path + " · " + (j.side || "") + " · baskets " + j.baskets;
  $("etf_kpis").innerHTML =
    kpi("units", fmt(j.units)) + kpi("estimate", fmt(j.estimate_cash)) +
    kpi("cash sub", fmt(j.cash_sub)) + kpi("fee", fmt(j.transfer_fee)) +
    kpi("net cash", fmt(j.net_cash)) + kpi("applied", j.applied ? ("seq " + j.seq) : "-");
  $("etf_detail").innerHTML =
    '<table><thead><tr><th>name</th><th>side</th><th>qty</th><th>px</th><th>cash</th><th>fee</th>' +
    "<th>sub</th><th>t+2</th></tr></thead><tbody>" +
    (j.leg || []).map((l) =>
      "<tr><td>" + l.name + "</td><td>" + l.side + "</td><td>" + fmt(l.qty) + "</td><td>" +
      px6(l.px) + "</td><td>" + fmt(l.cash) + "</td><td>" + fmt(l.fee) + "</td><td>" +
      (l.cash_sub ? "1" : "0") + "</td><td>" + (l.t2_cover ? "1" : "0") + "</td></tr>").join("") +
    "</tbody></table>";
  return false;
}

async function feeSplitRun(ev) {
  if (ev && ev.preventDefault) ev.preventDefault();
  const path = $("fee_path").value.trim();
  if (!path) { toast(t("sdPath"), false); return false; }
  const res = await call("/api/clearing/fee-split", {
    path: path,
    total_fee: Number($("fee_total").value || 0)
  }, t("feeRun"));
  if (!res.ok) return false;
  const j = res.j;
  $("fee_meta").textContent = j.path + " · total " + j.total_fee;
  $("fee_kpis").innerHTML = kpi("total", fmt(j.total_fee)) + kpi(t("dqRows"), fmt(j.rows));
  $("fee_detail").innerHTML =
    '<table><thead><tr><th>symbol</th><th>name</th><th>amount</th><th>qty</th><th>fee</th></tr></thead><tbody>' +
    (j.split || []).map((r) =>
      "<tr><td>" + esc(r.symbol || "") + "</td><td>" + r.name + "</td><td>" + fmt(r.amount) +
      "</td><td>" + fmt(r.qty) + "</td><td>" + fmt(r.fee) + "</td></tr>").join("") +
    "</tbody></table>";
  return false;
}

// ---- strategy following ------------------------------------------------------

function flParams() {
  const q = new URLSearchParams();
  const p = $("fl_path").value.trim();
  const b = $("fl_back").value.trim();
  const l = $("fl_live").value.trim();
  const o = $("fl_out").value.trim();
  const bars = $("fl_bars") && $("fl_bars").value.trim();
  if (p) q.set("path", p);
  if (b) q.set("back_path", b);
  if (l) q.set("live_path", l);
  if (o) q.set("out", o);
  if ($("fl_mark")) q.set("mark_mode", $("fl_mark").value || "close");
  if ($("fl_nmin")) q.set("nmin", $("fl_nmin").value || "30");
  if (bars) q.set("bar_path", bars);
  if ($("fl_source")) q.set("source", $("fl_source").value || "conf");
  if ($("fl_scale")) q.set("scale", $("fl_scale").value || "fixed");
  return q;
}

function flRender(j) {
  const cfg = j.cfg || {};
  const rep = j.report || {};
  $("fl_meta").textContent = (j.path || "") + (j.loaded ? "" : " · not loaded") + (j.msg ? " · " + j.msg : "");
  $("fl_kpis").innerHTML =
    kpi("config", esc(j.name || "-")) +
    kpi("mode", fmt(cfg.mode)) + kpi("scale", fmt(cfg.scale_mode)) +
    kpi("mark", fmt(cfg.mark_mode)) + kpi("source", esc(cfg.source || "conf")) +
    kpi("active", fmt(cfg.active_scale)) + kpi("cost ppm", fmt(cfg.trade_cost_ppm)) +
    kpi("positions", fmt((j.positions || []).length)) + kpi("fills", fmt((j.fills || []).length)) +
    kpi("marks", fmt((j.marks || []).length));
  const trades = j.trades || [];
  $("fl_tmeta").textContent = trades.length + " rows";
  $("fl_trows").innerHTML = trades.map((r) =>
    "<tr><td>" + r.name + "</td><td>" + fmt(r.pre_qty) + "</td><td>" + fmt(r.qty) + "</td><td>" +
    px6(r.avg_buy) + "</td><td>" + px6(r.avg_sell) + "</td><td>" + fmt(r.holding) + "</td><td>" +
    fmt(r.buy) + "</td><td>" + fmt(r.sell) + "</td><td>" + fmt(r.cost) + "</td><td>" +
    fmt(r.floating) + "</td><td>" + fmt(r.local_pnl) + "</td><td>" + fmt(r.rate_ppm) +
    "</td></tr>").join("") || '<tr><td colspan="12">-</td></tr>';
  const markMap = {};
  (j.marks || []).forEach((m) => { markMap[String(m.name)] = m.px; });
  $("fl_posrows").innerHTML = trades.map((r) =>
    "<tr><td>" + r.name + "</td><td>" + fmt(r.qty) + "</td><td>" + px6(r.pre_cost) + "</td><td>" +
    fmt(r.mult) + "</td><td>" + px6(markMap[String(r.name)] || 0) + "</td></tr>").join("") ||
    '<tr><td colspan="5">-</td></tr>';
  $("fl_rmeta").textContent = rep.have ? (rep.rows + " days · " + rep.months + " months" +
    (rep.path ? " · " + rep.path : "")) : "no NAV points";
  $("fl_rkpis").innerHTML = rep.have ? (
    kpi(t("flBackRet"), pctPpm(rep.back_return_ppm)) + kpi(t("flLiveRet"), pctPpm(rep.live_return_ppm)) +
    kpi(t("flDiff"), pctPpm(rep.diff_ppm)) + kpi(t("flDiffSum"), pctPpm(rep.sum_diff_ppm)) +
    kpi("tracking", pctPpm(rep.tracking_ppm)) + kpi(t("ftMaxDd") + " model", pctPpm(rep.back_max_dd_ppm)) +
    kpi(t("ftMaxDd") + " live", pctPpm(rep.live_max_dd_ppm)) +
    kpi("live days", fmt(rep.live_days)) + kpi("win days", fmt(rep.win_days))) : kpi("-", "-");
  $("fl_months").innerHTML = ((rep.month) || []).map((m) =>
    "<tr><td>" + m.month + "</td><td>" + pctPpm(m.back_return_ppm) + "</td><td>" +
    pctPpm(m.live_return_ppm) + "</td><td>" + pctPpm(m.diff_ppm) + "</td></tr>").join("") ||
    '<tr><td colspan="4">-</td></tr>';
  $("fl_drows").innerHTML = ((rep.row) || []).map((r) =>
    "<tr><td>" + r.day + "</td><td>" + r6(r.back_day_ppm) + "</td><td>" + r6(r.back_sum_ppm) +
    "</td><td>" + r6(r.live_day_ppm) + "</td><td>" + r6(r.live_sum_ppm) + "</td><td>" +
    pctPpm(r.diff_ppm) + "</td><td>" + pctPpm(r.sum_diff_ppm) + "</td><td>" +
    pctPpm(r.back_dd_ppm) + "</td><td>" + pctPpm(r.live_dd_ppm) + "</td><td>" +
    r6(r.month_live_ppm) + "</td></tr>").join("") || '<tr><td colspan="10">-</td></tr>';
}

async function flLoad() {
  const q = flParams();
  const { ok, j, status } = await dqGetJSON("/api/following" + (q.toString() ? "?" + q.toString() : ""));
  if (!ok) { toast(t("flLoad") + ": " + (j.msg || ("HTTP " + status)), false); return; }
  flRender(j);
}

async function flEval() {
  const q = flParams();
  const res = await call("/api/following", {
    action: "evaluate",
    path: q.get("path") || "",
    back_path: q.get("back_path") || "",
    live_path: q.get("live_path") || "",
    mark_mode: q.get("mark_mode") || "",
    bar_path: q.get("bar_path") || "",
    source: q.get("source") || "",
    scale: q.get("scale") || "",
    nmin: Number(q.get("nmin") || 30)
  }, t("flEval"));
  if (res.ok) flRender(res.j);
}

async function flExport() {
  const q = flParams();
  const res = await call("/api/following", {
    action: "export",
    path: q.get("path") || "",
    back_path: q.get("back_path") || "",
    live_path: q.get("live_path") || "",
    out: q.get("out") || "",
    mark_mode: q.get("mark_mode") || "",
    bar_path: q.get("bar_path") || "",
    source: q.get("source") || "",
    scale: q.get("scale") || "",
    nmin: Number(q.get("nmin") || 30)
  }, t("flExport"));
  if (res.ok) flRender(res.j);
}

Object.assign(window, {
    setPill,
    applyLang,
    toggleLang,
    renderMode,
    toast,
    api,
    call,
    showLogin,
    hideLogin,
    doLogin,
    logout,
    renderTabs,
    showTab,
    boot,
    loadFederationSystems,
    loadFederationOverview,
    switchSystem,
    federationReload,
    loadSymbols,
    loadInstruments,
    instLabel,
    quoteOf,
    loadQuotes,
    loadAh,
    ahLabel,
    ahPct,
    renderAh,
    drawEquityCurve,
    renderTradeQuotes,
    selectTradeInstrument,
    loadSession,
    phaseOf,
    phaseAllowsOrder,
    needsLimitPrice,
    sessionRefusal,
    renderSessionBanners,
    applyTicketPhase,
    phaseChip,
    phaseGated,
    hhmmssOf,
    updateClock,
    renderAcctKpis,
    positionQty,
    sellableQty,
    applyTifChoices,
    tifMaskOf,
    bumpQty,
    setQty,
    quickPrice,
    estTicket,
    closePos,
    reversePos,
    toggleHelp,
    pickSite,
    visibleTabs,
    installKeys,
    refreshTab,
    saveAcct,
    isProductTab,
    productInstruments,
    productSavedKey,
    productTitleKey,
    acctOptionsHtml,
    fillAcctSelect,
    creditReady,
    creditTermsOf,
    updateProductTitle,
    fillProductSelectors,
    selectProductClass,
    openProduct,
    renderProductAll,
    renderProductQuotes,
    selectProductInstrument,
    savePrAcct,
    productSelected,
    renderProductTicket,
    renderProductBook,
    toggleBook3D,
    applyBook3D,
    drawBook3D,
    loadProductDepth,
    renderProductStatus,
    renderOptionMeta,
    loadExerciseLog,
    renderExerciseLog,
    sendExercise,
    prBumpQty,
    prSetQty,
    prQuickPrice,
    prEstTicket,
    sendProductOrder,
    loadCreditPage,
    creditSourceName,
    renderCreditPage,
    renderCreditTicket,
    sendCreditOrder,
    fillDirectName,
    fillProductFind,
    fillCreditFind,
    pickSymbolHit,
    selectCreditInstrument,
    renderLocalNames,
    searchInstruments,
    renderCandidates,
    subscribeInstrument,
    unsubscribeInstrument,
    renderDepth,
    quoteDepth,
    loadDepth,
    loadAccounts,
    fillAccounts,
    prep,
    renderStatus,
    loadHealth,
    loadMonitor,
    loadApps,
    loadRoles,
    loadRiskTrend,
    drawRiskTrend,
    renderApps,
    renderMonitor,
    sortMonitor,
    rate,
    tick,
    renderEvents,
    resetAlarms,
    loadAlarms,
    renderAlarms,
    confirmAlarm,
    clearAlarms,
    renderAlarmBanner,
    loadClearing,
    loadClearTrades,
    settleClearing,
    renderClearing,
    renderClearPipeline,
    loadClearPipeline,
    runClearPipeline,
    fillAccts,
    submitCorp,
    submitExpense,
    submitShares,
    mv,
    renderRecon,
    submitRecon,
    submitCash,
    runClearing,
    drawCurve,
    loadSystem,
    renderSystem,
    renderPre,
    loadStrategies,
    loadStrategySeries,
    fillStratAcct,
    renderStrategies,
    renderStrategyPerf,
    stratSelect,
    stratPnl,
    stratOriginLabel,
    stratSpark,
    seatAppAction,
    loadPair,
    renderPair,
    renderPackages,
    createPkg,
    pkgAction,
    loadCredit,
    renderCredit,
    setCredit,
    clearCredit,
    setRiskLimits,
    loadBreakerConf,
    setBreakerConf,
    strategyAction,
    addStrategy,
    loadResearch,
    renderResearch,
    runResearch,
    applyResearch,
    researchIntoBacktest,
    pollResearch,
    loadBacktest,
    syncBtMode,
    renderBacktest,
    runBacktest,
    pollBacktest,
    exportMd,
    loadTape,
    refreshTapeMeta,
    renderTapeChips,
    fillTapeVersions,
    loadTapeRows,
    renderTapeRows,
    tapePage,
    loadTapeDescribe,
    renderTapeCols,
    loadGateways,
    fillGwSysSelect,
    gwCfgAction,
    gw,
    loadUsers,
    userAction,
    addUser,
    resetPass,
    loadLedger,
    renderLedger,
    fmtPx,
    fmtNs,
    fmtTs,
    loadGatewayBook,
    loadHops,
    loadBaseline,
    captureBaseline,
    loadProcs,
    loadSeats,
    seatAction,
    searchLogs,
    loadCanary,
    canaryAction,
    loadReplay,
    replayAction,
    ctl,
    orderBody,
    sendOrder,
    cancelOne,
    pickBookPrice,
    setBorrow,
    clearBorrow,
    loadBorrow,
    sendBasket,
    addBasketLeg,
    removeBasketLeg,
    algoBody,
    sendAlgo,
    algoCtl,
    autoState,
    condBody,
    sendCond,
    cancelCond,
    chaseBody,
    sendChase,
    stopChase,
    autoRows,
    loadAuto,
    previewJson,
    addNetRow,
    netBody,
    netText,
    previewNet,
    applyNet,
    unlockBody,
    unlockText,
    previewUnlock,
    applyUnlock,
    pairBody,
    pairText,
    previewPair,
    applyPair,
    normSide,
    parseOrderInput,
    loadOrderFile,
    previewImport,
    applyImport,
    loadFileOrder,
    reloadFileOrder,
    loadBasketPairFile,
    previewBasketPair,
    exportBasketRemain,
    // Controls wired from markup have to be reachable from a global scope the
    // inline handlers can see: this file is a module, so a top-level `function`
    // is not on `window` by itself.
    renderMonDetail,
    monResetLayout,
    monExport,
    monTrendFile,
    reloadMonitorConf,
    toggleMonWarn,
    monSiteNew,
    monSiteSave,
    monSiteRemove,
    monAppNew,
    monAppSave,
    monAppRemove,
    appAct,
    appConfOpen,
    appConfPick,
    appConfLoad,
    appConfSave,
    appConfFillSelect,
    monAcctSave,
    monAcctRemove,
    monGroupSave,
    monGroupRemove,
    monBandSave,
    monBandRemove,
    monTrendPick,
    loadRefTable,
    refTableSave,
    refTableRemove,
    dqQuality,
    dqClean,
    dqMinbar,
    dqComplete,
    dqScore,
    dqFuse,
    dqChecks,
    dqCatalog,
    ctLoad,
    ctStart,
    ctRun,
    ctCancel,
    ftLoad,
    sdRun,
    etfRun,
    feeSplitRun,
    flLoad,
    flEval,
    flExport
});
