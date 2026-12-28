<?php
require __DIR__ . '/lib.php';
send_headers();
$problem = setup_problem();
$wrong = false;
if ($problem === '' && isset($_POST['password']) && is_string($_POST['password'])) {
    if (sign_in($_POST['password'])) {
        header('Location: ' . strtok($_SERVER['REQUEST_URI'], '?'), true, 303);
        exit;
    }
    $wrong = true;
}
$in = $problem === '' && signed_in();
?>
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Nightscout monitors</title>
<style>
:root{
  color-scheme:light dark;
  --bg:#eef1f3;--card:#fff;--ink:#17212a;--soft:#586570;--line:#d5dce1;--field:#fff;
  --accent:#0b6170;--on-accent:#fff;--good:#0a7d1c;--warn:#fbb315;--bad:#c62f30;--bad-bg:#fbeaea;
}
@media (prefers-color-scheme:dark){:root{
  --bg:#10161b;--card:#1a2229;--ink:#e9eef1;--soft:#9dabb5;--line:#313c45;--field:#121a20;
  --accent:#5cc3d4;--on-accent:#07252b;--good:#53c556;--warn:#fbb315;--bad:#ff7b7b;--bad-bg:#3a1f22;
}}
*{box-sizing:border-box}
[hidden]{display:none!important}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 system-ui,sans-serif}
.wrap{max-width:1080px;margin:auto;padding:20px 16px 56px}
header{display:flex;flex-wrap:wrap;align-items:baseline;gap:4px 16px;margin-bottom:16px}
h1{font-size:22px;margin:0}
h2{font-size:18px;margin:0;overflow-wrap:anywhere}
p{margin:0}
.soft{color:var(--soft);font-size:14px}
.banner{background:var(--bad-bg);border:1px solid var(--bad);border-radius:8px;padding:12px 14px;margin-bottom:16px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(320px,100%),1fr));gap:16px;align-items:start}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:16px;min-width:0}
.card.bad{border-color:var(--bad)}
.top{display:flex;justify-content:space-between;align-items:baseline;gap:12px}
.link{white-space:nowrap;font-size:14px;color:var(--soft)}
.link.online::before{content:"●";color:var(--good);margin-right:6px}
.link.offline::before,.link.quiet::before{content:"○";color:var(--bad);margin-right:6px}
.reading{display:flex;flex-wrap:wrap;align-items:baseline;gap:0 10px;margin:10px 0 4px}
.reading b{font-size:46px;line-height:1.1;font-weight:650;font-variant-numeric:tabular-nums}
.old .reading b{color:var(--soft);font-size:28px;font-weight:500}
.issues{list-style:none;margin:10px 0 0;padding:0;display:grid;gap:6px;font-size:15px}
.issues li{display:grid;grid-template-columns:20px 1fr;gap:6px;overflow-wrap:anywhere}
.issues li::before{content:"!";display:grid;place-items:center;width:18px;height:18px;margin-top:2px;border-radius:50%;font-size:13px;font-weight:700}
.issues .critical::before{background:var(--bad);color:var(--card)}
.issues .warning::before{background:var(--warn);color:#17212a}
dl{display:grid;grid-template-columns:auto 1fr;gap:4px 16px;margin:14px 0 0;font-size:14px}
dt{color:var(--soft)}dd{margin:0;text-align:right;overflow-wrap:anywhere;font-variant-numeric:tabular-nums}
.buttons{display:flex;flex-wrap:wrap;gap:8px;margin-top:16px}
button,.button{font:inherit;font-size:15px;min-height:40px;padding:8px 14px;border-radius:7px;border:1px solid var(--line);background:transparent;color:var(--ink);cursor:pointer;text-decoration:none;display:inline-flex;align-items:center}
button:hover,.button:hover{border-color:var(--soft)}
button.main{background:var(--accent);border-color:var(--accent);color:var(--on-accent);font-weight:600}
button.danger{color:var(--bad)}
button:disabled{opacity:.5;cursor:default}
:focus-visible{outline:2px solid var(--accent);outline-offset:2px}
section{margin-top:32px}
section .card{margin-top:12px;display:grid;gap:14px}
.pick{display:grid;grid-template-columns:auto 1fr;gap:2px 10px;align-items:start}
.pick span{overflow-wrap:anywhere}
.pick .soft{grid-column:2}
.failed{color:var(--bad)}.done{color:var(--good)}
dialog{width:min(560px,calc(100vw - 24px));max-height:calc(100dvh - 24px);border:1px solid var(--line);border-radius:12px;background:var(--card);color:var(--ink);padding:20px;overflow:auto}
dialog::backdrop{background:#0009}
label{display:block;font-size:14px;color:var(--soft);min-width:0}
input,select{font:inherit}
input:not([type=checkbox],[type=range],[type=file]),select{display:block;width:100%;min-height:42px;margin-top:4px;padding:8px 10px;border:1px solid var(--line);border-radius:7px;background:var(--field);color:var(--ink)}
input[type=range]{display:block;width:100%;margin-top:12px;accent-color:var(--accent)}
input[type=checkbox]{width:18px;height:18px;margin:2px 0 0;accent-color:var(--accent)}
input[type=file]{max-width:100%}
.tick{display:grid;grid-template-columns:auto 1fr;gap:10px;color:var(--ink);font-size:16px}
.form{display:grid;gap:14px;margin-top:16px}
.two{display:grid;grid-template-columns:1fr 1fr;gap:12px}
fieldset{border:0;border-top:1px solid var(--line);margin:4px 0 0;padding:14px 0 0;display:grid;gap:12px;min-width:0}
summary{cursor:pointer;font-weight:600;padding:12px 0;border-top:1px solid var(--line)}
legend{font-weight:600;padding:0 8px 0 0}
.msg{border-radius:7px;padding:10px 12px;background:var(--bg);margin-top:14px}
.msg.error{background:var(--bad-bg);border:1px solid var(--bad)}
</style>
</head>
<body>
<?php if (!$in) { ?>
<div class="wrap" style="max-width:440px">
  <h1>Nightscout monitors</h1>
<?php if ($problem !== '') { ?>
  <div class="msg" style="background:var(--card)"><b>Not set up yet.</b><br><?= htmlspecialchars($problem) ?></div>
<?php } else { ?>
  <form method="post" class="form card">
    <label>Password<input type="password" name="password" autocomplete="current-password" required autofocus></label>
<?php if ($wrong) { ?>
    <div class="msg error" role="alert" style="margin:0">That isn't the password.</div>
<?php } ?>
    <div><button class="main">Sign in</button></div>
  </form>
<?php } ?>
</div>
</body>
</html>
<?php exit; } ?>
<div class="wrap">
  <header><h1>Nightscout monitors</h1><span class="soft" id="summary" role="status">Loading</span></header>
  <div class="banner" id="banner" role="alert" hidden></div>
  <div class="grid" id="grid"></div>
  <div class="card" id="empty" hidden>
    <h2>No monitors yet</h2>
    <p class="soft" style="margin-top:6px">On each monitor's settings page, turn on <b>Send status to an MQTT broker</b> and enter the same broker. It appears here within a minute.</p>
  </div>

  <section id="fw" hidden>
    <h2>Firmware update</h2>
    <div class="card">
      <label>Firmware file (.ino.bin)<br><input type="file" id="fwfile" accept=".bin" style="margin-top:6px"></label>
      <p class="soft" id="fwinfo">In Arduino IDE: Sketch, then Export Compiled Binary. The file is in the sketch's build folder.</p>
      <div id="fwlist" style="display:grid;gap:12px"></div>
      <div id="fwgo" hidden>
        <p class="soft">Monitors are updated one at a time. Each one can't sound alarms for a minute or two while it updates.</p>
        <button class="main" id="fwbtn" style="margin-top:12px">Update</button>
      </div>
      <div class="msg error" id="fwerr" role="alert" style="margin:0" hidden></div>
    </div>
  </section>
  <p class="soft" style="margin-top:32px">A hobby display, not a medical device. Don't rely on this page for alarms.</p>
</div>
<dialog id="dlg"></dialog>

<script>
"use strict";
const $ = id => document.getElementById(id);
// All text goes in as text, never as HTML
function el(tag, props = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
    else if (k in e) e[k] = v; else e.setAttribute(k, v);
  }
  e.append(...kids.flat(9).filter(k => k != null && k !== false));
  return e;
}
async function api(path, body, raw) {
  let r;
  try {
    r = await fetch("api.php?do=" + path, body === undefined ? {} :
      { method: "POST", headers: { "X-Dashboard": "1", "Content-Type": raw ? "application/octet-stream" : "application/json" }, body: raw ? body : JSON.stringify(body) });
  } catch { throw new Error("Can't reach the dashboard. Is its web server still on?"); }
  let j;
  try { j = await r.json(); } catch { throw new Error(`The web server had a problem (${r.status}).`); }
  if (!r.ok) throw Object.assign(new Error(j.error), { kind: j.kind });
  return j;
}

// ---- wording ----
const ARROWS = { DoubleUp: ["⇈", "rising fast"], SingleUp: ["↑", "rising"], FortyFiveUp: ["↗", "rising slowly"], Flat: ["→", "steady"],
  FortyFiveDown: ["↘", "falling slowly"], SingleDown: ["↓", "falling"], DoubleDown: ["⇊", "falling fast"] };
const BOARDS = { "ESP32-S3-Touch-LCD-2.8": "Waveshare ESP32-S3" };       // the other one already says "ESP32-32E"
const LINKS = { online: "Online", offline: "Offline", quiet: "No updates" };
function span(s) {
  const m = Math.floor(s / 60);
  return m < 60 ? m + " min" : m < 2880 ? Math.floor(m / 60) + " h " + m % 60 + " min" : Math.floor(m / 1440) + " days";
}
const ago = s => s < 60 ? "just now" : span(s) + " ago";
const signal = r => r >= -60 ? "good" : r >= -72 ? "fair" : "weak";
const num = v => typeof v === "number";

function body(m) {
  const s = m.state, old = m.stale || !fresh;
  const has = num(s.glucose);
  const [arrow, word] = ARROWS[s.trend] || ["", ""];
  const facts = [["Alarm sound", s.muted ? "Off" : "On"], ["Board", BOARDS[s.board] || s.board], ["Firmware", s.version]];
  if (num(s.uptime_s) && m.link === "online") facts.push(["Running for", span(s.uptime_s)]);
  if (num(s.wifi_rssi)) facts.push(["Wi-Fi", `${s.wifi_ssid}, ${signal(s.wifi_rssi)} (${s.wifi_rssi} dBm)`]);
  if (s.vpn && s.vpn !== "off") facts.push(["VPN", s.vpn]);
  if (num(s.in_range_pct)) facts.push(["Last 24 hours", `${s.in_range_pct}% in range, ${s.low_pct}% low`]);
  return el("div", { className: old ? "old" : "" },
    el("div", { className: "top" }, el("h2", {}, m.name), el("span", { className: "link " + m.link }, LINKS[m.link])),
    has ? el("div", { className: "reading" },
      el("b", {}, (s.unit === "mmol/L" ? s.glucose.toFixed(1) : s.glucose) + (old ? "" : " " + arrow)),
      el("span", { className: "soft" }, s.unit + (old ? ", old reading from " : "")
        + (old || !word ? "" : `, ${word}`) + (old ? "" : ", ") + (m.age_s == null ? "unknown time" : ago(m.age_s))))
      : el("p", { className: "soft", style: "margin-top:10px" }, "glucose" in s || "unit" in s ? "No reading yet" : "This monitor doesn't share its readings"),
    m.issues.length > 0 && el("ul", { className: "issues" }, m.issues.map(i => el("li", { className: i.level }, i.text))),
    el("dl", {}, facts.map(([k, v]) => [el("dt", {}, k), el("dd", {}, String(v))])));
}

// ---- the list ----
let data = null, fresh = false;
const cards = new Map();
const find = id => data.monitors.find(m => m.id === id);
const pageUrl = m => m.address ? "http://" + m.address + "/" : null;

function draw() {
  const list = data.monitors, bad = list.filter(m => m.issues.length).length;
  $("summary").textContent = !list.length ? "" : `${list.length} ${list.length === 1 ? "monitor" : "monitors"}, `
    + (!fresh ? "not up to date" : bad ? `${bad} ${bad === 1 ? "needs" : "need"} attention` : "all fine");
  $("empty").hidden = list.length > 0 || !data.broker.ok;
  for (const [id, c] of cards) if (!find(id)) { c.box.remove(); cards.delete(id); }
  list.forEach((m, i) => {
    let c = cards.get(m.id);
    if (!c) {
      const open = el("a", { className: "button", target: "_blank", rel: "noopener noreferrer" }, "Its own page");
      c = { box: el("article", { className: "card" }, el("div"), el("div", { className: "buttons" },
        el("button", { onclick: () => settings(m.id) }, "Settings"),
        el("button", { onclick: () => rename(m.id) }, "Rename"),
        el("button", { onclick: () => reboot(m.id) }, "Reboot"),
        el("button", { onclick: () => details(m.id) }, "Details"), open)), open };
      cards.set(m.id, c);
    }
    // the buttons stay put; only the text above them is replaced, and only when it changed
    const sig = JSON.stringify([m, fresh, m.age_s && Math.floor(m.age_s / 60)], (k, v) => k === "age_s" || k === "sent" || k === "started" ? undefined : v);
    if (sig !== c.sig) {
      c.sig = sig;
      c.box.firstChild.replaceWith(body(m));
      c.box.className = "card" + (m.issues.some(x => x.level === "critical") ? " bad" : "");
      c.open.hidden = !m.address;
      if (m.address) c.open.href = pageUrl(m);
    }
    if ($("grid").children[i] !== c.box) $("grid").insertBefore(c.box, $("grid").children[i] || null);
  });
  drawFirmware();
}

let timer;
async function refresh() {
  clearTimeout(timer);
  let trouble = "";
  try {
    data = await api("monitors");
    if (!data.broker.ok) trouble = `Not connected to the MQTT broker (${data.broker.text}). Anything below may be out of date.`;
  } catch (e) { trouble = e.message + (data ? " Everything below is out of date." : ""); }
  fresh = !trouble;
  $("banner").hidden = fresh;
  if ($("banner").textContent !== trouble) $("banner").textContent = trouble;
  if (data) draw(); else $("summary").textContent = "";
  timer = setTimeout(refresh, 3000);
}
document.addEventListener("visibilitychange", () => { if (!document.hidden) refresh(); });

// ---- pop-ups ----
const dlg = $("dlg");
let shown = 0;                                       // so a slow reply can't fill in a different pop-up
function show(title, ...kids) {
  shown++;
  dlg.replaceChildren(el("h2", { tabIndex: -1 }, title), ...kids.filter(Boolean));
  if (!dlg.open) dlg.showModal();
  return shown;
}
const close = () => dlg.close();
dlg.addEventListener("close", () => { shown++; dlg.replaceChildren(); });
const note = (text, error) => el("div", { className: "msg" + (error ? " error" : ""), role: error ? "alert" : "status" }, text);
const closeRow = (...more) => el("div", { className: "buttons" }, ...more, el("button", { type: "button", onclick: close }, "Close"));

function askPassword(m, why, then) {
  const pw = el("input", { type: "password", required: true, autocomplete: "off" });
  show(m.name, note(why), el("form", { className: "form", onsubmit: async ev => {
    ev.preventDefault();
    try { await api("monitor", { id: m.id, password: pw.value }); then(); } catch (e) { ev.target.append(note(e.message, true)); }
  } }, el("label", {}, "The password you set on that monitor's own settings page", pw),
    el("p", { className: "soft" }, "It's saved on the web server running this page."),
    el("div", { className: "buttons", style: "margin:0" }, el("button", { className: "main" }, "Continue"), el("button", { type: "button", onclick: close }, "Cancel"))));
  pw.focus();
}

function askKey(m, why, then) {
  const key = el("input", { required: true, autocomplete: "off", spellcheck: false });
  show(m.name, note(why), el("form", { className: "form", onsubmit: async ev => {
    ev.preventDefault();
    try { await api("monitor", { id: m.id, key: key.value }); await refresh(); then(); } catch (e) { ev.target.append(note(e.message, true)); }
  } }, el("label", {}, "Remote key", key),
    el("p", { className: "soft" }, "The monitor's own settings page shows it once, when remote control is turned on there. If you don't have it, press Turn on under Details while this web server can reach the monitor."),
    el("div", { className: "buttons", style: "margin:0" }, el("button", { className: "main" }, "Continue"), el("button", { type: "button", onclick: close }, "Cancel"))));
  key.focus();
}

async function settings(id, saved) {
  const m = find(id);
  const turn = show(m.name + ": settings", note("Asking the monitor"), closeRow());
  try {
    const got = saved || await api("settings&id=" + encodeURIComponent(id));
    if (turn === shown) settingsForm(m, got);
  } catch (e) {
    if (turn !== shown) return;
    if (e.kind === "password") askPassword(m, e.message, () => settings(id));
    else if (e.kind === "key") askKey(m, e.message, () => settings(id));
    else show(m.name + ": settings", note(e.message, true), closeRow(el("button", { onclick: () => settings(id) }, "Try again")));
  }
}

const CONNECTION = /^(mq|wg|wifi_)/;
function settingsForm(m, got) {
  const f = got.fields, boxes = {};
  const box = (k, label, props = {}) => {
    if (!(k in f)) return false;
    boxes[k] = el("input", props);
    boxes[k].value = f[k];                           // after min and max, or a slider clips it to 100
    return el("label", {}, label, boxes[k]);
  };
  const tick = (k, label) => k in f && el("label", { className: "tick" }, boxes[k] = el("input", { type: "checkbox", checked: f[k] }), label);
  const remote = got.via === "mqtt", hidden = { type: "password", autocomplete: "new-password" }, port = { type: "number", min: 1, max: 65535, required: true };
  const out = el("div");
  const mg = f.units === "mgdl";
  const send = el("button", { className: "main" }, "Save to monitor");
  const test = el("button", { type: "button", onclick: async () => {
    test.disabled = true;
    try { out.replaceChildren(note((await api("test", { id: m.id })).message)); } catch (e) { out.replaceChildren(note(e.message, true)); }
    test.disabled = false;
  } }, "Test alarm sound");
  const level = { inputMode: "decimal", required: true };
  boxes.units = el("select", {}, el("option", { value: "mmol", selected: !mg }, "mmol/L"), el("option", { value: "mgdl", selected: mg }, "mg/dL"));
  const form = el("form", { className: "form", onsubmit: async ev => {
    ev.preventDefault();
    const changes = {};
    for (const [k, b] of Object.entries(boxes)) {
      const v = b.type === "checkbox" ? b.checked : b.value.trim();
      if (v !== f[k]) changes[k] = v;
    }
    // Wi-Fi needs its name and password together
    if ("wifi_ssid" in changes || "wifi_pass" in changes) {
      changes.wifi_ssid = boxes.wifi_ssid.value.trim();
      changes.wifi_pass = boxes.wifi_pass.value;
      if (!changes.wifi_pass && !confirm(`Is ${changes.wifi_ssid} an open network with no password? If not, press Cancel and enter its password.`)) return;
    }
    if (!Object.keys(changes).length) return out.replaceChildren(note("Nothing has changed."));
    if (changes.sound === false && !confirm(`Turn the alarm sound off on ${m.name}? It stays off until someone turns it back on.`)) return;
    if (Object.keys(changes).some(k => CONNECTION.test(k)) && !confirm(`Change how ${m.name} connects? It restarts, and can't sound alarms until it's back. If it can't reach the broker within 5 minutes, it goes back to the old settings.`)) return;
    const turn = shown;
    send.disabled = true;
    out.replaceChildren(note("Saving"));
    try {
      const after = await api("settings", { id: m.id, changes });
      if (turn !== shown) return;
      if (after.restarting) show(m.name + ": settings", note(after.message), closeRow());
      else settings(m.id, after);
    } catch (e) { out.replaceChildren(note(e.message, true)); send.disabled = false; }
  } },
    el("fieldset", {}, el("legend", {}, "Alarms"), tick("sound", "Alarm sound on"),
      el("div", { className: "two" }, box("ulow", "Urgent low", level), box("low", "Low", level), box("high", "High", level), box("uhigh", "Urgent high", level)),
      el("p", { className: "soft" }, `In ${mg ? "mg/dL" : "mmol/L"}.`)),
    el("fieldset", {}, el("legend", {}, "Nightscout"), box("url", "Site address", { type: "text", inputMode: "url" }),
      box("secret", "New access token (blank keeps the saved one)", { type: "password", autocomplete: "new-password" }),
      el("label", {}, "Units", boxes.units)),
    el("fieldset", {}, el("legend", {}, "Screen"),
      el("div", { className: "two" }, box("nstart", "Dim from (hour)", { type: "number", min: 0, max: 23, required: true }), box("nend", "Until (hour)", { type: "number", min: 0, max: 23, required: true }),
        box("bday", "Day brightness", { type: "range", min: 10, max: 255 }), box("bnight", "Night brightness", { type: "range", min: 1, max: 255 })),
      el("p", { className: "soft" }, "Set both hours the same to turn night dimming off."),
      tick("flip", "Turn screen upside down"), tick("invert", "Invert colours")),
    remote && el("details", {}, el("summary", {}, "Connection and password"),
      el("div", { className: "form" },
        el("p", { className: "soft" }, "The monitor restarts if you change its Wi-Fi, MQTT or VPN. Blank passwords and keys stay as they are."),
        el("fieldset", {}, el("legend", {}, "Wi-Fi"), box("wifi_ssid", "Network name", { required: true }), box("wifi_pass", "Password", hidden)),
        el("fieldset", {}, el("legend", {}, "MQTT broker"), box("mqhost", "Address", { required: true }), box("mqport", "Port (not used for wss://)", port),
          box("mquser", "User name", { autocomplete: "off" }), box("mqpass", "Password", hidden),
          tick("mqbg", "Include glucose readings"), tick("mqcmd", "Allow restart over MQTT"), tick("mqvpn", "Send only through the WireGuard VPN")),
        el("fieldset", {}, el("legend", {}, "WireGuard VPN"), tick("wgon", "Use WireGuard VPN"), box("wgpriv", "This monitor's private key", hidden),
          box("wgaddr", "Monitor tunnel IP"), box("wggw", "Router tunnel IP"), box("wgpub", "Router public key"), box("wghost", "Router address"), box("wgport", "Port", port)),
        el("fieldset", {}, el("legend", {}, "Its own settings page"), box("webpass", "New password (6 characters or more)", { ...hidden, minLength: 6 })))),
    out, el("div", { className: "buttons", style: "margin:0" }, send, test, el("button", { type: "button", onclick: close }, "Close")));
  // the browser can't point at a wrong value inside a closed section
  form.addEventListener("invalid", ev => { const d = ev.target.closest("details"); if (d) d.open = true; }, true);
  const url = pageUrl(m);
  show(m.name + ": settings", got.message && note(got.message),
    got.open && note(`${m.name} has no password on its settings page, so anyone on the Wi-Fi can change it. Set one ${remote ? "under Connection and password" : "on its own page"}.`, true),
    form, remote ? el("p", { className: "soft", style: "margin-top:14px" }, "Sent encrypted over MQTT.")
      : el("p", { className: "soft", style: "margin-top:14px" }, "Wi-Fi, VPN, MQTT and password settings are on ",
      url ? el("a", { href: url, target: "_blank", rel: "noopener noreferrer", style: "color:inherit" }, "its own page") : "its own page", "."));
  dlg.scrollTop = 0;
}

function rename(id) {
  const m = find(id), out = el("div");
  const name = el("input", { value: m.name, maxLength: 40, placeholder: "Bedroom" });
  show("Rename " + m.name, el("form", { className: "form", onsubmit: async ev => {
    ev.preventDefault();
    try { await api("monitor", { id, name: name.value }); await refresh(); close(); } catch (e) { out.replaceChildren(note(e.message, true)); }
  } },
    el("label", {}, "Name (blank goes back to the automatic one)", name),
    el("p", { className: "soft" }, `Not sure which one this is? Its address is ${m.state.ip || "not known"}. Each monitor shows its own on the Info screen (tap its screen twice).`),
    out, el("div", { className: "buttons", style: "margin:0" }, el("button", { className: "main" }, "Save name"), el("button", { type: "button", onclick: close }, "Cancel"))));
  name.select();
}

const pause = ms => new Promise(done => setTimeout(done, ms));

// Whether a monitor has restarted since `before`. Compares its own times, so its clock and the server's needn't agree.
const restarted = (before, now) => now.started != null && now.started > (before.started || 0) + 5;

function reboot(id) {
  const m = find(id), title = "Reboot " + m.name;
  if (!m.state.commands)
    return show(title, note(`${m.name} is on firmware ${m.state.version}. Rebooting from here needs 1.0.10 or newer.`), closeRow());
  if (!m.state.commands.includes("reboot"))
    return show(title, note(`${m.name} isn't set to allow this. On its own page, under MQTT status messages, tick "Allow restart over MQTT". It needs a broker user name and password.`), closeRow());
  const go = el("button", { className: "main", onclick: async () => {
    const turn = show(title, note("Sending"), closeRow());
    const say = (text, error) => turn === shown && dlg.replaceChildren(el("h2", {}, title), note(text, error), closeRow());
    try {
      await refresh();
      const before = find(id);
      await api("reboot", { id });
      say("Restarting. This usually takes less than a minute.");
      for (const end = Date.now() + 120000; Date.now() < end && turn === shown; await pause(3000)) {
        await refresh();
        const now = find(id);
        if (fresh && now && now.link === "online" && restarted(before, now)) return say(`${now.name} has restarted and is back online.`);
        const said = now && now.sent > before.sent ? now.state.last_command || "" : "";
        if (said.startsWith("reboot refused")) return say(said.includes("just started")
          ? "Not rebooted: it only started a moment ago. Try again in a minute." : `Not rebooted: it has an alarm right now, and firmware ${now.state.version} refuses then. Version 1.0.11 or newer allows it.`, true);
      }
      say("It hasn't come back yet. Check its screen.", true);
    } catch (e) { say(e.message, true); }
  } }, "Reboot now");
  const alarm = m.state.alarm !== "none" && m.state.alarm.toLowerCase();
  show(title, alarm && note(`${m.name} has an alarm right now: ${alarm}.`, true),
    el("p", { style: "margin-top:12px" }, "It can't sound alarms until it's back, usually in less than a minute."), closeRow(go));
}

// Managing it over MQTT, so the web server doesn't need to reach it
function remoteControl(m, run) {
  const on = (m.state.commands || []).includes("settings"), again = () => details(m.id);
  const v = m.state.version.split(".").map(Number), ready = on || (v[0] - 1 || v[1] || v[2] - 12) >= 0;
  const b = (text, act) => el("button", { type: "button", onclick: act }, text);
  const pair = b(m.has_key ? "Make a new key" : "Turn on", () => {
    if (on && !confirm("This makes a new remote key. Anything using the old one stops working.")) return;
    run("pair", { id: m.id }, again);
  });
  return el("fieldset", { style: "margin-top:20px" }, el("legend", {}, "Remote control over MQTT"),
    el("p", { className: "soft" }, !ready ? "Needs firmware 1.0.12 or newer on the monitor."
      : m.has_key && on ? "On. Settings and firmware go over MQTT, encrypted, so this works without the VPN."
      : m.has_key ? "A key is saved, but the monitor isn't listening. Check that remote control is on there."
      : "Lets this page change settings and firmware over MQTT, without the VPN. Turn it on while this web server can still reach the monitor directly, or enter the key from the monitor's own page."),
    ready && el("div", { className: "buttons", style: "margin:0" }, pair,
      b(m.has_key ? "Enter a different key" : "Enter a key", () => askKey(m, "Enter the remote key for this monitor.", again)),
      m.has_key && b("Forget key", () => { if (confirm("Forget this monitor's remote key? You'd need to make a new one to use remote control again.")) run("monitor", { id: m.id, forget_key: true }, again); })));
}

function details(id) {
  const m = find(id);
  const host = el("input", { value: m.own_address, placeholder: m.address || "192.168.88.20" });
  const pw = el("input", { type: "password", autocomplete: "new-password", placeholder: m.has_password ? "saved" : "none" });
  const out = el("div");
  const run = async (path, body, done) => { try { await api(path, body); await refresh(); done(); } catch (e) { out.replaceChildren(note(e.message, true)); } };
  show(m.name, el("form", { className: "form", onsubmit: ev => {
    ev.preventDefault();
    run("monitor", { id, host: host.value, password: pw.value }, close);
  } },
    el("label", {}, "Address (blank uses the one it reports)", host),
    el("label", {}, "Its settings page password", pw), out,
    el("div", { className: "buttons", style: "margin:0" }, el("button", { className: "main" }, "Save"),
      m.has_password && el("button", { type: "button", onclick: () => run("monitor", { id, forget_password: true }, () => details(id)) }, "Forget password"),
      m.link !== "online" && el("button", { type: "button", className: "danger", onclick: () => {
        if (confirm(`Remove ${m.name} from this page? It comes back if it connects again.`)) run("remove", { id }, close);
      } }, "Remove"),
      el("button", { type: "button", onclick: close }, "Close"))),
    remoteControl(m, run),
    el("fieldset", { style: "margin-top:20px" }, el("legend", {}, "Everything it sent"),
      el("dl", { style: "margin:0" }, [["topic", m.id], ...Object.entries(m.state)].map(([k, v]) => [el("dt", {}, k),
        el("dd", {}, v !== null && /(_at|_time)$/.test(k) && num(v) ? new Date(v * 1000).toLocaleString() : String(v ?? "-"))]))));
}

// ---- firmware ----
let fwSig = "", steps = [], busy = false;
function drawFirmware() {
  const file = data.file, u = data.updating;
  for (const s of steps) if (s.sending && u && u.run === s.run && u.pct != null) s.text = `Sending over MQTT, ${u.pct}%. Don't unplug it`;
  $("fw").hidden = !data.monitors.length;
  $("fwfile").disabled = busy;
  const match = file ? data.monitors.filter(m => m.state.board === file.board) : [];
  const sig = JSON.stringify([file, steps, busy, match.map(m => [m.id, m.name, m.link, m.state.version])]);
  if (sig === fwSig) return;
  fwSig = sig;
  if (file) $("fwinfo").textContent = `Version ${file.version} for the ${BOARDS[file.board] || file.board} board.` + (!match.length ? " None of your monitors use that board."
    : busy ? " Keep this page open until it finishes." : steps.length ? " To update more monitors, choose the file again." : "");
  const picked = new Set(chosen());
  $("fwlist").replaceChildren(...(steps.length
    ? steps.map(s => el("div", {}, el("b", {}, s.name), el("div", { className: s.result, role: "status" }, s.text)))
    : match.map(m => el("label", { className: "pick" },
      el("input", { type: "checkbox", value: m.id, checked: picked.has(m.id) && m.link === "online", disabled: m.link !== "online", onchange: count }),
      el("span", { style: "color:var(--ink);font-size:16px" }, m.name),
      el("span", { className: "soft" }, m.link !== "online" ? "Not online" : m.state.version === file.version ? `Already on ${m.state.version}` : `Now on ${m.state.version}`)))));
  $("fwgo").hidden = !match.length || steps.length > 0;
  count();
}
const chosen = () => [...$("fwlist").querySelectorAll("input:checked")].map(b => b.value);
function count() {
  const n = chosen().length;
  $("fwbtn").disabled = !n;
  $("fwbtn").textContent = n ? `Update ${n} ${n === 1 ? "monitor" : "monitors"}` : "Choose monitors to update";
}
const fwError = t => { $("fwerr").hidden = !t; $("fwerr").textContent = t; };
$("fwfile").addEventListener("change", async ev => {
  const file = ev.target.files[0], size = 512 * 1024;
  if (!file) return;
  fwError("");
  $("fwfile").disabled = true;
  try {
    if (file.size > 16 * 1024 * 1024) throw new Error("That file is too big for the monitors.");
    const upload = [...crypto.getRandomValues(new Uint8Array(8))].map(b => b.toString(16).padStart(2, "0")).join("");
    for (let n = 0; n === 0 || n * size < file.size; n++)
      await api(`firmware&upload=${upload}&piece=${n}` + ((n + 1) * size >= file.size ? "&last=1" : ""), file.slice(n * size, (n + 1) * size), true);
    steps = [];
  } catch (e) { fwError(e.message); }
  ev.target.value = "";
  $("fwfile").disabled = false;
  refresh();
});

// Sends the file to one monitor, then waits for MQTT to say it's back on the new version
async function updateOne(step, version) {
  const tell = text => { step.text = text; drawFirmware(); };
  step.result = "running";
  tell("Sending. This can take a minute. Don't unplug it");
  await refresh();
  const before = find(step.id);
  step.run = String(Math.random()).slice(2);
  step.sending = true;
  let via;
  try { ({ via } = await api("update", { id: step.id, version, run: step.run })); } catch (e) {
    if (e.kind) throw e;
    // Only the web server gave up waiting. The dashboard carries on sending, so follow that instead
    for (;;) {
      await pause(3000);
      await refresh();
      const u = data.updating;
      if (!fresh && !(u && u.done)) continue;
      if (!u || u.run !== step.run) throw e;
      if (u.error) throw new Error(u.error);
      via = u.via;
      if (u.done || u.via === "direct" && u.lost) break;
      if (u.lost) throw new Error("Sending was interrupted. The monitor keeps its old firmware.");
    }
  }
  step.sending = false;
  tell("Restarting");
  // over MQTT the monitor puts off the restart while an alarm is sounding
  for (const end = Date.now() + (via === "mqtt" ? 900000 : 180000); Date.now() < end; await pause(3000)) {
    await refresh();
    const m = find(step.id);
    if (via === "mqtt" && m && m.link === "online" && !restarted(before, m))
      tell(m.state.alarm !== "none" && !m.state.alarm_snoozed ? "Sent. It restarts when its alarm stops" : "Sent. Restarting");
    if (!fresh || !m || m.link !== "online" || !restarted(before, m)) continue;
    if (m.state.version !== version) throw new Error(`It restarted but is still on ${m.state.version}.` + (/ undone: /.test(m.state.last_command) ? ` It says: ${m.state.last_command}.` : ""));
    step.result = "done";
    return tell(`Now on ${version}`);
  }
  throw new Error("It was sent, but the monitor hasn't come back on MQTT with the new version. Check its screen.");
}
$("fwbtn").addEventListener("click", async () => {
  const ids = chosen(), v = data.file.version;
  if (!confirm(`Install version ${v} on ${ids.map(i => find(i).name).join(", ")}? Don't unplug them, and keep this page open, until it finishes.`)) return;
  fwError("");
  steps = ids.map(id => ({ id, name: find(id).name, result: "waiting", text: "Waiting" }));
  busy = true;
  let failed = false;
  for (const step of steps) {
    if (failed) { step.result = "skipped"; step.text = "Not started, because the one before had a problem"; continue; }
    try { await updateOne(step, v); } catch (e) { failed = true; step.result = "failed"; step.text = e.message; }
  }
  busy = false;
  refresh();
});
addEventListener("beforeunload", ev => { if (busy) ev.preventDefault(); });
refresh();
</script>
</body>
</html>
