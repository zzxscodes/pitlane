// Multi-system console shell.
//
// Every tab shows all configured systems at once. The Systems tab is the
// unified control wall (per-system status, gateways, alarms and controls);
// every other tab mounts one complete embedded console panel per system, so a
// tab never hides a system behind a global selector and every operation is
// routed to the system that owns the panel or button.

const $ = (id) => document.getElementById(id);
const P = { MARKET:1, TRADE:2, RISKVIEW:4, RISKCTL:8, OPSVIEW:16, GATEWAY:32, USERS:64, AUDIT:128, CLEAR:256 };
const STATE = ["init", "running", "paused", "halted", "stopping"];
const TABS = ["systems", "ah", "strategies", "research", "backtest", "follow", "data", "trade",
              "product", "algo", "portfolio", "risk", "ops", "clear", "account"];
const CTRL_LABEL = { pause:"pause", resume:"resume", halt:"halt", resume_risk:"resumeRisk",
                     cancel_all:"cancelAll", reload:"reload", stop:"stop" };
const GATEWAY_LABEL = { start:"start", stop:"stopGw", restart:"restartGw" };

const I18N = {
  zh: {
    title: "pitlane 交易枢纽",
    user: "账号", password: "密码", mode: "模式", modeTestLong: "测试模式", modeLiveLong: "实盘模式",
    login: "登录", loginFailed: "登录失败", logout: "退出", sessionExpired: "会话已过期，请重新登录",
    tabSystems: "系统", tabAh: "跨市", tabStrategies: "策略", tabResearch: "研究",
    tabBacktest: "回测", tabFollow: "跟随", tabData: "数据", tabTrade: "交易", tabProduct: "品种交易", tabAlgo: "算法",
    tabPortfolio: "组合", tabCredit: "两融", tabRisk: "风控", tabOps: "运维", tabClear: "清算", tabAccount: "账号",
    init: "初始", running: "运行中", paused: "已暂停", halted: "已熔断", stopping: "停止中",
    sysFedTitle: "系统总览", sysFedReload: "重载系统配置",
    sysWallHint: "所有交易系统同时展示；状态、网关与风控操作会直接作用于对应系统，无需先切换系统。",
    sysFedOnline: "在线", sysFedOffline: "离线", sysFedError: "系统访问异常", sysFedLocal: "本机", localNode: "本机",
    refresh: "刷新", maximize: "放大", restore: "还原", state: "状态", mdTd: "MD / TD", quotes: "行情数",
    orders: "委托", fills: "成交", rejects: "拒绝", ordersTip: "引擎实际发往柜台的委托报送笔数（子单提交数）", fillsRejectsTip: "成交回报笔数 / 柜台拒单与本地风控、OMS 拒绝笔数", gateways: "网关", alarms: "告警", critical: "严重", processes: "进程",
    gwId: "标识", gwKind: "类型", gwAdapter: "适配器", gwAcct: "账户", gwEnv: "环境", gwState: "状态", gwAction: "操作",
    start: "启动", stopGw: "停止", restartGw: "重启", notAvailable: "不可用", noGateways: "当前模式下没有配置网关",
    pause: "暂停", resume: "恢复", cancelAll: "全撤", halt: "熔断", resumeRisk: "解除熔断", reload: "重载配置",
    stop: "停止系统", control: "系统控制", alarmConfirm: "确认", noAlarms: "暂无告警", sysNone: "未配置系统",
    jumpTrade: "交易", jumpRisk: "风控", jumpOps: "运维",
    requestFailed: "请求失败", sysReloaded: "系统配置已重载", confirmCancelAll: "确定撤销该系统全部在途委托？",
    confirmHalt: "确定熔断该系统？", confirmStop: "确定停止该系统？", working: "正在加载...",
    live: "实盘", test: "测试", env: "环境", ordersShort: "委托 / 成交 / 拒绝", members: "系统",
    procTitle: "进程与网关", procName: "进程", procRole: "角色 / 类型", procHealth: "状态",
    procPid: "PID", procConfig: "生效配置", procActions: "操作",
    procBuiltin: "内置进程", procUnmanaged: "非托管", stopProc: "停止", restartProc: "重启", config: "配置",
    noProcs: "没有可显示的进程", running: "运行中", stopped: "已停止", failed: "失败", missing: "缺失",
    disabled: "已停用", starting: "启动中", unknown: "未知",
    rolesTitle: "角色心跳", seatsTitle: "席位", controlTitle: "系统控制", strategies: "策略",
    hostLine: "主机", hostCpu: "CPU", hostMem: "内存", hostDisk: "磁盘", hostUp: "已运行",
    roleLive: "正常", roleStale: "卡住", roleUnknown: "未知", noRoles: "暂无角色心跳", noSeats: "暂无席位",
    seatState: "状态", seatOrders: "委托", seatRejects: "拒单", seatReconnects: "重连",
    cfgTitle: "编辑生效配置", cfgMain: "主配置", cfgExtra: "适配器配置", cfgSave: "保存",
    cfgSaveRestart: "保存并重启", cfgClose: "关闭", cfgSaved: "配置已保存", cfgSavedRestart: "配置已保存，重启已排队",
    cfgNoPerm: "当前账号没有修改进程配置的权限", cfgEmpty: "该进程没有可编辑的配置文件",
    cfgTruncated: "文件较大，仅显示前部，不能保存", cfgRemote: "跨主机进程，由所在主机写入并重启",
    cfgRestartOff: "内置/非托管进程不能单独重启", cfgLoadFail: "读取配置失败",
    appNode: "节点", confirmProcStop: "确定停止该进程？", refreshProc: "刷新", loadFailed: "加载失败",
    alarmConfirmAll: "确认全部", confirmClearAlarms: "确认该系统全部未确认告警？",
    attnTitle: "待处理事项", attnView: "查看", attnClear: "全部系统运行正常", attnMore: "另有 {n} 项未展开",
    sevWarn: "预警", sevInfo: "提示", updatedAt: "更新于", dataStale: "数据延迟",
    alarmMute: "静音", alarmUnmute: "取消静音", alarmMutedHint: "已静音：不再播放告警提示音", alarmOnHint: "声音开启：严重告警会提示",
    hostBeat: "心跳", hostTripped: "超阈值", procDrift: "参数已变更，需重启",
    attention: "待处理", attentionTitle: "跨系统待处理运维事项",
    attnSysOffline: "系统无法访问: {t}", attnSysInit: "系统未运行", attnSysPaused: "系统已暂停",
    attnSysHalted: "系统已熔断", attnSysStopping: "系统正在停止",
    attnMdDown: "行情通道断开 (MD)", attnTdDown: "交易通道断开 (TD)",
    attnAlarmCritical: "严重告警 {t}", attnAlarmWarn: "预警告警 {t}",
    attnGwStopped: "网关未启动: {t}", attnGwFailed: "网关失败: {t}",
    attnProcStopped: "进程未运行: {t}", attnProcFailed: "进程失败: {t}", attnProcMissing: "进程缺失: {t}",
    attnProcDrift: "进程参数已变更，需重启生效: {t}",
    attnRoleStale: "角色心跳停滞: {t}",
    attnHostCpu: "主机 CPU 超过阈值", attnHostMem: "主机内存超过阈值", attnHostDisk: "主机磁盘超过阈值",
    attnHostFds: "主机文件描述符超过阈值", attnHostHeartbeat: "引擎心跳滞后", attnHostIoWait: "主机 IO 等待超过阈值",
    attnLoadFailed: "运维状态加载失败: {t}", attnDataPartial: "部分数据加载失败: {t}"
  },
  en: {
    title: "pitlane Trading Hub",
    user: "User", password: "Password", mode: "Mode", modeTestLong: "Test mode", modeLiveLong: "Live mode",
    login: "Sign in", loginFailed: "Login failed", logout: "Sign out", sessionExpired: "Session expired, sign in again",
    tabSystems: "Systems", tabAh: "A/H", tabStrategies: "Strategies", tabResearch: "Research",
    tabBacktest: "Backtest", tabFollow: "Following", tabData: "Data", tabTrade: "Trade", tabProduct: "Products", tabAlgo: "Algos",
    tabPortfolio: "Portfolio", tabCredit: "Credit", tabRisk: "Risk", tabOps: "Ops", tabClear: "Clearing", tabAccount: "Accounts",
    init: "init", running: "running", paused: "paused", halted: "halted", stopping: "stopping",
    sysFedTitle: "System overview", sysFedReload: "Reload systems",
    sysWallHint: "Every trading system is shown together; status, gateway, and risk actions apply directly to the matching system without switching first.",
    sysFedOnline: "online", sysFedOffline: "offline", sysFedError: "system request failed", sysFedLocal: "Local", localNode: "local",
    refresh: "Refresh", maximize: "Maximize", restore: "Restore", state: "State", mdTd: "MD / TD", quotes: "Quotes",
    orders: "Orders", fills: "Fills", rejects: "Rejects", ordersTip: "Child orders actually submitted to venues", fillsRejectsTip: "Fill reports / venue rejects plus local risk or OMS refusals", gateways: "Gateways", alarms: "Alarms", critical: "critical", processes: "Processes",
    gwId: "ID", gwKind: "Kind", gwAdapter: "Adapter", gwAcct: "Account", gwEnv: "Env", gwState: "State", gwAction: "Action",
    start: "Start", stopGw: "Stop", restartGw: "Restart", notAvailable: "n/a", noGateways: "No gateways in this mode",
    pause: "Pause", resume: "Resume", cancelAll: "Cancel all", halt: "Halt", resumeRisk: "Resume risk", reload: "Reload conf",
    stop: "Stop system", control: "System control", alarmConfirm: "Confirm", noAlarms: "No alarms", sysNone: "No systems configured",
    jumpTrade: "Trade", jumpRisk: "Risk", jumpOps: "Ops",
    requestFailed: "request failed", sysReloaded: "systems reloaded", confirmCancelAll: "Cancel all working orders on this system?",
    confirmHalt: "Halt this system?", confirmStop: "Stop this system?", working: "loading...",
    live: "live", test: "test", env: "Env", ordersShort: "Orders / fills / rejects", members: "systems",
    procTitle: "Processes & gateways", procName: "Process", procRole: "Role / type", procHealth: "State",
    procPid: "PID", procConfig: "Effective config", procActions: "Actions",
    procBuiltin: "built-in", procUnmanaged: "unmanaged", stopProc: "Stop", restartProc: "Restart", config: "Config",
    noProcs: "No processes to show", running: "running", stopped: "stopped", failed: "failed", missing: "missing",
    disabled: "disabled", starting: "starting", unknown: "unknown",
    rolesTitle: "Role heartbeats", seatsTitle: "Seats", controlTitle: "System control", strategies: "Strategies",
    hostLine: "Host", hostCpu: "CPU", hostMem: "MEM", hostDisk: "Disk", hostUp: "Uptime",
    roleLive: "live", roleStale: "stalled", roleUnknown: "unknown", noRoles: "no role heartbeats", noSeats: "no seats",
    seatState: "state", seatOrders: "orders", seatRejects: "rejects", seatReconnects: "reconnects",
    cfgTitle: "Edit effective config", cfgMain: "Main config", cfgExtra: "Adapter config", cfgSave: "Save",
    cfgSaveRestart: "Save & restart", cfgClose: "Close", cfgSaved: "Config saved", cfgSavedRestart: "Config saved; restart queued",
    cfgNoPerm: "this account cannot edit process configs", cfgEmpty: "this process has no editable config file",
    cfgTruncated: "file is large; only the head is shown and cannot be saved", cfgRemote: "remote process; its host writes and restarts it",
    cfgRestartOff: "built-in/unmanaged processes cannot restart alone", cfgLoadFail: "failed to load config",
    appNode: "Node", confirmProcStop: "Stop this process?", refreshProc: "Refresh", loadFailed: "load failed",
    alarmConfirmAll: "Confirm all", confirmClearAlarms: "Confirm all open alarms on this system?",
    attnTitle: "Needs attention", attnView: "View", attnClear: "All systems normal", attnMore: "and {n} more",
    sevWarn: "warn", sevInfo: "info", updatedAt: "updated", dataStale: "stale",
    alarmMute: "Mute", alarmUnmute: "Unmute", alarmMutedHint: "Muted: alarm sounds are disabled", alarmOnHint: "Sound on: critical alarms beep",
    hostBeat: "beat", hostTripped: "over limit", procDrift: "params changed; restart",
    attention: "Attention", attentionTitle: "Cross-system operator attention",
    attnSysOffline: "System unreachable: {t}", attnSysInit: "System not running", attnSysPaused: "System paused",
    attnSysHalted: "System halted", attnSysStopping: "System stopping",
    attnMdDown: "Market data disconnected (MD)", attnTdDown: "Trading channel disconnected (TD)",
    attnAlarmCritical: "Critical alarm {t}", attnAlarmWarn: "Warning alarm {t}",
    attnGwStopped: "Gateway not started: {t}", attnGwFailed: "Gateway failed: {t}",
    attnProcStopped: "Process not running: {t}", attnProcFailed: "Process failed: {t}", attnProcMissing: "Process missing: {t}",
    attnProcDrift: "Process params changed; restart to apply: {t}",
    attnRoleStale: "Role heartbeat stalled: {t}",
    attnHostCpu: "Host CPU over limit", attnHostMem: "Host memory over limit", attnHostDisk: "Host disk over limit",
    attnHostFds: "Host file descriptors over limit", attnHostHeartbeat: "Engine heartbeat lagging", attnHostIoWait: "Host I/O wait over limit",
    attnLoadFailed: "Operator status failed to load: {t}", attnDataPartial: "Partial data failed to load: {t}"
  }
};
let lang = localStorage.getItem("pitlane_lang") || "zh";
const t = (k) => (I18N[lang] && I18N[lang][k]) || I18N.zh[k] || k;
const esc = (s) => String(s === undefined || s === null ? "" : s)
  .replace(/[&<>"']/g, (c) => ({ "&":"&amp;", "<":"&lt;", ">":"&gt;", '"':"&quot;", "'":"&#39;" }[c]));
const fmt = (n) => (n === undefined || n === null || !Number.isFinite(Number(n))) ? "-" : Number(n).toLocaleString("en-US");
const kpi = (l, v, title) => '<div class="kpi"' + (title ? ' title="' + esc(title) + '"' : "") +
  '><div class="l">' + esc(l) + '</div><div class="v">' + v + "</div></div>";
const statusOrders = (c) => Number(c.children != null ? c.children : c.orders) || 0;
const has = (bit) => !!(me && (me.perms & bit));

let token = "";
let me = null;
let systems = [];
let localInfo = { env: "live" };
let tab = localStorage.getItem("pitlane_tab") || "systems";
let overview = {};
let overviewBusy = false;
let lastOverviewAt = 0;
let lastOverviewDoneAt = 0;
let alarmMuted = localStorage.getItem("pitlane_mon_warn") === "0";
let booted = false;
let panels = new Map();
let panelKey = "";
let alarmSeen = new Map();
let cfgCtx = null;
let alarmSoundInit = false;
let beepCtx = null;
let lastBeepAt = 0;

function localSystem() {
  return { id: "local", name: t("sysFedLocal"), url: location.origin,
           env: localInfo.env || "live", local: true };
}
function sysList() { return systems.length ? systems : [localSystem()]; }
function sysName(s) { return s && s.local ? t("sysFedLocal") : ((s && (s.name || s.id)) || "-"); }
function sysPath(sysId, path) {
  if (!sysId || sysId === "local") return path;
  return "/api/remote/" + encodeURIComponent(sysId) + path;
}
function toast(text, ok) {
  const d = document.createElement("div");
  d.className = "msg " + (ok ? "ok" : "err");
  d.textContent = text;
  const box = $("toasts");
  if (box) box.appendChild(d);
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
async function timedFetch(path, opt, ms) {
  const c = new AbortController();
  const tm = setTimeout(() => c.abort(), ms);
  try { return await api(path, Object.assign({}, opt || {}, { signal: c.signal })); }
  finally { clearTimeout(tm); }
}
async function sysCall(sysId, path, body, label, btn) {
  if (btn) btn.disabled = true;
  try {
    const r = await api(sysPath(sysId, path), { method: "POST", body: JSON.stringify(body || {}) });
    let j = {};
    try { j = await r.json(); } catch (e) { j = {}; }
    if (!r.ok) {
      toast(label + ": " + (j.msg || ("HTTP " + r.status)), false);
      return { ok: false, j };
    }
    const ok = j.code === 0;
    let text = label + ": " + (j.msg || ("HTTP " + r.status));
    if (j.pending) text += "…";
    toast(text, ok);
    return { ok, j };
  } catch (e) {
    toast(label + ": " + (e && e.message === "401" ? t("sessionExpired") : t("requestFailed")), false);
    return { ok: false, j: {} };
  } finally {
    if (btn) btn.disabled = false;
  }
}
function showLogin() {
  token = ""; me = null; booted = false;
  localStorage.removeItem("pitlane_session");
  document.documentElement.classList.remove("has-session");
  const lg = $("login");
  if (lg) lg.classList.remove("hidden");
}
function hideLogin() {
  document.documentElement.classList.add("has-session");
  const lg = $("login"); if (lg) lg.classList.add("hidden");
}

async function doLogin(ev) {
  if (ev) ev.preventDefault();
  const err = $("l_err");
  if (err) err.textContent = "";
  const mode = ($("l_mode") && $("l_mode").value) || "test";
  localStorage.setItem("pitlane_mode", mode);
  try {
    const r = await fetch("/api/login", {
      method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ user: $("l_user").value, password: $("l_pass").value, mode })
    });
    const j = await r.json().catch(() => ({}));
    if (!r.ok || j.code !== 0) {
      if (err) err.textContent = j.msg || t("loginFailed");
      return false;
    }
    token = j.token || "";
    localStorage.setItem("pitlane_mode", j.mode || mode);
    if ($("l_pass")) $("l_pass").value = "";
    if (j.must_change) {
      const ask = lang === "zh" ? "请设置新密码（至少 6 位）" : "Set a new password (at least 6 characters)";
      const np = window.prompt(ask);
      if (!np || np.length < 6) { if (err) err.textContent = t("loginFailed"); return false; }
      const cr = await api("/api/user", { method: "POST", body: JSON.stringify({ action: "password", user: j.user, password: np }) });
      if (!cr.ok) { if (err) err.textContent = t("loginFailed"); return false; }
      const lr = await fetch("/api/login", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ user: j.user, password: np, mode })
      });
      const lj = await lr.json().catch(() => ({}));
      if (!lr.ok || lj.code !== 0) { if (err) err.textContent = lj.msg || t("loginFailed"); return false; }
      token = lj.token || "";
    }
    localStorage.setItem("pitlane_session", "1");
    document.documentElement.classList.add("has-session");
    await boot();
    return false;
  } catch (e) {
    if (err) err.textContent = String(e);
    return false;
  }
}
async function logout() {
  try { await api("/api/logout", { method: "POST" }); } catch (e) { /* ignore */ }
  localStorage.removeItem("pitlane_session");
  location.reload();
}

