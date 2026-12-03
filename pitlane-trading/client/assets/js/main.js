const $ = (id) => document.getElementById(id);
const P = { MARKET:1, TRADE:2, RISKVIEW:4, RISKCTL:8, OPSVIEW:16, GATEWAY:32, USERS:64, AUDIT:128, CLEAR:256 };
const I18N = {
  zh: {
    title: "pitlane 交易枢纽", login: "登录", logout: "退出", user: "账号", password: "密码",
    tabMarket: "行情", tabTrade: "交易", tabProduct: "品种交易", tabRisk: "风控", tabOps: "运维", tabAccount: "账号",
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
    rmsTitle: "风控限额", rmsHint: "进程内 Rms 逐笔闸门：手工单与策略子单共用；熔断拒绝全部委托，前置校验表示额外的盘前守卫已接入。",
    rmsQty: "单笔数量", rmsNotional: "单笔金额", rmsLong: "多头上限", rmsShort: "空头上限",
    rmsDaily: "日内金额", rmsRate: "每秒委托", rmsLive: "在途委托", rmsBand: "价格带 ppm",
    rmsTick: "最小变动", rmsLot: "最小手数", rmsHalted: "熔断", rmsPrecheck: "前置校验", rmsSet: "应用限额",
    parents: "父单", children: "子单", cancels: "撤单",
    tAck: "应答超时", tLife: "存续超时", tPull: "撤单超时",
    recentOrders: "最近订单", tag: "标签", side: "方向", state: "状态", qty: "数量", filled: "已成",
    px: "价格", ts: "时间", events: "事件", seq: "序号", kind: "类型", result: "结果",
    directOrder: "直通单", pxZeroTop: "价格（0=对手价）", sendIoc: "发送 IOC", qtyPositive: "数量必须大于或等于 1",
    depth: "盘口", hedge: "投保", hedgeSpec: "投机", hedgeArb: "套利", hedgeHedge: "套保", hedgeCovered: "备兑",
    pxMode: "价格类型", pxLimit: "限价", pxMarket: "市价", pxOpp: "对手价", pxOwn: "己方价",
    tif: "时效", tifIoc: "即时 IOC", tifFok: "全成或撤 FOK", tifDay: "当日 GFD",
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
    basket: "篮子单（目标仓）", applyBasket: "执行篮子", twap: "TWAP / VWAP 算法单", horizonMs: "总时长 ms",
    sliceMs: "切片 ms", startTwap: "启动算法单", flat: "空仓", noOrders: "暂无订单",
    algoStyle: "类型", algoCurve: "量分布", algoMin: "稀疏阈值",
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
    creditTitle: "信用额度", creditHint: "柜台额度接口未接入时由风控或运营手工录入；接入后由适配器写入。",
    creditAcct: "资金账号", creditSource: "来源", creditAsset: "总资产", creditDebt: "总负债",
    creditFundDebt: "融资负债", creditStockDebt: "融券负债", creditAssure: "担保比例 ppm",
    creditFinance: "融资额度", creditFinanceLeft: "融资可用", creditShortQuota: "融券额度",
    creditShortLeft: "融券可用", creditLongQty: "多头持仓", creditShortQty: "空头持仓",
    creditSpecialShort: "专项空头", creditSet: "录入额度", creditClear: "清除", creditNone: "未录入",
    srcCounter: "柜台", srcManual: "手工", srcNone: "未接入",
    fileOrder: "文件单导入", chooseFile: "选择文件", parsePreview: "解析预览", importSend: "批量下单",
    importRows: "已解析", importErrors: "错误", importNone: "没有可下单的行", importDone: "文件单已提交",
    gateways: "网关", gwId: "标识", gwKind: "类型", gwAdapter: "适配器", gwAcct: "账户",
    gwState: "状态", gwAuto: "自启", gwSince: "持续时间", gwAction: "操作", gwNone: "当前模式下没有配置网关",
    users: "账号", role: "角色", enabled: "启用", addUser: "新增账号", resetPass: "重置密码",
    roleHint: "viewer 只读；trader 可下单与看盘；risk 可控制风控并查看审计；ops 可管理网关；admin 拥有全部权限。",
    start: "启动", stopGw: "停止", yes: "是", no: "否", ok: "成功", failed: "失败", noData: "暂无数据",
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
    healthDisk: "磁盘使用", healthNet: "网络 收 / 发", healthBeat: "心跳延迟", healthUptime: "主机运行",
    healthOk: "正常", healthWarn: "告警", healthCrit: "严重",
    tabStrategies: "策略", tabResearch: "研究", tabBacktest: "回测", sysTitle: "系统概览",
    stratTitle: "策略", stratAdd: "新增策略", stratId: "ID", stratState: "状态",
    window: "窗口", sign: "方向", threshold: "阈值 ppm", instrument: "合约 ID", factor: "因子",
    position: "持仓", signals: "信号", orders: "订单", rejects: "拒单", note: "备注", cooldown: "冷却 ms",
    kindReturn: "收益率", kindMomentum: "动量", kindVolatility: "波动率", kindZScore: "ZScore",
    kindEma: "EMA", kindRsi: "RSI", kindOfi: "OFI", kindImbalance: "不平衡", kindPair: "配对价差",
    instrumentB: "B 合约 ID", ratioPpm: "B/A 比例 ppm", pairTitle: "配对价差", pairLegs: "腿",
    pairZ: "Z ppm", pairSpread: "价差", pairPos: "两腿持仓", pairRounds: "轮次",
    pairWinLoss: "胜/负", pairPnl: "已实现", pairStops: "超时/止损",
    stIdle: "空闲", stQueued: "排队", stDone: "完成", stStopped: "已停止",
    researchTitle: "研究结果", researchRun: "运行研究", researchApply: "应用到 research.conf",
    tape: "tape 路径", tapeHint: "tape 留空时使用守护进程当前的 tape。", horizon: "持有",
    samples: "样本", ic: "IC", rankIC: "RankIC", hit: "命中", rsTurnover: "换手", icir: "ICIR",
    score: "评分", backtestRun: "运行回测", feePpm: "手续费 ppm", cash: "现金",
    btReturn: "收益率", btAnnual: "年化", btSharpe: "Sharpe", btMaxDd: "最大回撤",
    btWin: "胜率", btNetPnl: "净盈亏", btTrades: "成交笔数", btEquity: "权益曲线", btDd: "回撤 ppm",
    tabData: "数据", dtLoad: "加载 tape", dtVersion: "版本", dtSince: "起始 us", dtUntil: "结束 us",
    mdSrc: ".plmd 目录 / 文件", mdOut: "输出目录 / CSV", mdExport: "导出 CSV",
    mdHint: "原始行情按合约拆分为引用 CSV，并生成 .prints.csv 逐笔成交。",
    dtLimit: "每页", dtPrev: "上一页", dtNext: "下一页", dtLatest: "最新",
    dtKind: "类型", dtVersions: "版本数", dtRows: "行数", dtBlocks: "块数", dtBytes: "字节",
    dtFirst: "起始 ts", dtLastTs: "结束 ts", dtSymbol: "合约", dtDescribe: "列统计", dtCol: "列",
    dtMin: "min", dtMax: "max", dtMean: "mean", dtLastVal: "last", dtBid: "bid", dtAsk: "ask",
    dtLast: "last", dtBidQty: "bid_qty", dtAskQty: "ask_qty", dtNeedBlock: "不是 block tape", dtNoPath: "请填写 tape 路径",
    ledgerTitle: "柜台账本", ledgerAssets: "资金", ledgerPositions: "持仓", ledgerAt: "更新",
    tier: "层级", available: "可用", margin: "保证金", frozen: "冻结", creditAmount: "信用",
    total: "总量", sellable: "可平", lastPx: "最新价", dirLong: "多", dirShort: "空",
    noneLedger: "暂无柜台账本",
    watchlist: "行情看板", changePpm: "涨跌", wlHint: "点击一行切换图表与下单合约，表头可排序。",
    quoteBoard: "行情报价", confirmSend: "下单确认", progress: "进度",
    ordHint: "买方绿色、卖方红色；进度为已成/委托数量。", bid1: "买一", ask1: "卖一",
    wlFilter: "过滤代码 / 合约号",
    helpTitle: "快捷键", helpTabs: "切换页签（按顺序）", helpLastTab: "切换到最后一个页签",
    helpSide: "交易页选中买入 / 卖出", helpFocus: "聚焦合约搜索框", helpRefresh: "立即刷新当前页数据",
    helpToggle: "打开或关闭本帮助", helpClose: "关闭帮助",
    helpNote: "输入框内不触发单键快捷键；组合键始终可用。",
    posClose: "平", posReverse: "反", allFlat: "全平", noQuote: "无行情",
    openPx: "开", highPx: "高", lowPx: "低", tickCount: "笔数",
    sessionDay: "日盘", sessionNight: "夜盘", sessionClosed: "休市",
    acctCash: "账户现金", acctGws: "网关", acctTd: "交易通道",
    estNotional: "估算名义", estMargin: "保证金", posTotal: "合计",
    revConfirm: "确认反手？将先平后开同数量。", flatConfirm: "确认一键平掉该合约全部持仓？",
    tabFuture: "期货", tabStock: "股票", tabHk: "港股通", tabOption: "期权", classAll: "全部",
    trend: "走势", depthChart: "深度图", equityCurve: "权益曲线", spreadLabel: "价差",
    tabEtf: "ETF", tabBond: "债券", tabUs: "美股", tabAlgo: "算法", tabPortfolio: "组合", tabCredit: "两融",
    productHint: "同一套直通单与风控，按品种类别过滤。", openChart: "打开图表",
    classQuotes: "品种行情", posAvail: "可平", instrumentInfo: "品种参数", quoteDetail: "盘口",
    productEmpty: "该类别暂未配置品种", creditTitle: "两融 / 信用", creditQuota: "信用额度",
    creditTicket: "信用委托", creditManual: "额度来自柜台适配器；未接入时可由风控页人工录入 credit.conf。",
    creditHint: "融资买入 / 买券还券 / 申购为买入，其余为卖出；业务经风控与柜台校验。",
    biz: "业务", bizMarginBuy: "融资买入", bizShortSell: "融券卖出", bizCover: "买券还券",
    bizRepay: "卖券还款", bizSubscribe: "申购", bizRedeem: "赎回",
    creditAsset: "资产", creditDebt: "负债", creditRatio: "担保比例", creditFinance: "融资",
    creditShort: "融券", creditLongShort: "多 / 空", noCredit: "暂无信用账户",
    creditSrc0: "未接入", creditSrc1: "柜台", creditSrc2: "手工", refresh: "刷新",
    tickSize: "最小变动", multiplier: "合约乘数", shortFlag: "可融券",
    category: "类别", gateway: "网关", creditSrc: "来源", contracts: "合约"
  },
  en: {
    title: "pitlane trading hub", login: "Login", logout: "Logout", user: "user", password: "password",
    tabMarket: "Market", tabTrade: "Trade", tabProduct: "Products", tabRisk: "Risk", tabOps: "Ops", tabAccount: "Accounts",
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
    rmsTitle: "Risk limits", rmsHint: "In-process Rms per-order gate shared by manual orders and strategy children; halted rejects everything, precheck means an extra pre-trade guard is wired.",
    rmsQty: "max qty", rmsNotional: "max notional", rmsLong: "max long", rmsShort: "max short",
    rmsDaily: "daily notional", rmsRate: "orders/s", rmsLive: "live orders", rmsBand: "price band ppm",
    rmsTick: "tick size", rmsLot: "lot size", rmsHalted: "halted", rmsPrecheck: "precheck", rmsSet: "Apply limits",
    parents: "parents", children: "children", cancels: "cancels",
    tAck: "ack timeouts", tLife: "life timeouts", tPull: "cancel timeouts",
    recentOrders: "recent orders", tag: "tag", side: "side", state: "state", qty: "qty", filled: "filled",
    px: "px", ts: "ts", events: "events", seq: "seq", kind: "kind", result: "result",
    directOrder: "direct order", pxZeroTop: "px (0=top)", sendIoc: "Send IOC", qtyPositive: "quantity must be at least 1",
    depth: "depth", hedge: "hedge", hedgeSpec: "speculation", hedgeArb: "arbitrage", hedgeHedge: "hedge", hedgeCovered: "covered",
    pxMode: "price type", pxLimit: "limit", pxMarket: "market", pxOpp: "opponent", pxOwn: "own",
    tif: "time in force", tifIoc: "IOC (FAK)", tifFok: "FOK", tifDay: "day (GFD)",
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
    basket: "basket (target position)", applyBasket: "Apply basket", twap: "TWAP / VWAP algo", horizonMs: "horizon ms",
    sliceMs: "slice ms", startTwap: "Start algo", flat: "flat", noOrders: "no orders",
    algoStyle: "style", algoCurve: "volume curve", algoMin: "sparse lot",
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
    creditTitle: "Credit terms", creditHint: "Manual entry until a counter credit feed is wired; an adapter writes it once available.",
    creditAcct: "Account", creditSource: "Source", creditAsset: "Assets", creditDebt: "Total debt",
    creditFundDebt: "Fund debt", creditStockDebt: "Stock debt", creditAssure: "Assure ratio ppm",
    creditFinance: "Finance quota", creditFinanceLeft: "Finance left", creditShortQuota: "Short quota",
    creditShortLeft: "Short left", creditLongQty: "Long qty", creditShortQty: "Short qty",
    creditSpecialShort: "Special short", creditSet: "Set terms", creditClear: "Clear", creditNone: "Not set",
    srcCounter: "Counter", srcManual: "Manual", srcNone: "None",
    fileOrder: "File orders", chooseFile: "Choose file", parsePreview: "Parse", importSend: "Send all",
    importRows: "rows", importErrors: "errors", importNone: "no rows to send", importDone: "file orders sent",
    gateways: "gateways", gwId: "id", gwKind: "kind", gwAdapter: "adapter", gwAcct: "account",
    gwState: "state", gwAuto: "auto", gwSince: "since", gwAction: "action", gwNone: "no gateways in this mode",
    users: "accounts", role: "role", enabled: "on", addUser: "add account", resetPass: "reset password",
    roleHint: "viewer reads only; trader adds orders; risk drives controls and audit; ops manages gateways; admin owns everything.",
    start: "start", stopGw: "stop", yes: "yes", no: "no", ok: "ok", failed: "failed", noData: "no data",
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
    healthDisk: "disk used", healthNet: "rx / tx", healthBeat: "heartbeat", healthUptime: "host uptime",
    healthOk: "ok", healthWarn: "warn", healthCrit: "critical",
    tabStrategies: "Strategies", tabResearch: "Research", tabBacktest: "Backtest", sysTitle: "system overview",
    stratTitle: "strategies", stratAdd: "add strategy", stratId: "id", stratState: "state",
    window: "window", sign: "sign", threshold: "threshold ppm", instrument: "instrument", factor: "factor",
    position: "position", signals: "signals", orders: "orders", rejects: "rejects", note: "note", cooldown: "cooldown ms",
    kindReturn: "return", kindMomentum: "momentum", kindVolatility: "volatility", kindZScore: "z-score",
    kindEma: "ema", kindRsi: "rsi", kindOfi: "ofi", kindImbalance: "imbalance", kindPair: "pair spread",
    instrumentB: "leg B id", ratioPpm: "B/A ratio ppm", pairTitle: "pair spread", pairLegs: "legs",
    pairZ: "z ppm", pairSpread: "spread", pairPos: "leg positions", pairRounds: "rounds",
    pairWinLoss: "win/loss", pairPnl: "realized", pairStops: "timeout/stop",
    stIdle: "idle", stQueued: "queued", stDone: "done", stStopped: "stopped",
    researchTitle: "research result", researchRun: "Run research", researchApply: "Apply to research.conf",
    tape: "tape path", tapeHint: "Leave tape empty to use the daemon's current tape.", horizon: "horizon",
    samples: "samples", ic: "IC", rankIC: "rankIC", hit: "hit", rsTurnover: "turnover", icir: "ICIR",
    score: "score", backtestRun: "Run backtest", feePpm: "fee ppm", cash: "cash",
    btReturn: "return", btAnnual: "annualized", btSharpe: "Sharpe", btMaxDd: "max drawdown",
    btWin: "win rate", btNetPnl: "net PnL", btTrades: "trades", btEquity: "equity curve", btDd: "drawdown ppm",
    tabData: "Data", dtLoad: "Load tape", dtVersion: "version", dtSince: "since us", dtUntil: "until us",
    mdSrc: ".plmd dir / file", mdOut: "output dir / CSV", mdExport: "Export CSV",
    mdHint: "Splits the raw tape per instrument into a quote CSV plus .prints.csv trades.",
    dtLimit: "page size", dtPrev: "prev", dtNext: "next", dtLatest: "latest",
    dtKind: "kind", dtVersions: "versions", dtRows: "rows", dtBlocks: "blocks", dtBytes: "bytes",
    dtFirst: "first ts", dtLastTs: "last ts", dtSymbol: "symbol", dtDescribe: "column stats", dtCol: "column",
    dtMin: "min", dtMax: "max", dtMean: "mean", dtLastVal: "last", dtBid: "bid", dtAsk: "ask",
    dtLast: "last", dtBidQty: "bid_qty", dtAskQty: "ask_qty", dtNeedBlock: "not a block tape", dtNoPath: "enter a tape path",
    ledgerTitle: "Counter ledger", ledgerAssets: "assets", ledgerPositions: "positions", ledgerAt: "updated",
    tier: "tier", available: "available", margin: "margin", frozen: "frozen", creditAmount: "credit",
    total: "total", sellable: "sellable", lastPx: "last", dirLong: "long", dirShort: "short",
    noneLedger: "no counter ledger",
    watchlist: "Watchlist", changePpm: "Chg", wlHint: "Click a row to switch the chart and ticket; headers sort.",
    quoteBoard: "Quote board", confirmSend: "Confirm", progress: "progress",
    ordHint: "Buys green, sells red; progress is filled / ordered.", bid1: "Bid 1", ask1: "Ask 1",
    wlFilter: "Filter code / id",
    helpTitle: "Shortcuts", helpTabs: "Switch tabs in order", helpLastTab: "Switch to the last tab",
    helpSide: "Select buy / sell on the trade tab", helpFocus: "Focus the instrument search",
    helpRefresh: "Refresh the current tab now", helpToggle: "Toggle this help", helpClose: "Close help",
    helpNote: "Single-key shortcuts are skipped while typing; chords always work.",
    posClose: "Close", posReverse: "Reverse", allFlat: "Flat all", noQuote: "no quote",
    openPx: "open", highPx: "high", lowPx: "low", tickCount: "ticks",
    sessionDay: "Day", sessionNight: "Night", sessionClosed: "Closed",
    acctCash: "Account cash", acctGws: "Gateways", acctTd: "Trade link",
    estNotional: "Est. notional", estMargin: "Margin", posTotal: "Total",
    revConfirm: "Reverse the position? Close then open the same quantity.",
    flatConfirm: "Flatten the whole position on this instrument?",
    tabFuture: "Futures", tabStock: "Stocks", tabHk: "HK", tabOption: "Options", classAll: "All",
    trend: "Trend", depthChart: "Depth", equityCurve: "Equity curve", spreadLabel: "Spread",
    tabEtf: "ETF", tabBond: "Bonds", tabUs: "US", tabAlgo: "Algos", tabPortfolio: "Portfolio", tabCredit: "Credit",
    productHint: "Same ticket and risk gate, filtered by product class.", openChart: "Open chart",
    classQuotes: "Class quotes", posAvail: "sellable", instrumentInfo: "Instrument", quoteDetail: "Book",
    productEmpty: "No instrument in this class", creditTitle: "Margin / credit", creditQuota: "Credit limits",
    creditTicket: "Credit order", creditManual: "Limits come from the broker adapter; when absent, risk ops can enter them in credit.conf.",
    creditHint: "Margin buy, buy-to-cover, and subscribe are buys; the rest are sells. Business kind passes the risk gate and broker checks.",
    biz: "business", bizMarginBuy: "margin buy", bizShortSell: "short sell", bizCover: "buy to cover",
    bizRepay: "sell to repay", bizSubscribe: "subscribe", bizRedeem: "redeem",
    creditAsset: "assets", creditDebt: "debt", creditRatio: "coverage", creditFinance: "finance",
    creditShort: "short", creditLongShort: "long / short", noCredit: "no credit account",
    creditSrc0: "not linked", creditSrc1: "counter", creditSrc2: "manual", refresh: "refresh",
    tickSize: "tick", multiplier: "multiplier", shortFlag: "short",
    category: "class", gateway: "gateway", creditSrc: "source", contracts: "contracts"
  }
};
let lang = localStorage.getItem("pitlane_lang") || "zh";
const t = (k) => (I18N[lang] && I18N[lang][k]) || I18N.zh[k] || k;

