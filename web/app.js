"use strict";
// TRIX Node Inverter (TN-INV) web UI. One page, hash routes, no external files: the gateway
// often sits on a network without internet.

const $ = (sel, root = document) => root.querySelector(sel);
const $$ = (sel, root = document) => Array.from(root.querySelectorAll(sel));
const esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
const num = (v, d = 0) => (v === null || v === undefined || Number.isNaN(+v) ? "-" : (+v).toFixed(d));
const kw = (w) => (Math.abs(w) >= 1000 ? `${num(w / 1000, 2)}<small>kW</small>` : `${num(w)}<small>W</small>`);

let auth = {};
let page = null; // { stop() } of the current view
let loadedFw = null; // firmware this copy of the UI came with

// ---------------------------------------------------------------- api

async function api(path, { method = "GET", body, raw } = {}) {
  const opt = { method, credentials: "same-origin", headers: {} };
  if (body !== undefined) {
    opt.headers["Content-Type"] = "application/json";
    opt.body = JSON.stringify(body);
  }
  if (raw) opt.body = raw;
  let res;
  try {
    res = await fetch(path, opt);
  } catch (e) {
    setLink(false, "offline");
    throw new Error("gateway not reachable");
  }
  let data = null;
  const type = res.headers.get("Content-Type") || "";
  if (type.includes("json")) data = await res.json().catch(() => null);
  else data = await res.text();
  if (res.status === 401 && data && (data.error === "unauthorized" || data.error === "setup_required")) {
    await refreshAuth();
    route();
    throw new Error("signed out");
  }
  if (!res.ok) {
    const msg = data && data.error ? data.error + (data.hint ? `: ${data.hint}` : "") : `HTTP ${res.status}`;
    const err = new Error(msg);
    err.status = res.status;
    err.data = data;
    throw err;
  }
  return data;
}

function toast(msg, ms = 3500) {
  const t = $("#toast");
  t.textContent = msg;
  t.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => (t.hidden = true), ms);
}

function setLink(ok, text) {
  const el = $("#link-state");
  el.className = "pill " + (ok === true ? "ok" : ok === false ? "bad" : "warn");
  el.textContent = text;
}

async function refreshAuth() {
  auth = await fetch("/api/auth", { credentials: "same-origin" }).then((r) => r.json()).catch(() => ({}));
  // A tab left open across a firmware update keeps running the old script, because moving
  // between pages only changes the hash. Load the new UI as soon as the version changes.
  if (auth.fw) {
    if (loadedFw && auth.fw !== loadedFw) {
      location.reload();
      return auth;
    }
    loadedFw = auth.fw;
  }
  $("#brand-name").textContent = auth.device || "TRIX Node Inverter";
  $("#brand-sub").textContent = auth.fw ? `firmware ${auth.fw}` : "";
  $("#nav").hidden = !auth.authed;
  $("#logout").hidden = !auth.authed;
  return auth;
}

// Runs fn now and every ms until the view changes. Skips a tick while the
// previous call is still running, so a slow inverter never stacks requests.
function every(ms, fn) {
  let busy = false;
  let stopped = false;
  const tick = async () => {
    if (busy || stopped || document.hidden) return;
    busy = true;
    try { await fn(); } catch (e) { /* shown by the view */ }
    busy = false;
  };
  tick();
  const id = setInterval(tick, ms);
  return () => { stopped = true; clearInterval(id); };
}

// ---------------------------------------------------------------- forms

// fields: [{key, label, type: text|number|password|select|bool, options:[[v,label]], hint, min, max, step}]
function formHtml(fields, values) {
  return fields.map((f) => {
    const v = values[f.key];
    let input;
    if (f.type === "select") {
      input = `<select name="${f.key}">${f.options.map(([o, l]) => `<option value="${esc(o)}"${String(o) === String(v) ? " selected" : ""}>${esc(l)}</option>`).join("")}</select>`;
    } else if (f.type === "bool") {
      input = `<label class="check"><input type="checkbox" name="${f.key}"${v ? " checked" : ""}> ${esc(f.check || "Enabled")}</label>`;
    } else if (f.type === "password") {
      input = `<input type="password" name="${f.key}" autocomplete="new-password" placeholder="${values[f.key + "_set"] ? "unchanged" : ""}">`;
    } else {
      const extra = f.type === "number" ? ` min="${f.min ?? ""}" max="${f.max ?? ""}" step="${f.step ?? 1}"` : "";
      input = `<input type="${f.type || "text"}" name="${f.key}" value="${esc(v)}"${extra}>`;
    }
    return `<div class="row"><label for="${f.key}">${esc(f.label)}</label><div>${input}${f.hint ? `<div class="hint">${esc(f.hint)}</div>` : ""}</div></div>`;
  }).join("");
}

function formValues(form, fields, original) {
  const out = {};
  for (const f of fields) {
    const el = form.elements[f.key];
    if (!el) continue;
    let v;
    if (f.type === "bool") v = el.checked;
    else if (f.type === "number" || f.numeric) v = el.value === "" ? undefined : Number(el.value);
    else v = el.value;
    if (f.type === "password" && v === "") continue;
    if (v !== undefined && v !== original[f.key]) out[f.key] = v;
  }
  return out;
}

// A settings card bound to /api/config.
function configCard(container, title, fields, intro = "") {
  container.insertAdjacentHTML("beforeend", `<section class="card"><h2>${esc(title)}</h2>${intro}<form><div class="body muted">Loading...</div><div class="actions"><button type="submit">Save</button></div></form></section>`);
  const card = container.lastElementChild;
  const form = $("form", card);
  let current = {};
  let shown = fields;
  const load = async () => {
    current = await api("/api/config");
    shown = fields.filter((f) => !f.show || f.show(current));
    $(".body", form).innerHTML = formHtml(shown, current);
    const fixed = $("[data-fixed]", card);
    if (fixed && current.pins_fixed) {
      fixed.textContent = `RS485 pins are fixed by the board: RX ${current.pin_rx}, TX ${current.pin_tx}, DE/RE ${current.pin_de}.`;
      fixed.hidden = false;
    }
  };
  form.addEventListener("submit", async (e) => {
    e.preventDefault();
    const changes = formValues(form, shown, current);
    if (!Object.keys(changes).length) return toast("Nothing changed");
    try {
      const r = await api("/api/config", { method: "POST", body: changes });
      current = r.config;
      $(".body", form).innerHTML = formHtml(fields, current);
      toast(r.errors.length ? `Saved with notes: ${r.errors.join("; ")}` : `Saved (${r.changed})`, r.errors.length ? 8000 : 3000);
    } catch (err) {
      toast(`Save failed: ${err.message}`);
    }
  });
  load().catch((e) => ($(".body", form).textContent = e.message));
  return card;
}