async function loadSystems() {
  if (!me) return;
  try {
    const r = await api("/api/federation/systems");
    if (!r.ok) throw new Error("HTTP " + r.status);
    const j = await r.json();
    localInfo = j.local || localInfo;
    const mode = (me && me.mode) || localInfo.env || "test";
    const remotes = (Array.isArray(j.systems) ? j.systems : []).filter((x) => !x.env || x.env === mode);
    systems = [localSystem()].concat(remotes);
  } catch (e) {
    if (me) systems = [localSystem()];
  }
  renderRail();
  if (tab === "systems") renderSystems();
  else ensurePanels(false);
  updatePanelHeaders();
}
async function reloadSystems() {
  const res = await sysCall("local", "/api/federation/reload", {}, t("sysFedReload"));
  if (!res.ok) return;
  await loadSystems();
  setTimeout(loadOverview, 300);
}

function visibleTabs() {
  const show = {
    systems: has(P.MARKET), ah: has(P.MARKET), strategies: has(P.MARKET),
    research: has(P.MARKET), backtest: has(P.MARKET), follow: has(P.MARKET), data: has(P.MARKET), trade: has(P.TRADE),
    product: has(P.TRADE), algo: has(P.TRADE), portfolio: has(P.TRADE),
    risk: has(P.RISKVIEW), ops: has(P.OPSVIEW), clear: has(P.CLEAR), account: has(P.USERS)
  };
  return TABS.filter((k) => show[k]);
}
function renderNav() {
  const allowed = new Set(visibleTabs());
  if (!allowed.has(tab)) tab = allowed.values().next().value || "systems";
  document.querySelectorAll("#tabs button").forEach((b) => {
    b.classList.toggle("hidden", !allowed.has(b.dataset.tab));
    b.classList.toggle("active", b.dataset.tab === tab);
  });
}
function renderHeader() {
  const modeEl = $("mode"), who = $("who"), on = $("ms_online");
  if (modeEl && me) {
    const live = me.mode === "live";
    modeEl.textContent = live ? t("live") : t("test");
    modeEl.className = "pill " + (live ? "mode-live" : "mode-test");
  }
  if (who) who.textContent = me ? (me.user + " · " + me.role) : "-";
  const list = sysList();
  let up = 0;
  for (const s of list) { const ov = overview[s.id]; if (ov && ov.ok) ++up; }
  if (on) {
    on.textContent = t("sysFedOnline") + " " + up + "/" + list.length;
    on.className = "pill " + (up === list.length && list.length ? "on" : up ? "warn" : "off");
    on.title = lastOverviewDoneAt ? t("updatedAt") + " " + fmtClock(lastOverviewDoneAt) : "";
  }
  renderRail();
  renderAttentionBadge();
  renderMuteBtn();
}
function renderRail() {
  const rail = $("ms_rail");
  if (!rail) return;
  const list = sysList();
  rail.innerHTML = list.map((s) => {
    const ov = overview[s.id];
    const issues = localIssues(s, ov);
    const crit = issues.filter((x) => x.sev === "critical").length;
    const warn = issues.filter((x) => x.sev === "warn").length;
    const dot = !ov || !ov.checked ? "" : (!ov.ok ? "" : (crit || warn ? "warn" : "on"));
    return '<button type="button" class="ms-syschip" data-sys="' + esc(s.id) + '" title="' +
      esc((s.url || sysName(s)) + (issues.length ? " · " + t("attention") + " " + issues.length : "")) +
      '"><span class="ms-dot ' + dot + '"></span><span>' + esc(sysName(s)) +
      '</span><span class="tag">' + esc(s.env || "-") + "</span>" +
      (crit ? '<span class="bad-ink">' + fmt(crit) + "</span>"
            : (warn ? '<span class="warn-ink">' + fmt(warn) + "</span>" : "")) + "</button>";
  }).join("");
}