const STATE = ["init", "running", "paused", "halted", "stopping"];
const PHASE = ["", "staged", "working", "partial", "pending", "filled", "cancelled", "rejected"];
const ACTION = { pause: "pause", resume: "resume", halt: "halt", resume_risk: "resumeRisk",
                 cancel_all: "cancelAll", reload: "reload", stop: "stop" };
// Held only for this page; the HttpOnly cookie carries the session across reloads.
let token = "";
let me = null;
let tab = "market";
let cursor = 0;
let symbols = [];
let instruments = [];
let instrMap = {};
let accounts = [];
let alarms = [];
let alarmCursor = 0;
let latestAlarm = null;
let lastClearing = null;
let lastClearPipe = null;
let lastClearAt = 0;
let sys = null;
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
const sparkHist = Object.create(null);
let wlKey = "code";
let wlDesc = false;
let lastQuotesAt = 0;
let lastClockAt = 0;
let helpOpen = false;
let lastStatus = null;
const equityHist = [];
let lastDepth = null;
const PRODUCT_TABS = ["product"];
const PRODUCT_CLASSES = ["future", "astock", "hkstock", "option", "etf", "bond", "usstock"];
let productClass = localStorage.getItem("pitlane_product_class") || "";
let lastPrDepth = null;
let book3d = localStorage.getItem("pitlane_book3d") === "1";
let prDepthBlocked = 0;
let creditAccounts = [];