// Admin unlock box used on every page that needs it.
function elevationBox(container, onChange) {
  const box = document.createElement("div");
  box.className = "notice";
  container.prepend(box);
  let timer = null;
  const draw = () => {
    clearInterval(timer);
    if (auth.elevated) {
      let left = auth.elevated_left_s;
      box.className = "notice ok";
      box.innerHTML = `Admin unlocked: changes are allowed for <strong id="elev-left"></strong>. <button class="ghost" id="elev-drop">Lock now</button>`;
      const show = () => ($("#elev-left", box).textContent = `${Math.floor(left / 60)}:${String(left % 60).padStart(2, "0")}`);
      show();
      timer = setInterval(() => {
        left -= 1;
        if (left <= 0) {
          auth.elevated = false;
          draw();
          onChange && onChange();
        } else show();
      }, 1000);
      $("#elev-drop", box).onclick = async () => {
        await api("/api/auth/unelevate", { method: "POST" });
        await refreshAuth();
        draw();
        onChange && onChange();
      };
    } else if (!auth.admin_set) {
      box.className = "notice warn";
      box.innerHTML = `Changes are locked. Set an admin password first on the <a href="#/system">System</a> page.`;
    } else {
      box.className = "notice warn";
      box.innerHTML = `<form class="inline" style="display:flex;gap:8px;flex-wrap:wrap;align-items:center">Changes are locked.
        <input type="password" name="pw" placeholder="Admin password" autocomplete="current-password" style="max-width:220px">
        <button type="submit">Unlock for 15 minutes</button></form>`;
      $("form", box).onsubmit = async (e) => {
        e.preventDefault();
        try {
          await api("/api/auth/elevate", { method: "POST", body: { password: e.target.pw.value } });
          await refreshAuth();
          draw();
          onChange && onChange();
        } catch (err) {
          toast(`Unlock failed: ${err.message}`);
        }
      };
    }
  };
  draw();
  return { stop: () => clearInterval(timer), redraw: draw };
}

// ---------------------------------------------------------------- sign in

function viewSignIn(view) {
  const setup = auth.setup_required;
  view.innerHTML = `<div class="center-box card">
    <h1>${setup ? "Create a password" : "Sign in"}</h1>
    <p class="muted small">${setup ? "This gateway has no web password yet. Choose one (6 characters or more); you will need it to open these pages." : esc(auth.device || "")}</p>
    <form>
      <div class="row" style="grid-template-columns:1fr"><input type="password" name="pw" placeholder="Password" autocomplete="${setup ? "new-password" : "current-password"}" required minlength="${setup ? 6 : 1}"></div>
      ${setup ? `<div class="row" style="grid-template-columns:1fr"><input type="password" name="pw2" placeholder="Repeat password" autocomplete="new-password" required></div>` : ""}
      <div class="actions"><button type="submit">${setup ? "Save and sign in" : "Sign in"}</button></div>
    </form></div>`;
  $("form", view).onsubmit = async (e) => {
    e.preventDefault();
    const f = e.target;
    if (setup && f.pw.value !== f.pw2.value) return toast("The two passwords differ");
    try {
      await api(setup ? "/api/auth/setup" : "/api/auth/login", { method: "POST", body: { password: f.pw.value } });
      await refreshAuth();
      route();
    } catch (err) {
      toast(err.message);
    }
  };
  $("input", view).focus();
  return {};
}

// ---------------------------------------------------------------- dashboard

// Power flow hero, ported from the SolarMonitor app (lib/widgets/hero_house.dart,
// design v10): the house picture with glowing dots running along its
// wires. The picture is drawn by scripts/draw_house.py, whose wires follow HERO_PATHS. Coordinates are in the 400x620 space of the mockup; everything else
// scales with the card width (1 unit = 0.25cqw). Text only, no pictograms.
const HERO_PATHS = {
  pv: [[154, 212], [181, 259], [177, 288], [185, 301], [214, 329], [224, 337]],
  load: [[232, 350], [252, 356], [290, 360]],
  batt: [[229, 352], [230, 360], [228, 372]],
  grid: [[342, 264], [344, 300], [290, 345]],
};
const HERO_POINTERS = [
  [[56, 120], [56, 166], [148, 206]],
  [[262, 116], [282, 150], [290, 340]],
  [[88, 486], [88, 430], [212, 384]],
  [[330, 486], [344, 300], [342, 264]],
];
const HERO_DOTS = { pv: 3, load: 3, batt: 2, grid: 3 };
const HERO_COLOR = { pv: "pv", load: "pv", batt: "batt", grid: "grid" };