function statusInfo(ov) {
  if (!ov || !ov.checked) {
    return { pending: true, up: false, state: t("working"), stateCls: "", gw: "-", crit: 0 };
  }
  if (!ov.ok) {
    return { up: false, state: t("sysFedOffline"), stateCls: "bad", gw: "-", crit: 0,
             err: ov.err || t("sysFedError") };
  }
  const st = ov.st || {};
  const halted = Number(st.halted) || 0;
  const sn = Number(st.state) || 0;
  const state = halted ? t("halted") : (t(STATE[sn]) || t("init"));
  const stateCls = (halted || sn === 3) ? "bad" : sn === 2 ? "warn" : sn === 1 ? "on" : "";
  const gws = ov.gws || [];
  const gwUp = gws.filter((g) => g.state === "running").length;
  const crit = (ov.al || []).filter((a) => a.sev === "critical").length;
  return { up: true, state, stateCls, gw: fmt(gwUp) + " / " + fmt(gws.length),
           crit, gwUp, gwTotal: gws.length, st };
}

const ATTN_KEY = {
  sys_offline: "attnSysOffline", sys_init: "attnSysInit", sys_paused: "attnSysPaused",
  sys_halted: "attnSysHalted", sys_stopping: "attnSysStopping", md_down: "attnMdDown", td_down: "attnTdDown",
  alarm_critical: "attnAlarmCritical", alarm_warn: "attnAlarmWarn", gw_stopped: "attnGwStopped",
  gw_failed: "attnGwFailed", proc_stopped: "attnProcStopped", proc_failed: "attnProcFailed",
  proc_missing: "attnProcMissing", proc_drift: "attnProcDrift", role_stale: "attnRoleStale",
  host_cpu: "attnHostCpu", host_mem: "attnHostMem", host_disk: "attnHostDisk", host_fds: "attnHostFds",
  host_heartbeat: "attnHostHeartbeat", host_iowait: "attnHostIoWait", attn_load_failed: "attnLoadFailed",
  data_partial: "attnDataPartial"
};
const SEV_RANK = { critical: 0, warn: 1, info: 2 };
const KIND_RANK = { system: 0, alarm: 1, gateway: 2, process: 3, role: 4, host: 5 };