const fmt = (n) => (n === undefined || n === null) ? "-" : Number(n).toLocaleString("en-US");
const money = (n) => (n === undefined || n === null) ? "-" : (Number(n) / 1e6).toFixed(2);
// Clearing books whole currency units, unlike the 1e-6 account and PnL fields.
const yuan = (n) => (n === undefined || n === null) ? "-" : Number(n).toFixed(2);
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
                   5:"kindEma", 6:"kindRsi", 7:"kindOfi", 8:"kindImbalance", 9:"kindPair" };
const JOB_KEY = { idle:"stIdle", queued:"stQueued", running:"running", done:"stDone", failed:"failed" };
const MOVE_KEY = { deposit:"dep", withdraw:"wd", dividend:"dividend", fee:"fee", interest:"interest",
                   subscribe:"subscribe", redeem:"redeem" };
const STRAT_KEY = { idle:"stIdle", running:"running", paused:"paused", stopped:"stStopped", failed:"failed" };
const kindName = (k) => (KIND_KEY[Number(k)] ? t(KIND_KEY[Number(k)]) : fmt(k));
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
  if ($("wl_q")) $("wl_q").placeholder = t("wlFilter");
  localStorage.setItem("pitlane_lang", lang);
  renderMode();
  fillSymbols();
  renderAlarms();
  renderAlarmBanner();
  renderClearing();
  const bar = $("sysbar");
  if (bar) bar.title = t("sysTitle");
  renderSystem();
  renderStrategies();
  renderResearch();
  renderBacktest();
  renderTapeChips();
  renderTapeRows(tapeTicks, tapeOffset, tapeTotal);
  renderWatchlist();
  renderAh();
  renderClearPipeline();
  renderTradeQuotes();
  renderAcctKpis();
  estTicket();
  updateClock();
  if (isProductTab(tab)) renderProductAll();
  if (tab === "credit") renderCreditPage();
  if (me) renderTabs();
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
  const o = Object.assign({ cache: "no-store" }, opt || {});
  o.headers = Object.assign({}, o.headers);
  if (token) o.headers["Authorization"] = "Bearer " + token;
  if (o.body) o.headers["Content-Type"] = "application/json";
  const r = await fetch(path, o);
  if (r.status === 401) { showLogin(); throw new Error("401"); }
  return r;
}

// POST helper: every mutating action goes through here so successes and
// failures (including 409 mode mismatches) always surface as a toast.
async function call(path, body, label) {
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
  $("login").classList.remove("hidden");
}
function hideLogin() { $("login").classList.add("hidden"); }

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
    await boot();
    return false;
  } catch (e) { $("l_err").textContent = String(e); return false; }
}

async function logout() {
  try { await api("/api/logout", { method: "POST" }); } catch (e) { /* ignore */ }
  showLogin();
}

function renderTabs() {
  const show = { market: has(P.MARKET), ah: has(P.MARKET), strategies: has(P.MARKET), research: has(P.MARKET),
                 backtest: has(P.MARKET), data: has(P.MARKET), trade: has(P.TRADE), risk: has(P.RISKVIEW),
                 ops: has(P.OPSVIEW), clear: has(P.CLEAR), account: has(P.USERS) };
  PRODUCT_TABS.forEach((k) => { show[k] = has(P.TRADE); });
  show.algo = has(P.TRADE);
  show.portfolio = has(P.TRADE);
  show.credit = has(P.RISKVIEW);
  const order = ["market", "ah", "strategies", "research", "backtest", "data", "trade"]
    .concat(PRODUCT_TABS, ["algo", "portfolio", "credit", "risk", "ops", "clear", "account"]);
  document.querySelectorAll("#tabs button").forEach((b) => {
    b.classList.toggle("hidden", !show[b.dataset.tab]);
    b.classList.toggle("active", b.dataset.tab === tab);
  });
  if (!show[tab]) tab = order.find((k) => show[k]) || "market";
  document.querySelectorAll("#tabs button").forEach((b) => b.classList.toggle("active", b.dataset.tab === tab));
  document.querySelectorAll("main section").forEach((sec) => sec.classList.add("hidden"));
  const secId = isProductTab(tab) ? "p-product" : "p-" + tab;
  if (show[tab] && $(secId)) $(secId).classList.remove("hidden");
  $("ctl_card").classList.toggle("hidden", !has(P.RISKCTL));
  $("rms_form").classList.toggle("hidden", !has(P.RISKCTL));
  const sysbar = $("sysbar");
  if (sysbar) sysbar.classList.toggle("hidden", !has(P.MARKET));
  $("who").textContent = me ? (me.user + " · " + me.role) : "-";
  const sb = $("btn_stop");
  if (sb) { sb.disabled = !isLive(); sb.title = isLive() ? "" : t("liveOnly"); }
  renderMode();
  if (tab === "market") loadSeries();
}
function showTab(k) {
  tab = k;
  localStorage.setItem("pitlane_tab", k);
  if (k === "risk" || k === "trade") resetAlarms();
  if (k === "trade") { loadAccounts(); fillDirectName(); loadPair(); lastDepthAt = 0; loadDepth(); lastAutoAt = 0; loadAuto(); lastQuotesAt = 0; loadQuotes(); renderTradeQuotes(); renderAcctKpis(); estTicket(); }
  if (k === "market") { lastQuotesAt = 0; loadQuotes(); }
  if (k === "ah") { lastAhAt = 0; loadAh(); }
  if (isProductTab(k)) { openProduct(productClass); loadQuotes(); }
  if (k === "algo") { lastAutoAt = 0; loadAuto(); }
  if (k === "portfolio") { loadPair(); loadAccounts(); }
  if (k === "credit") { loadCreditPage(); }
  if (k === "risk") loadCredit();
  if (k === "strategies") { loadStrategies(); fillStratAcct(); loadPair(); }
  if (k === "research") loadResearch();
  if (k === "backtest") loadBacktest();
  if (k === "data") loadTape();
  if (k === "ops") {
    loadCtp(); loadHops(); loadSeats(); loadCanary(); loadReplay(); loadBaseline(); loadFlame();
  }
  if (k === "clear") { lastClearAt = 0; loadClearing(); }
  if (k === "account") { lastLedgerAt = 0; loadLedger(); }
  renderTabs();
  if (k === "risk") drawEquityCurve();
  tick();
}

async function boot() {
  try {
    const r = await api("/api/me");
    if (!r.ok) { showLogin(); return; }
    me = await r.json();
  } catch (e) { showLogin(); return; }
  hideLogin();
  if (has(P.MARKET)) {
    await loadInstruments();
    loadAccounts();
    loadQuotes();
  }
  let savedTab = localStorage.getItem("pitlane_tab");
  if (PRODUCT_CLASSES.indexOf(savedTab) >= 0) { productClass = savedTab; savedTab = "product"; }
  if (savedTab) tab = savedTab;
  applyLang();
  showTab(tab);
  if (has(P.OPSVIEW) || has(P.GATEWAY)) loadGateways();
  if (has(P.USERS)) loadUsers();
}

function fillSymbols() {
  const sel = $("m_symbol");
  if (!sel) return;
  const cur = sel.value;
  if (instruments.length) {
    const groups = {};
    instruments.forEach((i) => { (groups[i.class] || (groups[i.class] = [])).push(i); });
    const order = CLS.filter((c) => groups[c]);
    Object.keys(groups).forEach((c) => { if (order.indexOf(c) < 0) order.push(c); });
    sel.innerHTML = order.map((c) =>
      '<optgroup label="' + esc(clsName(c)) + '">' +
      groups[c].map((i) => '<option value="' + i.name + '">' + esc(instLabel(i)) + " · " +
        esc(clsName(i.class)) + " · " + esc(i.ccy) + '</option>').join("") + '</optgroup>').join("");
    if (cur && instrMap[cur]) sel.value = cur;
  } else {
    sel.innerHTML = symbols.length
      ? symbols.map((s) => '<option value="' + s.name + '">' + s.name + '</option>').join("")
      : '<option value="1">1</option>';
    if (cur && symbols.some((s) => String(s.name) === cur)) sel.value = cur;
  }
  const saved = localStorage.getItem("pitlane_symbol");
  if (saved && [...sel.options].some((o) => o.value === saved)) sel.value = saved;
  updateMarketMeta();
  renderWatchlist();
}
async function loadSymbols() {
  try {
    const r = await api("/api/symbols");
    if (!r.ok) return;
    const j = await r.json();
    symbols = j.symbols || [];
    fillSymbols();
  } catch (e) { /* keep */ }
}
async function loadInstruments() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/instruments");
    if (!r.ok) { await loadSymbols(); return; }
    const j = await r.json();
    instruments = j.instruments || [];
    instrMap = {};
    instruments.forEach((i) => { instrMap[String(i.name)] = i; });
    if (!instruments.length) await loadSymbols();
    else { fillSymbols(); fillDirectName(); }
    if (isProductTab(tab)) { fillProductSelectors(); renderProductAll(); loadProductDepth(); }
    if (tab === "credit") renderCreditTicket();
  } catch (e) { await loadSymbols(); }
}
function updateMarketMeta() {
  const el = $("m_meta");
  if (!el) return;
  const i = instrMap[$("m_symbol").value];
  el.textContent = i ? (clsName(i.class) + " · " + i.ccy) : "-";
  el.className = "pill";
}

function instLabel(i) { return i && i.code ? i.code : ("#" + (i ? i.name : "")); }