function heroHouse(container) {
  const d = (pts) => "M" + pts.map((p) => p.join(" ")).join(" L");
  let dots = "";
  for (const [id, n] of Object.entries(HERO_DOTS)) {
    for (let i = 0; i < n; i++) {
      dots += `<circle r="5.5" class="hero-glow h-${HERO_COLOR[id]}" data-f="${id}" data-i="${i}" opacity="0"/>`;
      dots += `<circle r="2.5" class="hero-core h-${HERO_COLOR[id]}" data-f="${id}" data-i="${i}" opacity="0"/>`;
    }
  }
  const callout = (id, pos, label) =>
    `<div class="hero-co" style="${pos}"><div class="hero-co-l" id="hl-${id}">${label}</div><div class="hero-co-v" id="hv-${id}">-</div><div class="hero-co-p h-${HERO_COLOR[id]}" id="hp-${id}"></div></div>`;
  container.innerHTML = `<div class="hero">
    <div class="hero-shadow"></div>
    <img class="hero-house" src="/house.webp" alt="">
    <svg class="hero-flow" viewBox="0 0 400 620" aria-hidden="true">
      <defs><filter id="hero-blur" x="-1" y="-1" width="3" height="3"><feGaussianBlur stdDeviation="2.6"/></filter></defs>
      ${HERO_POINTERS.map((p) => `<path class="hero-pointer" d="${d(p)}"/>`).join("")}
      ${Object.entries(HERO_PATHS).map(([id, p]) => `<path class="hero-path" id="hpath-${id}" d="${d(p)}"/>`).join("")}
      ${dots}
    </svg>
    ${callout("pv", "top:15.5cqw;left:6cqw", "PV")}
    ${callout("load", "top:15cqw;left:53cqw", "LOAD")}
    ${callout("batt", "bottom:11.5cqw;left:6cqw", "BATTERY")}
    ${callout("grid", "bottom:11.5cqw;right:6cqw;text-align:right", "GRID")}
    <div class="hero-upd" id="hero-upd"></div>
  </div>`;

  const paths = {};
  for (const id of Object.keys(HERO_PATHS)) {
    const el = $("#hpath-" + id, container);
    paths[id] = { el, len: el.getTotalLength() };
  }
  const circles = $$("circle[data-f]", container);
  const phase = { pv: 0, load: 0, batt: 0, grid: 0 };
  const flow = { pv: 0, load: 0, batt: 0, grid: 0 };   // watts per wire
  const on = { pv: false, load: false, batt: false, grid: false };
  const rev = { pv: false, load: false, batt: false, grid: false };
  const still = matchMedia("(prefers-reduced-motion: reduce)").matches;
  // turns per second by power: much power = fast (slowest ~0.15, fastest ~0.75)
  const spd = (w) => 0.15 + 0.6 * Math.min(1, Math.abs(w) / 3500);
  let last = 0, raf = 0;

  const frame = (t) => {
    const dt = last ? (t - last) / 1000 : 0;
    last = t;
    if (!still) for (const id in phase) phase[id] = (phase[id] + dt * spd(flow[id])) % 1;
    for (const c of circles) {
      const id = c.dataset.f;
      if (!on[id]) { c.setAttribute("opacity", 0); continue; }
      let f = (phase[id] + c.dataset.i / HERO_DOTS[id]) % 1;
      if (rev[id]) f = 1 - f;
      const pt = paths[id].el.getPointAtLength(paths[id].len * f);
      // fade over the first and last 18% of the wire (smoothstep) so dots do not pop
      let e = Math.min(1, Math.max(0, f < 0.18 ? f / 0.18 : f > 0.82 ? (1 - f) / 0.18 : 1));
      e = e * e * (3 - 2 * e);
      c.setAttribute("cx", pt.x);
      c.setAttribute("cy", pt.y);
      c.setAttribute("opacity", (c.classList.contains("hero-glow") ? 0.28 : 1) * e);
    }
    raf = requestAnimationFrame(frame);
  };
  raf = requestAnimationFrame(frame);

  const kw = (w, dg = 2) => `${(Math.abs(w || 0) / 1000).toFixed(dg)} kW`;
  return {
    update(data) {
      const pv = data.pv.p_total ?? 0, load = data.load.p_total ?? 0;
      const batt = data.battery.p ?? 0, grid = data.grid.p_total ?? 0;  // grid > 0 = import
      Object.assign(flow, { pv, load, batt, grid });
      Object.assign(on, { pv: pv > 5, load: load > 5, batt: Math.abs(batt) > 5, grid: Math.abs(grid) > 5 });
      Object.assign(rev, { batt: batt < -5, grid: grid < -5 });
      $("#hv-pv").textContent = kw(pv);
      $("#hv-load").textContent = kw(load, 3);
      $("#hv-batt").textContent = kw(batt);
      $("#hv-grid").textContent = kw(grid);
      $("#hl-batt").textContent = data.battery.v >= 20 ? `BATTERY  ${num(data.battery.soc)}%` : "BATTERY";
      $("#hp-batt").textContent = batt > 5 ? "CHARGING" : batt < -5 ? "DISCHARGING" : "IDLE";
      $("#hp-grid").textContent = grid > 5 ? "FROM GRID" : grid < -5 ? "TO GRID" : "NO DRAW";
      $("#hero-upd").textContent = data.online ? `Updated ${new Date().toTimeString().slice(0, 8)}` : "Inverter not answering";
    },
    stop() { cancelAnimationFrame(raf); },
  };
}

function lineChart(el, rows, xLabel, series) {
  if (!rows.length) {
    el.innerHTML = `<p class="muted">No records yet. Hourly records start after the first full hour with the clock synced.</p>`;
    return;
  }
  const W = 720, H = 240, L = 44, R = 10, T = 10, B = 26;
  const vals = rows.flatMap((r) => series.map((s) => r[s.key] || 0));
  let max = Math.max(0.1, ...vals), min = Math.min(0, ...vals);
  const span = max - min;
  max += span * 0.05;
  const x = (i) => L + (rows.length === 1 ? (W - L - R) / 2 : (i * (W - L - R)) / (rows.length - 1));
  const y = (v) => T + ((max - v) * (H - T - B)) / (max - min);
  let svg = `<svg viewBox="0 0 ${W} ${H}" preserveAspectRatio="none">`;
  for (let k = 0; k <= 4; k++) {
    const v = min + ((max - min) * k) / 4;
    svg += `<line class="axis" x1="${L}" x2="${W - R}" y1="${y(v)}" y2="${y(v)}"/><text x="${L - 6}" y="${y(v) + 4}" text-anchor="end">${num(v, 1)}</text>`;
  }
  const step = Math.ceil(rows.length / 8);
  rows.forEach((r, i) => {
    if (i % step === 0 || i === rows.length - 1) svg += `<text x="${x(i)}" y="${H - 6}" text-anchor="middle">${esc(xLabel(r))}</text>`;
  });
  for (const s of series) {
    const pts = rows.map((r, i) => `${x(i).toFixed(1)},${y(r[s.key] || 0).toFixed(1)}`).join(" ");
    svg += `<polyline fill="none" stroke="${s.color}" stroke-width="2" points="${pts}"><title>${s.label}</title></polyline>`;
  }
  svg += "</svg>";
  el.innerHTML = svg + `<div class="legend">${series.map((s) => `<span style="--c:${s.color}">${s.label}</span>`).join("")}</div>`;
}