function attnText(it) {
  const val = it.kind === "alarm"
    ? (it.target ? "[" + it.target + "] " : "") + (it.detail || "")
    : (it.target || it.detail || "-");
  return t(ATTN_KEY[it.code] || it.code).replace("{t}", val);
}
function localIssues(s, ov) {
  if (!s || !ov || !ov.checked) return [];
  if (!ov.ok) {
    return [{ sev: "critical", kind: "system", code: "sys_offline", target: "",
              detail: ov.err || t("sysFedError"), ref: 0 }];
  }
  const out = [];
  if (ov.attnOk) {
    for (const it of (ov.attnItems || [])) {
      out.push({ sev: it.sev || "warn", kind: it.kind || "system", code: it.code || "",
                 target: it.target || "", detail: it.detail || "", ref: Number(it.ref) || 0 });
    }
  } else {
    out.push({ sev: "warn", kind: "system", code: "attn_load_failed", target: "",
               detail: ov.attnErr || "", ref: 0 });
  }
  if (ov.errs && ov.errs.length) {
    out.push({ sev: "warn", kind: "system", code: "data_partial", target: ov.errs.join(", "), detail: "", ref: 0 });
  }
  return out;
}
function allAttention() {
  const items = [];
  for (const s of sysList()) {
    for (const it of localIssues(s, overview[s.id])) {
      items.push(Object.assign({ sysId: s.id, sysName: sysName(s) }, it));
    }
  }
  items.sort((a, b) => (SEV_RANK[a.sev] ?? 3) - (SEV_RANK[b.sev] ?? 3) ||
    (KIND_RANK[a.kind] ?? 9) - (KIND_RANK[b.kind] ?? 9) ||
    String(a.sysName).localeCompare(String(b.sysName)) ||
    String(a.target).localeCompare(String(b.target)) ||
    (Number(b.ref) || 0) - (Number(a.ref) || 0));
  const critical = items.filter((x) => x.sev === "critical").length;
  const warn = items.filter((x) => x.sev === "warn").length;
  return { items, critical, warn, total: items.length };
}
function sevPill(sev) {
  const cls = sev === "critical" ? "off" : sev === "warn" ? "warn" : "";
  const label = sev === "critical" ? t("critical") : sev === "warn" ? t("sevWarn") : t("sevInfo");
  return '<span class="pill ' + cls + '">' + esc(label) + "</span>";
}
function fmtClock(ms) {
  const d = new Date(ms);
  const p2 = (n) => String(n).padStart(2, "0");
  return p2(d.getHours()) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds());
}
function fmtClockUs(us) {
  const n = Number(us);
  return n > 1e15 ? fmtClock(Math.round(n / 1000)) : "-";
}
function renderAttentionBadge() {
  const b = $("ms_attn");
  if (!b) return;
  const a = allAttention();
  if (!a.total) { b.classList.add("hidden"); b.textContent = ""; return; }
  b.classList.remove("hidden");
  const parts = [];
  if (a.critical) parts.push(t("critical") + " " + a.critical);
  if (a.warn) parts.push(t("sevWarn") + " " + a.warn);
  b.textContent = t("attention") + " " + parts.join(" · ");
  b.className = "pill ms-attn-pill " + (a.critical ? "off" : "warn");
  b.title = t("attentionTitle");
  b.setAttribute("aria-label", t("attentionTitle") + ": " + parts.join(", "));
}
function renderMuteBtn() {
  const b = $("muteBtn");
  if (!b) return;
  b.textContent = alarmMuted ? t("alarmUnmute") : t("alarmMute");
  b.title = alarmMuted ? t("alarmMutedHint") : t("alarmOnHint");
  b.className = "pill ms-mute" + (alarmMuted ? " muted" : "");
  b.setAttribute("aria-pressed", alarmMuted ? "true" : "false");
}
function toggleAlarmMute() {
  alarmMuted = !alarmMuted;
  localStorage.setItem("pitlane_mon_warn", alarmMuted ? "0" : "1");
  renderMuteBtn();
}
function renderAttentionPanel() {
  const box = $("sys_attention");
  if (!box) return;
  const list = sysList();
  if (!list.length) { box.className = "ms-attn hidden"; box.innerHTML = ""; return; }
  const attn = allAttention();
  const stamp = lastOverviewDoneAt ? t("updatedAt") + " " + fmtClock(lastOverviewDoneAt) : "";
  if (!attn.total && !lastOverviewDoneAt) {
    box.className = "ms-attn is-clear";
    box.textContent = t("working");
    return;
  }
  if (!attn.total) {
    box.className = "ms-attn is-clear";
    box.textContent = t("attnClear") + (stamp ? " · " + stamp : "");
    return;
  }
  const shown = attn.items.slice(0, 12);
  const canCtl = has(P.RISKCTL);
  box.className = "ms-attn";
  box.innerHTML = '<div class="ms-attn-head"><b>' + esc(t("attnTitle")) + "</b>" +
    (attn.critical ? '<span class="pill off">' + esc(t("critical")) + " " + fmt(attn.critical) + "</span>" : "") +
    (attn.warn ? '<span class="pill warn">' + esc(t("sevWarn")) + " " + fmt(attn.warn) + "</span>" : "") +
    '<span class="grow"></span><span class="hint">' + esc(stamp) + "</span></div>" +
    '<ul class="ms-attn-list">' + shown.map((it) =>
      '<li class="ms-attn-row">' + sevPill(it.sev) +
      '<span class="sys">' + esc(it.sysName) + "</span>" +
      '<span class="txt">' + esc(attnText(it)) + "</span>" +
      '<span class="act">' +
      (it.kind === "alarm" && canCtl && Number(it.ref) > 0
        ? '<button type="button" class="sm" data-act="alarm-confirm" data-sys="' + esc(it.sysId) +
          '" data-seq="' + Number(it.ref) + '">' + esc(t("alarmConfirm")) + "</button>" : "") +
      '<button type="button" class="sm" data-act="focus-sys" data-sys="' + esc(it.sysId) + '">' +
      esc(t("attnView")) + "</button>" +
      "</span></li>").join("") + "</ul>" +
    (attn.items.length > shown.length
      ? '<div class="ms-attn-more">' + esc(t("attnMore").replace("{n}", String(attn.items.length - shown.length))) +
        "</div>" : "");
}

