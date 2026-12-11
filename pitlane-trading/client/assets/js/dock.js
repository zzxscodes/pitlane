// Dock layout for the console's monitoring page.
//
// A dock is a tree of containers: a split holds children side by side (or one
// above the other) with a draggable splitter between each pair, and a tab group
// holds panes that share one slot. A pane is pure content — the dock owns the
// title bar, the caret that folds it, and the tab strip — so a panel can move
// between slots without losing the table inside it.
//
// Interactions, in the order an operator meets them:
//   * drag a title bar and drop it on the left/right/top/bottom edge of another
//     pane to split that slot, or on its middle to add it as a tab;
//   * drag a splitter to resize the two neighbours it separates;
//   * click a title bar to fold the pane, double-click to maximize it;
//   * the whole tree is saved (order, sizes, folded set, active tabs) and restored
//     on the next load, so a layout an operator built survives a restart.
//
// Everything is plain DOM and pointer events; there is no framework and nothing
// polls. Panes are never re-created, so moving one preserves its scroll position,
// its canvas contents and the interval a renderer keeps on it.

const SPLIT_MIN = 120;   // a slot narrower than this cannot be grabbed reliably
const DRAG_SLOP = 4;     // pixels of movement before a title press becomes a drag
const STORAGE_PREFIX = "pitlane_dock:";