function viewDashboard(view) {
  view.innerHTML = `
    <div id="dash-alert"></div>
    <div class="grid cols-5">
      <div class="card tile pv"><div class="label">Solar</div><div class="value" id="t-pv">-</div><div class="sub" id="t-pv-sub"></div></div>
      <div class="card tile batt"><div class="label">Battery</div><div class="value" id="t-batt">-</div><div class="sub" id="t-batt-sub"></div></div>
      <div class="card tile grid-t"><div class="label">Grid</div><div class="value" id="t-grid">-</div><div class="sub" id="t-grid-sub"></div></div>
      <div class="card tile load"><div class="label">Load</div><div class="value" id="t-load">-</div><div class="sub" id="t-load-sub"></div></div>
      <div class="card tile gen"><div class="label">GEN port</div><div class="value" id="t-gen">-</div><div class="sub" id="t-gen-sub"></div></div>
    </div>
    <div class="hero-row">
      <section class="hero-card" id="hero" aria-label="Power flow"></section>
      <section class="card"><div class="card-head"><h2>Energy today</h2><span class="muted small" id="flow-age"></span></div><div class="table-wrap"><table id="today"></table></div></section>
    </div>
    <div class="grid cols-2">
      <section class="card"><h2>PV strings</h2><div class="table-wrap"><table id="strings"></table></div></section>
      <section class="card"><h2>AC and inverter</h2><div class="table-wrap"><table id="ac"></table></div></section>
    </div>
    <section class="card chart">
      <div class="card-head"><h2>History</h2><div class="seg"><button data-r="hourly" class="on">24 hours</button><button data-r="daily">30 days</button></div></div>
      <div id="chart"></div>
    </section>`;

  const hero = heroHouse($("#hero", view));
  let range = "hourly";
  let hist = null;
  const series = [
    { key: "solar", label: "Solar kWh", color: "var(--pv)" },
    { key: "load", label: "Load kWh", color: "var(--load)" },
    { key: "imp", label: "Import kWh", color: "var(--grid)" },
    { key: "exp", label: "Export kWh", color: "var(--gen)" },
    { key: "batt", label: "Battery net kWh", color: "var(--batt)" },
  ];
  const drawChart = () => {
    if (!hist) return;
    const rows = hist[range] || [];
    const label = range === "daily"
      ? (r) => `${String(r.ymd).slice(6, 8)}/${String(r.ymd).slice(4, 6)}`
      : (r) => `${String(new Date(r.epoch * 1000).getHours()).padStart(2, "0")}:00`;
    lineChart($("#chart"), rows, label, series);
  };
  $$(".seg button", view).forEach((b) => (b.onclick = () => {
    range = b.dataset.r;
    $$(".seg button", view).forEach((x) => x.classList.toggle("on", x === b));
    drawChart();
  }));

  const draw = (d) => {
    const strings = d.pv_strings || 2;
    const pvP = d.pv.p_total ?? 0;
    $("#t-pv").innerHTML = kw(pvP);
    $("#t-pv-sub").textContent = `${num(d.pv.today_kwh, 1)} kWh today`;
    const bp = d.battery.p;
    $("#t-batt").innerHTML = `${num(d.battery.soc)}<small>%</small>`;
    $("#t-batt-sub").textContent = `${bp > 0 ? "charging" : bp < 0 ? "discharging" : "idle"} ${num(Math.abs(bp))} W, ${num(d.battery.v, 2)} V`;
    const gp = d.grid.p_total;
    $("#t-grid").innerHTML = kw(Math.abs(gp));
    $("#t-grid-sub").textContent = `${gp > 0 ? "importing" : gp < 0 ? "exporting" : "idle"}, ${num(d.grid.freq, 2)} Hz`;
    $("#t-load").innerHTML = kw(d.load.p_total);
    $("#t-load-sub").textContent = `${num(d.load.today_kwh, 1)} kWh today`;
    $("#t-gen").innerHTML = kw(d.gen.power);
    $("#t-gen-sub").textContent = `relay ${d.gen.relay ? "closed" : "open"}, ${num(d.gen.today_kwh, 2)} kWh today`;

    hero.update(d);
    $("#flow-age").textContent = d.online ? `updated ${num(d.age_ms / 1000, 1)} s ago` : "inverter not answering";

    $("#today").innerHTML = `<tr><th></th><th class="num">Today kWh</th><th class="num">Total kWh</th></tr>
      <tr><td>Production (PV + GEN)</td><td class="num">${num(d.pv.prod_today, 2)}</td><td class="num">${num(d.pv.prod_total, 1)}</td></tr>
      <tr><td>PV counter</td><td class="num">${num(d.pv.today_kwh, 1)}</td><td class="num">${num(d.pv.total_kwh, 1)}</td></tr>
      <tr><td>Solar used by load</td><td class="num">${num(d.pv.cons_today, 2)}</td><td class="num">${num(d.pv.cons_total, 1)}</td></tr>
      <tr><td>Load</td><td class="num">${num(d.load.today_kwh, 1)}</td><td class="num">${num(d.load.total_kwh, 1)}</td></tr>
      <tr><td>Grid import</td><td class="num">${num(d.grid.buy_today, 1)}</td><td class="num">${num(d.grid.buy_total, 1)}</td></tr>
      <tr><td>Grid export</td><td class="num">${num(d.grid.sell_today, 1)}</td><td class="num">${num(d.grid.sell_total, 1)}</td></tr>
      <tr><td>Battery charge</td><td class="num">${num(d.battery.chg_today, 1)}</td><td class="num">${num(d.battery.chg_total, 1)}</td></tr>
      <tr><td>Battery discharge</td><td class="num">${num(d.battery.dis_today, 1)}</td><td class="num">${num(d.battery.dis_total, 1)}</td></tr>
      <tr><td>GEN port (integrated)</td><td class="num">${num(d.gen.today_kwh, 2)}</td><td class="num">${num(d.gen.total_kwh, 1)}</td></tr>`;

    let s = `<tr><th>String</th><th class="num">Voltage V</th><th class="num">Current A</th><th class="num">Power W</th></tr>`;
    for (let k = 1; k <= strings; k++) {
      const p = d.pv["s" + k] || {};
      s += `<tr><td>PV${k}</td><td class="num">${num(p.v, 1)}</td><td class="num">${num(p.i, 1)}</td><td class="num">${num(p.p)}</td></tr>`;
    }
    $("#strings").innerHTML = s;

    let a = `<tr><th></th>${d.grid.v.map((_, k) => `<th class="num">L${k + 1}</th>`).join("")}</tr>`;
    const rowOf = (label, arr, dg) => `<tr><td>${label}</td>${arr.map((v) => `<td class="num">${num(v, dg)}</td>`).join("")}</tr>`;
    a += rowOf("Grid voltage V", d.grid.v, 1) + rowOf("Grid current A", d.grid.i, 2) + rowOf("Grid power W", d.grid.p, 0);
    a += rowOf("Load voltage V", d.load.v, 1) + rowOf("Load current A", d.load.i, 2) + rowOf("Load power W", d.load.p, 0);
    const span = d.grid.v.length;
    a += `<tr><td>Temperature DC / AC</td><td class="num" colspan="${span}">${num(d.system.dc_temp, 1)} / ${num(d.system.ac_temp, 1)} C</td></tr>`;
    a += `<tr><td>Battery temperature</td><td class="num" colspan="${span}">${num(d.battery.temp, 1)} C</td></tr>`;
    a += `<tr><td>Model / state</td><td class="num" colspan="${span}">${esc(d.model)} / ${esc(d.state_name)} (${d.state})</td></tr>`;
    $("#ac").innerHTML = a;

    $("#dash-alert").innerHTML = d.online ? "" : `<div class="notice bad">The inverter is not answering on RS485. Values below are the last ones read. Check wiring, slave id and baud rate on the Modbus page.</div>`;
  };

  const stopData = every(2000, async () => {
    const d = await api("/api/data");
    setLink(d.online, d.online ? "inverter online" : "inverter offline");
    draw(d);
  });
  const stopHist = every(60000, async () => {
    hist = await api("/api/history");
    drawChart();
  });
  return { stop: () => { stopData(); stopHist(); hero.stop(); } };
}