function ctlButton(sysId, action, label, cls, disabled) {
  return '<button type="button" class="sm' + (cls ? " " + cls : "") + '" data-act="ctl" data-sys="' +
    esc(sysId) + '" data-action="' + action + '"' + (disabled ? " disabled" : "") + ">" + esc(label) + "</button>";
}
function gwButton(sysId, g, action, label, cls) {
  return '<button type="button" class="sm' + (cls ? " " + cls : "") + '" data-act="gw" data-sys="' +
    esc(sysId) + '" data-id="' + esc(g.id) + '" data-action="' + action + '">' + esc(label) + "</button>";
}
function procHealthKey(h) {
  const k = String(h || "unknown");
  return ["running", "stopped", "failed", "missing", "disabled", "starting", "unknown"].includes(k) ? k : "unknown";
}
function procButton(sysId, p, action, label, cls) {
  return '<button type="button" class="sm' + (cls ? " " + cls : "") + '" data-act="proc" data-sys="' +
    esc(sysId) + '" data-id="' + esc(p.name) + '" data-control="' + esc(p.control || "") +
    '" data-action="' + action + '">' + esc(label) + "</button>";
}
function renderSystemProcesses(s, ov, gws, canGw) {
  const list = (ov && ov.appsOk && ov.apps && (ov.apps.apps || []).length)
    ? ov.apps.apps.slice()
    : (gws || []).map((g) => ({ name: g.id, role: g.kind, health: g.state, control: "gateway",
                                managed: 1, config: g.conf || "", pid: 0, builtin: 0 }));
  const gwById = {};
  (gws || []).forEach((g) => { gwById[g.id] = g; });
  list.sort((a, b) => (Number(a.order) || 0) - (Number(b.order) || 0) || String(a.name).localeCompare(String(b.name)));
  if (!list.length) return '<div class="hint">' + esc(t("noProcs")) + "</div>";
  const trs = list.map((p) => {
    const g = gwById[p.name];
    const hk = procHealthKey(p.health);
    const on = hk === "running" || hk === "starting";
    const ctlName = String(p.control || "");
    const role = esc(p.role || "-") + (g && g.adapter ? " · " + esc(g.adapter) + (g.acct ? " / " + esc(g.acct) : "") : "");
    let status = '<span class="' + (on ? "ok-ink" : (hk === "stopped" ? "warn-ink" : "bad-ink")) + '">' +
      esc(t(hk)) + "</span>";
    if (g && g.note) status += ' <span class="hint">(' + esc(g.note) + ")</span>";
    else if (p.note) status += ' <span class="hint">(' + esc(p.note) + ")</span>";
    if (Number(p.drift)) status += ' <span class="warn-ink" title="' + esc(t("procDrift")) + '">(' +
      esc(t("procDrift")) + ")</span>";
    const pid = Number(p.pid) > 0 ? fmt(p.pid) : "-";
    const cfgPaths = [];
    if (p.config) cfgPaths.push(String(p.config));
    if (g && g.conf && !cfgPaths.includes(String(g.conf))) cfgPaths.push(String(g.conf));
    const cfgNames = cfgPaths.map((x) => x.split("/").pop());
    const cfg = cfgNames.length ? '<span class="hint" title="' + esc(cfgPaths.join("\n")) + '">' +
      esc(cfgNames.join(" + ")) + "</span>" : '<span class="hint">-</span>';
    let act = "-";
    if (canGw) {
      if (ctlName === "builtin") {
        act = '<span class="hint">' + esc(t("procBuiltin")) + "</span>";
      } else if (!Number(p.managed) && ctlName !== "gateway") {
        act = '<span class="hint">' + esc(t("procUnmanaged")) + "</span>";
      } else if (hk === "disabled") {
        act = '<span class="hint">' + esc(t("disabled")) + "</span>";
      } else if (on) {
        act = procButton(s.id, p, "stop", t("stopProc"), "bad") + " " + procButton(s.id, p, "restart", t("restartProc"), "");
      } else {
        act = procButton(s.id, p, "start", t("start"), "");
      }
    }
    let cfgBtn = "";
    if (canGw && p.config) {
      cfgBtn = ' <button type="button" class="sm" data-act="proc-config" data-sys="' + esc(s.id) +
        '" data-id="' + esc(p.name) + '">' + esc(t("config")) + "</button>";
    }
    return "<tr><td><b>" + esc(p.name) + "</b></td><td>" + role + "</td><td>" + status +
      "</td><td>" + pid + "</td><td>" + cfg + "</td><td>" + act + cfgBtn + "</td></tr>";
  }).join("");
  return '<table class="ms-proc-tbl"><thead><tr><th>' + esc(t("procName")) + "</th><th>" + esc(t("procRole")) +
    "</th><th>" + esc(t("procHealth")) + "</th><th>" + esc(t("procPid")) + "</th><th>" + esc(t("procConfig")) +
    "</th><th>" + esc(t("procActions")) + "</th></tr></thead><tbody>" + trs + "</tbody></table>";
}
function renderSystemRoles(ov) {
  const roles = ov && ov.roles && Array.isArray(ov.roles.roles) ? ov.roles.roles : null;
  if (!roles) return '<div class="hint">-</div>';
  if (!roles.length) return '<div class="hint">' + esc(t("noRoles")) + "</div>";
  const rank = { stale: 0, live: 1, unknown: 2 };
  const sorted = roles.slice().sort((a, b) => {
    const ra = rank[String(a.state || "unknown")] ?? 3, rb = rank[String(b.state || "unknown")] ?? 3;
    return ra - rb || String(a.name || "").localeCompare(String(b.name || ""));
  });
  const staleUs = Number(ov.roles.stale_us) || 0;
  return '<div class="ms-pill-list">' + sorted.map((r) => {
    const st = String(r.state || "unknown");
    const cls = st === "live" ? "on" : (st === "stale" ? "off" : "");
    const age = st === "unknown" ? "-" : (Number(r.age_us) > 0 ? (Number(r.age_us) / 1e6).toFixed(1) + "s" : "-");
    const key = st === "live" ? "roleLive" : st === "stale" ? "roleStale" : "roleUnknown";
    const title = st === "stale" && staleUs > 0
      ? t("roleStale") + " > " + (staleUs / 1e6).toFixed(0) + "s" : t("rolesTitle");
    return '<span class="pill ' + cls + '" title="' + esc(title) + '">' +
      esc(r.name || "-") + " · " + esc(t(key)) + " · " + esc(age) + "</span>";
  }).join(" ") + "</div>";
}
function renderSystemSeats(ov) {
  const seats = ov && ov.seats && Array.isArray(ov.seats.seats) ? ov.seats.seats : null;
  if (!seats) return '<div class="hint">-</div>';
  if (!seats.length) return '<div class="hint">' + esc(t("noSeats")) + "</div>";
  return '<div class="ms-pill-list">' + seats.map((x) => {
    const st = String(x.state || "-");
    const cls = st === "active" ? "on" : "warn";
    return '<span class="pill ' + cls + '" title="' + esc(t("seatOrders")) + " / " + esc(t("seatRejects")) +
      " / " + esc(t("seatReconnects")) + '">' + esc(x.name || ("#" + x.id)) + " · " + esc(st) +
      " · " + fmt(x.orders || 0) + "/" + fmt(x.rejects || 0) + "/" + fmt(x.reconnects || 0) + "</span>";
  }).join(" ") + "</div>";
}
function renderSystemHost(ov) {
  const h = ov && ov.host;
  if (!h || (!h.stamp_us && !h.limits)) return "";
  const pct = (ppm) => (Number.isFinite(Number(ppm)) ? (Number(ppm) / 10000).toFixed(1) + "%" : "-");
  const dur = (us) => {
    const n = Number(us) || 0;
    if (n >= 1e6) return (n / 1e6).toFixed(1) + "s";
    return n >= 1e3 ? (n / 1e3).toFixed(1) + "ms" : Math.round(n) + "us";
  };
  const lv = Number(h.level) || 0;
  const bits = Number(h.bits) || 0;
  const tripped = [];
  if (bits & 1) tripped.push(t("hostCpu"));
  if (bits & 2) tripped.push(t("hostMem"));
  if (bits & 4) tripped.push(t("hostDisk"));
  if (bits & 8) tripped.push("FDs");
  if (bits & 16) tripped.push(t("hostBeat"));
  if (bits & 32) tripped.push("I/O wait");
  const lim = h.limits || {};
  const limits = t("hostTripped") + ": CPU " + pct(lim.cpu_ppm) + " / MEM " + pct(lim.mem_ppm) +
    " / DISK " + pct(lim.disk_ppm) + " / FDs " + fmt(lim.fds) + " / " + t("hostBeat") + " " + dur(lim.heartbeat_us);
  const cls = lv >= 2 ? " bad" : lv >= 1 ? " warn" : "";
  return '<div class="hint ms-host-line' + cls + '" title="' + esc(limits) + '">' + esc(t("hostLine")) + " · " +
    esc(t("hostCpu")) + " " + pct(h.cpu_ppm) + " · " + esc(t("hostMem")) + " " + pct(h.mem_ppm) + " · " +
    esc(t("hostDisk")) + " " + pct(h.disk_used_ppm) + " · FDs " + fmt(h.fds) + " · " + esc(t("hostBeat")) + " " +
    dur(h.heartbeat_us) + " · " + esc(t("hostUp")) + " " + Math.round((Number(h.uptime_s) || 0) / 3600) + "h" +
    (tripped.length ? " · " + esc(t("hostTripped")) + ": " + esc(tripped.join(", ")) : "") + "</div>";
}
function renderFreshness() {
  const meta = $("sys_meta");
  if (!meta) return;
  const list = sysList();
  let up = 0;
  for (const s of list) { const ov = overview[s.id]; if (ov && ov.ok) ++up; }
  let text = t("sysFedOnline") + " " + up + " / " + list.length;
  if (lastOverviewDoneAt) {
    text += " · " + t("updatedAt") + " " + fmtClock(lastOverviewDoneAt);
    const age = Date.now() - lastOverviewDoneAt;
    meta.classList.toggle("ms-fresh-stale", age > 8000);
    if (age > 8000) text += " · " + t("dataStale") + " " + Math.round(age / 1000) + "s";
  } else {
    meta.classList.remove("ms-fresh-stale");
  }
  meta.textContent = text;
  const box = $("sys_attention");
  if (box) box.classList.toggle("ms-fresh-stale", !!lastOverviewDoneAt && Date.now() - lastOverviewDoneAt > 8000);
}
function renderSystems() {
  const wall = $("sys_wall");
  if (!wall) return;
  const list = sysList();
  const canGw = has(P.GATEWAY), canCtl = has(P.RISKCTL);
  const cards = list.map((s, idx) => {
    const ov = overview[s.id];
    const info = statusInfo(ov);
    const st = (ov && ov.ok && ov.st) || {};
    const gws = (ov && ov.gws) || [];
    // Actionable alarms only: info rows are audit trail and live in the ops log.
    const alarms = ((ov && ov.al) || []).filter((a) => a.sev === "critical" || a.sev === "warn").sort((a, b) => {
      const sa = a.sev === "critical" ? 0 : 1;
      const sb = b.sev === "critical" ? 0 : 1;
      return sa - sb || (Number(b.seq) || 0) - (Number(a.seq) || 0);
    });
    const al = alarms.slice(0, 8);
    const title = '<div class="ms-wall-title"><b>' + esc(sysName(s)) + "</b>" +
      '<span class="pill">' + esc(s.env || "-") + "</span>" +
      '<span class="pill ' + info.stateCls + '">' + esc(info.state) + "</span>" +
      '<span class="hint">' + esc(s.local ? (location.host || "local") : (s.url || s.id)) + "</span></div>";
    const jumps = (has(P.TRADE) ? '<button type="button" class="sm" data-act="jump" data-sys="' + esc(s.id) +
        '" data-tab="trade">' + esc(t("jumpTrade")) + "</button>" : "") +
      (has(P.RISKVIEW) ? '<button type="button" class="sm" data-act="jump" data-sys="' + esc(s.id) +
        '" data-tab="risk">' + esc(t("jumpRisk")) + "</button>" : "") +
      (has(P.OPSVIEW) ? '<button type="button" class="sm" data-act="jump" data-sys="' + esc(s.id) +
        '" data-tab="ops">' + esc(t("jumpOps")) + "</button>" : "");
    let bodyHtml = "";
    if (ov && ov.checked && !ov.ok) {
      bodyHtml = '<div class="ms-err">' + esc(t("sysFedOffline")) + ": " + esc(ov.err || "") +
        ' <button type="button" class="sm" data-act="wall-refresh">' + esc(t("refresh")) + "</button></div>";
    } else {
      const procHtml = renderSystemProcesses(s, ov, gws, canGw);
      const alarmRows = al.length ? '<ul class="ms-alarm-list">' + al.map((a) =>
        "<li>" + sevPill(a.sev) + '<span class="txt"><span class="hint">' + esc(fmtClockUs(a.ts)) + "</span> [" +
        esc(a.kind || "-") + "] " + esc(a.text || "") + "</span>" +
        (canCtl ? '<span class="act"><button type="button" class="sm" data-act="alarm-confirm" data-sys="' +
          esc(s.id) + '" data-seq="' + Number(a.seq) + '">' + esc(t("alarmConfirm")) + "</button></span>" : "") +
        "</li>").join("") + "</ul>" : '<div class="hint">' + esc(t("noAlarms")) + "</div>";
      const alarmHead = '<div class="ms-sec-head"><h3>' + esc(t("alarms")) + "</h3>" +
        (alarms.length > al.length ? '<span class="hint">' + fmt(alarms.length) + "</span>" : "") +
        (canCtl && alarms.length ? '<button type="button" class="sm" data-act="alarm-confirm-all" data-sys="' +
          esc(s.id) + '">' + esc(t("alarmConfirmAll")) + "</button>" : "") + "</div>";
      const state = Number(st.state);
      const halted = Number(st.halted) ? true : false;
      const ctls = [];
      if (canCtl) {
        ctls.push(ctlButton(s.id, "pause", t("pause"), "", state !== 1));
        ctls.push(ctlButton(s.id, "resume", t("resume"), "", state !== 2));
        ctls.push(ctlButton(s.id, "cancel_all", t("cancelAll"), "bad", false));
        ctls.push(ctlButton(s.id, "halt", t("halt"), "bad", state === 3));
        ctls.push(ctlButton(s.id, "resume_risk", t("resumeRisk"), "", !halted));
      }
      if (canGw) {
        ctls.push(ctlButton(s.id, "reload", t("reload"), "", false));
        ctls.push(ctlButton(s.id, "stop", t("stop"), "bad", state === 4));
      }
      bodyHtml = renderSystemHost(ov) +
        '<div class="ms-wall-sec"><h3>' + esc(t("procTitle")) + "</h3>" + procHtml + "</div>" +
        '<div class="ms-wall-split ms-wall-split-2">' +
          '<div class="ms-wall-sec"><h3>' + esc(t("rolesTitle")) + "</h3>" + renderSystemRoles(ov) +
            "<h3>" + esc(t("seatsTitle")) + "</h3>" + renderSystemSeats(ov) + "</div>" +
          '<div class="ms-wall-sec"><h3>' + esc(t("controlTitle")) + "</h3>" +
            (ctls.length ? '<div class="ms-ctl-row">' + ctls.join("") + "</div>" : '<div class="hint">-</div>') +
            alarmHead + alarmRows + "</div>" +
        "</div>";
    }
    return '<div class="ms-wall-card" data-sys="' + esc(s.id) + '" data-idx="' + idx + '">' +
      '<div class="ms-wall-head">' + title + '<div class="ms-wall-actions">' + jumps + "</div></div>" +
      bodyHtml + "</div>";
  });
  wall.innerHTML = cards.join("");
  renderAttentionPanel();
  renderFreshness();
}