/* ---------- quotes, watchlist, ticket helpers ---------- */
function quoteOf(name) {
  const n = Number(name);
  return quotes.find((q) => Number(q.name) === n) || null;
}
async function loadQuotes() {
  if (!has(P.MARKET)) return;
  if (Date.now() - lastQuotesAt < 1500) return;
  lastQuotesAt = Date.now();
  try {
    const sel = Number((($("d_name") || {}).value) || 0);
    const r = await api("/api/quotes" + (sel > 0 ? "?name=" + sel : ""));
    if (!r.ok) return;
    const j = await r.json();
    quotes = j.quotes || [];
    feedSpark();
    renderWatchlist();
    renderTradeQuotes();
    if (isProductTab(tab)) { renderProductQuotes(); renderProductBook(); }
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

function sortedQuotes() {
  const arr = quotes.slice();
  const val = (q) => {
    if (wlKey === "code") return (q.code || "") + "/" + q.name;
    if (wlKey === "change") return Number(q.change_ppm) || 0;
    if (wlKey === "ticks") return Number(q.ticks) || 0;
    return Number(q[wlKey]) || 0;
  };
  arr.sort((a, b) => {
    const va = val(a), vb = val(b);
    const c = typeof va === "string" ? va.localeCompare(vb) : va - vb;
    return wlDesc ? -c : c;
  });
  return arr;
}
function feedSpark() {
  for (let i = 0; i < quotes.length; ++i) {
    const q = quotes[i];
    if (!q || Number(q.has) === 0) continue;
    const px = Number(q.last) || Number(q.bid) || 0;
    if (!px) continue;
    const a = sparkHist[q.name] || (sparkHist[q.name] = []);
    a.push(px);
    if (a.length > 60) a.shift();
  }
}
// Inline SVG keeps the watchlist trend column dependency-free and cheap to redraw.
function sparkSvg(name) {
  const a = sparkHist[name];
  if (!a || a.length < 2) return "";
  const w = 68, h = 20, p = 1;
  let lo = a[0], hi = a[0];
  for (let i = 1; i < a.length; ++i) {
    if (a[i] < lo) lo = a[i];
    if (a[i] > hi) hi = a[i];
  }
  const span = hi - lo || 1;
  let d = "";
  for (let i = 0; i < a.length; ++i) {
    const x = p + (i * (w - 2 * p)) / (a.length - 1);
    const y = h - p - ((a[i] - lo) / span) * (h - 2 * p);
    d += (i ? " L" : "M") + x.toFixed(1) + " " + y.toFixed(1);
  }
  const up = a[a.length - 1] >= a[0];
  return '<svg class="spark" viewBox="0 0 68 20" preserveAspectRatio="none"><path d="' + d +
    '" fill="none" stroke="' + (up ? "var(--ok)" : "var(--bad)") + '" stroke-width="1.2"/></svg>';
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
  const minSpan = Math.max(1e6, Math.abs(hi) * 1e-6);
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
  g.fillText(money(equityHist[equityHist.length - 1]), w - padR, padT + 8);
  g.fillStyle = muted;
  g.textAlign = "left";
  g.fillText(money(lo), padL, h - 4);
  g.textAlign = "right";
  g.fillText(money(hi), w - padR, h - 4);
}
function renderWatchlist() {
  const tb = $("wl_rows");
  if (!tb) return;
  const q = (($("wl_q") && $("wl_q").value) || "").trim().toLowerCase();
  const rows = sortedQuotes().filter((x) => !q || String(x.name).indexOf(q) >= 0 ||
    String(x.code || "").toLowerCase().indexOf(q) >= 0);
  const sel = $("m_symbol") ? String($("m_symbol").value) : "";
  tb.innerHTML = rows.length ? rows.map((x) => {
    const chg = Number(x.change_ppm) || 0;
    const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
    const hasQ = Number(x.has) !== 0;
    return '<tr class="qrow' + (String(x.name) === sel ? " sel" : "") + '" onclick="selectSymbol(' + x.name + ')">' +
      '<td><div class="q-code">' + esc(x.code || ("#" + x.name)) + '</div><div class="q-sub">#' + x.name +
      " · " + esc(clsName(x.class)) + '</div></td>' +
      '<td class="' + cls + '">' + (hasQ ? px6(x.last) : "-") + '</td>' +
      '<td class="wl-trend">' + sparkSvg(x.name) + '</td>' +
      '<td class="' + cls + '">' + (hasQ ? (chg / 1e4).toFixed(2) + "%" : "-") + '</td>' +
      '<td>' + (hasQ ? px6(x.bid) : "-") + '</td><td>' + (hasQ ? px6(x.ask) : "-") + '</td>' +
      '<td>' + fmt(x.ticks) + '</td></tr>';
  }).join("") : '<tr><td colspan="7" class="empty">' + t("noData") + '</td></tr>';
  const meta = $("wl_meta");
  if (meta) meta.textContent = rows.length + " / " + quotes.length;
  document.querySelectorAll("table.wl th[data-sort]").forEach((th) => {
    th.classList.toggle("sorted", th.dataset.sort === wlKey);
    th.textContent = t(th.dataset.t) + (th.dataset.sort === wlKey ? (wlDesc ? " ▼" : " ▲") : "");
  });
}
function sortWatchlist(key) {
  if (wlKey === key) wlDesc = !wlDesc; else { wlKey = key; wlDesc = false; }
  renderWatchlist();
}
function renderTradeQuotes() {
  const box = $("tq_rows");
  if (!box) return;
  const sel = $("d_name") ? String($("d_name").value) : "";
  box.innerHTML = quotes.length ? sortedQuotes().map((x) => {
    const chg = Number(x.change_ppm) || 0;
    const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
    const hasQ = Number(x.has) !== 0;
    return '<div class="qchip' + (String(x.name) === sel ? " sel" : "") + '" onclick="selectTradeInstrument(' + x.name + ')">' +
      '<div class="t"><span>' + esc(x.code || ("#" + x.name)) + '</span><span class="' + cls + '">' +
      (hasQ ? (chg / 1e4).toFixed(2) + "%" : "-") + '</span></div>' +
      '<div class="p ' + cls + '">' + (hasQ ? px6(x.last) : "-") + '</div>' +
      '<div class="s">' + (hasQ ? px6(x.bid) + " / " + px6(x.ask) + " · " + fmt(x.ticks) + t("tickCount") : t("noQuote")) +
      '</div></div>';
  }).join("") : '<div class="empty">' + t("noData") + '</div>';
  const meta = $("tq_meta");
  if (meta) meta.textContent = quotes.length ? quotes.length + " " + t("symbol") : "";
}
function selectSymbol(name) {
  const n = Number(name) || 0;
  if (!(n > 0)) return;
  const sel = $("m_symbol");
  if (sel && instrMap[String(n)]) sel.value = String(n);
  localStorage.setItem("pitlane_symbol", String(n));
  if ($("d_find")) $("d_find").value = "";
  fillDirectName();
  const dn = $("d_name");
  if (dn && [...dn.options].some((o) => o.value === String(n))) dn.value = String(n);
  renderWatchlist();
  renderTradeQuotes();
  updateMarketMeta();
  if (me) loadSeries();
  if (tab === "trade") { lastDepthAt = 0; loadDepth(); estTicket(); }
}
function selectTradeInstrument(name) {
  const n = Number(name) || 0;
  if (!(n > 0)) return;
  localStorage.setItem("pitlane_symbol", String(n));
  if ($("d_find")) $("d_find").value = "";
  fillDirectName();
  const dn = $("d_name");
  if (dn && [...dn.options].some((o) => o.value === String(n))) dn.value = String(n);
  renderTradeQuotes();
  lastDepthAt = 0;
  loadDepth();
  estTicket();
}
function marketSessionKey(now) {
  const d = now.getDay(), m = now.getHours() * 60 + now.getMinutes();
  if (d === 0 || d === 6) return "sessionClosed";
  if ((m >= 540 && m <= 690) || (m >= 810 && m <= 900)) return "sessionDay";
  if (m >= 1260 || m <= 150) return "sessionNight";
  return "sessionClosed";
}
function updateClock() {
  if (Date.now() - lastClockAt < 900) return;
  lastClockAt = Date.now();
  const now = new Date();
  const pad = (n) => String(n).padStart(2, "0");
  const el = $("clk");
  if (el) el.textContent = pad(now.getHours()) + ":" + pad(now.getMinutes()) + ":" + pad(now.getSeconds());
  const s = $("sess");
  if (s) {
    const k = marketSessionKey(now);
    s.textContent = t(k);
    s.className = "pill" + (k === "sessionDay" ? " on" : k === "sessionNight" ? " warn" : "");
  }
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
    const q = Math.abs(positionQty(num("d_name")));
    if (!q) { toast(t("flat"), false); return; }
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
  if (tab === "market") { lastQuotesAt = 0; loadQuotes(); lastDepthAt = 0; loadSeries(); }
  else if (tab === "ah") { lastAhAt = 0; loadAh(); }
  else if (tab === "trade") { lastQuotesAt = 0; loadQuotes(); lastDepthAt = 0; loadDepth(); lastAutoAt = 0; loadAuto(); }
  else if (isProductTab(tab)) { lastQuotesAt = 0; loadQuotes(); loadProductDepth(); }
  else if (tab === "algo") { lastAutoAt = 0; loadAuto(); }
  else if (tab === "portfolio") loadPair();
  else if (tab === "credit") loadCreditPage();
  else if (tab === "ops") { loadCtp(); loadHops(); loadSeats(); loadCanary(); loadReplay(); loadBaseline(); }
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
           etf: "tabEtf", bond: "tabBond", usstock: "tabUs" }[cls] || "classQuotes";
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
  if (saved && [...sel.options].some((o) => o.value === saved)) sel.value = saved;
  else if (cur && [...sel.options].some((o) => o.value === cur)) sel.value = cur;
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
  loadProductDepth();
}
function openProduct(cls) {
  productClass = cls || "";
  localStorage.setItem("pitlane_product_class", productClass);
  lastPrDepth = null;
  prDepthBlocked = 0;
  updateProductTitle();
  fillProductSelectors();
  renderProductAll();
  loadProductDepth();
}
function renderProductAll() {
  updateProductTitle();
  fillProductSelectors();
  renderProductQuotes();
  renderProductStatus();
  renderProductTicket();
}
function renderProductQuotes() {
  const tb = $("pr_rows");
  if (!tb) return;
  const list = productInstruments();
  const sel = $("pr_name") ? String($("pr_name").value) : "";
  tb.innerHTML = list.length ? list.map((i) => {
    const q = quoteOf(i.name);
    const hasQ = q && Number(q.has) !== 0;
    const chg = q ? Number(q.change_ppm) || 0 : 0;
    const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
    const avail = Math.abs(positionQty(i.name, $("pr_acct") ? $("pr_acct").value : ""));
    return '<tr class="qrow' + (String(i.name) === sel ? " sel" : "") + '" onclick="selectProductInstrument(' + i.name + ')">' +
      '<td><div class="q-code">' + esc(instLabel(i)) + '</div><div class="q-sub">#' + i.name + " · " + esc(clsName(i.class)) + '</div></td>' +
      '<td class="' + cls + '">' + (hasQ ? px6(q.last) : "-") + '</td>' +
      '<td class="' + cls + '">' + (hasQ ? (chg / 1e4).toFixed(2) + "%" : "-") + '</td>' +
      '<td>' + (hasQ ? px6(q.bid) : "-") + '</td><td>' + (hasQ ? px6(q.ask) : "-") + '</td>' +
      '<td>' + fmt(avail) + '</td></tr>';
  }).join("") : '<tr><td colspan="6" class="empty">' + t("productEmpty") + '</td></tr>';
  if ($("pr_qmeta")) $("pr_qmeta").textContent = list.length + " " + t("symbol");
  if ($("pr_meta")) $("pr_meta").textContent = list.length + " / " + quotes.length + " " + t("quotes");
}
function selectProductInstrument(name) {
  const sel = $("pr_name");
  if (!sel) return;
  const n = String(Number(name));
  if ([...sel.options].some((o) => o.value === n)) sel.value = n;
  localStorage.setItem(productSavedKey(), n);
  lastPrDepth = null;
  prDepthBlocked = 0;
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
  return sel && sel.value ? instrMap[String(Number(sel.value))] || null : null;
}
function renderProductTicket() {
  const i = productSelected();
  const stats = $("pr_stats"), info = $("pr_info");
  if (!i) {
    if (stats) stats.innerHTML = "";
    if (info) info.innerHTML = '<div class="empty">' + t("productEmpty") + "</div>";
    if ($("pr_book")) $("pr_book").innerHTML = "";
    if ($("pr_est")) $("pr_est").textContent = "";
    return;
  }
  const q = quoteOf(i.name);
  const hasQ = q && Number(q.has) !== 0;
  const chg = q ? Number(q.change_ppm) || 0 : 0;
  const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
  if (stats) {
    const cell = (l, v, c) => '<div class="st"><div class="l">' + esc(l) + '</div><div class="v ' + (c || "") +
      '">' + v + "</div></div>";
    stats.innerHTML = cell(t("openPx"), hasQ ? px6(q.open) : "-") + cell(t("highPx"), hasQ ? px6(q.high) : "-") +
      cell(t("lowPx"), hasQ ? px6(q.low) : "-") + cell(t("last"), hasQ ? px6(q.last) : "-", cls) +
      cell(t("changePpm"), hasQ ? (chg / 1e4).toFixed(2) + "%" : "-", cls) +
      cell(t("tickCount"), hasQ ? fmt(q.ticks) : "-");
  }
  if (info) {
    const rows = [
      [t("instrument"), esc(instLabel(i))], [t("category"), esc(clsName(i.class))],
      [t("clearCcy"), esc(i.ccy)], [t("tickSize"), px6(i.tick)], [t("multiplier"), fmt(i.mult)],
      [t("margin"), ((Number(i.margin_ppm) || 0) / 1e4).toFixed(2) + "%"],
      [t("fee"), ((Number(i.fee_ppm) || 0) / 1e4).toFixed(2) + "%"],
      [t("shortFlag"), Number(i.short) > 0 ? t("on") : t("off")], [t("gateway"), esc(i.gw || "-")]
    ];
    info.innerHTML = "<table><tbody>" + rows.map((r) =>
      "<tr><td>" + r[0] + "</td><td>" + r[1] + "</td></tr>").join("") + "</tbody></table>";
  }
  if ($("pr_hedge_row")) $("pr_hedge_row").style.display = (i.class === "future" || i.class === "option") ? "" : "none";
  renderProductBook();
  prEstTicket();
}
function renderProductBook() {
  const box = $("pr_book");
  if (!box) return;
  const i = productSelected();
  const f = (x) => (x / 1e4).toFixed(4);
  const d = lastPrDepth && i && Number(lastPrDepth.name) === Number(i.name) ? lastPrDepth : null;
  if (d && ((d.bids && d.bids.length) || (d.asks && d.asks.length))) {
    let html = '<table><thead><tr><th>' + t("side") + "</th><th>" + t("px") + "</th><th>" +
      t("qty") + '</th></tr></thead><tbody>';
    for (let k = d.asks.length - 1; k >= 0; --k)
      html += '<tr class="sell"><td>' + t("sell") + (k + 1) + '</td><td>' + f(d.asks[k][0]) + '</td><td>' + d.asks[k][1] + '</td></tr>';
    html += '<tr class="mid"><td colspan="3">' + f(d.last) + '</td></tr>';
    for (let k = 0; k < d.bids.length; ++k)
      html += '<tr class="buy"><td>' + t("buy") + (k + 1) + '</td><td>' + f(d.bids[k][0]) + '</td><td>' + d.bids[k][1] + '</td></tr>';
    box.innerHTML = html + "</tbody></table>";
    applyBook3D();
    return;
  }
  const q = i ? quoteOf(i.name) : null;
  box.innerHTML = q && Number(q.has) !== 0
    ? '<table><tbody><tr class="buy"><td>' + t("bid1") + '</td><td>' + f(q.bid) + '</td><td>' + fmt(q.bid_qty) +
      '</td></tr><tr class="sell"><td>' + t("ask1") + '</td><td>' + f(q.ask) + '</td><td>' + fmt(q.ask_qty) +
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
  if (!has(P.MARKET)) return;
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
        ? '<div class="pos-act"><button class="sm" onclick="closePos(' + p.name + ',\'' + esc(acctId) + '\',' + qty + ',' + side +
          ')">' + t("posClose") + '</button><button class="sm" onclick="reversePos(' + p.name + ',\'' + esc(acctId) + '\',' + qty +
          ',' + side + ')">' + t("posReverse") + '</button></div>' : "";
      return "<tr><td>" + esc(instLabel(instrMap[String(p.name)] || { name: p.name })) + "</td><td>" + esc(acctId) +
        "</td><td>" + fmt(today) + "</td><td>" + fmt(yday) + "</td><td>" + px6(p.avg_px) + '</td><td class="' +
        (Number(p.unrealized) < 0 ? "down" : Number(p.unrealized) > 0 ? "up" : "") + '">' + money(p.unrealized) +
        "</td><td>" + act + "</td></tr>";
    });
    $("pr_pos").innerHTML = rows.length ? rows.join("") : '<tr><td colspan="7" class="empty">' + t("flat") + "</td></tr>";
    if ($("pr_pos_foot")) $("pr_pos_foot").innerHTML = rows.length
      ? '<tr><th>' + t("posTotal") + '</th><td></td><td></td><td></td><td></td><td class="' +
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
        '%"></i></div></td><td>' + px6(o.px) + "</td></tr>";
    }).join("") : '<tr><td colspan="8" class="empty">' + t("noOrders") + "</td></tr>";
    if ($("pr_ordmeta")) $("pr_ordmeta").textContent = rows.length + " " + t("contracts");
  }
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
    const q = i ? Math.abs(positionQty(i.name, $("pr_acct") ? $("pr_acct").value : "")) : 0;
    if (!q) { toast(t("flat"), false); return; }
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
}
function sendProductOrder(ev) {
  ev.preventDefault();
  const i = productSelected();
  const qty = num("pr_qty");
  if (!i) { toast(t("noInstrument"), false); return false; }
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  const raw = num("pr_px");
  const body = { name: Number(i.name), side: num("pr_side"), off: num("pr_off"), qty,
    px: raw > 0 ? Math.round(raw * 1e4) : 0, hedge: num("pr_hedge"), px_mode: num("pr_pxmode"), tif: num("pr_tif") };
  const acct = $("pr_acct") ? $("pr_acct").value : "";
  if (acct) body.acct = acct;
  call("/api/order", body, t("order"));
  return false;
}
function gotoProductChart() {
  const i = productSelected();
  if (!i) return;
  selectSymbol(i.name);
  showTab("market");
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
  renderCreditTicket();
}
function renderCreditTicket() {
  const sel = $("cr_name");
  if (sel && instruments.length && (!sel.options.length || !sel.options[0].value)) {
    sel.innerHTML = instruments.length ? instruments.map((i) =>
      '<option value="' + i.name + '">' + esc(instLabel(i)) + " · " + esc(clsName(i.class)) + "</option>").join("")
      : '<option value="">-</option>';
  }
  const biz = num("cr_biz");
  const side = (biz === 1 || biz === 3 || biz === 5) ? 1 : 2;
  if ($("cr_side")) $("cr_side").value = side === 1 ? t("buy") : t("sell");
  if ($("cr_acct")) localStorage.setItem("pitlane_credit_acct", $("cr_acct").value);
}
function sendCreditOrder(ev) {
  ev.preventDefault();
  const qty = num("cr_qty");
  const name = num("cr_name");
  if (!(name > 0)) { toast(t("noInstrument"), false); return false; }
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  const biz = num("cr_biz");
  const side = (biz === 1 || biz === 3 || biz === 5) ? 1 : 2;
  const raw = num("cr_px");
  const body = { name, side, off: 0, qty, biz, px: raw > 0 ? Math.round(raw * 1e4) : 0, px_mode: 0, tif: 0 };
  const acct = $("cr_acct") ? $("cr_acct").value : "";
  if (acct) body.acct = acct;
  call("/api/order", body, t("creditTicket"));
  return false;
}