// ---------------------------------------------------------------- inverter

function viewInverter(view) {
  view.innerHTML = `
    <div class="notice warn">Changes here are written to the inverter and affect the house supply. Every write is read back and recorded in the audit log.</div>
    <div id="elev"></div>
    <section class="card"><div class="card-head"><h2>Settings</h2><button class="ghost" id="reload">Read again</button></div><div id="settings" class="muted">Reading from inverter...</div></section>
    <section class="card"><h2>Time of use</h2><div id="tou" class="muted">Reading...</div></section>
    <section class="card"><h2>Reactive power monitor</h2><p class="muted small">Raw holding registers 86-93 for the PF/Q test. Which of these carry reactive power and power factor on the hybrid is not confirmed yet.</p><div id="mon"></div></section>`;
  let data = null;
  const box = elevationBox($("#elev", view), () => render());

  const options = (s) => s.split("|").map((p) => p.split(":"));
  const render = () => {
    if (!data) return;
    if (data.supported === false) {
      $("#settings").textContent = data.reason;
      $("#tou").textContent = "";
      return;
    }
    const lock = auth.elevated ? "" : " disabled";
    let t = `<div class="table-wrap"><table><tr><th>Setting</th><th class="num">Register</th><th>Current</th><th>New value</th></tr>`;
    for (const d of data.defs) {
      const cur = data.values[d.key];
      let curText = cur === undefined ? `<span class="bad">not read</span>` : esc(cur);
      let input;
      if (d.options) {
        const opts = options(d.options);
        const hit = opts.find(([v]) => +v === cur);
        if (hit) curText = `${esc(hit[1])} (${cur})`;
        input = `<select name="${d.key}"${lock}><option value="">-</option>${opts.map(([v, l]) => `<option value="${v}">${esc(l)}</option>`).join("")}</select>`;
      } else {
        input = `<input type="number" name="${d.key}" min="${d.min}" max="${d.max}" placeholder="${d.min}-${d.max}"${lock}>`;
      }
      t += `<tr><td>${esc(d.label)}${d.experimental ? ` <span class="pill warn">experimental</span>` : ""}</td><td class="num mono">${d.reg}</td><td>${curText} ${d.unit ? esc(d.unit) : ""}</td><td>${input}</td></tr>`;
    }
    t += `</table></div><div class="actions"><button id="write-settings"${lock}>Write changed values</button></div>`;
    $("#settings").innerHTML = t;
    $("#settings").classList.remove("muted");
    $("#write-settings").onclick = async () => {
      const body = {};
      $$("#settings [name]").forEach((el) => { if (el.value !== "") body[el.name] = Number(el.value); });
      if (!Object.keys(body).length) return toast("Enter at least one new value");
      const exp = data.defs.filter((d) => d.experimental && body[d.key] !== undefined);
      const lines = Object.entries(body).map(([k, v]) => `${k} = ${v}`).join("\n");
      if (!confirm(`Write to the inverter?\n\n${lines}${exp.length ? "\n\nIncludes EXPERIMENTAL registers." : ""}`)) return;
      try {
        const r = await api("/api/inverter/settings", { method: "POST", body });
        const bad = Object.entries(r.results).filter(([, v]) => !v.ok);
        toast(bad.length ? `Failed: ${bad.map(([k, v]) => `${k} (${v.error})`).join(", ")}` : "Written and verified", 8000);
        load();
      } catch (e) { toast(e.message); }
    };

    const tou = data.tou;
    let u = `<label class="check"><input type="checkbox" id="tou-en"${tou.enabled ? " checked" : ""}${lock}> Time of use enabled</label>
      <div class="table-wrap"><table><tr><th>Slot</th><th>Start (HHMM)</th><th>Sell power W</th><th>Battery min V</th></tr>`;
    tou.slots.forEach((s, i) => {
      u += `<tr><td>${i + 1}</td><td><input type="text" inputmode="numeric" pattern="[0-9]{1,4}" data-f="time" value="${s.time === undefined ? "" : String(s.time).padStart(4, "0")}"${lock}></td>
        <td><input type="number" min="0" max="8000" data-f="power" value="${s.power ?? ""}"${lock}></td>
        <td><input type="number" min="38" max="63" step="0.01" data-f="voltage" value="${s.voltage ?? ""}"${lock}></td></tr>`;
    });
    u += `</table></div><div class="actions"><button id="write-tou"${lock}>Write time of use</button></div>`;
    $("#tou").innerHTML = u;
    $("#tou").classList.remove("muted");
    $("#write-tou").onclick = async () => {
      const slots = $$("#tou tr").slice(1).map((tr) => {
        const o = {};
        $$("input", tr).forEach((el) => { if (el.value !== "") o[el.dataset.f] = Number(el.value); });
        return o;
      });
      if (!confirm("Write the time of use program to the inverter?")) return;
      try {
        const r = await api("/api/inverter/tou", { method: "POST", body: { enabled: $("#tou-en").checked, slots } });
        const bad = r.results.filter((x) => !x.ok);
        toast(bad.length ? `${bad.length} field(s) failed: ${bad.map((b) => `${b.field}${b.slot !== undefined ? " slot " + (b.slot + 1) : ""}`).join(", ")}` : "Written and verified", 8000);
        load();
      } catch (e) { toast(e.message); }
    };

    const m = data.reactive_monitor || {};
    $("#mon").innerHTML = `<div class="table-wrap"><table><tr>${Object.keys(m).map((k) => `<th class="num mono">${k.slice(1)}</th>`).join("")}</tr><tr>${Object.values(m).map((v) => `<td class="num mono">${v}</td>`).join("")}</tr></table></div>`;
  };
  const load = async () => {
    try {
      data = await api("/api/inverter");
      auth.elevated = data.elevated;
      render();
      if (data.read_error) toast(`Some registers did not answer: ${data.read_error}`);
    } catch (e) {
      $("#settings").textContent = e.message;
    }
  };
  $("#reload").onclick = load;
  load();
  return { stop: box.stop };
}