function panelFrameSrc(sysId) {
  // One unified page across all configured systems: the embedded page fetches
  // every system, merges rows, and routes each action by account/counter/product.
  return "/assets/legacy.html?embed=1&unified=1&sys=local&tab=" + encodeURIComponent(tab);
}
function ensurePanels(force) {
  if (tab === "systems") return;
  const list = sysList();
  const key = tab + "|" + list.map((s) => s.id).join("|") + "|" + lang;
  if (!force && key === panelKey && panels.size === 1) return;
  panelKey = key;
  const grid = $("panel_grid");
  if (!grid) return;
  grid.innerHTML = "";
  panels.clear();
  const el = document.createElement("div");
  el.className = "ms-panel ms-panel-unified";
  el.dataset.sys = "all";
  el.innerHTML =
    '<div class="ms-panel-head">' +
      '<div class="ms-panel-title"><b>' + esc(lang === "zh" ? "统一交易台" : "Unified desk") + "</b>" +
        '<span class="pill" data-r="unimulti">' + fmt(list.length) + '</span>' +
        '<span class="hint" data-r="unihint">' + esc(lang === "zh" ? "统一展示全部系统的数据；交易和控制操作会自动发送到对应系统" : "All systems in one view; trading and control actions are sent to the matching system") + "</span></div>" +
      '<div class="ms-panel-meta" data-r="unisys"></div>' +
      '<div class="ms-panel-actions">' +
        '<button type="button" class="sm" data-pact="reload" data-sys="all">' + esc(t("refresh")) + "</button>" +
        '<button type="button" class="sm" data-pact="full" data-sys="all">' + esc(t("maximize")) + "</button>" +
      "</div></div>" +
    '<div class="ms-frame-wrap">' +
      '<iframe class="ms-frame" loading="lazy" title="unified" src="' + panelFrameSrc("local") + '"></iframe>' +
      '<div class="ms-offline"><div><b>' + esc(t("sysFedOffline")) + '</b><div class="hint" data-r="err"></div>' +
        '<button type="button" class="sm" data-pact="retry" data-sys="all">' + esc(t("refresh")) + "</button></div></div>" +
    "</div>";
  grid.appendChild(el);
  panels.set("all", { el, frame: el.querySelector("iframe"), err: el.querySelector('[data-r="err"]'), offline: false });
  updatePanelHeaders();
}
function reloadPanel(sysId) {
  const p = panels.get("all") || panels.get(sysId);
  if (!p || !p.frame) return;
  p.frame.src = panelFrameSrc("local") + "&r=" + Date.now();
}
function updatePanelHeaders() {
  const p = panels.get("all");
  if (!p) return;
  const box = p.el.querySelector('[data-r="unisys"]');
  if (box) {
    box.innerHTML = sysList().map((s) => {
      const ov = overview[s.id];
      const info = statusInfo(ov);
      const off = !!(ov && ov.checked && !ov.ok);
      const issues = localIssues(s, ov);
      const crit = issues.some((x) => x.sev === "critical");
      const warn = issues.some((x) => x.sev === "warn");
      const cls = off || crit ? "bad" : (warn ? "warn" : "on");
      return '<span class="pill ' + cls + '">' + esc(sysName(s)) + " · " + esc(info.state) + " · " +
        esc(info.gw) + (issues.length ? " · " + esc(t("attention")) + " " + fmt(issues.length) : "") + "</span>";
    }).join(" ");
  }
  const ov = overview.local;
  const offline = !!(ov && ov.checked && !ov.ok);
  p.el.classList.toggle("is-offline", offline);
  if (offline && p.err) p.err.textContent = ov.err || "";
  if (p.offline && !offline && ov && ov.ok) reloadPanel("local");
  p.offline = offline;
}
function focusSystem(sysId) {
  if (tab === "systems") {
    const card = Array.from(document.querySelectorAll("#sys_wall .ms-wall-card")).find((e) => e.dataset.sys === sysId);
    if (card) {
      card.scrollIntoView({ behavior: "smooth", block: "center" });
      card.classList.add("ms-focus");
      setTimeout(() => card.classList.remove("ms-focus"), 1500);
    }
    return;
  }
  const p = panels.get("all") || panels.get(sysId);
  if (p) {
    p.el.scrollIntoView({ behavior: "smooth", block: "start" });
    p.el.classList.add("focus");
    setTimeout(() => p.el.classList.remove("focus"), 1500);
  }
}

function showTab(k, force) {
  const allowed = visibleTabs();
  if (!allowed.includes(k)) k = allowed[0] || "systems";
  tab = k;
  localStorage.setItem("pitlane_tab", k);
  renderNav();
  const secSys = $("sec_systems"), secPanels = $("sec_panels");
  if (secSys) secSys.classList.toggle("hidden", k !== "systems");
  if (secPanels) secPanels.classList.toggle("hidden", k === "systems");
  if (k === "systems") renderSystems();
  else ensurePanels(!!force);
  updatePanelHeaders();
  loadOverview();
}

function applyLang() {
  document.documentElement.lang = lang === "zh" ? "zh-CN" : "en";
  document.title = t("title");
  document.querySelectorAll("[data-t]").forEach((el) => { el.textContent = t(el.dataset.t); });
  const lb = $("langBtn");
  if (lb) lb.textContent = lang === "zh" ? "EN" : "中文";
  localStorage.setItem("pitlane_lang", lang);
  renderHeader();
  if (me && booted) {
    renderNav();
    if (tab === "systems") renderSystems();
    else ensurePanels(true);
  }
}
function toggleLang() {
  lang = lang === "zh" ? "en" : "zh";
  applyLang();
  if (me) loadOverview();
}

