"use strict";
// a88 GUI page. It holds no flash logic: it names actions, the Python bridge
// builds the engine's command lines, and every engine string is shown with
// textContent only (never as HTML).

const S = { serial: null, busy: 0, desc: null, plan: null };
const $ = (id) => document.getElementById(id);
const api = () => window.pywebview.api;

function el(tag, text, cls) {
  const e = document.createElement(tag);
  if (text !== undefined && text !== null) e.textContent = String(text);
  if (cls) e.className = cls;
  return e;
}

function log(ev) {
  const t = (ev.t || new Date().toISOString()).slice(11, 19);
  const line = el("div", `${t} ${ev.msg ?? ""}`, "k-" + (ev.kind || "info"));
  $("log").appendChild(line);
  $("log").scrollTop = $("log").scrollHeight;
}

function setBusy(delta, label) {
  S.busy = Math.max(0, S.busy + delta);
  document.querySelectorAll("[data-device], #writeplan").forEach((b) => (b.disabled = S.busy > 0));
  $("jobstate").textContent = S.busy ? `running: ${label || ""}` : "";
}

function lastData(events, kinds) {
  for (let i = events.length - 1; i >= 0; i--) if (kinds.includes(events[i].kind)) return events[i];
  return {};
}

async function follow(jobId, label, quiet) {
  const events = [];
  let since = 0;
  for (;;) {
    const r = await api().poll(jobId, since);
    if (r.error) { log({ kind: "error", msg: r.error }); return { events, code: 1 }; }
    for (const ev of r.events) { events.push(ev); if (!quiet || ["error", "warn", "run_error"].includes(ev.kind)) log(ev); }
    since = r.next;
    if (r.done) return { events, code: r.code, run_id: r.run_id };
    await new Promise((res) => setTimeout(res, 250));
  }
}

async function read(action, params, quiet = true) {
  const r = await api().start(action, params || {});
  if (r.error) { log({ kind: "error", msg: r.error }); return { events: [], code: 1 }; }
  return follow(r.job, action, quiet);
}

function confirmDialog(title, says, checklist) {
  return new Promise((resolve) => {
    $("mtitle").textContent = title;
    $("msays").textContent = says || "(no message)";
    const box = $("mcheck");
    box.replaceChildren();
    const boxes = checklist.map((item) => {
      const l = el("label"); const c = el("input"); c.type = "checkbox";
      l.append(c, document.createTextNode(" " + item)); box.appendChild(l); return c;
    });
    const ok = $("mok");
    const upd = () => (ok.disabled = !boxes.every((c) => c.checked));
    boxes.forEach((c) => c.addEventListener("change", upd));
    upd();
    $("modal").classList.remove("hidden");
    const done = (v) => { $("modal").classList.add("hidden"); ok.onclick = null; $("mcancel").onclick = null; resolve(v); };
    ok.onclick = () => done(true);
    $("mcancel").onclick = () => done(false);
  });
}

async function device(action, params, label) {
  if (S.busy) { log({ kind: "warn", msg: "another action is running" }); return null; }
  setBusy(1, label);
  try {
    const p = await api().preview(action, params);
    if (p.error) { log({ kind: "error", msg: p.error }); return null; }
    if (p.flags.length) {
      const ok = await confirmDialog(label || action, p.engine_says, p.checklist);
      if (!ok) { log({ kind: "info", msg: `${label || action}: cancelled` }); return null; }
    }
    const confirmed = {};
    p.flags.forEach((f) => (confirmed[f] = true));
    const r = await api().start(action, params, confirmed);
    if (r.error) { log({ kind: "error", msg: r.error }); return null; }
    log({ kind: "step", msg: `${label || action}` });
    return await follow(r.job, label, false);
  } finally {
    setBusy(-1);
  }
}

function dl(id, rows) {
  const d = $(id);
  d.replaceChildren();
  for (const [k, v] of rows) { d.append(el("dt", k), el("dd", v)); }
}

function params(spec) {
  const p = {};
  for (const part of (spec || "").split(",").filter(Boolean)) {
    const [k, lit] = part.split("=");
    if (lit !== undefined) p[k] = lit;
    else if (k === "addr") p.addr = $("addr").value.trim();
    else if (k === "port") p.port = $("port").value.trim();
    else if (k === "expect") p.expect = $("expect").value;
    else if (k === "raw") p.raw = $("raw").checked;
    else if (k === "from") p.from = $("from").value;
    else if (k === "recover") p.recover = $("recover").checked;
  }
  return p;
}

async function refreshUnit() {
  if (!S.serial) return;
  const b = await read("j6_backups", { serial: S.serial });
  const rows = (lastData(b.events, ["result"]).backups) || [];
  const tb = $("backups").querySelector("tbody");
  tb.replaceChildren();
  for (const r of rows) {
    const tr = el("tr");
    tr.append(el("td", r.name), el("td", r.state), el("td", r.flash_sha256), el("td", r.imported ? "imported" : ""));
    tb.appendChild(tr);
  }
  const m = lastData((await read("j6_moves", { serial: S.serial })).events, ["result"]);
  const mv = [["State", m.state ? `${m.state} (${m.state_name})` : "no backup yet"],
              ["Allowed", (m.moves || []).join(", ")], ["Newest backup", m.newest || "-"]];
  dl("moves", mv); dl("moves2", mv);
  const sel = $("from");
  sel.replaceChildren(el("option", "newest vendor-state backup (tool-made)"));
  sel.firstChild.value = "";
  for (const v of m.vendor_backups || []) {
    const o = el("option", `${v.name}${v.imported ? " (imported)" : ""}  ${v.flash_sha256}`); o.value = v.name; sel.appendChild(o);
  }
  $("recoverl").classList.toggle("hidden", !m.failed_write);
}