// The ticket searches the counter catalog (fetched by the trading gateway) and
// falls back to the configured names when the catalog is unavailable. An empty
// or purely numeric query stays local; anything else is a fuzzy server search,
// so typing "au 2612" or "黄金" lists the matching candidates.
let findTimer = 0;
let findSeq = 0;
function fillDirectName() {
  const q = (($("d_find") && $("d_find").value) || "").trim();
  if (!q || /^\d+$/.test(q)) {
    clearTimeout(findTimer);
    renderLocalNames();
    return;
  }
  clearTimeout(findTimer);
  findTimer = setTimeout(() => searchInstruments(q), 180);
}
function renderLocalNames() {
  const sel = $("d_name");
  if (!sel) return;
  if (!instruments.length) {
    sel.innerHTML = symbols.length
      ? symbols.map((s) => '<option value="' + s.name + '">' + esc(s.code || s.name) + " · #" + s.name +
          '</option>').join("")
      : '<option value="1">#1</option>';
    return;
  }
  const cur = sel.value;
  const q = (($("d_find") && $("d_find").value) || "").trim().toLowerCase();
  const list = instruments.filter((i) => !q || String(i.name) === q ||
    (i.code || "").toLowerCase().indexOf(q) >= 0);
  if (!list.length) { sel.innerHTML = '<option value="0">-</option>'; return; }
  sel.innerHTML = list.map((i) =>
    '<option value="' + i.name + '">' + (i.code ? esc(i.code) + " · #" + i.name : "#" + i.name) +
    '</option>').join("");
  if (cur && list.some((i) => String(i.name) === cur)) sel.value = cur;
  else sel.value = String(list[0].name);
}
async function searchInstruments(q) {
  const seq = ++findSeq;
  try {
    const r = await api("/api/instruments/search?q=" + encodeURIComponent(q) + "&limit=20");
    if (!r.ok) { renderLocalNames(); return; }
    const j = await r.json();
    if (seq !== findSeq) return;
    // Paper mode has no counter catalog; keep filtering the configured names.
    if (!j.ready) { renderLocalNames(); return; }
    renderCandidates(j.matches || []);
  } catch (e) { renderLocalNames(); }
}
function renderCandidates(list) {
  const sel = $("d_name");
  if (!sel) return;
  if (!list.length) { sel.innerHTML = '<option value="0">-</option>'; return; }
  sel.innerHTML = list.map((m) => {
    const bits = [];
    if (m.code) bits.push(m.code); else if (m.name) bits.push("#" + m.name);
    if (m.label && m.label !== m.code) bits.push(m.label);
    if (m.exchange) bits.push(m.exchange);
    const label = esc(bits.join(" · "));
    // A search hit that is not subscribed yet stays selectable: picking it
    // asks the feed to subscribe, and the quote arrives before the ticket is
    // used. The list itself never needs quotes.
    return '<option value="' + (m.name > 0 ? m.name : "sub:" + esc(m.code)) + '">' + label +
      (m.name > 0 ? "" : " · " + esc(t("subscribeHint"))) + '</option>';
  }).join("");
  const first = list.find((m) => m.name > 0) || list[0];
  if (first) sel.value = first.name > 0 ? String(first.name) : "sub:" + first.code;
}

