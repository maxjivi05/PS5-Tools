"use strict";

const Ingame = (() => {
  const POLL_MS = 2000;
  const READINGS = {
    fps: "ingame.r_fps", graph: "ingame.r_graph", low1: "ingame.r_low1", cpu: "ingame.r_cpu", cpu_temp: "ingame.r_cpu_temp",
    soc_temp: "ingame.r_soc_temp", gpu_clock: "ingame.r_gpu_clock", power: "ingame.r_power", fan: "ingame.r_fan", memory: "ingame.r_memory"
  };
  const STATES = {
    loading: "ingame.state_loading", waiting: "ingame.state_waiting", ready: "ingame.state_ready", quiet: "ingame.state_quiet",
    disabled: "ingame.state_disabled", refused: "ingame.state_refused"
  };
  const CLOSED = { fg: "ingame.closed_fg", all: "ingame.closed_all" };
  const MODELS = { "3.1-fast": "LSFG 3.1 Fast", "3.1": "LSFG 3.1", "4": "LSFG 4" };
  const KINDS = { ready: "ok", refused: "warn" };

  const load = () => API.get("/api/ingame");
  const save = body => API.post("/api/ingame", body);

  function range(lo, hi, step, label) {
    const out = [];
    for (let v = lo; v <= hi; v += step) out.push({ value: v, label: label(v) });
    return out;
  }

  function status(state, title) {
    const s = state.session;
    if (!s || s.title !== title) return null;
    if (s.why === "ingame.why_late") return { text: t("ingame.next_start"), kind: "warn" };
    const why = s.why ? t(s.why, { detail: s.detail }) : "";
    return { text: t(STATES[s.state], { width: s.width, height: s.height, why }), kind: KINDS[s.state] || "info" };
  }

  function blocked(state) {
    const text = state.blocked ? t(state.blocked, { detail: state.firmware }) : "";
    return text.charAt(0).toUpperCase() + text.slice(1);
  }

  function frames(state, title) {
    const s = state.session, f = s && s.title === title ? s.fg : null;
    if (!f || f.state === "off") return "";
    if (f.why) return t("ingame.fg_off", { why: t(f.why, { model: MODELS[f.model], width: s.width, height: s.height }) });
    return f.state === "on" ? t("ingame.fg_on", { fps: f.fps, shown: f.shown || f.fps }) : t("ingame.fg_waiting");
  }

  function form(initial, title) {
    const el = UI.el;
    let state = initial;
    const mine = () => (title && state.games[title]) || {};
    const shown = () => mine().settings || state.defaults;
    const percent = v => v + " %";
    const change = body => save(body).then(r => {
      state = r;
      fill();
    }).catch(e => {
      UI.toast(UI.errorText(e), "error");
      fill();
    });
    const set = part => change(title ? { title, settings: part } : { defaults: part });
    const pick = (name, key, options, read) => {
      const node = UI.select(options, "", { "aria-label": t(key) });
      node.addEventListener("change", () => set({ [name]: read(node.value) }));
      return { name, node, field: UI.field(t(key), node) };
    };
    const line = (key, node) => el("label", { class: "row" }, [el("div", { class: "row-main" }, el("div", { class: "row-title", text: t(key) })), node]);
    const on = UI.toggle(false);
    const defaults = UI.toggle(false);
    const closeFix = UI.toggle(false);
    const hud = UI.toggle(false);
    const fg = UI.toggle(false);
    const note = el("p", { class: "muted" });
    const closed = el("p", { class: "muted" });
    const fgNote = el("p", { class: "muted" });
    const readings = Object.keys(READINGS).map(id => ({ id, node: UI.toggle(false) }));
    const picks = [
      pick("position", "ingame.position", [{ value: "top", label: t("ingame.top") }, { value: "bottom", label: t("ingame.bottom") }], String),
      pick("opacity", "ingame.opacity", range(20, 100, 10, percent), Number),
      pick("size", "ingame.size", range(80, 150, 10, percent), Number),
      pick("shortcut", "ingame.shortcut", [{ value: "l3_r3", label: "L3 + R3" }, { value: "l1_r1_l3", label: "L1 + R1 + L3" }, { value: "l1_r1_touch", label: "L1 + R1 + Touchpad" }], String),
      pick("hold_ms", "ingame.hold", range(500, 2000, 250, v => v / 1000 + " s"), Number)
    ];
    const fgPicks = [
      pick("fg_model", "ingame.fg_model", Object.keys(MODELS).map(id => ({ value: id, label: MODELS[id] })), String),
      pick("fg_target", "ingame.fg_target", ["2x", "60", "90", "120"].map(v => ({ value: v, label: v === "2x" ? v : v + " fps" })), String)
    ];
    on.addEventListener("change", () => change({ title, on: on.checked }));
    defaults.addEventListener("change", () => change({ title, settings: defaults.checked ? null : {} }));
    closeFix.addEventListener("change", () => change({ title, close_fix: closeFix.checked }));
    hud.addEventListener("change", () => set({ hud: hud.checked }));
    fg.addEventListener("change", () => set({ fg: fg.checked }));
    readings.forEach(r => r.node.addEventListener("change", () => set({ readings: readings.filter(x => x.node.checked).map(x => x.id) })));

    function fill() {
      const s = shown();
      const st = title ? status(state, title) : null;
      on.checked = !!mine().on;
      on.disabled = !!state.blocked && !on.checked;
      defaults.checked = !mine().settings;
      closeFix.checked = mine().close_fix !== false;
      hud.checked = s.hud;
      fg.checked = s.fg;
      readings.forEach(r => { r.node.checked = s.readings.includes(r.id); });
      picks.concat(fgPicks).forEach(p => { p.node.value = String(s[p.name]); });
      note.textContent = st ? st.text : blocked(state);
      note.hidden = !note.textContent;
      closed.textContent = CLOSED[mine().closed] ? t(CLOSED[mine().closed]) : "";
      closed.hidden = !closed.textContent;
      fgNote.textContent = title ? frames(state, title) : "";
      fgNote.hidden = !fgNote.textContent;
    }

    fill();
    const body = el("div", { class: "stack" }, [
      note,
      closed,
      title ? line("ingame.enable", on) : null,
      title ? line("ingame.use_defaults", defaults) : null,
      state.close_fixes.includes(title) ? line("ingame.close_fix", closeFix) : null,
      line("ingame.fg", fg),
      fgNote,
      fgPicks.map(p => p.field),
      line("ingame.hud", hud),
      picks.map(p => p.field),
      el("h3", { text: t("ingame.readings") }),
      readings.map(r => line(READINGS[r.id], r.node))
    ]);
    const timer = setInterval(async () => {
      if (body.querySelector("select[data-open]")) return;
      const next = await load().catch(() => null);
      if (!next || body.querySelector("select[data-open]")) return;
      state = next;
      fill();
    }, POLL_MS);
    return { body, stop: () => clearInterval(timer) };
  }

  async function open(title, name) {
    const f = form(await load(), title);
    return UI.dialog({ title: name || t("ingame.defaults"), body: f.body, onClose: f.stop });
  }

  function card(state) {
    const all = UI.toggle(state.enabled, { "aria-label": t("ingame.global") });
    all.disabled = !!state.blocked && !all.checked;
    all.addEventListener("change", () => save({ enabled: all.checked }).then(() => UI.toast(t("common.saved"), "ok")).catch(e => {
      all.checked = !all.checked;
      UI.toast(UI.errorText(e), "error");
    }));
    return UI.card(null, UI.row(t("ingame.global"), blocked(state) || t("ingame.warning"),
      [UI.button(t("ingame.defaults"), () => open(null, null), { icon: "settings", small: true }), all], { key: "ingame" }), { key: "ingame" });
  }

  function badge(state, title) {
    const s = state.enabled ? status(state, title) : null;
    return s ? UI.badge(s.text, s.kind) : null;
  }

  return { load, open, card, badge };
})();