export function createDock(opts) {
  const root = typeof opts.root === "string" ? document.getElementById(opts.root) : opts.root;
  if (!root) return null;
  const key = STORAGE_PREFIX + (opts.key || "dock");

  // Panel registry: id -> { el, title, folded }. Built from the markup once.
  const panels = new Map();
  [...root.querySelectorAll("[data-pane]")].forEach((el) => {
    const id = el.dataset.pane;
    const head = el.querySelector(".mon-pane-head, .dk-head");
    const ttl = el.querySelector(".ttl");
    // The title keeps its `data-t` span so a language switch still finds it.
    const titleHtml = ttl ? ttl.outerHTML : '<span class="ttl">' + (el.dataset.title || id) + "</span>";
    if (head) head.remove();
    // The pane becomes content-only; a body wrapper keeps the existing padding.
    let body = el.querySelector(".mon-pane-body");
    if (!body) {
      body = document.createElement("div");
      body.className = "mon-pane-body";
      while (el.firstChild) body.appendChild(el.firstChild);
      el.appendChild(body);
    }
    el.classList.add("dk-pane");
    panels.set(id, { id, el, titleHtml, folded: false });
  });

  const defaultModel = opts.model ? opts.model() : defaultLayout([...panels.keys()]);

  let model = null;
  let dragging = null;      // { id, ghost, moved, fromTab:... }
  let maximized = null;     // { id, saved }

  // ---- model helpers -----------------------------------------------------

  function paneNode(id) { return { type: "pane", id }; }

  function tabsNode(ids) { return { type: "tabs", ids: ids.slice(), active: ids[0] }; }

  function hasPane(node, id) {
    if (!node) return false;
    if (node.type === "pane") return node.id === id;
    if (node.type === "tabs") return node.ids.indexOf(id) >= 0;
    return node.children.some((c) => hasPane(c, id));
  }

  // Removes a pane from the tree, pruning containers that end up empty. Returns the
  // new tree (the root may itself become empty).
  function removePane(node, id) {
    if (!node) return null;
    if (node.type === "pane") return node.id === id ? null : node;
    if (node.type === "tabs") {
      const ids = node.ids.filter((x) => x !== id);
      if (!ids.length) return null;
      return { type: "tabs", ids, active: ids.indexOf(node.active) >= 0 ? node.active : ids[0] };
    }
    const children = node.children.map((c) => removePane(c, id)).filter(Boolean);
    if (!children.length) return null;
    if (children.length === 1) return children[0];
    // A split that lost a child hands that child's share to its neighbour.
    const sizes = children.map((_, i) => (node.sizes && node.sizes[i]) || 1);
    const total = sizes.reduce((a, b) => a + b, 0) || 1;
    return { type: "split", dir: node.dir, children, sizes: sizes.map((s) => s / total) };
  }

  // Inserts `id` next to `targetId` according to the drop zone. `side` is one of
  // left | right | top | bottom | center.
  function insertPane(node, targetId, id, side) {
    if (!node) return paneNode(id);
    if (node.type === "pane" && node.id === targetId) {
      if (side === "center") return tabsNode([node.id, id]);
      const dir = side === "left" || side === "right" ? "h" : "v";
      const pair = side === "left" || side === "top" ? [paneNode(id), node] : [node, paneNode(id)];
      return { type: "split", dir, children: pair, sizes: [0.5, 0.5] };
    }
    if (node.type === "tabs" && node.ids.indexOf(targetId) >= 0) {
      if (side === "center") {
        const ids = node.ids.concat([id]);
        return { type: "tabs", ids, active: id };
      }
      // Splitting a tab away from its group: the group keeps the others and the new
      // pane takes the requested edge of the whole group.
      const dir = side === "left" || side === "right" ? "h" : "v";
      const pair = side === "left" || side === "top" ? [paneNode(id), node] : [node, paneNode(id)];
      return { type: "split", dir, children: pair, sizes: [0.5, 0.5] };
    }
    if (node.type === "split") {
      return {
        type: "split",
        dir: node.dir,
        sizes: node.sizes,
        children: node.children.map((c) => insertPane(c, targetId, id, side))
      };
    }
    return node;
  }

  function normalize(node) {
    if (!node) return null;
    if (node.type === "pane") return node;
    if (node.type === "tabs") {
      const ids = node.ids.filter((id) => panels.has(id));
      if (!ids.length) return null;
      return { type: "tabs", ids, active: ids.indexOf(node.active) >= 0 ? node.active : ids[0] };
    }
    const children = node.children.map(normalize).filter(Boolean);
    if (!children.length) return null;
    if (children.length === 1) return children[0];
    const sizes = children.map((_, i) => {
      const v = node.sizes && node.sizes[i];
      return Number.isFinite(v) && v > 0 ? v : 1 / children.length;
    });
    const total = sizes.reduce((a, b) => a + b, 0) || 1;
    return { type: "split", dir: node.dir === "v" ? "v" : "h", children, sizes: sizes.map((s) => s / total) };
  }

  // ---- rendering ---------------------------------------------------------

  function makeHead(pane, inTabs, tabCount) {
    const head = document.createElement("div");
    head.className = "dk-head";
    head.draggable = true;
    head.dataset.pane = pane.id;
    if (inTabs && tabCount > 1) {
      // Inside a tab group the group draws the strip; the head then only carries
      // the fold caret so the strip stays one row.
      head.classList.add("dk-head-inline");
    }
    const caret = document.createElement("span");
    caret.className = "dk-caret";
    caret.textContent = "▾";
    caret.title = "fold";
    head.appendChild(caret);

    const title = document.createElement("span");
    title.className = "dk-title";
    title.innerHTML = pane.titleHtml;
    head.appendChild(title);

    const grow = document.createElement("span");
    grow.className = "grow";
    head.appendChild(grow);

    const cnt = document.createElement("span");
    cnt.className = "dk-cnt hint";
    cnt.dataset.cnt = pane.id;
    head.appendChild(cnt);

    const max = document.createElement("button");
    max.className = "dk-btn";
    max.type = "button";
    max.textContent = "⤢";
    max.title = "maximize";
    head.appendChild(max);

    max.addEventListener("click", (ev) => {
      ev.stopPropagation();
      toggleMaximize(pane.id);
    });
    caret.addEventListener("click", (ev) => {
      ev.stopPropagation();
      toggleFold(pane.id);
    });
    head.addEventListener("click", (ev) => {
      if (ev.target.closest(".dk-btn")) return;
      if (head.dataset.dragged === "1") return;
      toggleFold(pane.id);
    });
    head.addEventListener("dblclick", (ev) => {
      if (ev.target.closest(".dk-btn") || ev.target.closest(".dk-caret")) return;
      toggleMaximize(pane.id);
    });
    wireHeadDrag(head, pane.id);
    return head;
  }

  function renderNode(node, parentEl) {
    if (!node) return;
    if (node.type === "pane" || node.type === "tabs") {
      const ids = node.type === "pane" ? [node.id] : node.ids;
      const box = document.createElement("div");
      box.className = "dk-tabs";
      box.dataset.node = "tabs";

      if (ids.length > 1) {
        const strip = document.createElement("div");
        strip.className = "dk-strip";
        ids.forEach((id) => {
          const p = panels.get(id);
          const tab = document.createElement("div");
          tab.className = "dk-tab" + (id === node.active ? " active" : "");
          tab.dataset.tab = id;
          tab.innerHTML = p ? p.titleHtml : id;
          tab.addEventListener("click", () => {
            node.active = id;
            save();
            render();
          });
          strip.appendChild(tab);
        });
        box.appendChild(strip);
      }

      ids.forEach((id) => {
        const p = panels.get(id);
        if (!p) return;
        const active = ids.length === 1 || node.active === id;
        p.el.classList.toggle("hidden", !active);
        p.el.classList.toggle("folded", p.folded);
        if (ids.length > 1) {
          // The strip already names the pane, so drop the per-pane head there.
          const stale = p.el.querySelector(".dk-head");
          if (stale) stale.remove();
        } else if (!p.el.querySelector(".dk-head")) {
          p.el.insertBefore(makeHead(p, false, 1), p.el.firstChild);
        }
        if (!p.el.parentNode || p.el.parentNode !== box) box.appendChild(p.el);
      });
      parentEl.appendChild(box);
      return;
    }

    // split
    const box = document.createElement("div");
    box.className = "dk-split " + (node.dir === "v" ? "v" : "h");
    node.children.forEach((child, i) => {
      if (i > 0) box.appendChild(makeSplitter(node, i));
      // The cell is the sizing wrapper: it carries the flex share the splitter
      // adjusts, so it must be the element appended, not the node rendered inside
      // it. Appending the child directly would drop the share and let every pane
      // fall back to its natural width.
      const cell = document.createElement("div");
      cell.className = "dk-cell";
      cell.style.flex = String(node.sizes[i] || 1 / node.children.length) + " 1 0";
      renderNode(child, cell);
      box.appendChild(cell);
    });
    parentEl.appendChild(box);
  }

  function makeSplitter(node, index) {
    const sp = document.createElement("div");
    sp.className = "dk-splitter";
    sp.addEventListener("mousedown", (ev) => {
      ev.preventDefault();
      const split = sp.parentNode;
      const cells = [...split.children].filter((c) => c !== sp);
      const before = cells[index - 1];
      const after = cells[index];
      if (!before || !after) return;
      const horizontal = node.dir !== "v";
      const start = horizontal ? ev.clientX : ev.clientY;
      const b0 = before.getBoundingClientRect();
      const a0 = after.getBoundingClientRect();
      const span = (horizontal ? b0.width + a0.width : b0.height + a0.height) || 1;
      sp.classList.add("active");
      const move = (e) => {
        const delta = (horizontal ? e.clientX : e.clientY) - start;
        const bSize = (horizontal ? b0.width : b0.height) + delta;
        const aSize = (horizontal ? a0.width : a0.height) - delta;
        if (bSize < SPLIT_MIN || aSize < SPLIT_MIN) return;
        const share = bSize / span;
        node.sizes[index - 1] = share;
        node.sizes[index] = 1 - share;
        // Adjust the whole vector so the neighbours keep their proportions.
        before.style.flex = share + " 1 0";
        after.style.flex = (1 - share) + " 1 0";
      };
      const up = () => {
        sp.classList.remove("active");
        window.removeEventListener("mousemove", move);
        window.removeEventListener("mouseup", up);
        save();
      };
      window.addEventListener("mousemove", move);
      window.addEventListener("mouseup", up);
    });
    return sp;
  }

  function render() {
    root.innerHTML = "";
    const wrap = document.createElement("div");
    wrap.className = "dk-root";
    renderNode(model, wrap);
    root.appendChild(wrap);
    applyFoldClasses();
  }

  function applyFoldClasses() {
    panels.forEach((p) => {
      p.el.classList.toggle("folded", p.folded);
      const caret = p.el.querySelector(".dk-caret");
      if (caret) caret.textContent = p.folded ? "▸" : "▾";
    });
  }

  // ---- drag a pane to another slot ---------------------------------------

  function wireHeadDrag(head, id) {
    let pressX = 0, pressY = 0, armed = false, ghost = null;

    head.addEventListener("dragstart", (ev) => {
      // Native drag starts immediately; suppress it until the pointer has moved,
      // so a click that folds a pane does not also begin a move.
      if (!armed) {
        ev.preventDefault();
        return;
      }
      ev.dataTransfer.effectAllowed = "move";
      try { ev.dataTransfer.setData("text/plain", id); } catch (e) { /* ignore */ }
      dragging = { id };
    });
    head.addEventListener("dragend", () => {
      clearZones();
      dragging = null;
      head.dataset.dragged = "0";
    });

    head.addEventListener("mousedown", (ev) => {
      if (ev.button !== 0) return;
      if (ev.target.closest(".dk-btn") || ev.target.closest(".dk-caret")) return;
      pressX = ev.clientX;
      pressY = ev.clientY;
      const move = (e) => {
        if (Math.abs(e.clientX - pressX) + Math.abs(e.clientY - pressY) > DRAG_SLOP) armed = true;
        if (!armed || ghost) return;
        // A lightweight ghost follows the pointer; the real pane stays put until
        // the drop, so a cancelled drag leaves the layout untouched.
        head.dataset.dragged = "1";
        ghost = document.createElement("div");
        ghost.className = "dk-ghost";
        const label = head.querySelector(".dk-title");
        ghost.textContent = label ? label.textContent : id;
        document.body.appendChild(ghost);
        dragging = { id, ghost };
        showZoneTarget(e.clientX, e.clientY);
      };
      const up = () => {
        window.removeEventListener("mousemove", move);
        window.removeEventListener("mouseup", up);
        if (ghost) ghost.remove();
        ghost = null;
        clearZones();
        setTimeout(() => { armed = false; head.dataset.dragged = "0"; }, 0);
        dragging = null;
      };
      window.addEventListener("mousemove", (e) => {
        move(e);
        if (!ghost) return;
        ghost.style.left = e.clientX + 12 + "px";
        ghost.style.top = e.clientY + 12 + "px";
        showZoneTarget(e.clientX, e.clientY);
      });
      window.addEventListener("mouseup", up);
    });
  }

  function clearZones() {
    root.querySelectorAll(".dk-zone").forEach((z) => z.remove());
    root.querySelectorAll(".dk-target").forEach((z) => z.classList.remove("dk-target"));
  }

  // Finds the pane under the pointer and overlays five drop zones on it. The zone
  // is decided by where inside the pane the pointer sits: the outer quarter of each
  // edge splits, the middle becomes a tab.
  function showZoneTarget(x, y) {
    clearZones();
    if (!dragging) return;
    const el = document.elementFromPoint(x, y);
    const paneEl = el && el.closest(".dk-pane");
    if (!paneEl) return;
    const id = paneEl.dataset.pane;
    if (!id || id === dragging.id) return;
    const box = paneEl.getBoundingClientRect();
    const fx = (x - box.left) / box.width;
    const fy = (y - box.top) / box.height;
    const edge = Math.min(fx, 1 - fx, fy, 1 - fy);
    let side = "center";
    if (edge < 0.25) {
      side = fx < 0.25 ? "left" : fx > 0.75 ? "right" : fy < 0.25 ? "top" : "bottom";
    }
    paneEl.classList.add("dk-target");
    const zone = document.createElement("div");
    zone.className = "dk-zone";
    const RECTS = {
      left: ["0%", "0%", "50%", "100%"],
      right: ["50%", "0%", "50%", "100%"],
      top: ["0%", "0%", "100%", "50%"],
      bottom: ["0%", "50%", "100%", "50%"],
      center: ["20%", "20%", "60%", "60%"]
    };
    const [l, t, w, h] = RECTS[side];
    zone.style.left = l; zone.style.top = t; zone.style.width = w; zone.style.height = h;
    zone.dataset.side = side;
    zone.dataset.target = id;
    paneEl.appendChild(zone);
    // The drop is handled on the pane so the zone can stay non-interactive.
    paneEl.onmouseup = () => dock(id, side);
    dragging.side = side;
    dragging.target = id;
  }

  function dock(targetId, side) {
    if (!dragging || !dragging.id) return;
    const id = dragging.id;
    if (id === targetId) return;
    let tree = removePane(model, id);
    if (!tree) tree = paneNode(id);
    tree = insertPane(tree, targetId, id, side);
    model = normalize(tree) || paneNode(id);
    const node = findPane(model, targetId);
    if (node && node.type === "tabs") node.active = targetId;
    save();
    render();
  }

  function findPane(node, id) {
    if (!node) return null;
    if (node.type === "pane") return node.id === id ? node : null;
    if (node.type === "tabs") return node.ids.indexOf(id) >= 0 ? node : null;
    for (const c of node.children) {
      const hit = findPane(c, id);
      if (hit) return hit;
    }
    return null;
  }

  // ---- fold, maximize, persist ------------------------------------------

  function toggleFold(id) {
    const p = panels.get(id);
    if (!p) return;
    p.folded = !p.folded;
    applyFoldClasses();
    save();
  }

  function toggleMaximize(id) {
    if (maximized && maximized.id === id) {
      model = maximized.saved;
      maximized = null;
      save();
      render();
      return;
    }
    maximized = { id, saved: model };
    model = paneNode(id);
    save();
    render();
  }

  function save() {
    try {
      localStorage.setItem(key, JSON.stringify({
        model,
        folded: [...panels.values()].filter((p) => p.folded).map((p) => p.id)
      }));
    } catch (e) { /* storage may be full or blocked; the layout then just does not persist */ }
  }

  function load() {
    let saved = null;
    try { saved = JSON.parse(localStorage.getItem(key) || "null"); } catch (e) { saved = null; }
    if (saved && saved.model) {
      // Anything the saved tree does not mention is appended, so a panel added to
      // the markup by a later build still appears.
      const tree = normalize(saved.model);
      if (tree) {
        panels.forEach((p) => { p.folded = (saved.folded || []).indexOf(p.id) >= 0; });
        const missing = [...panels.keys()].filter((id) => !hasPane(tree, id));
        if (!missing.length) return tree;
        // Fold the strays into the first slot as tabs so nothing is lost.
        const first = firstPane(tree);
        let out = tree;
        missing.forEach((id) => {
          out = first ? insertPane(out, first, id, "center") : paneNode(id);
        });
        return normalize(out);
      }
    }
    return null;
  }

  function firstPane(node) {
    if (!node) return null;
    if (node.type === "pane") return node.id;
    if (node.type === "tabs") return node.ids[0];
    for (const c of node.children) {
      const hit = firstPane(c);
      if (hit) return hit;
    }
    return null;
  }

  function reset() {
    try { localStorage.removeItem(key); } catch (e) { /* ignore */ }
    panels.forEach((p) => { p.folded = false; });
    maximized = null;
    model = normalize(defaultModel) || paneNode([...panels.keys()][0]);
    render();
  }

  // ---- public API --------------------------------------------------------

  model = load() || normalize(defaultModel) || paneNode([...panels.keys()][0]);
  render();

  return {
    reset,
    toggleFold,
    toggleMaximize,
    // Lets a renderer put "tripped/total" on a pane's title bar.
    setCount(id, text, warn) {
      const el = root.querySelector('.dk-cnt[data-cnt="' + id + '"]');
      if (!el) return;
      el.textContent = text;
      el.className = "dk-cnt hint" + (warn ? " warn-ink" : "");
    },
    // Re-apply the fold classes after a language switch redraws the titles.
    refresh() { applyFoldClasses(); },
    // Bring a pane to the front of its tab group, unfold it and scroll it into
    // view. The process inventory uses this so clicking "config" shows the pane
    // instead of only loading data into a tab the operator still has to find.
    show(id) {
      const activate = (node) => {
        if (!node) return false;
        if (node.type === "pane") return node.id === id;
        if (node.type === "tabs") {
          if (node.ids.indexOf(id) < 0) return false;
          node.active = id;
          return true;
        }
        if (node.type === "split") {
          for (const c of node.children) if (activate(c)) return true;
        }
        return false;
      };
      if (!activate(model)) return false;
      const p = panels.get(id);
      if (p) p.folded = false;
      render();
      applyFoldClasses();
      requestAnimationFrame(() => {
        const el = p && p.el;
        if (el) el.scrollIntoView({ block: "nearest", inline: "nearest" });
      });
      return true;
    }
  };
}