let subPollSeq = 0;
async function subscribeInstrument(code) {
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
      const dn = $("d_name");
      if (!dn) return;
      for (const o of Array.from(dn.options)) {
        if (o.value === "sub:" + code) o.remove();
      }
      const opt = document.createElement("option");
      opt.value = String(hit.name);
      opt.textContent = code;
      dn.appendChild(opt);
      dn.value = String(hit.name);
      lastDepthAt = 0;
      loadDepth();
      estTicket();
      renderTradeQuotes();
      lastQuotesAt = 0;
      loadQuotes();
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
  if (!d || ((!d.bids || !d.bids.length) && (!d.asks || !d.asks.length))) {
    box.innerHTML = '<div class="empty">' + t("depthEmpty") + "</div>";
    if ($("d_depth_meta")) $("d_depth_meta").textContent = "-";
    return;
  }
  let html = '<table><thead><tr><th>' + t("offset") + '</th><th>' + t("px") + '</th><th>' +
    t("qty") + '</th></tr></thead><tbody>';
  for (let i = d.asks.length - 1; i >= 0; --i) {
    html += '<tr class="sell"><td>' + t("sell") + (i + 1) + '</td><td>' + f(d.asks[i][0]) +
      '</td><td>' + d.asks[i][1] + '</td></tr>';
  }
  html += '<tr class="mid"><td colspan="3">' + f(d.last) + '</td></tr>';
  for (let i = 0; i < d.bids.length; ++i) {
    html += '<tr class="buy"><td>' + t("buy") + (i + 1) + '</td><td>' + f(d.bids[i][0]) +
      '</td><td>' + d.bids[i][1] + '</td></tr>';
  }
  box.innerHTML = html + '</tbody></table>';
  if ($("d_depth_meta")) {
    const parts = [instLabel({ name: d.name, code: d.code })];
    if (d.status) parts.push(d.status);
    if ((d.upper || 0) > 0 || (d.lower || 0) > 0) {
      parts.push(t("upper") + " " + f(d.upper) + " / " + t("lower") + " " + f(d.lower));
    }
    $("d_depth_meta").textContent = parts.join(" · ");
  }
}
// Paper mode has no CTP depth book, so show the best bid/ask from the quote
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
        " · " + esc(a.ccy) + " " + money(a.cash) + '</option>').join("")
    : '<option value="">-</option>';
  if (cur && accounts.some((a) => a.id === cur)) sel.value = cur;
  const saved = localStorage.getItem("pitlane_acct");
  if (saved && accounts.some((a) => a.id === saved)) sel.value = saved;
  renderAcctKpis();
  fillAcctSelect($("pr_acct"), "pitlane_acct");
  fillAcctSelect($("cr_acct"), "pitlane_credit_acct");
  if (isProductTab(tab)) { renderProductQuotes(); renderProductStatus(); prEstTicket(); }
  if (tab === "credit") renderCreditPage();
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

function drawCandles(cv, bars) {
  const { g, w, h } = prep(cv);
  const padL = 6, padR = 70, padT = 8, padB = 18;
  if (!bars || !bars.length) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("noData"), 10, 20);
    return;
  }
  let lo = Infinity, hi = -Infinity;
  bars.forEach((b) => { lo = Math.min(lo, b.l); hi = Math.max(hi, b.h); });
  if (hi === lo) { hi += 1; lo -= 1; }
  const iw = w - padL - padR, ih = h - padT - padB;
  const x = (i) => padL + iw * (i + 0.5) / bars.length;
  const y = (v) => padT + ih * (1 - (v - lo) / (hi - lo));
  const cw = Math.max(1, Math.min(9, iw / bars.length * 0.7));

  g.strokeStyle = "#1e252e";
  g.fillStyle = "#5b6875";
  for (let k = 0; k <= 4; ++k) {
    const v = lo + (hi - lo) * k / 4;
    const yy = Math.round(y(v)) + 0.5;
    g.beginPath(); g.moveTo(padL, yy); g.lineTo(w - padR, yy); g.stroke();
    g.fillText(px6(v), w - padR + 6, yy + 3);
  }
  bars.forEach((b, i) => {
    const up = b.c >= b.o;
    g.strokeStyle = g.fillStyle = up ? "#3fb950" : "#f85149";
    const xx = Math.round(x(i)) + 0.5;
    g.beginPath(); g.moveTo(xx, y(b.h)); g.lineTo(xx, y(b.l)); g.stroke();
    const top = y(Math.max(b.o, b.c));
    const bot = y(Math.min(b.o, b.c));
    g.fillRect(xx - cw / 2, top, cw, Math.max(1, bot - top));
  });
  g.fillStyle = "#5b6875";
  g.fillText(new Date(bars[0].t / 1000).toLocaleTimeString(), padL, h - 5);
  g.fillText(new Date(bars[bars.length - 1].t / 1000).toLocaleTimeString(), w - padR - 58, h - 5);
}

function drawTicks(cv, ticks) {
  const { g, w, h } = prep(cv);
  const padL = 6, padR = 70, padT = 8, padB = 18;
  if (!ticks || !ticks.length) {
    g.fillStyle = "#8b98a7";
    g.fillText(t("noData"), 10, 20);
    return;
  }
  let lo = Infinity, hi = -Infinity;
  ticks.forEach((k) => { lo = Math.min(lo, k.bid, k.ask, k.px); hi = Math.max(hi, k.bid, k.ask, k.px); });
  if (hi === lo) { hi += 1; lo -= 1; }
  const iw = w - padL - padR, ih = h - padT - padB;
  const x = (i) => padL + iw * i / Math.max(1, ticks.length - 1);
  const y = (v) => padT + ih * (1 - (v - lo) / (hi - lo));
  g.strokeStyle = "#1e252e"; g.fillStyle = "#5b6875";
  for (let k = 0; k <= 3; ++k) {
    const v = lo + (hi - lo) * k / 3;
    const yy = Math.round(y(v)) + 0.5;
    g.beginPath(); g.moveTo(padL, yy); g.lineTo(w - padR, yy); g.stroke();
    g.fillText(px6(v), w - padR + 6, yy + 3);
  }
  const line = (key, color) => {
    g.strokeStyle = color; g.beginPath();
    ticks.forEach((k, i) => { const yy = y(k[key]); i ? g.lineTo(x(i), yy) : g.moveTo(x(i), yy); });
    g.stroke();
  };
  line("px", "#d7dde5");
  line("bid", "#3fb950");
  line("ask", "#f85149");
}

function renderMarketStats(bars, last) {
  const box = $("m_stats");
  if (!box) return;
  if (!bars || !bars.length) { box.innerHTML = ""; return; }
  let hi = -Infinity, lo = Infinity, vol = 0;
  bars.forEach((b) => { hi = Math.max(hi, b.h); lo = Math.min(lo, b.l); vol += Number(b.v) || 0; });
  const first = bars[0], end = bars[bars.length - 1];
  const chg = first.o ? (end.c - first.o) / Math.abs(first.o) : 0;
  const cls = chg > 0 ? "chg-up" : chg < 0 ? "chg-down" : "";
  const cell = (l, v, c) => '<div class="st"><div class="l">' + esc(l) + '</div><div class="v ' +
    (c || "") + '">' + v + "</div></div>";
  box.innerHTML =
    cell(t("openPx"), px6(first.o)) +
    cell(t("highPx"), px6(hi)) +
    cell(t("lowPx"), px6(lo)) +
    cell(t("last"), last ? px6(last.px) : px6(end.c), cls) +
    cell(t("changePpm"), (chg * 100).toFixed(2) + "%", cls) +
    cell(t("tickCount"), fmt(vol)) +
    cell(t("dtRows"), fmt(bars.length));
}

