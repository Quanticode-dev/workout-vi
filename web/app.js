"use strict";

const LEVELS = [
  ["Wie im Spiel", "folgt Jasons / Lucias Level"],
  ["Beginner", "3 × 8, leicht"],
  ["Fortgeschritten", "3 × 10, mittel"],
  ["Erfahren", "4 × 8, schwer"],
  ["Profi", "5 × 6, sehr schwer"],
];
const REST_SECONDS = 90;

let state = null;
let catalog = [];
let history = null;
let diagnostics = null;
let tab = "train";
let draft = null; // {uid, amount, weight}: what the steppers show
let restUntil = 0;
let busy = false;

const $ = (id) => document.getElementById(id);
const esc = (v) => String(v).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const num = (v) => Number(v).toLocaleString("de-DE", { maximumFractionDigits: 1 });
const clock = (s) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, "0")}`;
const exercise = (id) => catalog.find((e) => e.id === id);
const exerciseName = (id) => {
  const e = exercise(id);
  if (!e) return id;
  return state.profile.equipment === "home" ? e.home : e.name;
};

async function api(path, body) {
  const res = await fetch(`/api/${path}`, body && {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body),
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(data.error || `Fehler ${res.status}`);
  return data;
}

let toastTimer;
function toast(message) {
  $("toast").textContent = message;
  $("toast").hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { $("toast").hidden = true; }, 4000);
}

async function send(command, body = {}) {
  if (busy) return false;
  busy = true;
  try {
    await api(command, body);
    await refresh(true);
    return true;
  } catch (e) {
    toast(e.message);
    return false;
  } finally {
    busy = false;
  }
}

async function refresh(force) {
  const next = await api("state");
  const changed = !state || state.rev !== next.rev;
  state = next;
  // Don't pull the keyboard away while someone is typing.
  const typing = document.activeElement && document.activeElement.matches("input, select");
  if (force || (changed && !typing)) render();
  renderStatus();
}

async function poll() {
  try {
    if (!catalog.length) catalog = await api("catalog");
    await refresh(false);
  } catch {
    $("status").textContent = "Keine Verbindung zum PC";
    $("status").className = "";
  }
  setTimeout(poll, 1000);
}

function renderStatus() {
  const { live } = state;
  const who = live.character || "Das Spiel";
  let text = "Ohne Spielerkennung";
  if (live.mode !== "manual") {
    text = live.exercise ? `${who}: ${exercise(live.exercise).name}`
      : live.inGym ? `${who} ist im Gym`
      : live.character ? `${who} ist unterwegs` : "Mit dem Spiel verbunden";
  }
  if ($("status").textContent !== text) $("status").textContent = text;
  $("status").className = live.mode === "manual" ? "" : "live";
}

/* ---------- Views ---------- */

const options = (selected) => catalog
  .map((e) => `<option value="${esc(e.id)}"${e.id === selected ? " selected" : ""}>${esc(e.name)}</option>`)
  .join("");

function levelPicker() {
  const { level } = state.profile;
  const { live } = state;
  const game = live.strength
    ? `gerade Kraft ${live.strength}, Ausdauer ${live.cardio || "?"}`
    : "ohne Spiel wie Beginner";
  return `<fieldset class="levels"><legend>Dein Level</legend>${LEVELS.map(([name, hint], i) => `
    <button type="button" data-do="level" data-level="${i}" aria-pressed="${level === i}">
      <span>${name}</span><small>${i === 0 ? esc(game) : hint}</small></button>`).join("")}</fieldset>`;
}

function unknownNotice() {
  const { unknown, character } = state.live;
  if (!unknown) return "";
  return `<section class="notice"><p>${esc(character || "Deine Figur")} macht eine Übung, die ich noch nicht kenne. Welche ist es? Ich merke sie mir.</p>
    <select id="learn" aria-label="Übung">${options()}</select>
    <div class="row"><button type="button" data-do="learn" data-hash="${esc(unknown)}">Übung merken</button></div></section>`;
}

function viewStart() {
  const { live } = state;
  const who = live.character || "Deine Figur";
  const recent = live.recent.map(exerciseName);
  const title = live.exercise ? `${esc(who)} trainiert. Du auch?` : "Bereit fürs Training?";
  const intro = recent.length
    ? `Aus dem Spiel übernommen: <strong>${recent.map(esc).join(", ")}</strong>`
    : live.mode === "manual"
      ? "Starte ein Workout und füge deine Übungen selbst hinzu."
      : "Geh im Spiel ins Gym. Jede Übung landet automatisch hier.";
  return `${unknownNotice()}<h2>${title}</h2><p class="soft">${intro}</p>
    <p><button type="button" class="main" data-do="start">${recent.length ? "Mitmachen" : "Workout starten"}</button></p>
    ${levelPicker()}`;
}

const setLabel = (plan, amount, weight) =>
  plan.unit === "time" ? clock(amount)
    : plan.unit === "weight" ? `${amount} × ${num(weight)} kg` : `${amount} Wdh.`;

function stepper(key, label, value, step) {
  return `<div class="stepper"><label for="in-${key}">${label}</label><div>
    <button type="button" data-do="step" data-key="${key}" data-step="${-step}" aria-label="${label} verringern">−</button>
    <input id="in-${key}" data-key="${key}" type="number" inputmode="decimal" min="0" step="any" value="${value}">
    <button type="button" data-do="step" data-key="${key}" data-step="${step}" aria-label="${label} erhöhen">+</button>
  </div></div>`;
}

function viewWorkout() {
  const { active } = state;
  const entry = active.exercises.find((e) => e.uid === active.current);
  let current = `<h2>Los geht’s</h2><p class="soft">${state.live.mode === "manual"
    ? "Füge deine erste Übung hinzu."
    : "Starte im Spiel eine Übung oder füge selbst eine hinzu."}</p>`;

  if (entry) {
    const { plan, sets, uid } = entry;
    if (!draft || draft.uid !== uid) {
      const last = sets[sets.length - 1];
      draft = { uid, amount: last ? last.amount : plan.amount, weight: last ? last.weight : plan.weight };
    }
    const chips = [
      ...sets.map((s) => `<li class="done">${setLabel(plan, s.amount, s.weight)}</li>`),
      ...Array.from({ length: Math.max(0, plan.sets - sets.length) },
        () => `<li>${setLabel(plan, plan.amount, plan.weight)}</li>`),
    ];
    const finished = sets.length >= plan.sets;
    current = `<h2>${esc(plan.name)}</h2>
      <p class="soft">${finished ? "Alle Sätze geschafft." : `Satz ${sets.length + 1} von ${plan.sets}`} · Level ${esc(LEVELS[plan.level][0])}</p>
      <ul class="sets" aria-label="Sätze">${chips.join("")}</ul>
      <div class="steppers">
        ${plan.unit === "weight" ? stepper("weight", plan.perHand ? "Gewicht pro Hand (kg)" : "Gewicht (kg)", draft.weight, plan.step) : ""}
        ${plan.unit === "time" ? stepper("amount", "Dauer (Sekunden)", draft.amount, 30) : stepper("amount", "Wiederholungen", draft.amount, 1)}
      </div>
      <button type="button" class="main" data-do="set">${finished ? "Extra-Satz geschafft" : "Satz geschafft"}</button>
      <div class="row">
        ${sets.length ? '<button type="button" class="plain" data-do="undo">Letzten Satz löschen</button>'
          : '<button type="button" class="plain" data-do="remove">Übung entfernen</button>'}
      </div>`;
  }

  const list = active.exercises.map((e) => `<li><button type="button" data-do="select" data-uid="${e.uid}">
    <span class="${e.uid === active.current ? "now" : ""}">${esc(e.plan.name)}</span>
    <span class="count">${e.sets.length} / ${e.plan.sets}</span></button></li>`).join("");

  return `${unknownNotice()}${current}
    ${list ? `<h3>Dein Workout</h3><ul class="list">${list}</ul>` : ""}
    <h3>Übung hinzufügen</h3>
    <select id="add" aria-label="Übung">${options()}</select>
    <div class="row"><button type="button" data-do="add">Hinzufügen</button></div>
    <div class="row"><button type="button" data-do="finish">Workout beenden</button>
    <button type="button" class="plain" data-do="discard">Verwerfen</button></div>`;
}

const volume = (w) => w.exercises.reduce((sum, e) => sum + e.sets.reduce(
  (s, x) => s + x.amount * x.weight * (e.plan.unit === "weight" && e.plan.perHand ? 2 : 1), 0), 0);
const setCount = (w) => w.exercises.reduce((n, e) => n + e.sets.length, 0);

function viewHistory() {
  if (!history) return '<p class="soft">Lade …</p>';
  if (!history.length) return '<h2>Noch nichts hier</h2><p class="soft">Dein erstes beendetes Workout erscheint in dieser Liste.</p>';
  const week = history.filter((w) => state.now - w.startedAt < 7 * 864e5);
  const items = [...history].reverse().map((w) => {
    const date = new Date(w.startedAt).toLocaleDateString("de-DE", { weekday: "short", day: "numeric", month: "short" });
    const minutes = Math.max(1, Math.round((w.endedAt - w.startedAt) / 60000));
    const kg = volume(w);
    return `<details><summary><span>${esc(date)}</span><span class="count">${setCount(w)} ${setCount(w) === 1 ? "Satz" : "Sätze"} · ${minutes} min</span></summary>
      <ul>${w.exercises.map((e) => `<li>${esc(e.plan.name)}: ${e.sets.map((s) => setLabel(e.plan, s.amount, s.weight)).join(", ")}</li>`).join("")}</ul>
      ${kg ? `<p class="soft">${num(kg)} kg insgesamt bewegt</p>` : ""}
      <button type="button" class="plain" data-do="delete" data-id="${w.id}">Löschen</button></details>`;
  }).join("");
  return `<h2>Verlauf</h2><dl class="totals">
    <div><dd>${week.length}</dd><dt>Workouts in 7 Tagen</dt></div>
    <div><dd>${num(week.reduce((s, w) => s + volume(w), 0))} kg</dd><dt>bewegt in 7 Tagen</dt></div></dl>${items}`;
}

function viewProfile() {
  const p = state.profile;
  const pressed = (v) => `aria-pressed="${p.equipment === v}"`;
  return `<h2>Profil</h2><p class="soft">Gilt für neue Übungen. Gewichte sind Startvorschläge, danach merkt sich die App, was du wirklich hebst.</p>
    <div class="field"><label for="bodyweight">Körpergewicht (kg)</label>
      <input id="bodyweight" type="number" inputmode="decimal" min="30" max="300" step="any" value="${p.bodyweight}"></div>
    <div class="field"><label>Wo trainierst du?</label><div class="row">
      <button type="button" data-do="equipment" data-value="home" ${pressed("home")}>Zu Hause, ohne Geräte</button>
      <button type="button" data-do="equipment" data-value="gym" ${pressed("gym")}>Mit Gewichten</button></div></div>
    ${levelPicker()}
    <details id="diag"><summary>Diagnose</summary>
      <p class="soft">Rohdaten, die das Spiel im Gym meldet. Hilfreich, wenn Übungen falsch erkannt werden.</p>
      <pre>${diagnostics ? esc(JSON.stringify(diagnostics, null, 1)) : "Lade …"}</pre>
      <button type="button" data-do="forget">Gemerkte Übungen vergessen</button></details>`;
}

function render() {
  if (!state) return;
  const diagOpen = $("diag") && $("diag").open;
  $("view").innerHTML = tab === "history" ? viewHistory()
    : tab === "profile" ? viewProfile()
    : state.active ? viewWorkout() : viewStart();
  if (diagOpen && $("diag")) $("diag").open = true;
  for (const b of document.querySelectorAll("nav button")) {
    if (b.dataset.tab === tab) b.setAttribute("aria-current", "page");
    else b.removeAttribute("aria-current");
  }
  renderRest();
}

/* ---------- Rest timer ---------- */

function renderRest() {
  const left = Math.ceil((restUntil - Date.now()) / 1000);
  if (restUntil && left <= 0) {
    restUntil = 0;
    if (navigator.vibrate) navigator.vibrate([200, 100, 200]);
  }
  const on = restUntil > 0;
  $("rest").hidden = !on;
  document.body.classList.toggle("resting", on);
  if (on) $("rest-time").textContent = clock(left);
}
setInterval(renderRest, 250);

/* ---------- Actions ---------- */

const loadHistory = async () => { history = await api("history"); render(); };
const loadDiagnostics = async () => { diagnostics = await api("diagnostics"); render(); };
const profile = (change) => send("profile", { ...state.profile, ...change });

const actions = {
  async tab(el) {
    tab = el.dataset.tab;
    render();
    scrollTo(0, 0);
    if (tab === "history") await loadHistory();
    if (tab === "profile") await loadDiagnostics();
  },
  level: (el) => profile({ level: Number(el.dataset.level) }),
  equipment: (el) => profile({ equipment: el.dataset.value }),
  start: () => send("workout/start"),
  learn: (el) => send("learn", { hash: el.dataset.hash, exercise: $("learn").value }),
  add: () => send("exercise/add", { exercise: $("add").value }),
  select: async (el) => { if (await send("exercise/select", { uid: Number(el.dataset.uid) })) scrollTo(0, 0); },
  remove: () => send("exercise/remove", { uid: state.active.current }),
  undo: () => send("set/undo", { uid: state.active.current }),
  step(el) {
    const { key } = el.dataset;
    draft[key] = Math.max(0, Math.round((draft[key] + Number(el.dataset.step)) * 100) / 100);
    $(`in-${key}`).value = draft[key];
  },
  async set() {
    if (await send("set/add", { uid: draft.uid, amount: Math.round(draft.amount), weight: draft.weight })) {
      restUntil = Date.now() + REST_SECONDS * 1000;
      renderRest();
    }
  },
  async finish() {
    if (await send("workout/finish")) {
      restUntil = 0;
      tab = "history";
      await loadHistory();
      toast("Stark! Workout gespeichert.");
    }
  },
  async discard() {
    if (confirm("Dieses Workout verwerfen? Die Sätze gehen verloren.") && await send("workout/discard")) {
      restUntil = 0;
      renderRest();
    }
  },
  async delete(el) {
    if (confirm("Dieses Workout löschen?") && await send("history/delete", { id: Number(el.dataset.id) })) await loadHistory();
  },
  async forget() { if (await send("learn/reset")) await loadDiagnostics(); },
  "rest-more"() { restUntil += 30000; renderRest(); },
  "rest-skip"() { restUntil = 0; renderRest(); },
};

document.addEventListener("click", async (event) => {
  const el = event.target.closest("[data-do]");
  if (!el) return;
  try {
    await actions[el.dataset.do](el);
  } catch (e) {
    toast(e.message);
  }
});
document.addEventListener("input", (event) => {
  const { key } = event.target.dataset;
  if (key && draft) draft[key] = event.target.valueAsNumber || 0;
});
document.addEventListener("change", (event) => {
  if (event.target.id === "bodyweight") profile({ bodyweight: event.target.valueAsNumber || 0 });
});

poll();