// ---------------------------------------------------------------- modbus

async function viewModbus(view) {
  view.innerHTML = `<div id="cfg"></div>
    <section class="card"><h2>Read registers</h2>
      <form id="probe" style="display:flex;gap:8px;flex-wrap:wrap;align-items:end">
        <label>Address<br><input type="number" name="addr" min="0" max="65535" value="59" style="width:120px"></label>
        <label>Count<br><input type="number" name="count" min="1" max="64" value="10" style="width:90px"></label>
        <button type="submit">Read</button>
      </form>
      <div id="probe-out" class="table-wrap" style="margin-top:12px"></div>
    </section>`;
  let models = [];
  try { models = await api("/api/models"); } catch (e) { /* form still works */ }
  const pinsFree = (c) => !c.pins_fixed;
  const pins = "GPIO number. ESP32-S3: 1-18 (not 3), 21, 38-42, 47, 48. ESP32 WROOM: 4, 5, 13, 14, 16-19, 21-23, 25-27, 32, 33. Heltec LoRa 32 V2: 17, 22, 23, 25, 32, 33";
  configCard($("#cfg", view), "Inverter and RS485", [
    { key: "model", label: "Inverter model", type: "select", options: models.map((m) => [m.id, `${m.label}${m.verified ? "" : " (not verified)"}`]) },
    { key: "modbus_id", label: "Slave id", type: "number", min: 1, max: 247 },
    { key: "baud", label: "Baud rate", type: "select", numeric: true, options: [1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200].map((b) => [b, b]) },
    { key: "parity", label: "Parity", type: "select", options: [["N", "None"], ["E", "Even"], ["O", "Odd"]] },
    { key: "stopbits", label: "Stop bits", type: "select", numeric: true, options: [[1, "1"], [2, "2"]] },
    { key: "pin_rx", label: "RX pin", type: "number", min: 0, max: 48, hint: pins, show: pinsFree },
    { key: "pin_tx", label: "TX pin", type: "number", min: 0, max: 48, show: pinsFree },
    { key: "pin_de", label: "DE/RE pin", type: "number", min: -1, max: 48, hint: "-1 for an auto-direction RS485 module", show: pinsFree },
    { key: "de_mode", label: "Direction control", type: "select", numeric: true, options: [[1, "UART hardware (recommended)"], [2, "Software GPIO"], [0, "None (auto-direction module)"]], show: pinsFree },
    { key: "poll_ms", label: "Pause between polls (ms)", type: "number", min: 500, max: 60000, step: 100 },
    { key: "mb_timeout_ms", label: "Reply timeout (ms)", type: "number", min: 100, max: 2000, step: 50 },
  ], `<p class="muted small">Changes apply right away; the bus is reopened with the new settings.</p><p class="muted small" data-fixed hidden></p>`);

  $("#probe", view).onsubmit = async (e) => {
    e.preventDefault();
    const addr = +e.target.addr.value, count = +e.target.count.value;
    try {
      const r = await api(`/api/modbus/read?addr=${addr}&count=${count}`);
      let t = `<p class="small">Result: <strong>${esc(r.result)}</strong></p><table><tr><th class="num">Register</th><th class="num">Unsigned</th><th class="num">Signed</th><th class="num">Hex</th></tr>`;
      r.values.forEach((v, i) => {
        t += v === null
          ? `<tr><td class="num mono">${addr + i}</td><td colspan="3" class="bad">no answer</td></tr>`
          : `<tr><td class="num mono">${addr + i}</td><td class="num mono">${v}</td><td class="num mono">${v > 32767 ? v - 65536 : v}</td><td class="num mono">0x${v.toString(16).padStart(4, "0").toUpperCase()}</td></tr>`;
      });
      $("#probe-out").innerHTML = t + "</table>";
    } catch (err) { toast(err.message); }
  };
  return {};
}

// ---------------------------------------------------------------- connections

