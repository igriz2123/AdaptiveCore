"use strict";

const $ = id => document.getElementById(id);
const names = { bplus: "B+Tree", pgm: "Educational PGM", official: "Official Dynamic PGM",
  BPlusTree: "B+Tree", PGM: "Educational PGM", OfficialDynamicPGM: "Official Dynamic PGM" };
const presetNames = { operations: "Normal key-value operations", forward: "B+Tree → educational PGM",
  reverse: "Educational PGM → B+Tree", cancel: "Cancellation and source preservation",
  official: "Official Dynamic PGM migration", cost: "Cost-aware decisions", drift: "Workload drift",
  concurrent: "Four concurrent clients" };
const form = $("controls");
const view = { config: null, study: null, timer: null, running: false };
const stages = ["Snapshot", "Mutation capture", "Construction", "Replay and catch-up", "Logical parity",
  "Target ready", "Cutover", "Reader drain", "Reclamation", "Cancellation and cleanup"];
const tiles = ["Operations", "Ops/s", "Point / range", "Put / erase", "Attempts / completed", "Cancelled",
  "Pending / detached", "Sequence lag", "CPU ms", "Working set", "Private commit", "p50 / p95 / p99 (ms)",
  "Initial / final entries", "Foreground clients", "Controller", "Maximum pending",
  "Physical records retained", "Physical replay calls", "Replay progress (logical)", "Calls avoided",
  "Scheduler", "Target / recent p95 (µs)", "Last admission outcome", "Temporary estimate / budget",
  "Observed incremental peak estimate", "Observed simultaneous peak estimate"];

