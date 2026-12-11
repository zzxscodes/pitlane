// Frontend session-phase check for client/assets/js/main.js.
//
// Loads the real module body in jsdom (with the ES import stripped and dock
// stubbed), then drives the phase/TIF helpers against synthetic session frames.
// Exits 0 with a notice when jsdom is not installed so the C++ test suite does
// not require Node.
'use strict';

const fs = require('fs');
const path = require('path');

let JSDOM;
try {
  JSDOM = require('jsdom').JSDOM;
} catch (e) {
  JSDOM = null;
}

const mainPath = path.join(__dirname, '..', 'client', 'assets', 'js', 'main.js');
let src = fs.readFileSync(mainPath, 'utf8');
src = src.replace(/^import\s+\{[^}]*\}\s+from\s+"\.\/dock\.js";\s*$/m,
                  'const createDock = () => ({}); const defaultLayout = () => ({});');

const test = `
(function () {
  sessionDoc = {
    gate: 1, auction_price: 1, sec: 9 * 3600 + 16 * 60, rows: [
      { id: "astock", session: 1, spans: [
        { b: 9 * 3600 + 15 * 60, e: 9 * 3600 + 20 * 60, kind: "auction", order: 1, cancel: 1 },
        { b: 9 * 3600 + 20 * 60, e: 9 * 3600 + 25 * 60, kind: "auction_nocancel", order: 1, cancel: 0 },
        { b: 9 * 3600 + 25 * 60, e: 9 * 3600 + 30 * 60, kind: "pre_open", order: 0, cancel: 0 },
        { b: 9 * 3600 + 30 * 60, e: 9 * 3600 + 59 * 60, kind: "continuous", order: 1, cancel: 1 },
        { b: 9 * 3600 + 59 * 60, e: 10 * 3600, kind: "auction_match", order: 0, cancel: 0 },
        { b: 10 * 3600, e: 11 * 3600 + 30 * 60, kind: "continuous", order: 1, cancel: 1 }
      ], prev_spans: [] },
      { id: "future-night-0230", session: 1, spans: [
        { b: 9 * 3600 + 25 * 60, e: 9 * 3600 + 29 * 60, kind: "auction", order: 1, cancel: 1 }
      ], prev_spans: [
        { b: 21 * 3600, e: 2 * 3600 + 30 * 60, kind: "continuous", order: 1, cancel: 1 }
      ] },
      { id: "us", session: 1, spans: [], prev_spans: [] }
    ]
  };
  instrMap = {
    "1": { session: "astock", tif: 39 },
    "2": { session: "future-night-0230", tif: 39 },
    "3": { session: "us", tif: 39 }
  };
  const p = phaseOf(1);
  if (!p || p.kind !== "auction" || !phaseAllowsOrder(p)) throw new Error("auction phase");
  if (!needsLimitPrice(1, 1) || !needsLimitPrice(1, 2) || needsLimitPrice(1, 0)) throw new Error("auction price rule");
  const sel = document.getElementById("d_tif");
  applyTifChoices(sel, "1");
  if (sel.value !== "2") throw new Error("auction TIF day: " + sel.value);
  const opt0 = sel.querySelector('option[value="0"]');
  const opt2 = sel.querySelector('option[value="2"]');
  if (!opt0.disabled || !opt0.hidden || opt2.disabled) throw new Error("auction TIF mask");

  sessionDoc.sec = 9 * 3600 + 21 * 60;
  const p2 = phaseOf(1);
  if (p2.kind !== "auction_nocancel" || p2.cancel !== 0) throw new Error("no-cancel phase");

  sessionDoc.sec = 10 * 3600;
  applyTifChoices(sel, "1");
  if (sel.querySelector('option[value="0"]').disabled || sel.value !== "2") throw new Error("continuous TIF restore");
  if (needsLimitPrice(1, 1)) throw new Error("continuous price rule");

  sessionDoc.sec = 3600;
  const pn = phaseOf(2);
  if (!pn || pn.kind !== "continuous" || !pn.known) throw new Error("night tail prev_spans");

  const pu = phaseOf(3);
  if (pu !== null) throw new Error("ladder-less US profile must not be gated");

  sessionDoc.sec = 9 * 3600 + 59 * 60 + 30;
  const pm = phaseOf(1);
  if (!pm || pm.kind !== "auction_match" || phaseAllowsOrder(pm)) throw new Error("auction_match phase");

  // Unified strategy performance view: inline and seat rows both render with
  // PnL, sparklines, a legend, and chart drawing without throwing.
  strategies = [
    { id: "local:s1", _native_id: "s1", _sys: "local", origin: "inline", seat: 0,
      state: 1, state_name: "running", kind: 2, window: 4, sign: 1, threshold_ppm: 10,
      acct: 1, instrument: 1, factor: 12, position: 1, signals: 2, orders: 2, rejects: 0,
      fills: 2, fill_qty: 2, realized: 7, unrealized: 3, pnl: 10 },
    { id: "mp:seat0", _native_id: "seat0", _sys: "mp", origin: "seat", seat: 0,
      state: 1, state_name: "running", kind: 2, window: 4, sign: 1, threshold_ppm: 10,
      acct: 1, instrument: 1, factor: 11, position: 1, signals: 2, orders: 2, rejects: 0,
      fills: 2, fill_qty: 2, realized: -3, unrealized: 1, pnl: -2 }
  ];
  accounts = [{ num: 1, id: "default", name: "Default" }];
  instrMap = { "1": { code: "au2602" } };
  UNI.sys = [{ id: "local", name: "local" }, { id: "mp", name: "MP" }];
  stratSeries = {
    "local:s1": [[1000, 10, 7, 3, 1, 12, 2, 2, 0], [2000, 12, 8, 4, 1, 14, 3, 3, 0]],
    "mp:seat0": [[1000, -5, -5, 0, 0, 10, 1, 1, 0], [2000, -2, -3, 1, 1, 11, 2, 2, 0]]
  };
  stratSelected = "local:s1";
  renderStrategies();
  renderStrategyPerf();
  if (document.querySelectorAll("#strat_rows tr[data-sp-row]").length !== 2)
    throw new Error("strategy rows rendered");
  if (document.querySelectorAll("#strat_rows svg.spark").length !== 2)
    throw new Error("strategy sparklines rendered");
  if (document.querySelectorAll("#sp_legend button[data-sp-id]").length !== 2)
    throw new Error("strategy legend rendered");
  const lg = document.querySelector('#sp_legend button[data-sp-id="mp:seat0"]');
  if (!lg) throw new Error("seat legend entry");
  lg.click();
  if (stratSelected !== "mp:seat0") throw new Error("strategy selection by legend");
  if (!document.getElementById("sp_legend") || !document.getElementById("sp_chart") ||
      !document.getElementById("sp_detail") || !document.getElementById("sp_mode"))
    throw new Error("strategy performance containers");
  const cb = document.querySelector('#sp_legend input[data-sp-vis="local:s1"]');
  if (!cb) throw new Error("strategy visibility checkbox");
  cb.checked = false;
  cb.dispatchEvent(new window.Event("change"));
  if (!stratHidden.has("local:s1")) throw new Error("strategy hidden toggle");
  document.getElementById("sp_mode").value = "norm";
  renderStrategyPerf();
  if (document.getElementById("sp_legend").querySelectorAll("button[data-sp-id]").length !== 2)
    throw new Error("normalized comparison keeps legend");
  stratHidden.clear();
  renderStrategyPerf();
  if (!Number.isFinite(stratPnl(strategies[0])) || stratReturnPpm(strategies[0]) === undefined)
    throw new Error("strategy pnl formatting helpers");

  window.__frontend_ok = true;
})();
`;