async function loadSeries() {
  if (!has(P.MARKET)) return;
  const name = $("m_symbol").value || "1";
  const tf = $("m_tf").value;
  localStorage.setItem("pitlane_tf", tf);
  updateMarketMeta();
  try {
    const r = await api("/api/series?name=" + name + "&tf_ms=" + tf + "&limit=240");
    if (r.ok) {
      const j = await r.json();
      drawCandles($("m_chart"), j.bars || []);
      renderMarketStats(j.bars || [], j.last);
      if (j.last) {
        $("m_last").textContent = t("last") + " " + px6(j.last.px) + "  " + px6(j.last.bid) + "/" + px6(j.last.ask);
      }
    }
    const src = $("m_src").value;
    const url = src === "tape" ? "/api/history?name=" + name + "&limit=300"
                               : "/api/ticks?name=" + name + "&limit=300";
    const rt = await api(url);
    if (rt.ok) { const jt = await rt.json(); drawTicks($("m_tick"), jt.ticks || []); }
  } catch (e) { /* keep polling */ }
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
  $("k_equity").textContent = money(r.equity);
  $("k_net").textContent = fmt(r.net_qty);
  $("k_real").textContent = money(r.realized);
  $("k_unreal").textContent = money(r.unrealized);
  $("k_dd").textContent = money(r.drawdown);
  $("k_dd").className = "v" + (r.drawdown > 0 ? " bad" : "");
  $("k_turn").textContent = money(r.turnover);
  $("k_fill").textContent = fmt(c.fills) + " / " + fmt(c.rejects);
  $("k_rate").textContent = fmt(c.orders_1s);
  $("k_rej").textContent = fmt(c.reject_ppm);
  $("k_quotes").textContent = fmt(c.quotes);
  $("k_peak").textContent = money(r.peak);
  $("k_fees").textContent = money(r.fees);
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
    return '<tr><td>' + p.name + '</td><td>' + esc(acctId) + '</td><td>' + fmt(today) + '</td><td>' + fmt(yday) +
      '</td><td>' + px6(p.avg_px) + '</td><td>' + money(p.realized) + '</td><td class="' +
      (Number(p.unrealized) < 0 ? "down" : Number(p.unrealized) > 0 ? "up" : "") + '">' + money(p.unrealized) +
      '</td><td>' + act + '</td></tr>';
  });
  $("pos").innerHTML = posRows.length ? posRows.join("") : '<tr><td colspan="8" class="empty">' + t("flat") + '</td></tr>';
  const foot = $("pos_foot");
  if (foot) foot.innerHTML = posRows.length
    ? '<tr><th>' + t("posTotal") + '</th><td></td><td>' + fmt(sumToday) + '</td><td>' + fmt(sumYday) +
      '</td><td></td><td>' + money(sumReal) + '</td><td class="' + (sumUnreal < 0 ? "down" : sumUnreal > 0 ? "up" : "") +
      '">' + money(sumUnreal) + '</td><td></td></tr>' : "";

  const rows = (j.orders || []).slice().reverse();
  const opened = rows.filter((o) => o.phase !== 5 && o.phase !== 6 && o.phase !== 7).length;
  if ($("ord_meta")) $("ord_meta").textContent = rows.length + " · " + t("working") + " " + opened;
  if ($("ord_cancel_all")) $("ord_cancel_all").disabled = !has(P.RISKCTL) || !rows.length;
  $("orders").innerHTML = rows.length ? rows.map((o) => {
    const qty = Number(o.qty) || 0, filled = Number(o.filled) || 0;
    const pct = qty > 0 ? Math.max(0, Math.min(100, Math.round(filled * 100 / qty))) : 0;
    const sideCls = o.side === 1 ? "up" : o.side === 2 ? "down" : "";
    return '<tr><td>' + o.tag + '</td><td>' + o.name + '</td><td class="' + sideCls + '">' +
      (o.side === 1 ? t("buy") : o.side === 2 ? t("sell") : o.side) + '</td><td>' +
      (PHASE[o.phase] ? t(PHASE[o.phase]) : o.phase) +
      (Number(o.src) === 1 ? ' <span class="pill">AUTO</span>' : '') + '</td><td>' + fmt(qty) + '</td><td>' + fmt(filled) +
      '</td><td><div class="fillbar"><i class="' + (pct >= 100 ? "full" : "") + '" style="width:' + pct +
      '%"></i></div></td><td>' + px6(o.px) + '</td><td>' + Math.round(o.ts / 1000) + '</td></tr>';
  }).join("") : '<tr><td colspan="9" class="empty">' + t("noOrders") + '</td></tr>';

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
    const BITS = [[1, "cpu"], [2, "mem"], [4, "disk"], [8, "fds"], [16, "beat"]];
    const bits = BITS.filter((b) => (Number(j.bits) & b[0]) !== 0).map((b) => b[1]);
    if ($("h_bits")) $("h_bits").textContent = bits.length ? bits.join(",") : "-";
    if ($("h_fds")) $("h_fds").textContent = fmt(j.fds);
    if ($("h_disk")) $("h_disk").textContent = (Number(j.disk_used_ppm) / 1e4).toFixed(1) + "%";
    if ($("h_net")) $("h_net").textContent = rate(j.rx_bps) + " / " + rate(j.tx_bps);
    if ($("h_beat")) $("h_beat").textContent = (Number(j.heartbeat_us) / 1000).toFixed(0) + " ms";
    if ($("h_up")) $("h_up").textContent = Math.round(Number(j.uptime_s) / 3600) + " h";
  } catch (e) { /* keep polling */ }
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
  try {
    if (Date.now() - lastSysAt >= 2000) {
      lastSysAt = Date.now();
      loadSystem();
      if (tab === "strategies") { loadStrategies(); loadPair(); }
      else if (tab === "trade") loadPair();
      else if (tab === "risk") loadCredit();
      else if (tab === "research") loadResearch();
      else if (tab === "backtest") loadBacktest();
      else if (tab === "data" && Date.now() - lastTapeAt >= 5000) { lastTapeAt = Date.now(); refreshTapeMeta(); }
    }
    if (has(P.MARKET)) {
      const r = await api("/api/status");
      if (r.ok) renderStatus(await r.json());
      if (tab === "market" || tab === "trade" || isProductTab(tab)) loadQuotes();
      if (tab === "ah") loadAh();
      if (isProductTab(tab)) loadProductDepth();
      if (tab === "market") loadSeries();
      if (tab === "trade") {
        loadDepth();
        if (Date.now() - lastAutoAt >= 1000) { lastAutoAt = Date.now(); loadAuto(); }
      }
    }
    if (has(P.RISKVIEW) && (tab === "risk" || tab === "trade")) loadAlarms();
    if (has(P.OPSVIEW) && tab === "ops") {
      const e = await api("/api/events?since=" + cursor);
      if (e.ok) renderEvents(await e.json());
      loadGateways();
      loadCtp();
      loadHops();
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
  const ev = j.events || [];
  if (!ev.length) return;
  cursor = Math.max(cursor, j.cursor || 0);
  const head = ev.slice().reverse().slice(0, 20);
  $("events").innerHTML = head.map((e) =>
    '<tr><td>' + e.seq + '</td><td>' + e.kind + '</td><td>' + e.msg + '</td><td>' +
    Math.round(e.ts / 1000) + '</td></tr>').join("");
}

/* ---------- alarms ---------- */
function resetAlarms() {
  alarms = [];
  latestAlarm = null;
  alarmCursor = 0;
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
    if (!list.length) return;
    latestAlarm = list[list.length - 1];
    alarms = list.slice().reverse().concat(alarms).slice(0, 20);
    renderAlarms();
    renderAlarmBanner();
  } catch (e) { /* keep polling */ }
}
function renderAlarms() {
  const tb = $("alarms");
  if (!tb) return;
  tb.innerHTML = alarms.length ? alarms.slice(0, 20).map((a) =>
    '<tr><td>' + hhmmss(a.ts) + '</td><td class="sev-' + esc(a.sev) + '">' + esc(a.sev) + '</td><td>' + esc(a.kind) +
    '</td><td>' + esc(a.env) + '</td><td class="txt">' + esc(a.text) + '</td></tr>').join("")
    : '<tr><td colspan="5" class="empty">' + t("noAlarms") + '</td></tr>';
}
function renderAlarmBanner() {
  const el = $("alarm_banner");
  if (!el) return;
  if (!latestAlarm) { el.className = "card span12 alarm hidden"; el.textContent = ""; return; }
  const a = latestAlarm;
  el.className = "card span12 alarm " + (a.sev === "critical" ? "critical" : a.sev === "warn" ? "warn" : "info");
  el.textContent = hhmmss(a.ts) + " · " + a.kind + " · " + a.text;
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
    return '<div class="card"><h2>' + t("acct") + ' ' + esc(a.id) +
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
  const el = $("sys_strip");
  if (!el || !sys) return;
  const j = sys, gw = j.gateways || {}, st = j.strategies || {},
        rs = j.research || {}, bt = j.backtest || {};
  const stateTxt = t(STATE[j.state] || "init") + (j.halted ? " · " + t("halted") : "");
  const stateCls = (j.halted || j.state === 3) ? "bad-ink" : j.state === 1 ? "ok-ink" : "";
  const mdtd = (j.md_up ? "MD ✓" : "MD ✗") + " / " + (j.td_up ? "TD ✓" : "TD ✗");
  const gwTxt = fmt(gw.running) + " / " + fmt(gw.total) +
    (Number(gw.failed) ? ' <span class="bad-ink">✗' + fmt(gw.failed) + "</span>" : "");
  el.innerHTML =
    kpi(t("state"), '<span class="' + stateCls + '">' + esc(stateTxt) + "</span>") +
    kpi(t("mdTd"), '<span class="' + (j.md_up && j.td_up ? "ok-ink" : "bad-ink") + '">' + esc(mdtd) + "</span>") +
    kpi(t("gateways"), gwTxt) +
    kpi(t("tabStrategies"), fmt(st.running) + " / " + fmt(st.total)) +
    kpi(t("tabResearch"), esc(jobName(rs.state)) + " · " + fmt(rs.rows || 0)) +
    kpi(t("tabBacktest"), esc(jobName(bt.state)) + (Number(bt.id) ? " #" + fmt(bt.id) : ""));
  renderPre(j.pre);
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
    '<div class="sub">flow</div><div>' + esc(accts || "-") + "</div>";
}