async function fetchSysJson(base, path) {
  try {
    const r = await timedFetch(base + path, {}, 4000);
    if (!r.ok) return { ok: false, status: r.status };
    return { ok: true, j: await r.json() };
  } catch (e) {
    return { ok: false, err: e && e.name === "AbortError" ? "timeout" : String((e && e.message) || e) };
  }
}
async function loadOverview() {
  if (!me || overviewBusy) return;
  overviewBusy = true;
  lastOverviewAt = Date.now();
  try {
    const list = sysList();
    const out = await Promise.all(list.map(async (s) => {
      const base = s.local ? "" : "/api/remote/" + encodeURIComponent(s.id);
      const st = await fetchSysJson(base, "/api/status");
      let gws = [], al = [], apps = {}, appsOk = false;
      let roles = null, seats = null, host = null, strats = null;
      let attnOk = false, attnItems = [], attnErr = "", attnSum = null;
      const errs = [];
      if (st.ok) {
        const wantDetail = tab === "systems";
        const reqs = [
          fetchSysJson(base, "/api/gateways"),
          fetchSysJson(base, "/api/alarms?since=0"),
          fetchSysJson(base, "/api/apps"),
          fetchSysJson(base, "/api/ops/attention")
        ];
        const names = ["gateways", "alarms", "apps", "attention"];
        if (wantDetail) {
          reqs.push(fetchSysJson(base, "/api/roles"));
          reqs.push(fetchSysJson(base, "/api/ops/seats"));
          reqs.push(fetchSysJson(base, "/api/host/health"));
          reqs.push(fetchSysJson(base, "/api/strategies"));
          names.push("roles", "seats", "host", "strategies");
        }
        const res = await Promise.all(reqs);
        const g = res[0], a = res[1], ap = res[2], at = res[3];
        if (g.ok) gws = g.j.gateways || [];
        if (a.ok) al = a.j.alarms || [];
        if (ap.ok) { apps = ap.j || {}; appsOk = true; }
        if (at.ok && at.j && Array.isArray(at.j.items)) { attnOk = true; attnItems = at.j.items; attnSum = at.j; }
        else attnErr = (at && (at.err || (at.status ? "HTTP " + at.status : ""))) || "invalid response";
        if (wantDetail) {
          if (res[4] && res[4].ok) roles = res[4].j;
          if (res[5] && res[5].ok) seats = res[5].j;
          if (res[6] && res[6].ok) host = res[6].j;
          if (res[7] && res[7].ok) strats = res[7].j;
        }
        for (let i = 0; i < res.length; ++i) {
          if (!res[i].ok && names[i] !== "attention") errs.push(names[i]);
        }
      }
      const err = st.ok ? "" : (st.err || (t("sysFedError") + (st.status ? " HTTP " + st.status : "")));
      return [s.id, { checked: true, ok: st.ok, err, st: st.j || {}, gws, al, apps, appsOk,
                      attnOk, attnItems, attnErr, attnSum, errs,
                      roles, seats, host, strats, at: Date.now() }];
    }));
    overview = Object.fromEntries(out);
    lastOverviewDoneAt = Date.now();
    updateAllOverviewUI();
    checkAlarmBeep();
  } finally {
    overviewBusy = false;
    renderHeader();
    renderFreshness();
  }
}
function updateAllOverviewUI() {
  renderHeader();
  if (tab === "systems") renderSystems();
  else updatePanelHeaders();
}
function checkAlarmBeep() {
  let newCrit = false;
  for (const s of sysList()) {
    const ov = overview[s.id];
    if (!ov || !ov.ok || !Array.isArray(ov.al)) continue;
    let maxSeq = 0;
    for (const a of ov.al) if (a.sev === "critical") maxSeq = Math.max(maxSeq, Number(a.seq) || 0);
    if (!alarmSeen.has(s.id)) alarmSeen.set(s.id, maxSeq);
    else if (maxSeq > alarmSeen.get(s.id)) { alarmSeen.set(s.id, maxSeq); newCrit = true; }
  }
  if (!alarmSoundInit) { alarmSoundInit = true; return; }
  if (newCrit && Date.now() - lastBeepAt > 5000) {
    lastBeepAt = Date.now();
    beep();
  }
}
function beep() {
  if (alarmMuted) return;
  try {
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return;
    if (!beepCtx) beepCtx = new AC();
    if (beepCtx.state === "suspended") { beepCtx.resume(); return; }
    const t0 = beepCtx.currentTime;
    [880, 660, 880].forEach((hz, i) => {
      const o = beepCtx.createOscillator(), g = beepCtx.createGain();
      o.frequency.value = hz;
      g.gain.setValueAtTime(0.0001, t0 + i * 0.16);
      g.gain.exponentialRampToValueAtTime(0.12, t0 + i * 0.16 + 0.02);
      g.gain.exponentialRampToValueAtTime(0.0001, t0 + i * 0.16 + 0.13);
      o.connect(g); g.connect(beepCtx.destination);
      o.start(t0 + i * 0.16); o.stop(t0 + i * 0.16 + 0.14);
    });
  } catch (e) { /* audio permission not granted yet */ }
}

