// User interface. Reads the Experiment, draws it, and turns input into strikes.
"use strict";
{
const $ = (id) => document.getElementById(id);
const RATES = [0, 0.2, 0.5, 1, 2, 4, 8, 16, 32, 64, 128];
const NAMES = Object.keys(PROFILES);
const OPENING = { left: "bare", right: "hardened", mission: 1, seed: 78, rate: 8 };
const reduced = matchMedia("(prefers-reduced-motion: reduce)").matches;
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();

let lang = "en", T = TEXT.en, lab = null, playing = false, speed = 1.5, look = 1, probe = null, opening = true;
const heat = new Float32Array(4096), seen = new Uint32Array(4096);
const flashes = [];          // strikes being drawn: { at, x, bend }

// ---- Text --------------------------------------------------------------------
function setLanguage(next) {
  lang = next; T = TEXT[lang];
  document.documentElement.lang = lang;
  for (const el of document.querySelectorAll("[data-t]")) if (typeof T[el.dataset.t] === "string") el.textContent = T[el.dataset.t];
  $("lang").textContent = lang === "en" ? "ไทย" : "English";
  $("lang").lang = lang === "en" ? "th" : "en";
  for (const i of [0, 1]) {
    const select = $("profile" + i), value = select.value || (lab ? lab.options[i ? "right" : "left"] : "");
    select.replaceChildren(...NAMES.map((n) => new Option(T.profiles[n], n)));
    if (value) select.value = value;
  }
  $("howList").replaceChildren(...T.how.map(([title, body]) => {
    const d = document.createElement("div"), h = document.createElement("h3"), p = document.createElement("p");
    h.textContent = title; p.textContent = body; d.append(h, p); return d;
  }));
  $("pipe").replaceChildren(...T.stages.map((name) => {
    const d = document.createElement("div");
    d.append(Object.assign(document.createElement("b"), { textContent: name }), document.createElement("code"), document.createElement("small"));
    return d;
  }));
  $("regions").replaceChildren();
  [0, 32, 48, 64, 96, 128, 224].forEach((row, k) => {
    const label = document.createElement("span"), rule = document.createElement("i");
    label.textContent = T.regions[k]; label.style.top = `calc(${row / 2.56}% + 3px)`; rule.style.top = row / 2.56 + "%";
    $("regions").append(rule, label);
  });
  drawCharts();
  if (lab) { lookLabels(); refresh(true); }
}

// ---- Scene -------------------------------------------------------------------
const scene = $("scene"), pen = scene.getContext("2d");
function fit(canvas) {
  const r = Math.min(devicePixelRatio || 1, 2), w = Math.round(canvas.clientWidth * r), h = Math.round(canvas.clientHeight * r);
  if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
  return [canvas.clientWidth, canvas.clientHeight, r];
}
function lander(c, size, p) {
  c.save();
  c.rotate(p.tilt);
  const u = size / 10;
  if (p.throttle > 0.02 && p.flight === FLYING) {                       // exhaust
    const len = u * (3 + 11 * p.throttle) * (reduced ? 1 : 0.9 + 0.2 * Math.random());
    c.fillStyle = "#ffffff"; c.beginPath(); c.moveTo(-1.5 * u, 3.4 * u); c.lineTo(1.5 * u, 3.4 * u); c.lineTo(0, 3.4 * u + len); c.fill();
    c.fillStyle = "#ff7ab0"; c.beginPath(); c.moveTo(-0.8 * u, 3.4 * u); c.lineTo(0.8 * u, 3.4 * u); c.lineTo(0, 3.4 * u + len * 0.6); c.fill();
  }
  c.lineWidth = Math.max(1.2, 0.35 * u); c.strokeStyle = "#ffffff"; c.lineJoin = "round";
  c.beginPath();                                                       // legs
  for (const s of [-1, 1]) { c.moveTo(s * 2.6 * u, 1 * u); c.lineTo(s * 5.2 * u, 5 * u); c.moveTo(s * 2.8 * u, 2.6 * u); c.lineTo(s * 4.4 * u, 3.8 * u); c.moveTo(s * 4.3 * u, 5 * u); c.lineTo(s * 6.1 * u, 5 * u); }
  c.stroke();
  const shape = (points, fill) => { c.fillStyle = fill; c.beginPath(); points.forEach(([x, y], i) => (i ? c.lineTo(x * u, y * u) : c.moveTo(x * u, y * u))); c.closePath(); c.fill(); };
  shape([[-1.1, 2.4], [1.1, 2.4], [1.7, 3.5], [-1.7, 3.5]], "#9fb2ff");     // nozzle
  shape([[-3.4, -0.4], [3.4, -0.4], [3.4, 2.4], [-3.4, 2.4]], "#ffffff");    // descent stage
  shape([[-3.4, -0.4], [-1.1, -0.4], [-1.1, 2.4], [-3.4, 2.4]], "#c9d4ff");
  shape([[-2.4, -3.9], [-1.2, -5], [1.2, -5], [2.4, -3.9], [2.4, -0.8], [-2.4, -0.8]], "#ffffff");   // cabin
  shape([[0.3, -4], [1.9, -3.4], [1.9, -2], [0.3, -2.4]], "#0d1f96");
  c.beginPath(); c.moveTo(-1.4 * u, -5 * u); c.lineTo(-2 * u, -6.6 * u); c.stroke();
  c.restore();
}
function wreck(c, size) {
  const u = size / 10;
  c.fillStyle = "#ffffff"; c.strokeStyle = "#ffffff"; c.lineWidth = Math.max(1.2, 0.35 * u);
  for (const [x, y, a, w, h] of [[-5, 3.6, 0.5, 4, 2], [1, 3.4, -0.3, 5, 2.4], [6, 4.2, 1, 2.4, 1.6], [-9, 4.4, 0.2, 1.6, 1], [10, 4.4, 0.7, 1.4, 1]]) {
    c.save(); c.translate(x * u, y * u); c.rotate(a); c.fillRect((-w / 2) * u, (-h / 2) * u, w * u, h * u); c.restore();
  }
  c.beginPath(); for (const [x, y, x2, y2] of [[-3, 2, -7, -2], [3, 2, 6, -3], [0, 2, 1, -4]]) { c.moveTo(x * u, y * u); c.lineTo(x2 * u, y2 * u); } c.stroke();
}
function drawScene(now) {
  const [W, H, r] = fit(scene), c = pen, half = W / 2, ground = 64, narrow = W < 860;
  c.setTransform(r, 0, 0, r, 0, 0);
  c.clearRect(0, 0, W, H);
  const top = narrow ? 170 : 40, k = Math.min((half - 20) / 330, (H - ground - top) / 275), size = narrow ? 34 : 50;
  for (const i of [0, 1]) {
    c.save();
    c.beginPath(); c.rect(i * half, 0, half, H); c.clip();
    if (i) { c.fillStyle = "#0d1f96"; c.globalAlpha = 0.35; c.fillRect(half, 0, half, H); c.globalAlpha = 1; }
    const cx = i * half + half * (narrow ? 0.5 : 0.46), X = (x) => cx + x * k, Y = (y) => H - ground - y * k;

    c.fillStyle = "#ffffff"; c.beginPath(); c.moveTo(i * half, H);          // Moon
    for (let step = 0; step <= 100; step++) {
      const x = half * step / 100, m = (x + i * half - cx) / k, rough = clamp((Math.abs(m) - 16) / 25, 0, 1);
      c.lineTo(i * half + x, Y(0) + size * 0.5 + rough * (5 * Math.sin(m / 23 + i) + 3 * Math.sin(m / 9)));
    }
    c.lineTo((i + 1) * half, H); c.fill();
    c.fillStyle = "#c9d4ff";
    for (const [x, y, w] of [[-95, 30, 26], [70, 26, 18], [120, 40, 30], [-40, 44, 14]]) { c.beginPath(); c.ellipse(X(x), Y(0) + size * 0.5 + y, w * k * 0.6, w * k * 0.16, 0, 0, 7); c.fill(); }
    c.fillStyle = "#1a37d6"; c.fillRect(X(-12), Y(0) + size * 0.5, 24 * k, 4);  // pad

    const path = (trail) => { c.beginPath(); trail.forEach(([x, y], n) => (n ? c.lineTo(X(x), Y(y)) : c.moveTo(X(x), Y(y)))); };
    c.lineWidth = 1.5; c.strokeStyle = "#ffffff80"; c.setLineDash([2, 6]); path(lab.trails[2]); c.stroke(); c.setLineDash([]);
    const p = lab.plant(i), px = X(p.x), py = Y(Math.max(0, p.y));
    c.lineWidth = 2; c.strokeStyle = "#ffffff"; path([...lab.trails[i], [p.x, p.y]]); c.stroke();
    c.save(); c.translate(px, py);
    if (p.flight === CRASHED || (p.flight === TIMEOUT && p.y < 5)) wreck(c, size); else lander(c, size, p);
    c.restore();

    for (const f of flashes) {                                               // upsets arriving
      const age = (now - f.at) / 420;
      if (age > 1 || p.flight !== FLYING) continue;
      c.globalAlpha = 1 - age; c.strokeStyle = "#ff7ab0"; c.lineWidth = 2;
      c.beginPath(); c.moveTo(px + f.x * 1.3, py - 170); c.lineTo(px + f.x * 0.06, py); c.stroke();
      c.beginPath(); c.arc(px, py, size * (0.45 + age * 0.7), 0, 7); c.stroke();
      c.globalAlpha = 1;
    }
    c.restore();
  }
  c.fillStyle = "#ffffff"; c.fillRect(half - 1, 0, 2, H - ground);
  if (!narrow) {
    c.font = "14px Archivo, 'Noto Sans Thai', 'Segoe UI', sans-serif"; c.fillStyle = "#ffffffcc";
    c.fillText(T.ghost, 24, H - ground - 6);
  }
  while (flashes.length && now - flashes[0].at > 420) flashes.shift();
}

// ---- Status text over the scene -------------------------------------------------
function describe(i, e) {
  const name = T.ev[e.kind];
  if (!name) return "";
  let where = "";
  if (e.kind === 4 || e.kind === 5) where = " (" + (e.pc >= 0x10000 && e.pc < 0x18000 ? lab.symbol(i, e.pc) : T.offProgram) + ")";
  if (e.kind === 8) where = " (" + (T.tasks[e.info] || "?") + ")";
  return name + where;
}
function drawStatus() {
  for (const i of [0, 1]) {
    const p = lab.plant(i), verdict = [T.flying, T.landed, T.crashed, T.timeout][p.flight];
    if ($("verdict" + i).textContent !== verdict) $("verdict" + i).textContent = verdict;
    const [high, sink, fuel] = $("gauge" + i).children;
    high.textContent = `${T.altitude} ${Math.max(0, p.y).toFixed(0)} m`;
    sink.textContent = `${T.speedV} ${Math.max(0, -p.vy).toFixed(1)} m/s`;
    fuel.textContent = `${T.fuel} ${p.fuel.toFixed(0)} kg`;
    const lines = lab.events(i, 64).filter((e) => T.ev[e.kind]).slice(-4).map((e) => `${e.time.toFixed(1)} s  ${describe(i, e)}`);
    const fixes = lab.w.stat(i, 1);
    if (fixes) lines.unshift(`${T.ev[2]} ×${fixes}`);
    if (p.flight >= CRASHED && !lab.w.alarm_raised(i)) lines.push(T.unnoticed);
    const key = lines.join("\n"), log = $("log" + i);
    if (log.dataset.key !== key) { log.dataset.key = key; log.replaceChildren(...lines.map((s) => Object.assign(document.createElement("li"), { textContent: s }))); }
  }
  $("timeLabel").textContent = T.at(lab.time.toFixed(1), lab.strikes.length);
  const slider = $("time");
  slider.max = Math.max(25, Math.ceil(lab.time));
  if (document.activeElement !== slider || playing) slider.value = lab.time;
  $("rateLabel").textContent = T.rate(lab.rate);
  $("play").textContent = playing ? T.pause : lab.finished ? T.replay : T.play;
  $("opening").hidden = !opening;
}

// ---- Inside the computer -----------------------------------------------------------
const memory = $("memory"), memPen = memory.getContext("2d"), pixels = memPen.createImageData(512, 256), px32 = new Uint32Array(pixels.data.buffer);
const registers = $("registers"), regPen = registers.getContext("2d");
let insideVisible = true;
new IntersectionObserver(([e]) => { insideVisible = e.isIntersecting; if (insideVisible && lab) refresh(true); }).observe($("inside"));

const abgr = (r, g, b) => (255 << 24 | b << 16 | g << 8 | r) >>> 0;
const OFF = abgr(13, 31, 150), ON = abgr(110, 134, 255), HOT_ON = abgr(255, 255, 255), HOT_OFF = abgr(44, 70, 214);
function drawMemory() {
  const ram = lab.ram(look);
  for (let w = 0; w < 4096; w++) {
    const v = ram[w];
    if (v !== seen[w]) { seen[w] = v; heat[w] = 1; } else if (heat[w] > 0) heat[w] -= 0.08;
    const on = heat[w] > 0.05 ? HOT_ON : ON, off = heat[w] > 0.05 ? HOT_OFF : OFF;
    let at = (w >> 4) * 512 + (w & 15) * 32;
    for (let b = 31; b >= 0; b--) px32[at++] = (v >>> b) & 1 ? on : off;
  }
  memPen.putImageData(pixels, 0, 0);
  memPen.strokeStyle = "#ff7ab0"; memPen.lineWidth = 2;
  for (const s of lab.strikes.slice(-24)) {
    if (s.target !== 0 || lab.time - s.time > 3) continue;
    const w = s.bit >> 5;
    memPen.strokeRect((w & 15) * 32 + 31 - (s.bit & 31) - 3.5, (w >> 4) - 3.5, 8, 8);
  }
}
const REG = "zero ra sp gp tp t0 t1 t2 s0 s1 a0 a1 a2 a3 a4 a5".split(" ");
const regGrid = () => { const w = registers.clientWidth, h = registers.clientHeight; return { left: 46, cell: (w - 54) / 32, row: (h - 8) / 32 }; };
function drawRegisters() {
  registers.style.height = Math.max(256, memory.clientHeight) + "px";
  const [W, H, r] = fit(registers), c = regPen, v = lab.regs(look), g = regGrid();
  c.setTransform(r, 0, 0, r, 0, 0); c.clearRect(0, 0, W, H);
  c.font = `${Math.min(12, g.row)}px "JetBrains Mono", ui-monospace, monospace`; c.textBaseline = "middle";
  for (let n = 0; n < 32; n++) {
    const y = 4 + n * g.row;
    c.fillStyle = n < 16 ? "#ffffff" : "#9fb2ff"; c.fillText(n < 16 ? REG[n] : n === 16 ? "x16" : REG[n - 16] + "′", 6, y + g.row / 2);
    for (let b = 0; b < 32; b++) { c.fillStyle = (v[n] >>> (31 - b)) & 1 ? (n < 16 ? "#ffffff" : "#9fb2ff") : "#2c46d6"; c.fillRect(g.left + b * g.cell, y + 1, Math.max(1, g.cell - 1.5), Math.max(1, g.row - 2)); }
  }
  c.strokeStyle = "#ff7ab0"; c.lineWidth = 2;
  for (const s of lab.strikes.slice(-24)) {
    if (s.target !== 2 || lab.time - s.time > 3) continue;
    c.strokeRect(g.left + (31 - (s.bit & 31)) * g.cell - 2, 4 + (1 + (s.bit >> 5)) * g.row - 1, g.cell + 3, g.row + 2);
  }
}
function drawPipeline() {
  const asleep = lab.w.sleeping(look);
  [...$("pipe").children].forEach((box, s) => {
    const pc = lab.w.stage(look, s, 0) >>> 0, word = lab.w.stage(look, s, 1) >>> 0, valid = lab.w.stage(look, s, 2);
    const code = box.children[1], where = box.children[2];
    code.textContent = s === 0 ? "0x" + pc.toString(16) : valid ? lab.disassemble(word, pc) : T.bubble;
    where.textContent = s === 3 && asleep ? T.asleep : s === 0 || valid ? lab.symbol(look, pc) : "";
  });
  const load = 100 * lab.w.active_cycles(look) / Math.max(1, lab.w.cycle(look));
  $("cpu").textContent = T.cpu(load.toFixed(0), (lab.w.stat(look, 0) / 1e6).toFixed(2));
}
function drawProbe() {
  let text = T.probeIdle;
  if (probe) text = T.probe("0x" + (0x20000 + probe.word * 4).toString(16), lab.symbol(look, 0x20000 + probe.word * 4), probe.bit);
  if ($("probe").textContent !== text) $("probe").textContent = text;
}
function drawInside() { drawMemory(); drawRegisters(); drawPipeline(); drawProbe(); }
function memoryBit(ev) {
  const box = memory.getBoundingClientRect(), x = Math.floor((ev.clientX - box.left) / box.width * 512), y = Math.floor((ev.clientY - box.top) / box.height * 256);
  if (x < 0 || y < 0 || x > 511 || y > 255) return null;
  return { word: y * 16 + (x >> 5), bit: 31 - (x & 31) };
}

// ---- Loop -----------------------------------------------------------------------
let last = 0, slowTick = 0, hits = 0;
function refresh(force) {
  const now = performance.now();
  if (lab.strikes.length > hits) flashes.push({ at: now, x: (Math.random() - 0.5) * 160 });
  hits = lab.strikes.length;
  drawScene(now);
  if (force || now - slowTick > 90) { slowTick = now; drawStatus(); if (insideVisible) drawInside(); }
}
function frame(now) {
  const dt = Math.min(0.05, (now - last) / 1000);
  last = now;
  if (playing) {
    lab.advance(dt * speed);
    if (lab.finished) playing = false;
    refresh(!playing);
  } else if (flashes.length) refresh(false);
  requestAnimationFrame(frame);
}
function restart(options) { lab.reset(options); lookLabels(); hits = 0; flashes.length = 0; heat.fill(0); refresh(true); }
function strikeAt(target, bit) { opening = false; lab.strike(target, bit); refresh(true); }

function bind() {
  $("lang").onclick = () => setLanguage(lang === "en" ? "th" : "en");
  $("play").onclick = () => { if (lab.finished) restart({}); playing = !playing; refresh(true); };
  $("strike").onclick = () => { opening = false; lab.randomStrike(); refresh(true); };
  $("fresh").onclick = () => { opening = false; restart({ mission: 1 + Math.floor(Math.random() * 1e6), seed: 1 + Math.floor(Math.random() * 1e6) }); playing = true; refresh(true); };
  $("rate").oninput = (e) => { opening = false; lab.rate = RATES[e.target.value]; refresh(true); };
  $("speed").onchange = (e) => { speed = Number(e.target.value); };
  $("time").oninput = (e) => {
    playing = false;
    const t = Number(e.target.value);
    if (t < lab.time) lab.rewind(t); else lab.advance(t - lab.time);
    hits = lab.strikes.length; refresh(true);
  };
  for (const i of [0, 1]) {
    $("profile" + i).onchange = (e) => { opening = false; restart({ [i ? "right" : "left"]: e.target.value }); };
    $("look" + i).onclick = () => { look = i; heat.fill(0); lookLabels(); refresh(true); };
  }
  $("cycle").onclick = () => { playing = false; lab.stepCycle(); refresh(true); };
  memory.onpointermove = (e) => { probe = memoryBit(e); drawProbe(); };
  memory.onpointerleave = () => { probe = null; drawProbe(); };
  memory.onclick = (e) => { const b = memoryBit(e); if (b) strikeAt(0, b.word * 32 + b.bit); };
  registers.onclick = (e) => {
    const box = registers.getBoundingClientRect(), g = regGrid(), n = Math.floor((e.clientY - box.top - 4) / g.row), b = Math.floor((e.clientX - box.left - g.left) / g.cell);
    if (n >= 1 && n < 32 && b >= 0 && b < 32) strikeAt(2, (n - 1) * 32 + 31 - b);
  };
  addEventListener("resize", () => refresh(true));
}
function lookLabels() {
  for (const i of [0, 1]) {
    $("look" + i).textContent = `${i ? T.right : T.left}: ${T.profiles[lab.options[i ? "right" : "left"]]}`;
    $("look" + i).setAttribute("aria-pressed", String(look === i));
  }
}

// ---- Charts -----------------------------------------------------------------------
const NS = "http://www.w3.org/2000/svg";
function svg(tag, attrs, text) {
  const el = document.createElementNS(NS, tag);
  for (const k in attrs) el.setAttribute(k, attrs[k]);
  if (text !== undefined) el.textContent = text;
  return el;
}
// One line per computer; "before" lines fly the flight software as it was before the fix.
const STORM = [["bare", "storm", "--s1"], ["watchdog", "stormBefore", "--s2"], ["watchdog", "storm", "--s3"], ["hardened", "storm", "--s4"], ["lockstep", "storm", "--s5"]];
const lineLabel = (name, set) => T.profiles[name] + (set === "stormBefore" ? T.beforeFix : "");
const BITS_BARE = 133104, FLIGHT_S = 24.8;
const tidy = (n) => n >= 1000 ? (Math.round(n / 100) * 100).toLocaleString("en-US") : n >= 100 ? Math.round(n / 10) * 10 : n >= 10 ? Math.round(n) : n.toFixed(1);

function drawStorm() {
  const host = $("storm"), W = host.clientWidth;
  if (!W) return;
  const narrow = W < 620, H = narrow ? 300 : 340, m = { l: 44, r: narrow ? 12 : 230, t: 12, b: 46 };
  const flux = [...new Set(DATA.storm.map((d) => d.flux))].sort((a, b) => a - b), hitsAt = (f) => f * BITS_BARE / 1e6 * FLIGHT_S;
  const lo = Math.log10(hitsAt(flux[0])), hi = Math.log10(hitsAt(flux[flux.length - 1]));
  const X = (f) => m.l + (Math.log10(hitsAt(f)) - lo) / (hi - lo) * (W - m.l - m.r), Y = (v) => m.t + (1 - v) * (H - m.t - m.b);
  const s = svg("svg", { viewBox: `0 0 ${W} ${H}`, height: H, role: "img", "aria-label": T.stormTitle });
  for (const v of [0, 0.25, 0.5, 0.75, 1]) {
    s.append(svg("line", { x1: m.l, x2: W - m.r, y1: Y(v), y2: Y(v), stroke: css("--line"), "stroke-width": 1 }),
             svg("text", { x: m.l - 8, y: Y(v) + 4, "text-anchor": "end", class: "dim" }, v * 100 + "%"));
  }
  flux.forEach((f, i) => { if (!narrow || i % 2 === 0) s.append(svg("text", { x: X(f), y: H - m.b + 20, "text-anchor": "middle", class: "dim" }, tidy(hitsAt(f)))); });
  s.append(svg("text", { x: m.l, y: H - 6, class: "dim" }, T.stormX));
  const ends = [];
  for (const [name, set, color] of STORM) {
    const rows = DATA[set].filter((d) => d.name === name).sort((a, b) => a.flux - b.flux), ink = css(color);
    s.append(svg("polygon", { points: [...rows.map((d) => `${X(d.flux)},${Y(d.hi)}`), ...rows.slice().reverse().map((d) => `${X(d.flux)},${Y(d.lo)}`)].join(" "), fill: ink, opacity: 0.13 }),
             svg("polyline", { points: rows.map((d) => `${X(d.flux)},${Y(d.landed / d.runs)}`).join(" "), fill: "none", stroke: ink, "stroke-width": 2, "stroke-linejoin": "round" }));
    for (const d of rows) s.append(svg("circle", { cx: X(d.flux), cy: Y(d.landed / d.runs), r: 4, fill: ink, stroke: css("--zone"), "stroke-width": 2 }));
    ends.push({ label: lineLabel(name, set), ink, y: Y(rows[rows.length - 1].landed / rows[rows.length - 1].runs) });
  }
  host.replaceChildren();
  if (narrow) {
    const key = document.createElement("div"); key.className = "key"; key.style.flexWrap = "wrap";
    for (const e of ends) { const l = document.createElement("span"), b = document.createElement("i"); b.style.background = e.ink; l.append(b, e.label); key.append(l); }
    host.append(key);
  } else {
    ends.sort((a, b) => a.y - b.y);
    ends.forEach((e, i) => { e.at = i ? Math.max(e.y, ends[i - 1].at + 19) : e.y; });
    const over = ends[ends.length - 1].at - Y(0); if (over > 0) for (const e of ends) e.at -= over;
    ends.forEach((e, i) => { if (i) e.at = Math.max(e.at, ends[i - 1].at + 19); });
    for (const e of ends) s.append(svg("line", { x1: W - m.r + 7, y1: e.y, x2: W - m.r + 20, y2: e.at, stroke: e.ink, "stroke-width": 1.5 }), svg("text", { x: W - m.r + 25, y: e.at + 4 }, e.label));
  }
  const cross = svg("line", { y1: m.t, y2: H - m.b, stroke: css("--ink"), "stroke-width": 1, visibility: "hidden" });
  s.append(cross);
  s.addEventListener("pointermove", (ev) => {
    const box = s.getBoundingClientRect(), x = (ev.clientX - box.left) * W / box.width;
    const f = flux.reduce((a, b) => (Math.abs(X(b) - x) < Math.abs(X(a) - x) ? b : a));
    cross.setAttribute("x1", X(f)); cross.setAttribute("x2", X(f)); cross.setAttribute("visibility", "visible");
    const lines = STORM.map(([name, set]) => { const d = DATA[set].find((q) => q.name === name && q.flux === f); return `${lineLabel(name, set)}: ${(100 * d.landed / d.runs).toFixed(0)}%`; });
    showTip(ev, [`${tidy(hitsAt(f))} ${T.stormX.split("(")[0]}`, ...lines]);
  });
  s.addEventListener("pointerleave", () => { cross.setAttribute("visibility", "hidden"); $("tip").hidden = true; });
  host.append(s);
}
function showTip(ev, lines) {
  const tip = $("tip");
  tip.replaceChildren(...lines.map((l) => Object.assign(document.createElement("div"), { textContent: l })));
  tip.hidden = false;
  tip.style.left = Math.min(ev.clientX + 14, innerWidth - tip.offsetWidth - 8) + "px";
  tip.style.top = Math.max(8, ev.clientY - tip.offsetHeight - 10) + "px";
}
function drawHot() {
  const get = (set, s) => (set.find((d) => d.symbol === s) || { lost: 0 }).lost;
  const names = DATA.hotBefore.filter((d) => d.lost > 0).sort((a, b) => b.lost - a.lost).map((d) => d.symbol), top = get(DATA.hotBefore, names[0]);
  const host = $("hot"), key = document.createElement("div");
  key.className = "key";
  for (const [label, color] of [[T.hotBefore, "--s1"], [T.hotAfter, "--s5"]]) { const l = document.createElement("span"), b = document.createElement("i"); b.style.background = `var(${color})`; l.append(b, label); key.append(l); }
  host.replaceChildren(key, ...names.map((n) => {
    const row = document.createElement("div"); row.className = "bar";
    row.append(Object.assign(document.createElement("span"), { textContent: T.hotNames[n] || n }));
    for (const [set, color] of [[DATA.hotBefore, "--s1"], [DATA.hotAfter, "--s5"]]) {
      const d = document.createElement("div"), b = document.createElement("i"), v = get(set, n);
      b.style.width = `calc((100% - 44px) * ${v / top})`; b.style.background = `var(${color})`; d.append(b, v.toFixed(v ? 1 : 0)); row.append(d);
    }
    return row;
  }));
}
// Critical bits for silent corruption over some targets, with a 95% half-width (Wilson).
function silentBits(report, targets) {
  let bits = 0, variance = 0;
  for (const t of report.targets) {
    if (!targets.includes(t.target)) continue;
    const z = 1.959964, p = t.silent / t.n, scale = t.weight * t.bits;
    const half = z / (1 + z * z / t.n) * Math.sqrt(p * (1 - p) / t.n + z * z / (4 * t.n * t.n));
    bits += p * scale; variance += (half * scale) ** 2;
  }
  return { bits, err: Math.sqrt(variance) };
}
function drawCost() {
  const head = document.createElement("tr"), number = (v) => Math.round(v).toLocaleString("en-US");
  head.append(...T.costHead.map((h) => Object.assign(document.createElement("th"), { textContent: h })));
  const rows = DATA.campaign.map((r) => {
    const tr = document.createElement("tr");
    const cell = ({ bits, err }) => (bits === 0 ? `0 (< ${number(Math.ceil(err * 2))})` : `${bits < 10 ? bits.toFixed(1) : number(bits)} ± ${number(Math.ceil(err))}`);
    const cells = [T.profiles[r.name], cell(r.loss), cell(silentBits(r, ["ram", "ecc-bits"])), cell(silentBits(r, ["regfile", "pipeline", "csr", "pc"])), `${(100 * r.cpu_load).toFixed(0)}%`];
    tr.append(...cells.map((c) => Object.assign(document.createElement("td"), { textContent: c })));
    return tr;
  });
  $("cost").replaceChildren(head, ...rows);
}
function drawCharts() {
  drawStorm(); drawHot(); drawCost();
  for (const [key, arg] of [["stormCaption", DATA.storm[0].runs], ["hotCaption", DATA.hotBefore.reduce((a, d) => a + d.n, 0).toLocaleString("en-US")]])
    document.querySelector(`[data-t=${key}]`).textContent = T[key](arg);
  $("stamp").textContent = T.stamp(DATA.campaign.reduce((a, r) => a + r.injections, 0).toLocaleString("en-US"));
}

// ---- Start ------------------------------------------------------------------------
async function start() {
  const bytes = Uint8Array.from(atob(WASM_BASE64), (ch) => ch.charCodeAt(0));
  const { instance } = await WebAssembly.instantiate(bytes, {});
  lab = new Experiment(instance.exports);
  lab.reset(OPENING);
  $("profile0").value = OPENING.left; $("profile1").value = OPENING.right;
  $("rate").value = RATES.indexOf(OPENING.rate); $("speed").value = String(speed);
  bind(); lookLabels();
  playing = !reduced;
  refresh(true);
  requestAnimationFrame((t) => { last = t; frame(t); });
}
setLanguage("en");
new ResizeObserver(drawStorm).observe($("storm"));
new MutationObserver(drawCharts).observe(document.documentElement, { attributes: true, attributeFilter: ["data-theme"] });
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", drawCharts);
start().catch((error) => {
  $("verdict0").textContent = "The simulator could not start in this browser.";
  $("log0").textContent = String(error);
});
}