function element(tag, text) {
  const node = document.createElement(tag);
  node.textContent = text ?? "";
  return node;
}
function option(value, text) {
  const node = element("option", text);
  node.value = value;
  return node;
}
function show(id, value) { $(id).textContent = value ?? "Unavailable"; }
function number(val, digits = 1) {
  return val == null || val === "" ? "Unavailable" :
    Number(val).toLocaleString(undefined, { maximumFractionDigits: digits });
}
function mib(val) { return val == null || val === "" ? "Unavailable" : number(Number(val) / 1048576, 2) + " MiB"; }
function ms(val) { return val == null || val === "" ? "Unavailable" : number(Number(val) / 1e6, 3); }
async function api(url, payload) {
  const options = payload === undefined ? {} : {method: "POST", headers: {"Content-Type": "application/json",
    "X-AdaptiveCore-Token": view.config.token}, body: JSON.stringify(payload)};
  const response = await fetch(url, options);
  const data = await response.json();
  if (!response.ok) throw new Error(data.error);
  return data;
}
function configure() {
  for (const [key, value] of Object.entries(view.config.presets[$("preset").value])) form.elements[key].value = value;
  controls();
}
function controls() {
  const automatic = form.elements.controller.value !== "manual";
  form.elements.target.disabled = view.running || automatic;
  form.elements.mode.disabled = view.running || automatic;
  form.elements.clients.disabled = view.running || automatic;
  if (automatic) {
    form.elements.clients.value = "1";
    form.elements.mode.value = "manual";
  }
  show("scope", automatic ? "Scheduled trace switches from the chosen mix to point reads. Metrics are available after completion." :
    "Live closed-loop foreground clients. Controller-free scripted triggers are demonstration actions.");
  $("start").disabled = view.running;
  $("stop").disabled = !view.running;
}
function chart(points) {
  const canvas = $("chart"), ctx = canvas.getContext("2d"), width = canvas.width, height = canvas.height;
  ctx.clearRect(0, 0, width, height);
  ctx.font = "14px Segoe UI";
  ctx.fillStyle = "#455d66";
  ctx.strokeStyle = "#becfd2";
  if (points.length < 2) {
    ctx.fillText("Waiting for measured throughput samples", 15, 32);
    return;
  }
  const max = Math.max(1, ...points);
  ctx.fillText(number(max, 0) + " ops/s", 12, 24);
  ctx.beginPath(); ctx.moveTo(12, height - 15); ctx.lineTo(width - 12, height - 15); ctx.stroke();
  ctx.strokeStyle = "#08685e"; ctx.lineWidth = 3; ctx.beginPath();
  points.forEach((value, i) => {
    const x = 12 + i * (width - 24) / (points.length - 1), y = height - 15 - value / max * (height - 53);
    if (i) ctx.lineTo(x, y); else ctx.moveTo(x, y);
  });
  ctx.stroke();
}
function render(state) {
  view.running = state.running;
  controls();
  const events = state.events;
  const latest = type => events.findLast(e => e.type === type);
  const last = latest("exit"), live = events.findLast(e => ["stage", "state", "terminal"].includes(e.type));
  const metrics = latest("metrics"), run = latest("run")?.data, result = latest("result");
  const workload = latest("workload")?.data;
  const controller = {manual:"Manual", legacy:"Legacy", cost:"Cost-aware binary", "cost-three":"Cost-aware three-backend",
    drift:"Drift-aware cost", admission:"Feasibility-aware admission"}[state.config?.controller];
  const migration = latest("migration")?.data;
  const admission = latest("admission")?.data;
  const eventMemory = latest("event-memory")?.data;
  const scheduler = latest("scheduler") ?? latest("scheduler-post")?.data;
  const logical = live?.replayed ?? migration?.ReplayedMutations;
  const physical = live?.physical_replay ?? migration?.PhysicalReplayOperations;
  const response = events.find(e => e.type === "latency" && e.data.Definition === "ResponseLatency")?.data;
  const phase = live?.stage ?? migration?.State ?? (state.running ? "Running" : "Idle");
  const manual = state.config?.controller === "manual";
  show("active", names[live?.active ?? (migration?.State === "Completed" ? migration.MigrationTargetFamily :
    migration?.SourceFamily ?? run?.ActualInitialFamily ?? state.config?.initial)]);
  show("candidate", names[live?.candidate] ?? "—");
  show("stage", phase);
  show("runStatus", state.running ? "Running" : last ? (last.timeout ? "Timed out" : last.stopped ? "Stopped" :
    last.code === 0 ? "Complete" : "Failed") : latest("error") ? "Failed" : "Ready");
  const actionAllowed = state.running && manual && Boolean(live);
  document.querySelectorAll("[data-action]").forEach(node => {
    const action = node.dataset.action;
    node.disabled = !actionAllowed || (action === "cancel" && (!live?.candidate || live.published)) ||
      (action === "migrate" && (live.candidate || live.retired));
  });
  const marks = new Set();
  function mark(...positions) { positions.forEach(i => marks.add(i)); }
  for (const event of events) {
    if (event.type === "stage" || event.type === "state" || event.type === "terminal") {
      if (event.stage === "Snapshotting") mark(0, 1);
      if (event.stage === "Building") mark(2);
      if (event.stage === "CatchingUp") mark(3);
      if (["CatchingUp", "ReadyToCutover"].includes(event.stage) && event.lag === 0 &&
          event.candidate_sequence === event.source_sequence) mark(4);
      if (event.stage === "ReadyToCutover") mark(5);
      if (event.published) mark(6);
      if (event.stage === "DrainingOldReaders") mark(7);
      if (event.reclaimed) mark(8);
      if (event.stage === "Cancelled" && event.log_entries === 0 && !event.retired) mark(9);
    }
    if (event.type === "migration") {
      const m = event.data;
      if (+m.SnapshotNs > 0) mark(0);
      if (+m.CapturedMutations > 0) mark(1);
      if (+m.BuildNs > 0) mark(2);
      if (m.CatchupWallNs !== "") mark(3);
      if (m.State === "Completed") mark(4,5,6,7,8);
      if (m.State === "Cancelled") mark(9);
    }
  }
  for (const [i, node] of [...$("lifecycle").children].entries()) {
    node.dataset.seen = marks.has(i);
    node.textContent = (marks.has(i) ? "✓ " : "○ ") + stages[i];
  }
  show("migrationNote", live?.stage === "Cancelled" ?
    "Candidate cancelled. Source is authoritative. The terminal record reports the remaining log." :
    "Parity is sequence equality. Ready also requires target preparation. The cutover gate publishes the new index.");
  show("metricSource", run ? "Post-run measurements" : result ? "Live and post-run measurements" : "Live samples");
  const points = workload ? number(workload.PointReads, 0) + " / " + number(workload.RangeQueries, 0) :
    metrics ? number(metrics.point, 0) + " / " + number(metrics.range, 0) : null;
  const mutations = run ? number(+run.NewKeyInserts + +run.Overwrites, 0) + " / " + number(run.SuccessfulDeletes, 0) :
    metrics ? number(metrics.put, 0) + " / " + number(metrics.erase, 0) : null;
  const transfers = events.filter(e => e.type === "migration");
  const latency = result ? [result.p50_ns, result.p95_ns, result.p99_ns] :
    response ? [response.P50Ns, response.P95Ns, response.P99Ns] : [];
  const values = [number(result?.operations ?? run?.Operations ?? metrics?.operations, 0),
    number(run?.AchievedOpsPerSecond ?? metrics?.rate, 0), points, mutations,
    run ? transfers.length + " / " + transfers.filter(e => e.data.State === "Completed").length :
      metrics || result ? number(result?.attempts ?? metrics.attempts, 0) + " / " + number(result?.completed ?? metrics.completed, 0) : null,
    number(run ? transfers.filter(e => e.data.State === "Cancelled").length : result?.cancelled ?? metrics?.cancelled, 0),
    live ? number(live.pending, 0) + " / " + number(live.detached, 0) : null,
    number(live?.lag ?? migration?.FinalSequenceLag, 0), number(run?.ProcessCpuTotalMs ?? metrics?.cpu_ms),
    mib(run?.WorkingSetEndBytes ?? metrics?.working_set_bytes), mib(run?.PrivateCommitEndBytes ?? metrics?.private_bytes),
    latency.length ? latency.map(ms).join(" / ") : null,
    state.config ? number(state.config.size, 0) + " / " + number(result?.dataset_size ?? run?.FinalEntries, 0) : null,
    number(state.config?.clients, 0), controller, number(live?.maximum_pending ?? migration?.MaximumPendingEntries, 0),
    number(live?.log_entries, 0), number(physical, 0), number(logical, 0),
    Number(logical) > 0 && Number(physical) <= Number(logical) ? number((1 - physical / logical) * 100) + "%" : null,
    scheduler?.reason ?? scheduler?.Reason ?? (state.config?.latency_target_us ? "Awaiting a decision" : "Off"),
    state.config?.latency_target_us ? number(state.config.latency_target_us) + " / " +
      number(scheduler?.foreground_p95_ns != null ? scheduler.foreground_p95_ns / 1000 :
        scheduler?.ForegroundP95Ns ? scheduler.ForegroundP95Ns / 1000 : null) : null,
    admission?.Outcome, admission ? mib(admission.EstimatedBytes) + " / " + mib(admission.BudgetBytes) : null,
    eventMemory ? mib(eventMemory.IncrementalPeakEstimatedBytes) : null,
    eventMemory ? mib(eventMemory.SimultaneousPeakEstimatedBytes) : null];
  [...$("metrics").children].forEach((node, i) => { node.lastElementChild.textContent = values[i] ?? "Unavailable"; });
  chart(events.filter(e => e.type === "metrics").slice(-35).map(e => e.rate));
  const messages = [];
  for (const event of events) {
    if (event.type === "stage" || event.type === "terminal") messages.push(event.stage + " · " + number(event.ms, 0) + " ms");
    if (event.type === "action") messages.push(event.name + (event.accepted ? " accepted" : " declined"));
    if (event.type === "migration") messages.push(event.data.SourceFamily + " → " + event.data.MigrationTargetFamily + " · " + event.data.State);
    if (event.type === "drift" && event.data.Confirmed === "true") messages.push("Confirmed drift at operation " + event.data.Observation + " · distance " + number(event.data.Distance, 3));
    if (event.type === "decision" && event.data.Selected === "true" && event.data.Action === "1") messages.push("Cost-selected " + (names[event.data.Candidate] ?? event.data.Candidate) + " · predicted migration " + ms(event.data.MigrationNs) + " ms");
    if (event.type === "error" || event.type === "message") messages.push(event.text);
  }
  const decision = latest("decision")?.data;
  if (decision) messages.push("Last cost score · " + (names[decision.Candidate] ?? decision.Candidate) +
    " · " + decision.ScoreReason + " · net " + ms(decision.NetNs) + " ms");
  $("log").replaceChildren(...messages.slice(-25).reverse().map(text => element("li", text)));
  show("verdict", result ? (result.valid ? "Exact foreground replies and final contents verified." : "Correctness check failed.") :
    run ? "Post-run oracle and final-state checks passed." : last?.timeout ? "The watchdog ended the C++ process." : "");
}
async function poll() {
  try { render(await api("/api/status")); }
  catch (error) { show("error", error.message); }
  view.timer = setTimeout(poll, 350);
}
async function call(url, body) {
  try { show("error", ""); await api(url, body); render(await api("/api/status")); }
  catch (error) { show("error", error.message); }
}
async function loadStudy() {
  view.study = await api("/api/history/" + $("study").value);
  show("historySource", view.study.source ? "Source " + view.study.source : "Source unavailable");
  show("caveat", view.study.caveat);
  const columns = view.study.columns;
  const names = ["cell", "scope", "profile", "axis", "arm", "first", "second", "arm_a", "arm_b",
    "side_a", "side_b", "metric", "unit", "size", "clients", "offered", "population", "pairs",
    "paired_n", "n", "mean_difference", "mean", "paired_difference_mean", "paired_proportion_difference",
    "ci95_low", "ci95_high", "ci_low", "ci_high", "difference_ci_low", "difference_ci_high"];
  view.study.visible = names.filter(x => columns.includes(x));
  $("columns").replaceChildren(element("tr", ""));
  $("columns").firstElementChild.append(...view.study.visible.map(k => element("th", k.replaceAll("_", " "))));
  filter();
}
function filter() {
  if (!view.study) return;
  const term = $("filter").value.toLowerCase();
  const matches = view.study.rows.filter(row => Object.values(row).join(" ").toLowerCase().includes(term));
  show("coverage", !view.study.available ? "Saved table unavailable in this checkout." :
    matches.length + " matching rows of " + view.study.rows.length + " loaded from the archived statistical table.");
  $("rows").replaceChildren(...matches.map(row => {
    const tr = element("tr", "");
    tr.append(...view.study.visible.map(k => element("td", row[k] && /^-?\d+\.\d+(e-?\d+)?$/i.test(row[k]) ?
      number(row[k], 4) : row[k])));
    return tr;
  }));
}
async function init() {
  view.config = await api("/api/config");
  for (const name of ["initial", "target"])
    form.elements[name].append(...["bplus", "pgm", ...(view.config.official ? ["official"] : [])].map(k => option(k, names[k])));
  for (const [key, text] of Object.entries(presetNames)) {
    const item = option(key, text);
    if (key === "official" && !view.config.official) item.disabled = true;
    $("preset").append(item);
  }
  stages.forEach(text => $("lifecycle").appendChild(element("li", text)));
  tiles.forEach(text => {
    const item = element("div", "");
    item.append(element("span", text), element("strong", "Unavailable"));
    $("metrics").append(item);
  });
  view.config.studies.forEach((s, i) => $("study").appendChild(option(i, s)));
  $("preset").addEventListener("change", configure);
  form.elements.controller.addEventListener("change", controls);
  form.addEventListener("submit", event => {
    event.preventDefault();
    const data = Object.fromEntries(["initial", "target", "size", "clients", "writes", "ranges", "mode", "controller"]
      .map(k => [k, ["size","clients","writes","ranges"].includes(k) ? Number(form.elements[k].value) : form.elements[k].value]));
    if (data.controller !== "manual") data.target = data.initial === "pgm" ? "bplus" : "pgm";
    data.compression = form.elements.compression.checked;
    data.latency_target_us = Number(form.elements.latency_target_us.value);
    call("/api/start", data);
  });
  $("stop").onclick = () => call("/api/action", {action: "stop"});
  document.querySelectorAll("[data-action]").forEach(button =>
    button.onclick = () => call("/api/action", {action: button.dataset.action}));
  $("liveTab").onclick = () => tab(false);
  $("historyTab").onclick = () => tab(true);
  $("study").onchange = () => loadStudy().catch(err => show("coverage", err.message));
  $("filter").oninput = filter;
  configure();
  poll();
}
function tab(historical) {
  $("history").hidden = !historical; $("live").hidden = historical;
  $("historyTab").setAttribute("aria-pressed", historical); $("liveTab").setAttribute("aria-pressed", !historical);
  if (historical && !view.study) loadStudy().catch(err => show("coverage", err.message));
}
init().catch(error => show("error", error.message));