async function onSystemsClick(ev) {
  const btn = ev.target.closest("[data-act]");
  if (!btn) return;
  const act = btn.dataset.act;
  const sysId = btn.dataset.sys || "local";
  if (act === "jump") {
    const target = btn.dataset.tab;
    showTab(target);
    setTimeout(() => focusSystem(sysId), 40);
    return;
  }
  if (act === "wall-refresh") { loadOverview(); return; }
  if (act === "focus-sys") { focusSystem(sysId); return; }
  if (act === "alarm-confirm-all") {
    if (!window.confirm(t("confirmClearAlarms"))) return;
    await sysCall(sysId, "/api/alarms/confirm", {}, t("alarmConfirmAll"), btn);
    loadOverview();
    return;
  }
  if (act === "gw") {
    const action = btn.dataset.action, id = btn.dataset.id;
    if (action === "stop" && !window.confirm(t("confirmStop") + " [" + id + "]")) return;
    const label = t(GATEWAY_LABEL[action] || action);
    await sysCall(sysId, "/api/gateway", { action, id }, label + " " + id, btn);
    setTimeout(loadOverview, 300);
    setTimeout(loadOverview, 1400);
    return;
  }
  if (act === "alarm-confirm") {
    const seq = Number(btn.dataset.seq);
    await sysCall(sysId, "/api/alarms/confirm", { seq }, t("alarmConfirm") + " #" + seq, btn);
    loadOverview();
    return;
  }
  if (act === "proc") {
    const name = btn.dataset.id, control = btn.dataset.control || "";
    const action = btn.dataset.action;
    if (action === "stop" && !window.confirm(t("confirmProcStop") + " [" + name + "]")) return;
    const label = action === "start" ? t("start") : action === "stop" ? t("stopProc") : t("restartProc");
    if (control === "gateway") await sysCall(sysId, "/api/gateway", { action, id: name }, label + " " + name, btn);
    else await sysCall(sysId, "/api/app", { action, name }, label + " " + name, btn);
    setTimeout(loadOverview, 300);
    setTimeout(loadOverview, 1400);
    return;
  }
  if (act === "proc-config") {
    openProcessConfig(sysId, btn.dataset.id);
    return;
  }
  if (act === "ctl") {
    const action = btn.dataset.action;
    if (action === "cancel_all" && !window.confirm(t("confirmCancelAll"))) return;
    if (action === "halt" && !window.confirm(t("confirmHalt"))) return;
    if (action === "stop" && !window.confirm(t("confirmStop"))) return;
    const label = t(CTRL_LABEL[action] || action);
    await sysCall(sysId, "/api/control", { action }, label, btn);
    setTimeout(loadOverview, 300);
    setTimeout(loadOverview, 1400);
  }
}
function closeProcessConfig() {
  cfgCtx = null;
  const m = $("sys_cfg");
  if (m) m.classList.add("hidden");
}
async function openProcessConfig(sysId, name) {
  if (!has(P.GATEWAY)) { toast(t("cfgNoPerm"), false); return; }
  if (!name) return;
  let cur = null;
  try {
    const r = await api(sysPath(sysId, "/api/app/config?name=" + encodeURIComponent(name)));
    const j = await r.json().catch(() => ({}));
    if (!r.ok) { toast(t("cfgLoadFail") + ": " + (j.msg || ("HTTP " + r.status)), false); return; }
    cur = j;
  } catch (e) {
    toast(t("cfgLoadFail") + ": " + ((e && e.message) || e), false);
    return;
  }
  const sys = sysList().find((x) => x.id === sysId);
  const files = Array.isArray(cur.files) ? cur.files : [];
  const main = files.find((f) => f.key === "main");
  const extra = files.find((f) => f.key === "extra");
  const remote = Number(cur.remote) === 1 || (Number(cur.node) > 0 && Number(cur.node) !== Number(cur.local_node));
  const cut = (main && Number(main.truncated)) || (extra && Number(extra.truncated));
  const mainOk = !!(main && Number(main.exists));
  const extraOk = !!(extra && Number(extra.exists));
  cfgCtx = { sysId, name, cur, main, extra, mainOk, extraOk, remote, cut };
  if ($("cfg_title")) $("cfg_title").textContent = (sys ? sysName(sys) + " · " : "") + name +
    (cur.role ? " · " + cur.role : "");
  const nodeText = cur.node !== undefined && Number.isFinite(Number(cur.node)) ? fmt(cur.node) : "-";
  if ($("cfg_meta")) $("cfg_meta").textContent = "PID " + (Number(cur.pid) > 0 ? fmt(cur.pid) : "-") +
    " · " + t("appNode") + " " + nodeText + " · " + (main && main.path ? main.path : "-");
  if ($("cfg_main_label")) $("cfg_main_label").textContent = t("cfgMain");
  if ($("cfg_extra_label")) $("cfg_extra_label").textContent = t("cfgExtra");
  if ($("sys_cfg_save")) $("sys_cfg_save").textContent = t("cfgSave");
  if ($("sys_cfg_saverestart")) $("sys_cfg_saverestart").textContent = t("cfgSaveRestart");
  if ($("sys_cfg_close")) $("sys_cfg_close").textContent = t("cfgClose");
  if ($("sys_cfg_cancel")) $("sys_cfg_cancel").textContent = t("cfgClose");
  const hint = $("cfg_hint");
  if (hint) {
    hint.textContent = remote ? t("cfgRemote") : (cut ? t("cfgTruncated")
      : ((!mainOk && !extraOk) ? t("cfgEmpty") : ""));
  }
  const mainEl = $("cfg_main");
  if (mainEl) {
    mainEl.value = mainOk ? (main.text || "") : "";
    mainEl.disabled = !mainOk || !!cut;
  }
  const extraEl = $("cfg_extra");
  if (extraEl) {
    extraEl.value = extraOk ? (extra.text || "") : "";
    extraEl.disabled = !extraOk || !!cut;
  }
  if ($("cfg_extra_wrap")) $("cfg_extra_wrap").style.display = extraOk ? "" : "none";
  const saveBtn = $("sys_cfg_save");
  if (saveBtn) saveBtn.disabled = !!cut || (!mainOk && !extraOk);
  const rsBtn = $("sys_cfg_saverestart");
  if (rsBtn) {
    const can = !cut && (mainOk || extraOk) && !Number(cur.builtin) &&
      (remote || Number(cur.managed) === 1 || Number(cur.gateway) === 1);
    rsBtn.disabled = !can;
    rsBtn.title = can ? "" : t("cfgRestartOff");
  }
  const m = $("sys_cfg");
  if (m) m.classList.remove("hidden");
}
async function saveProcessConfig(restart) {
  if (!cfgCtx || !cfgCtx.cur) return;
  const { sysId, cur, main, extra, mainOk, extraOk, cut } = cfgCtx;
  if (cut) { toast(t("cfgTruncated"), false); return; }
  const body = { name: cur.name };
  if (main && mainOk) body.main = ($("cfg_main") && $("cfg_main").value) || "";
  if (extra && extraOk) body.extra = ($("cfg_extra") && $("cfg_extra").value) || "";
  if (!(main && mainOk) && !(extra && extraOk)) { toast(t("cfgEmpty"), false); return; }
  if (restart) body.restart = 1;
  const btn = $(restart ? "sys_cfg_saverestart" : "sys_cfg_save");
  if (btn) btn.disabled = true;
  try {
    const r = await api(sysPath(sysId, "/api/app/config"), { method: "POST", body: JSON.stringify(body) });
    const j = await r.json().catch(() => ({}));
    if (!r.ok || (j.code !== undefined && j.code !== 0)) {
      toast((restart ? t("cfgSaveRestart") : t("cfgSave")) + ": " + (j.msg || ("HTTP " + r.status)), false);
      return;
    }
    toast(restart ? t("cfgSavedRestart") : t("cfgSaved"), true);
    closeProcessConfig();
    setTimeout(loadOverview, 300);
    setTimeout(loadOverview, 1400);
  } catch (e) {
    toast((restart ? t("cfgSaveRestart") : t("cfgSave")) + ": " + ((e && e.message) || e), false);
  } finally {
    if (btn) btn.disabled = false;
  }
}
function onPanelClick(ev) {
  const btn = ev.target.closest("[data-pact]");
  if (!btn) return;
  const sysId = btn.dataset.sys;
  const p = panels.get(sysId);
  if (!p) return;
  if (btn.dataset.pact === "reload" || btn.dataset.pact === "retry") {
    reloadPanel(sysId);
    if (btn.dataset.pact === "retry") setTimeout(loadOverview, 200);
  } else if (btn.dataset.pact === "full") {
    const full = p.el.classList.toggle("ms-fullscreen");
    btn.textContent = full ? t("restore") : t("maximize");
  }
}
function closeFullscreen() {
  let closed = false;
  panels.forEach((p) => {
    if (p.el.classList.contains("ms-fullscreen")) {
      p.el.classList.remove("ms-fullscreen");
      const btn = p.el.querySelector('[data-pact="full"]');
      if (btn) btn.textContent = t("maximize");
      closed = true;
    }
  });
  return closed;
}

function updateClock() {
  const el = $("clk");
  if (!el) return;
  const d = new Date();
  const p2 = (n) => String(n).padStart(2, "0");
  el.textContent = p2(d.getHours()) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds());
}

async function boot() {
  try {
    const r = await api("/api/me");
    if (!r.ok) { showLogin(); return; }
    me = await r.json();
  } catch (e) {
    showLogin();
    return;
  }
  hideLogin();
  await loadSystems();
  const savedTab = localStorage.getItem("pitlane_tab");
  if (savedTab === "credit") {
    localStorage.setItem("pitlane_product_class", "credit");
    tab = "product";
  } else if (savedTab && TABS.includes(savedTab)) tab = savedTab;
  booted = true;
  applyLang();
  showTab(tab, true);
  loadOverview();
}

$("login_form").addEventListener("submit", doLogin);
$("logoutBtn").addEventListener("click", logout);
$("langBtn").addEventListener("click", toggleLang);
$("btn_refresh_all").addEventListener("click", () => {
  loadSystems().then(() => {
    if (tab !== "systems") ensurePanels(true);
    loadOverview();
  });
});
$("btn_reload_sys").addEventListener("click", reloadSystems);
$("tabs").addEventListener("click", (ev) => {
  const b = ev.target.closest("button[data-tab]");
  if (!b) return;
  showTab(b.dataset.tab);
});
$("ms_rail").addEventListener("click", (ev) => {
  const b = ev.target.closest("[data-sys]");
  if (b) focusSystem(b.dataset.sys);
});
$("ms_attn").addEventListener("click", () => {
  if (tab !== "systems") showTab("systems");
  const box = $("sys_attention");
  if (box) box.scrollIntoView({ behavior: "smooth", block: "start" });
});
$("muteBtn").addEventListener("click", toggleAlarmMute);
window.addEventListener("storage", (ev) => {
  if (ev.key !== "pitlane_mon_warn") return;
  alarmMuted = localStorage.getItem("pitlane_mon_warn") === "0";
  renderMuteBtn();
});
$("sec_systems").addEventListener("click", onSystemsClick);
$("panel_grid").addEventListener("click", onPanelClick);
window.addEventListener("keydown", (ev) => {
  if (ev.key !== "Escape") return;
  const m = $("sys_cfg");
  if (m && !m.classList.contains("hidden")) { closeProcessConfig(); return; }
  closeFullscreen();
});
if ($("sys_cfg_close")) $("sys_cfg_close").addEventListener("click", closeProcessConfig);
if ($("sys_cfg_cancel")) $("sys_cfg_cancel").addEventListener("click", closeProcessConfig);
if ($("sys_cfg_save")) $("sys_cfg_save").addEventListener("click", () => saveProcessConfig(false));
if ($("sys_cfg_saverestart")) $("sys_cfg_saverestart").addEventListener("click", () => saveProcessConfig(true));
if ($("sys_cfg")) $("sys_cfg").addEventListener("click", (ev) => { if (ev.target && ev.target.id === "sys_cfg") closeProcessConfig(); });

$("l_mode").value = localStorage.getItem("pitlane_mode") === "live" ? "live" : "test";
applyLang();
updateClock();
if (localStorage.getItem("pitlane_session") === "1") boot(); else showLogin();
setInterval(() => {
  updateClock();
  if (me) renderFreshness();
  if (me && Date.now() - lastOverviewAt >= 2500) loadOverview();
}, 1000);