function viewConnect(view) {
  view.innerHTML = `
    <section class="card"><div class="card-head"><h2>TRIX</h2><span id="trix-pill" class="pill">...</span></div>
      <dl class="kv" id="trix"></dl>
      <p class="muted small">Broker, credentials and the site come from the TRIX provisioning URL entered in the setup portal. The telemetry interval is set from TRIX (command <span class="mono">set interval_s</span>). To move this gateway to another site or WiFi, use Factory reset on the System page.</p>
    </section>
    <div id="lm"></div>`;
  configCard($("#lm", view), "Local MQTT (Home Assistant)", [
    { key: "lm_enabled", label: "Second broker", type: "bool", check: "Publish to a local broker as well" },
    { key: "lm_host", label: "Broker host" },
    { key: "lm_port", label: "Port", type: "number", min: 1, max: 65535 },
    { key: "lm_user", label: "Username" },
    { key: "lm_pass", label: "Password", type: "password" },
    { key: "lm_topic", label: "Base topic", hint: "Publishes <topic>/status (firmware 2.x JSON) and <topic>/availability" },
    { key: "lm_interval_s", label: "Interval (s)", type: "number", min: 1, max: 3600 },
    { key: "lm_ha", label: "Home Assistant", type: "bool", check: "Publish MQTT discovery" },
  ], `<p class="muted small">For Home Assistant and the older SolarWeb / CYD consumers that read the 2.x payload. TRIX does not need this.</p><p class="small" id="lm-state"></p>`);
  const stop = every(5000, async () => {
    const s = await api("/api/status");
    const t = s.trix;
    $("#trix-pill").className = "pill " + (t.connected ? "ok" : "bad");
    $("#trix-pill").textContent = t.connected ? "connected" : "not connected";
    $("#trix").innerHTML = `<dt>Site</dt><dd class="mono">${esc(t.site || "-")}</dd><dt>Device id</dt><dd class="mono">${esc(t.device_id)}</dd>
      <dt>Topic</dt><dd class="mono">trix/${esc(t.site || "?")}/${esc(t.device_id)}/telemetry</dd>
      <dt>Telemetry every</dt><dd>${t.interval_s} s</dd><dt>Signed OTA</dt><dd>${t.ota ? "enabled" : "disabled (no public key in this build)"}</dd>
      <dt>WiFi</dt><dd>${esc(s.wifi.ssid)}, ${s.wifi.rssi_dbm} dBm, ${esc(s.wifi.ip)}</dd>`;
    const lm = s.local_mqtt;
    const el = $("#lm-state");
    if (el) el.innerHTML = lm.enabled ? (lm.connected ? `<span class="ok">Connected</span>` : `<span class="bad">Not connected</span>`) : `<span class="muted">Off</span>`;
  });
  return { stop };
}

// ---------------------------------------------------------------- system