if (!JSDOM) {
  console.log('session_frontend_check: jsdom not installed; skipped DOM eval');
} else {
const legacyPath = path.join(__dirname, '..', 'client', 'assets', 'legacy.html');
const html = fs.readFileSync(legacyPath, 'utf8');
const dom = new JSDOM(html, { runScripts: 'outside-only', url: 'http://127.0.0.1/' });
dom.window.setInterval = () => 0;
dom.window.setTimeout = () => 0;
dom.window.requestAnimationFrame = () => 0;
dom.window.fetch = () => new Promise(() => {});
dom.window.Path2D = function () {};
const fakeCtx = new Proxy({
  measureText: () => ({ width: 0 }),
  createLinearGradient: () => ({ addColorStop: () => {} }),
  createRadialGradient: () => ({ addColorStop: () => {} }),
  getImageData: () => ({ data: [] })
}, {
  get(target, prop) {
    if (prop in target) return target[prop];
    return () => {};
  },
  set(target, prop, value) {
    target[prop] = value;
    return true;
  }
});
dom.window.HTMLCanvasElement.prototype.getContext = () => fakeCtx;
try {
  dom.window.eval(src + '\n' + test);
} catch (e) {
  console.error('session_frontend_check failed:', e && e.stack ? e.stack : e);
  process.exit(1);
}
if (!dom.window.__frontend_ok) {
  console.error('session_frontend_check failed');
  process.exit(1);
}
// Regression: an embedded frame or a remembered session must hide the login
// overlay before the deferred module runs; otherwise every tab switch flashes
// the login dialog while the new iframe parses.
const css = fs.readFileSync(path.join(__dirname, '..', 'client', 'assets', 'app.css'), 'utf8');
try {
  const embedDom = new JSDOM(html, {
    runScripts: 'dangerously',
    url: 'http://127.0.0.1/assets/legacy.html?embed=1&unified=1&tab=trade'
  });
  if (!embedDom.window.document.documentElement.classList.contains('embed'))
    throw new Error('embedded frame does not mark <html> before paint');
  const style = embedDom.window.document.createElement('style');
  style.textContent = css;
  embedDom.window.document.head.appendChild(style);
  if (embedDom.window.getComputedStyle(embedDom.window.document.getElementById('login')).display !== 'none')
    throw new Error('embedded login overlay is visible before module boot');
  const plainDom = new JSDOM(html, { runScripts: 'dangerously', url: 'http://127.0.0.1/assets/legacy.html' });
  if (plainDom.window.document.documentElement.classList.contains('embed'))
    throw new Error('standalone page must not set embed');

  const indexHtml = fs.readFileSync(path.join(__dirname, '..', 'client', 'index.html'), 'utf8');
  const indexDom = new JSDOM(indexHtml, {
    runScripts: 'dangerously',
    url: 'http://127.0.0.1/',
    beforeParse(w) { w.localStorage.setItem('pitlane_session', '1'); }
  });
  if (!indexDom.window.document.documentElement.classList.contains('has-session'))
    throw new Error('remembered session does not hide login before boot');
} catch (e) {
  console.error('session_frontend_check login-flash failed:', e && e.stack ? e.stack : e);
  process.exit(1);
}
}
// Regression: order status and column header share the filled key with the
// data-page bar fill column; the data-page key must stay separate so filled
// orders still read 已成交 / 成交 instead of 填充.
try {
  const legacySrc = fs.readFileSync(path.join(__dirname, '..', 'client', 'assets', 'legacy.html'), 'utf8');
  if (!src.includes('filled: "已成交"')) throw new Error('order phase filled is not 已成交');
  if (/filled:\s*"填充"/.test(src)) throw new Error('data fill key overrides the order filled label');
  if (legacySrc.includes('data-t="filled"')) throw new Error('table header still uses the order filled key');
  if (!legacySrc.includes('data-t="dqFilled"') || !legacySrc.includes('data-t="ordFilled"')) throw new Error('table header keys not split');
  if (!src.includes('    appConfPick,')) throw new Error('config picker handler not exported to inline onchange');
  if (!src.includes('    pickSite,')) throw new Error('site picker handler not exported to inline onclick');
  if (!src.includes('    loadRefTable,')) throw new Error('reference table handler not exported to inline onchange');
  if (legacySrc.includes('id="tq_rows"') || legacySrc.includes('id="pr_rows"')) throw new Error('trade/product still dump every quote row');
  if (legacySrc.includes('quote-strip') || src.includes('qchip')) throw new Error('all-instrument quote strip is still present');
  if (!legacySrc.includes('id="d_find"') || !legacySrc.includes('id="pr_find"') || !legacySrc.includes('id="cr_find"'))
    throw new Error('quote lookup search boxes missing');
  if (!legacySrc.includes('id="tq_stats"') || !legacySrc.includes('id="pr_stats"') || !legacySrc.includes('id="cr_quote"'))
    throw new Error('single-instrument quote panels missing');
  if (!src.includes('/api/quotes?name=')) throw new Error('console does not query quotes by selected name');
  if (!legacySrc.includes('id="d_pos"')) throw new Error('trade tab positions missing');
  if (!src.includes('pickBookPrice') || !src.includes('cancelOne') || !src.includes('confirmTicket'))
    throw new Error('click-to-price, per-order cancel, or confirm dialog missing');
  if (!src.includes('ticketRiskHints') || !src.includes('quoteStale') || !src.includes('nearLimit'))
    throw new Error('confirm-dialog stale-quote or near-limit hints missing');
  if (!src.includes('refuseBeyondLimit') || !src.includes('pxAboveUpper') || !src.includes('pxBelowLower'))
    throw new Error('frontend does not block prices beyond the daily limits');
  if (src.includes('/api/compliance') || legacySrc.includes('id="cmp_rows"'))
    throw new Error('compliance board is still present');
  if (!legacySrc.includes('id="borrow_rows"') || !src.includes('/api/borrow'))
    throw new Error('borrow board missing');
  if (!legacySrc.includes('id="dq_s_path"') || !src.includes('/api/data/score') || !src.includes('/api/data/fuse') ||
      !src.includes('/api/data/complete'))
    throw new Error('daily score, fuse, or completeness missing');
  if (!legacySrc.includes('id="etf_path"') || !src.includes('/api/clearing/etf') || !src.includes('/api/clearing/fee-split'))
    throw new Error('ETF expansion or fee split missing');
  if (!legacySrc.includes('id="fl_mark"') || !src.includes('mark_mode') || !legacySrc.includes('id="fl_scale"'))
    throw new Error('following mark mode missing');
  if (!legacySrc.includes('id="dq_q_session"'))
    throw new Error('data session filter missing');
  if (legacySrc.includes('data-tab="credit"')) throw new Error('credit is still a standalone tab');
  if (legacySrc.includes('id="p-credit"')) throw new Error('credit still has its own page section');
  if (!legacySrc.includes('<option value="credit"')) throw new Error('credit product class missing from product selector');
  if (!legacySrc.includes('pr-credit') || !src.includes('applyProductMode')) throw new Error('credit product mode missing');
  const multiSrc = fs.readFileSync(path.join(__dirname, '..', 'client', 'assets', 'js', 'multisys.js'), 'utf8');
  for (const key of ['procTitle', 'appNode']) {
    if (!multiSrc.includes(key + ':')) throw new Error('systems page translation missing: ' + key);
  }
} catch (e) {
  console.error('session_frontend_check wording failed:', e && e.stack ? e.stack : e);
  process.exit(1);
}
console.log('session_frontend_check: ok');