async function loadStrategies() {
  if (!has(P.MARKET)) return;
  try {
    const r = await api("/api/strategies");
    if (!r.ok) return;
    const j = await r.json();
    strategies = j.strategies || [];
    renderStrategies();
  } catch (e) { /* keep polling */ }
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
    tb.innerHTML = '<tr><td colspan="15" class="empty">' + t("noData") + '</td></tr>';
    return;
  }
  tb.innerHTML = strategies.map((s) => {
    const act = (a, key, cls) => '<button class="sm' + (cls ? " " + cls : "") + '" data-act="' + a +
      '" data-id="' + esc(s.id) + '">' + t(key) + '</button>';
    const btns = [];
    if (s.state !== 1) btns.push(act("start", "start"));
    if (s.state === 1) btns.push(act("pause", "pause"));
    if (s.state === 2) btns.push(act("resume", "resume"));
    if (s.state !== 3) btns.push(act("stop", "stop"));
    btns.push(act("remove", "delete", "bad"));
    return '<tr><td>' + esc(s.id) + '</td><td>' + esc(stratName(s)) + '</td><td>' + esc(kindName(s.kind)) +
      '</td><td>' + fmt(s.window) + '</td><td>' + esc(signName(s.sign)) + '</td><td title="' +
      esc(s.threshold_ppm) + '">' + pctPpm(s.threshold_ppm, 4) + '</td><td>' + esc(acctLabel(s.acct)) +
      '</td><td>' + (Number(s.kind) === 9 ? fmt(s.instrument) + "/" + fmt(s.instrument_b) : fmt(s.instrument)) +
      '</td><td>' + fmt(s.factor) + '</td><td>' + fmt(s.position) +
      '</td><td>' + fmt(s.signals) + '</td><td>' + fmt(s.orders) + '</td><td' +
      (Number(s.rejects) ? ' class="bad-ink"' : '') + '>' + fmt(s.rejects) + '</td><td class="txt">' +
      esc(s.note || "") + '</td><td>' + btns.join(" ") + '</td></tr>';
  }).join("");
  tb.querySelectorAll("button[data-act]").forEach((b) => {
    b.onclick = () => strategyAction(b.dataset.act, b.dataset.id, b);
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
    tb.innerHTML = '<tr><td colspan="10" class="empty">' + t("noData") + '</td></tr>';
    return;
  }
  tb.innerHTML = rows.map((p) =>
    '<tr><td>' + esc(p.id) + '</td><td>' + esc(p.state_name) + '</td><td>' + fmt(p.name_a) + '/' +
    fmt(p.name_b) + '</td><td>' + fmt(p.z_ppm) + '</td><td>' + fmt(p.spread) + '</td><td>' +
    fmt(p.pos_a) + '/' + fmt(p.pos_b) + '</td><td>' + fmt(p.rounds) + '</td><td>' + fmt(p.wins) +
    '/' + fmt(p.losses) + '</td><td' + (Number(p.realized) < 0 ? ' class="bad-ink"' : '') + '>' +
    fmt(p.realized) + '</td><td>' + fmt(p.timeouts) + '/' + fmt(p.stop_hits) + '</td></tr>').join("");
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
    return '<tr><td>' + fmt(p.id) + '</td><td>' + esc(t(PKG_STATE_KEY[p.state_name] || "pkgState")) + '</td><td>' +
      fmt(p.name_a) + '/' + fmt(p.name_b) + '</td><td>' + fmt(p.qty_a) + '/' + fmt(p.qty_b) + '</td><td>' +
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
  const sel = $("cr_acct");
  if (sel) {
    const want = sel.value;
    sel.innerHTML = rows.map((a) => '<option value="' + a.acct + '">' + esc(a.id) + '</option>').join("");
    if (want) sel.value = want;
  }
}
async function setCredit(ev) {
  ev.preventDefault();
  const res = await call("/api/credit", {
    action: "set",
    acct: Number($("cr_acct").value || 0),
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
  const acct = Number($("cr_acct").value || 0);
  if (!acct) return;
  const res = await call("/api/credit", { action: "clear", acct }, t("creditClear"));
  if (res.ok) loadCredit();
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
    card("kind", esc(kindName(b.kind))) +
    card("window", fmt(b.window)) +
    card("horizon", fmt(b.horizon)) +
    card("sign", esc(signName(b.sign))) +
    card("threshold", '<span title="' + esc(b.threshold_ppm) + '">' + pctPpm(b.threshold_ppm, 4) + "</span>") +
    card("samples", fmt(b.n)) +
    card("ic", r6(b.ic, 4)) +
    card("rankIC", r6(b.rank_ic, 4)) +
    card("hit", pctPpm(b.hit, 2)) +
    card("rsTurnover", r6(b.turnover, 4)) +
    card("score", r6(b.score, 4));
  setPill("rs_status", j.state || "idle");
  const pill = $("rs_status");
  if (pill) pill.title = j.note || "";
  const rows = (j.rows || []).slice(0, 20);
  tb.innerHTML = rows.length ? rows.map((r) =>
    '<tr><td>' + esc(kindName(r.kind)) + '</td><td>' + fmt(r.window) + '</td><td>' + fmt(r.horizon) +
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
    return backtest;
  } catch (e) { return null; }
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
    kpi(t("btMaxDd"), metric("max_dd_ppm", (v) => pctPpm(v, 4))) +
    kpi(t("btWin"), metric("win_ppm", (v) => pctPpm(v, 2))) +
    kpi(t("turnover"), metric("turnover", money)) +
    kpi(t("fees"), metric("fees", money)) +
    kpi(t("btNetPnl"), '<span class="' + tint(j.net_pnl) + '">' + metric("net_pnl", money) + "</span>") +
    kpi(t("btTrades"), metric("trades", fmt));
  setPill("bt_status", j.state || "idle");
  const pill = $("bt_status");
  if (pill) pill.title = j.note || "";
  const curve = j.curve || [];
  drawCurve($("bt_equity"), curve, "eq", "#58a6ff");
  drawCurve($("bt_dd"), curve, "dd", "#f85149");
}
async function runBacktest(ev) {
  ev.preventDefault();
  const btn = ev.target.querySelector('button[type="submit"]');
  if (btn) btn.disabled = true;
  try {
    const cash = Number($("bt_cash").value || 0);
    const res = await call("/api/backtest", {
      tape: ($("bt_tape").value || "").trim(),
      name: num("bt_name"),
      kind: num("bt_kind"),
      window: num("bt_window"),
      sign: num("bt_sign"),
      threshold_ppm: num("bt_threshold"),
      qty: num("bt_qty"),
      fee_ppm: num("bt_fee"),
      cash: Math.round(cash * 1e6)
    }, t("backtestRun"));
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
const tapeEmptyKey = () => (tapeMeta && tapeMeta.kind && tapeMeta.kind !== "block") ? "dtNeedBlock" : "noData";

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

async function loadTape() {
  if (!has(P.MARKET)) return;
  const path = tapePath();
  if (!path) { $("dt_err").textContent = t("dtNoPath"); return; }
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
  if (!tapeMeta || tapeMeta.kind !== "block") {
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

function renderTapeRows(ticks, start, total) {
  const tb = $("dt_rows");
  if (!tb) return;
  const rows = ticks || [];
  tb.innerHTML = rows.length ? rows.map((k) =>
    "<tr><td>" + fmt(k.ts) + "</td><td>" + px6(k.bid) + "</td><td>" + px6(k.ask) + "</td><td>" + px6(k.last) +
    "</td><td>" + fmt(k.bid_qty) + "</td><td>" + fmt(k.ask_qty) + "</td></tr>").join("")
    : '<tr><td colspan="6" class="empty">' + t(tapeEmptyKey()) + "</td></tr>";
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
  if (!has(P.MARKET) || !tapeMeta || tapeMeta.kind !== "block") { renderTapeCols([]); return; }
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

async function loadGateways() {
  if (!has(P.OPSVIEW)) return;
  try {
    const r = await api("/api/gateways");
    if (!r.ok) return;
    const j = await r.json();
    const gws = j.gateways || [];
    let up = 0;
    gws.forEach((g) => { if (g.state === "running") ++up; });
    $("o_gw").textContent = up + " / " + gws.length;
    const live = isLive();
    $("gw_summary").textContent = t("gwTest") + " " + (live ? "—" : up + "/" + gws.length) + " " + t("gwUp") +
      "  ·  " + t("gwLive") + " " + (live ? up + "/" + gws.length : "—") + " " + t("gwUp");
    if (tab !== "ops") return;
    const can = has(P.GATEWAY);
    $("gws").innerHTML = gws.length ? gws.map((g) => {
      const ms = g.since ? Math.max(0, Date.now() - Math.round(g.since / 1000)) : 0;
      const act = can
        ? (g.state === "running"
            ? '<button class="sm bad" onclick="gw(\'stop\',\'' + g.id + '\')">' + t("stopGw") + '</button>'
            : '<button class="sm" onclick="gw(\'start\',\'' + g.id + '\')"' + (g.available ? '' : ' disabled') + '>' +
              (g.available ? t("start") : t("notAvailable")) + '</button>')
        : "-";
      return '<tr><td>' + g.id + '</td><td>' + g.kind + '</td><td>' + g.adapter + '</td><td>' + g.acct +
        '</td><td' + (g.env === "live" ? ' class="bad-ink"' : '') + '>' + esc(g.env) + '</td><td>' + g.state +
        (g.note ? ' <span class="hint">(' + g.note + ')</span>' : '') + '</td><td>' +
        (g.auto ? t("yes") : t("no")) + '</td><td>' + Math.round(ms / 1000) + 's</td><td>' + act + '</td></tr>';
    }).join("") : '<tr><td colspan="9" class="empty">' + t("gwNone") + '</td></tr>';
  } catch (e) { /* keep */ }
}

async function gw(action, id) {
  await call("/api/gateway", { action, id }, (action === "start" ? t("start") : t("stopGw")) + " " + id);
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
  const body = { action: "add", user: $("u_name").value, password: $("u_pass").value, role: $("u_role").value };
  call("/api/user", body, t("addUser")).then((res) => {
    if (res.ok) { $("u_name").value = ""; $("u_pass").value = ""; loadUsers(); }
  });
  return false;
}

function resetPass(ev) {
  ev.preventDefault();
  const body = { action: "password", user: $("p_name").value, password: $("p_pass").value };
  call("/api/user", body, t("resetPass")).then((res) => {
    if (res.ok) { $("p_name").value = ""; $("p_pass").value = ""; }
  });
  return false;
}

/* ---------- counter ledger ---------- */
// The counter snapshot is polled at a slower cadence than the status board
// because the CTP adapter refreshes it every five seconds.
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
    '<tr><td>' + fmt(a.acct) + '</td><td>' + tier(a) + '</td><td>' + yuan(a.dynamic_equity) +
    '</td><td>' + yuan(a.available_cash) + '</td><td>' + yuan(a.margin) + '</td><td>' + yuan(a.frozen_cash) +
    '</td><td>' + yuan(a.credit) + '</td><td>' + yuan(a.realized_pnl) + '</td><td>' + yuan(a.unrealized_pnl) +
    '</td><td>' + yuan(a.accumulated_fee) + '</td></tr>').join("")
    : '<tr><td colspan="10" class="empty">' + t("noneLedger") + '</td></tr>';
  const ps = j.positions || [];
  tp.innerHTML = ps.length ? ps.map((p) => {
    const short = p.direction === "short";
    return '<tr><td>' + fmt(p.acct) + '</td><td>' + p.name + '</td><td>' + dir(p.direction) + '</td><td>' +
      fmt(p.total) + '</td><td>' + fmt(short ? p.today_sell : p.today_buy) + '</td><td>' +
      fmt(short ? p.yesterday_sell : p.yesterday_buy) + '</td><td>' + fmt(p.sellable) + '</td><td>' +
      fmtPx(p.avg_open_px) + '</td><td>' + fmtPx(p.last_px) + '</td><td>' + yuan(p.margin) + '</td><td>' +
      yuan(p.unrealized_pnl) + '</td><td>' + yuan(p.realized_pnl) + '</td><td>' + yuan(p.commission) +
      '</td></tr>';
  }).join("")
    : '<tr><td colspan="13" class="empty">' + t("noneLedger") + '</td></tr>';
}

/* ---------- ctp / perf / ops extensions ---------- */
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

async function loadCtp() {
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
    }).join("") : '<tr><td colspan="8" class="empty">无实时 CTP 行情</td></tr>';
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

async function loadFlame() {
  try {
    const r = await api("/api/perf/flame");
    if (!r.ok) return;
    const j = await r.json();
    $("pf_folded").textContent = j.folded ? j.folded : "(空)";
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
  await call("/api/control", { action }, t(ACTION[action] || action));
}

function orderBody() {
  const acct = $("d_acct").value;
  return acct ? { acct } : {};
}

function sendOrder(ev) {
  ev.preventDefault();
  const raw = num("d_px");
  const qty = num("d_qty");
  const name = num("d_name");
  if (!(qty >= 1)) { toast(t("qtyPositive"), false); return false; }
  if (!(name > 0)) { toast(t("noInstrument"), false); return false; }
  const side = num("d_side");
  if ($("d_confirm") && $("d_confirm").checked) {
    const px = raw > 0 ? raw.toFixed(4) : t("pxOpp") || "opponent";
    if (!confirm(t("sendBtn") + " " + name + " " + (side === 1 ? t("buy") : t("sell")) + " " + qty + " @ " + px + "?"))
      return false;
  }
  const body = Object.assign({ name, side, off: num("d_off"), qty,
    px: raw > 0 ? Math.round(raw * 1e4) : 0,
    hedge: num("d_hedge"), px_mode: num("d_pxmode"), tif: num("d_tif") }, orderBody());
  call("/api/order", body, t("order"));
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
  return Object.assign({ name: num("u_name"), long_qty: num("u_long"), short_qty: num("u_short"),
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

for (let i = 0; i < 3; ++i) {
  const row = document.createElement("div");
  row.className = "leg";
  row.innerHTML = '<span class="n">' + (i + 1) + '</span>' +
    '<input class="bname" type="number" min="0" value="' + (i === 0 ? 1 : 0) + '" title="' + t("name") + '">' +
    '<input class="btarget" type="number" value="0" title="' + t("qty") + '">';
  $("legs").appendChild(row);
}
addNetRow(0, 0, 1, 1, 1);
addNetRow(0, 0, 1, 2, 1);
addNetRow(0, 0, 1, 1, 1);

window.addEventListener("resize", () => {
  if (tab === "market" && me) loadSeries();
  else if (tab === "backtest" && me) renderBacktest();
});

$("l_mode").value = localStorage.getItem("pitlane_mode") === "live" ? "live" : "test";
const savedTf = localStorage.getItem("pitlane_tf");
if (savedTf && $("m_tf")) $("m_tf").value = savedTf;
if ($("d_find")) $("d_find").addEventListener("input", fillDirectName);
if ($("d_name")) $("d_name").addEventListener("change", () => {
  const picked = String($("d_name").value || "");
  if (picked.indexOf("sub:") === 0) {
    subscribeInstrument(picked.slice(4));
    return;
  }
  lastDepthAt = 0; loadDepth(); estTicket(); renderTradeQuotes();
});
if ($("d_side")) $("d_side").addEventListener("change", estTicket);
installKeys();
applyLang();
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
    fillSymbols,
    loadSymbols,
    loadInstruments,
    updateMarketMeta,
    instLabel,
    quoteOf,
    loadQuotes,
    loadAh,
    ahLabel,
    ahPct,
    renderAh,
    sortedQuotes,
    feedSpark,
    sparkSvg,
    drawEquityCurve,
    renderWatchlist,
    sortWatchlist,
    renderTradeQuotes,
    selectSymbol,
    selectTradeInstrument,
    marketSessionKey,
    updateClock,
    renderAcctKpis,
    positionQty,
    bumpQty,
    setQty,
    quickPrice,
    estTicket,
    closePos,
    reversePos,
    toggleHelp,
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
    prBumpQty,
    prSetQty,
    prQuickPrice,
    prEstTicket,
    sendProductOrder,
    gotoProductChart,
    loadCreditPage,
    creditSourceName,
    renderCreditPage,
    renderCreditTicket,
    sendCreditOrder,
    fillDirectName,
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
    drawCandles,
    drawTicks,
    renderMarketStats,
    loadSeries,
    renderStatus,
    loadHealth,
    rate,
    tick,
    renderEvents,
    resetAlarms,
    loadAlarms,
    renderAlarms,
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
    fillStratAcct,
    renderStrategies,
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
    strategyAction,
    addStrategy,
    loadResearch,
    renderResearch,
    runResearch,
    applyResearch,
    pollResearch,
    loadBacktest,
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
    loadCtp,
    loadHops,
    loadBaseline,
    captureBaseline,
    loadFlame,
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
    sendBasket,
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
    applyImport
});