// The layout a fresh browser gets: the seven aggregation axes across the top, the
// detail and the trend beside them, and the operational panes along the bottom.
// Anything an operator changes from here is remembered instead.
export function defaultLayout(ids) {
  const pick = (...names) => names.filter((n) => ids.indexOf(n) >= 0);
  const tabs = (list) => (list.length === 1 ? { type: "pane", id: list[0] }
    : { type: "tabs", ids: list, active: list[0] });
  const row = (list) => (list.length === 1 ? tabs(list) : {
    type: "split",
    dir: "h",
    sizes: list.map(() => 1 / list.length),
    children: list.map((id) => ({ type: "pane", id }))
  });

  // Rows one and two: the aggregation axes, laid in the reference desk's 3+3 order so
  // a row of panes fits a normal screen without horizontal scrolling. `detail` and the
  // market axis share the third row; everything else is tabbed underneath.
  const r1 = pick("total", "product", "account");
  const r2 = pick("strategy", "product_strategy", "account_strategy");
  const r3 = pick("account_market", "detail");

  // Below them, three themed tab groups rather than one long strip: configuration,
  // the trading core, and diagnostics. Twenty-odd titles in one row is a list an
  // operator has to scan; three short ones are three things they can recognise.
  const config = pick("sites", "members", "groups", "acctlimits", "bands", "placeamt", "refdata", "siteform", "appform", "appconf");
  const core = pick("ops_overview", "ops_host", "ops_apps", "ops_roles", "ops_gateways");
  const diag = pick("ops_decode", "ops_hops", "ops_perf", "ops_seats", "ops_logs", "ops_canary", "ops_replay", "trend");

  // Anything not named above still gets a place, so a pane added to the markup is
  // never dropped from a fresh layout just because nobody listed it here.
  const seen = new Set([...r1, ...r2, ...r3, ...config, ...core, ...diag]);
  ids.forEach((id) => { if (!seen.has(id)) diag.push(id); });

  const rows = [];
  if (r1.length) rows.push(row(r1));
  if (r2.length) rows.push(row(r2));
  if (r3.length) rows.push(row(r3));
  const lower = [config, core, diag].filter((g) => g.length);
  if (lower.length) {
    rows.push(lower.length === 1 ? tabs(lower[0]) : {
      type: "split",
      dir: "h",
      sizes: lower.map(() => 1 / lower.length),
      children: lower.map(tabs)
    });
  }
  if (rows.length === 1) return rows[0];
  // The three axis rows share the top half in equal parts; the grouped panes take
  // the rest. Three equal rows is what makes the reference layout readable: no row
  // is starved, and every axis pane gets the same height.
  const axisRows = r3.length ? 3 : 2;
  const rest = rows.length - axisRows;
  const axisShare = rest > 0 ? 0.58 / axisRows : 1 / rows.length;
  const sizes = rows.map((_, i) => (i < axisRows ? axisShare : 0.42 / rest));
  return { type: "split", dir: "v", sizes, children: rows };
}