async function refresh() {
  const v = lastData((await read("version")).events, ["result"]);
  $("version").textContent = v.version ? `a88 ${v.version} (${v.commit || ""})` : "a88 (from source)";
  const u = lastData((await read("units_list")).events, ["result"]);
  S.serial = (u.on_usb && u.on_usb[0]) || (u.with_backups && u.with_backups[0]) || S.serial;
  const ports = lastData((await read("usb_ports")).events, ["result", "error"]);
  dl("kb", [["Serial", S.serial || "none found"], ["On USB", (u.on_usb || []).join(", ") || "no"],
            ["Mode", ports.mode || ports.msg || "-"]]);
  await refreshUnit();
  const h = lastData((await read("hotspot_status")).events, ["result", "error"]);
  const e = lastData((await read("esp_ports")).events, ["result", "error"]);
  const probeRows = [["Hotspot", h.state ? `${h.state}, SSID ${h.ssid ?? "?"}${h.ready ? ", ready for the probe" : ", not set for the probe"}` : (h.msg || "-")],
                     ["Clients", (h.clients || []).map((c) => `${c[0]} ${c[1] || ""}`).join("; ") || "-"],
                     ["ESP32 on USB", (e.ports || []).map((p) => `${p.device} ${p.bridge}`).join(", ") || "none"]];
  dl("probe", probeRows); dl("hotspot", probeRows.slice(0, 2)); dl("esp", probeRows.slice(2));
  await refreshRuns(true);
}

async function refreshRuns(autoAttach) {
  const r = lastData((await read("runs")).events, ["result"]);
  const tb = $("runlist").querySelector("tbody");
  tb.replaceChildren();
  for (const run of (r.runs || []).slice().reverse()) {
    const tr = el("tr");
    const b = el("button", "Follow"); b.onclick = () => attach(run.run_id);
    tr.append(el("td", run.run_id), el("td", run.args.join(" ")),
              el("td", run.state === "finished" ? `exit ${run.code}` : run.state.toUpperCase()), el("td"));
    if (run.state === "running") tr.lastChild.appendChild(b);
    tb.appendChild(tr);
  }
  const running = r.running || [];
  $("running").classList.toggle("hidden", !running.length);
  $("running").textContent = running.length ? `A detached run is in progress: ${running.join(", ")}. Its events follow below.` : "";
  if (autoAttach) for (const id of running) attach(id);
}

async function attach(runId) {
  const r = await api().attach(runId);
  if (r.error) { log({ kind: "error", msg: r.error }); return; }
  setBusy(1, runId);
  log({ kind: "step", msg: `following run ${runId}` });
  try { await follow(r.job, runId, false); } finally { setBusy(-1); refreshRuns(false); }
}

async function onDevice(btn) {
  const action = btn.dataset.device;
  const p = params(btn.dataset.params);
  if (btn.dataset.file) {
    const f = await api().pick_file(btn.dataset.file);
    if (f.error || f.cancelled) { if (f.error) log({ kind: "error", msg: f.error }); return; }
    p[btn.dataset.file] = f.token;
    log({ kind: "info", msg: `image: ${f.name}` });
  }
  const res = await device(action, p, btn.textContent);
  if (!res) return;
  const rr = lastData(res.events, ["run_result"]);
  if (action === "j6_plan" && rr.plan) {
    S.plan = rr.plan; $("planid").textContent = rr.plan; $("planbox").classList.remove("hidden");
  }
  if (action === "j6_write") { S.plan = null; $("planbox").classList.add("hidden"); }
  if (action.startsWith("j6_") || action.startsWith("loader_") || action.startsWith("usb_")) refreshUnit();
}

async function onRead(btn) {
  const res = await read(btn.dataset.read, params(btn.dataset.params), false);
  const r = lastData(res.events, ["result"]);
  if (btn.dataset.read === "probe_find" && r.found && r.found.length) $("addr").value = r.found[0];
  if (btn.dataset.read === "runs") refreshRuns(false);
}

async function init() {
  S.desc = await api().describe();
  if (S.desc.smoke) { window.a88ready = true; return; }     // the build's window test: no engine command
  if (S.desc.test_mode || Object.values(S.desc.models).some(Boolean)) $("badge").classList.remove("hidden");
  document.querySelectorAll("#tabs button").forEach((b) => b.addEventListener("click", () => {
    document.querySelectorAll("#tabs button, .tab").forEach((x) => x.classList.remove("active"));
    b.classList.add("active"); $(b.dataset.tab).classList.add("active");
  }));
  document.querySelectorAll("[data-device]").forEach((b) => b.addEventListener("click", () => onDevice(b)));
  document.querySelectorAll("[data-read]").forEach((b) => b.addEventListener("click", () => onRead(b)));
  $("refresh").addEventListener("click", refresh);
  $("clearlog").addEventListener("click", () => $("log").replaceChildren());
  $("writeplan").addEventListener("click", async () => {
    if (!S.plan) return;
    const res = await device("j6_write", { plan: S.plan, addr: $("addr").value.trim() }, `Write plan ${S.plan}`);
    if (res) { S.plan = null; $("planbox").classList.add("hidden"); refreshUnit(); }
  });
  $("wiring").textContent = (await read("probe_wiring")).events.filter((e) => e.kind === "info")
    .map((e) => e.msg).join("\n");
  await refresh();
  window.a88ready = true;
}

window.addEventListener("pywebviewready", init);