function viewSystem(view) {
  view.innerHTML = `
    <div id="elev"></div>
    <div class="grid cols-2">
      <section class="card"><h2>Gateway</h2><dl class="kv" id="sys"></dl>
        <div class="actions"><button class="ghost" id="reboot">Reboot</button></div></section>
      <section class="card"><h2>Passwords</h2>
        <form id="pw-web"><h3>Web password</h3>
          <div class="row"><label>Current</label><input type="password" name="current" autocomplete="current-password" required></div>
          <div class="row"><label>New</label><input type="password" name="password" autocomplete="new-password" minlength="6" required></div>
          <div class="actions"><button type="submit">Change web password</button></div></form>
        <form id="pw-admin"><h3>Admin password</h3><p class="muted small">Unlocks inverter writes, restore, firmware upload and factory reset for 15 minutes. Must differ from the web password.</p>
          <div class="row" id="admin-cur"><label>Current</label><input type="password" name="current" autocomplete="off"></div>
          <div class="row"><label>New</label><input type="password" name="password" autocomplete="new-password" minlength="6" required></div>
          <div class="actions"><button type="submit">Set admin password</button></div></form>
      </section>
    </div>
    <div id="general"></div>
    <div class="grid cols-2">
      <section class="card"><h2>Backup and restore</h2>
        <p class="muted small">The backup holds every setting, including password hashes and the local broker password. Keep it private.</p>
        <div class="actions"><a href="/api/system/backup"><button type="button" class="ghost">Download backup</button></a></div>
        <h3>Restore (admin)</h3><input type="file" id="restore-file" accept=".json,application/json">
        <div class="actions"><button id="restore" class="ghost">Restore</button></div></section>
      <section class="card"><h2>Firmware</h2>
        <p class="muted small">Normally updated by TRIX: signed, checked, and applied within 6 hours of a release. Upload here only when the gateway cannot reach TRIX. The file is not signature-checked, so it needs the admin unlock.</p>
        <input type="file" id="fw-file" accept=".bin">
        <div class="actions"><button id="fw-upload" class="ghost">Upload and reboot</button></div>
        <p class="small" id="fw-progress"></p>
        <h3>Factory reset (admin)</h3><p class="muted small">Clears gateway settings, energy history, the audit log and the TRIX provisioning, then reopens the setup portal (WiFi trix-setup-xxxxxx).</p>
        <div class="actions"><button id="factory" class="danger">Factory reset</button></div></section>
    </div>
    <section class="card"><div class="card-head"><h2>Audit log</h2><span><button class="ghost" id="audit-load">Refresh</button> <button class="ghost" id="audit-clear">Clear (admin)</button></span></div><pre class="log" id="audit"></pre></section>`;

  const box = elevationBox($("#elev", view));
  if (!auth.admin_set) $("#admin-cur", view).hidden = true;

  configCard($("#general", view), "General", [
    { key: "device_name", label: "Display name", hint: "Also the Home Assistant device name" },
    { key: "tz", label: "Time zone (POSIX)", hint: "ICT-7 for Thailand. Used for day boundaries and the schedule" },
    { key: "sell_on_day", label: "Solar sell on, day", type: "number", min: 0, max: 31, hint: "Day of month to turn selling on; 0 = off" },
    { key: "sell_off_day", label: "Solar sell off, day", type: "number", min: 0, max: 31, hint: "Day of month to turn selling off; 0 = off" },
    { key: "remote_control", label: "Remote control from TRIX", type: "bool", check: "Allow", hint: "Lets the TRIX dashboard change work mode, TOU, battery and selling on/off. The export cap and grid settings stay local. Needs the admin unlock to change" },
    { key: "led_pin", label: "Status LED pin", type: "number", min: -1, max: 48, hint: "-1 = none. Takes effect after a reboot" },
  ]);

  const stop = every(5000, async () => {
    const s = await api("/api/status");
    const m = s.modbus || {};
    $("#sys").innerHTML = `<dt>Firmware</dt><dd>${esc(s.fw)} (${esc(s.type)}, TrixNode ${esc(s.lib)})</dd><dt>Chip</dt><dd>${esc(s.chip)}</dd>
      <dt>Uptime</dt><dd>${Math.floor(s.uptime_s / 86400)} d ${new Date(s.uptime_s * 1000).toISOString().slice(11, 19)}</dd>
      <dt>Local time</dt><dd>${s.time_synced ? esc(s.local_time) : `<span class="warn">not synced</span>`}</dd>
      <dt>Free memory</dt><dd>${num(s.heap / 1024)} KB (lowest ${num(s.heap_min / 1024)} KB)</dd>
      <dt>WiFi</dt><dd>${esc(s.wifi.ip)} ${esc(s.wifi.mac)}</dd>
      <dt>Modbus</dt><dd>${m.frames_ok ?? "-"} ok / ${m.frames_err ?? "-"} errors, last error ${esc(m.last_error ?? "-")}</dd>`;
  });

  $("#reboot").onclick = async () => {
    if (!confirm("Reboot the gateway?")) return;
    await api("/api/system/reboot", { method: "POST" });
    toast("Rebooting, the page reconnects in about 20 s", 8000);
  };
  $("#pw-web").onsubmit = async (e) => {
    e.preventDefault();
    try {
      await api("/api/auth/password", { method: "POST", body: { current: e.target.current.value, password: e.target.password.value } });
      e.target.reset();
      toast("Web password changed. Other browsers are signed out.");
    } catch (err) { toast(err.message); }
  };
  $("#pw-admin").onsubmit = async (e) => {
    e.preventDefault();
    try {
      await api("/api/auth/admin", { method: "POST", body: { current: e.target.current.value, password: e.target.password.value } });
      e.target.reset();
      await refreshAuth();
      box.redraw();
      $("#admin-cur", view).hidden = false;
      toast("Admin password saved");
    } catch (err) { toast(err.message); }
  };
  $("#restore").onclick = async () => {
    const f = $("#restore-file").files[0];
    if (!f) return toast("Choose a backup file first");
    let body;
    try { body = JSON.parse(await f.text()); } catch (e) { return toast("Not a JSON file"); }
    if (!confirm("Replace the settings with this backup?")) return;
    try {
      const r = await api("/api/system/restore", { method: "POST", body });
      toast(`Restored ${r.changed} setting(s)${r.errors.length ? "; " + r.errors.join("; ") : ""}`, 8000);
    } catch (err) { toast(err.message); }
  };
  $("#fw-upload").onclick = () => {
    const f = $("#fw-file").files[0];
    if (!f) return toast("Choose a firmware .bin first");
    if (!confirm(`Flash ${f.name} (${num(f.size / 1024)} KB) and reboot?`)) return;
    const fd = new FormData();
    fd.append("firmware", f, f.name);
    const xhr = new XMLHttpRequest();
    xhr.open("POST", "/api/system/firmware");
    xhr.upload.onprogress = (ev) => ($("#fw-progress").textContent = `Uploading ${num((ev.loaded / ev.total) * 100)} %`);
    xhr.onload = () => {
      let r = {};
      try { r = JSON.parse(xhr.responseText); } catch (e) { /* plain text */ }
      $("#fw-progress").textContent = xhr.status === 200 ? "Done. Rebooting..." : `Failed: ${r.error || xhr.status}${r.hint ? " (" + r.hint + ")" : ""}`;
    };
    xhr.onerror = () => ($("#fw-progress").textContent = "Upload failed: connection lost");
    xhr.send(fd);
  };
  $("#factory").onclick = async () => {
    if (!confirm("Erase all settings and TRIX provisioning? The gateway reopens its setup portal.")) return;
    try {
      await api("/api/system/factory_reset", { method: "POST" });
      toast("Resetting. Join WiFi trix-setup-xxxxxx to set it up again.", 10000);
    } catch (err) { toast(err.message); }
  };
  const loadAudit = async () => {
    const text = await api("/api/audit");
    const lines = String(text || "").trim().split("\n").filter(Boolean).reverse();
    $("#audit").textContent = lines.map((l) => {
      try {
        const e = JSON.parse(l);
        const when = e.ts ? new Date(e.ts * 1000).toLocaleString() : `uptime ${e.up_s} s`;
        return `${when}  ${e.cat.padEnd(7)} ${e.msg}`;
      } catch (err) { return l; }
    }).join("\n") || "Empty";
  };
  $("#audit-load").onclick = loadAudit;
  $("#audit-clear").onclick = async () => {
    if (!confirm("Clear the audit log?")) return;
    try { await api("/api/audit/clear", { method: "POST" }); loadAudit(); } catch (err) { toast(err.message); }
  };
  loadAudit();
  return { stop: () => { stop(); box.stop(); } };
}

// ---------------------------------------------------------------- router

const ROUTES = { "/": viewDashboard, "/inverter": viewInverter, "/modbus": viewModbus, "/connect": viewConnect, "/system": viewSystem };

async function route() {
  if (page && page.stop) page.stop();
  page = null;
  const view = $("#view");
  if (!auth.authed) {
    setLink(null, auth.setup_required ? "setup" : "signed out");
    page = viewSignIn(view);
    return;
  }
  const path = location.hash.replace(/^#/, "") || "/";
  const fn = ROUTES[path] || viewDashboard;
  $$("#nav a").forEach((a) => a.classList.toggle("active", a.getAttribute("href") === "#" + path));
  view.innerHTML = "";
  page = (await fn(view)) || {};
}

$("#logout").onclick = async () => {
  await api("/api/auth/logout", { method: "POST" }).catch(() => {});
  await refreshAuth();
  route();
};
window.addEventListener("hashchange", route);
refreshAuth().then(route);
// Notices a firmware update (and a reboot that ended the session) while the tab stays open.
setInterval(async () => {
  if (document.hidden) return;
  const was = auth.authed;
  await refreshAuth();
  if (was && !auth.authed) route();
}, 20000);
