"use strict";

App.register({
  id: "payloads",
  key: "nav.payloads",
  icon: "chip",
  topics: ["payloads", "config", "github"],
  skeleton: { grid: [6, 3, 5, 2, 3] },
  async render(root, ctx, life) {
    const el = UI.el;
    const [data, autoload, procs, tile, guard, setup] = await Promise.all([API.get("/api/payloads"), API.get("/api/autoload"), API.get("/api/payloads/processes"), API.get("/api/system/tile").catch(() => null), API.get("/api/guard").catch(() => null), API.get("/api/setup").catch(() => null)]);
    if (!life.isCurrent()) return;
    const configs = new Map(await Promise.all(data.sources.filter(s => s.config && (!s.group || s.active)).map(s =>
      API.get("/api/payloads/config?id=" + encodeURIComponent(s.id)).then(r => [s.id, r], e => [s.id, { error: e }]))));
    if (!life.isCurrent()) return;
    ctx.elfldr = data.elfldr;
    PAYLOAD_SOURCES = data.sources;
    const rerender = () => App.reload();
    const updates = data.sources.filter(s => s.current && hasUpdate(s));


    const interval = UI.select([1, 3, 6, 12, 24, 48, 168].map(h => ({ value: String(h), label: t("payloads.every_h", { n: h }) })), String(ctx.config.update_interval_h || 12), { "aria-label": t("payloads.auto_interval") });
    const autoAll = UI.toggle(ctx.config.auto_update, { "aria-label": t("payloads.auto_update") });
    const syncAll = UI.toggle(ctx.config.autoload_sync, { "aria-label": t("payloads.autoload_sync") });
    const saveAuto = () => API.post("/api/config", { auto_update: autoAll.checked, autoload_sync: syncAll.checked, update_interval_h: Number(interval.value) }).then(c => {
      ctx.config = c;
      UI.toast(t("common.saved"), "ok");
    }).catch(e => UI.toast(UI.errorText(e), "error"));
    autoAll.addEventListener("change", saveAuto);
    syncAll.addEventListener("change", saveAuto);
    interval.addEventListener("change", saveAuto);

    const pending = data.restart || {};
    const restartNotice = kind => el("div", { class: "notice notice-warn split" }, [
      el("span", { class: "grow", text: t(kind === "self" ? "restart.self_notice" : "restart.console_notice") }),
      UI.button(t(kind === "self" ? "restart.self" : "restart.console"), () => Flows.restart(kind), { small: true, icon: "refresh" })
    ]);
    const statusCard = UI.card(t("payloads.title"), [
      el("div", { class: "split" }, [
        el("span", { class: "grow", text: t("payloads.elfldr", { host: ctx.config.elfldr_host, port: ctx.config.elfldr_port }) }),
        data.elfldr ? UI.badge(t("status.online"), "ok") : UI.badge(t("status.offline"), "err")
      ]),
      el("label", { class: "field field-inline mt-lg" }, [el("span", { text: t("payloads.auto_update") }), autoAll]),
      UI.field(t("payloads.auto_interval"), interval),
      el("label", { class: "field field-inline" }, [el("span", { text: t("payloads.autoload_sync") }), syncAll])
    ], { icon: "refresh" });

    const notices = [
      Flows.guardNotice(guard, rerender),
      pending.self ? restartNotice("self") : null,
      pending.console ? restartNotice("console") : null,
      data.elfldr ? null : el("div", { class: "notice notice-warn split" }, [
        el("span", { class: "grow", text: t("payloads.elfldr", { host: ctx.config.elfldr_host, port: ctx.config.elfldr_port }) }),
        UI.badge(t("status.offline"), "err")
      ])
    ].filter(Boolean);
    if (notices.length) root.appendChild(el("div", { class: "stack payload-notices", "data-key": "notices" }, notices));
    root.appendChild(UI.menu([
      { key: "payloads.update_all", args: { n: updates.length }, icon: "download", variant: "primary", when: () => updates.length > 0, action: () => updateAll(updates).then(rerender) },
      { key: "payloads.check", icon: "refresh", action: () => API.runJob("/api/payloads/check").then(rerender) },
      { key: "payloads.add", icon: "plus", action: () => addSource().then(ok => ok && rerender()) }
    ], ctx, { small: true }));
    if (setup) root.appendChild(el("div", { class: "grid setup-entry", "data-key": "list-setup" }, UI.fold(Setup.card(setup, ctx, rerender), { id: "setup" })));
    const shown = sortSources(data.sources.filter(s => !s.group || s.active));
    PAYLOAD_GROUPS.forEach(g => {
      const list = shown.filter(s => payloadGroup(s) === g.id);
      if (!list.length) return;
      root.appendChild(el("h2", { class: "section-title", "data-key": "group-" + g.id, text: t(g.key) }));
      root.appendChild(el("div", { class: "grid", "data-key": "list-" + g.id }, list.map(s => sourceCard(s, data.sources, ctx, rerender, configs.get(s.id), (data.autoload_held || []).includes(s.id)))));
    });
    const alive = (procs && procs.processes) || [];
    root.appendChild(el("h2", { class: "section-title", "data-key": "group-settings", text: t("payloads.settings") }));
    root.appendChild(el("div", { class: "grid", "data-key": "list-settings" }, [
      UI.fold(statusCard, { id: "updates" }),
      UI.fold(relapseCard(data.sources, autoload, ctx, rerender), { id: "autoload" }),
      UI.fold(runningCard(data.sources, procs), { id: "running", sub: String(alive.length) }),
      UI.fold(Accounts.githubCard(ctx), { id: "github" }),
      tile ? UI.fold(tileCard(tile, ctx, rerender), { id: "tile" }) : null
    ]));
    root.appendChild(el("div", { class: "menu mt-lg" }, UI.button(t("payloads.reset"), () => resetSources().then(rerender), { variant: "ghost", icon: "undo", small: true })));
  }
});

const PAYLOAD_GROUPS = [
  { id: "loaded", key: "payloads.loaded" },
  { id: "installed", key: "payloads.installed" },
  { id: "available", key: "payloads.not_installed" }
];

function isSelf(s) {
  return s.id === "ps5-tools" && s.running === true;
}

function payloadGroup(s) {
  return s.loaded === true || s.running === true ? "loaded" : onConsole(s) ? "installed" : "available";
}

function runningCard(sources, procs) {
  const el = UI.el;
  const list = (procs && procs.processes) || [];
  const nameOf = id => (sources.find(s => s.id === id) || { name: "" }).name;
  return UI.card(t("payloads.running_list"), list.length
    ? el("div", { class: "stack" }, list.map(p => UI.row(p.source ? nameOf(p.source) : p.name, p.name + " · " + t("payloads.pid", { pid: p.pid }), UI.badge(t("payloads.running"), "ok"), { key: String(p.pid) })))
    : UI.empty(t("payloads.none_running"), "server"), { icon: "server" });
}

function stateBadge(s) {
  if (s.role === "kernel") return s.loaded ? UI.badge(t("payloads.loaded"), "ok") : null;
  if (s.running === true) return UI.badge(t("payloads.running"), "ok");
  if (s.running === false) return UI.badge(t("payloads.stopped"), "info");
  return null;
}

async function stopPayload(s, path, body) {
  if (!(await UI.confirm(t("payloads.stop_title", { name: s.name }), t("payloads.stop_message", { name: s.name }), "payloads.stop", "danger"))) return false;
  await API.runJob(path || "/api/payloads/stop", body || { id: s.id });
  UI.toast(t("payloads.stopped_done", { name: s.name }), "ok");
  return true;
}

async function unloadKernel(s) {
  if (!(await UI.confirm(t("payloads.stop_title", { name: s.name }), t("payloads.unload_restart"), "restart.console", "danger"))) return;
  await API.post("/api/system/reboot");
  UI.toast(t("restart.console_done"), "ok");
}

function configBlock(s, ctx, res) {
  const el = UI.el;
  const box = el("div", { class: "stack mt" });
  let notice = null;
  const showNotice = () => {
    if (notice) return;
    const canLoad = !!s.current && s.loadable && ctx.elfldr;
    notice = el("div", { class: "notice notice-warn split" }, [
      el("span", { class: "grow", text: t("payloads.config_saved", { name: s.name }) }),
      canLoad ? UI.button(t("payloads.load"), () => loadPayload(s), { small: true, icon: "play" }) : null
    ]);
    box.insertBefore(notice, box.firstChild);
  };
  if (!res || res.error) {
    box.appendChild(el("p", { class: "muted", text: UI.errorText(res && res.error) }));
  } else {
    (res.entries || []).forEach(e => {
      const sw = UI.toggle(e.value === 1, { "aria-label": e.key });
      sw.addEventListener("change", () => {
        const values = {};
        values[e.key] = sw.checked ? 1 : 0;
        API.runJob("/api/payloads/config", { id: s.id, values }).then(showNotice).catch(err => {
          sw.checked = !sw.checked;
          UI.toast(UI.errorText(err), "error");
        });
      });
      box.appendChild(el("label", { class: "field field-inline" }, [el("span", { text: e.key }), sw]));
    });
  }
  return el("div", {}, [el("h3", { class: "field-label", text: t("payloads.settings") }), box]);
}

function verParts(v) {
  const m = String(v || "").match(/\d+(?:\.\d+)*/);
  return m ? m[0].split(".").map(Number) : null;
}

function cmpVer(a, b) {
  const x = verParts(a), y = verParts(b);
  if (!x || !y) return 0;
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (x[i] || 0) - (y[i] || 0);
    if (d) return d > 0 ? 1 : -1;
  }
  return 0;
}

function consoleCopy(s) {
  return s.current ? null : s.on_console || s.loader || null;
}

function foreignLoader(s) {
  return !s.current && !s.on_console && !!s.loader;
}

function consoleVersion(s) {
  const c = consoleCopy(s);
  return s.current ? s.current.version : c && c.version ? c.version : "";
}

function hasUpdate(s) {
  if (!s.latest || s.latest === "url") return false;
  if (s.current) return s.id === "ps5-tools" ? cmpVer(s.latest, s.current.version) > 0 : s.latest !== s.current.version;
  if (foreignLoader(s)) return true;
  const v = consoleVersion(s);
  return !!v && cmpVer(s.latest, v) > 0;
}

function onConsole(s) {
  return !!(s.current || consoleCopy(s) || s.running === true);
}

function sortSources(list) {
  const rank = s => (hasUpdate(s) ? 0 : onConsole(s) ? 1 : 2);
  return list.map((s, i) => [s, i]).sort((a, b) => rank(a[0]) - rank(b[0]) || a[1] - b[1]).map(x => x[0]);
}

const STAGES = [
  { msg: "job.checking", label: "stage.check" },
  { msg: "job.downloading", label: "stage.download" },
  { msg: "job.extracting", label: "stage.extract" },
  { msg: "job.installing", label: "stage.install" }
];

function stagesFor(s) {
  if (s.kind === "files") return STAGES.filter(x => x.msg !== "job.extracting");
  const archive = s.type === "actions" || /\.(zip|7z|rar|tar|gz|xz)$/i.test(s.type === "url" ? s.url || "" : s.asset || "");
  return archive ? STAGES : STAGES.filter(x => x.msg !== "job.extracting");
}

async function installJob(s, body) {
  const card = document.querySelector('[data-source="' + CSS.escape(s.id) + '"]');
  const head = card && card.querySelector(".card-head");
  if (!head) return API.runJob("/api/payloads/update", body);
  const tracker = UI.stages(stagesFor(s));
  head.after(tracker.node);
  card.classList.add("card-busy");
  card.dataset.liveKeep = "1";
  card.scrollIntoView({ block: "nearest", behavior: window.Motion && Motion.reduced() ? "auto" : "smooth" });
  try {
    const res = await API.runJob("/api/payloads/update", body, j => tracker.set(j.msg, j.pct));
    card.classList.add("card-ok");
    await tracker.finish();
    return res;
  } catch (e) {
    await tracker.fail();
    tracker.node.remove();
    throw e;
  } finally {
    card.classList.remove("card-busy");
    delete card.dataset.liveKeep;
  }
}

async function updateAll(list) {
  let ok = 0;
  for (const s of list) {
    try {
      await installJob(s, { id: s.id });
      ok++;
    } catch (e) {
      UI.toast(s.name + ": " + UI.errorText(e), "error");
    }
  }
  if (ok) UI.toast(t("payloads.updated_n", { n: ok }), "ok");
}

async function resetSources() {
  if (!(await UI.confirm(t("payloads.reset_title"), t("payloads.reset_message"), "payloads.reset", "danger"))) return;
  await API.post("/api/payloads/reset");
  UI.toast(t("common.saved"), "ok");
}

function shortSha(s) {
  return s ? s.slice(0, 12) + "…" + s.slice(-8) : "";
}

const ROLE_KEYS = { kernel: "payloads.role_kernel", daemon: "payloads.role_daemon", oneshot: "payloads.role_oneshot" };
const TYPE_KEYS = { github: "payloads.type_github", actions: "payloads.type_actions", url: "payloads.type_url" };

let PAYLOAD_SOURCES = [];

function sourcePicker(s, all, rerender) {
  const members = s.group ? all.filter(x => x.group === s.group) : [];
  if (members.length < 2) return null;
  const pick = UI.select(members.map(m => ({ value: m.id, label: m.name })), s.id, { class: "input source-pick", "aria-label": t("payloads.source") });
  pick.addEventListener("change", () => {
    pick.disabled = true;
    API.post("/api/payloads/source", { id: pick.value, picked: true })
      .then(() => API.runJob("/api/payloads/check").catch(() => null))
      .then(rerender)
      .catch(e => {
        pick.disabled = false;
        pick.value = s.id;
        UI.toast(UI.errorText(e), "error");
      });
  });
  return pick;
}

function sourceCard(s, all, ctx, rerender, config, held) {
  const el = UI.el;
  const where = s.type === "url" ? s.url
    : s.type === "actions" ? s.repo + (s.branch ? " · " + s.branch : "") + " · " + (s.artifact || "*")
    : s.repo + " · " + s.asset + (s.prerelease ? " · " + t("payloads.prerelease") : "");
  const upd = hasUpdate(s);
  const needsGh = s.needs_github;
  const items = [
    { key: s.current ? "payloads.update" : "payloads.download", icon: "download", variant: "primary", when: () => upd || !onConsole(s), disabledWhen: () => needsGh, action: () => update(s).then(rerender) },
    { key: "payloads.apply", icon: "upload", action: () => applyToLoader(s, s.loader.path).then(rerender), when: () => loaderStale(s) && !upd && !held },
    { key: "payloads.held_use", icon: "rocket", when: () => held, action: () => useHeld(s).then(ok => ok && rerender()) },
    { key: "payloads.stop", icon: "x", action: () => stopPayload(s).then(ok => ok && rerender()), when: () => s.stoppable === true && s.running === true },
    { key: "payloads.stop", icon: "x", action: () => unloadKernel(s), when: () => s.role === "kernel" && s.loaded === true },
    { key: "payloads.restart", icon: "refresh", action: () => Flows.restart("self"), when: () => isSelf(s) },
    { key: "payloads.load", icon: "play", action: () => loadPayload(s), when: c => !!s.current && s.loadable && c.elfldr && !isSelf(s) },
    { key: "payloads.rollback", icon: "undo", compact: true, action: () => rollback(s).then(rerender), when: () => !!s.previous },
    { key: "payloads.sha", icon: "info", compact: true, action: () => shaDialog(s), when: () => !!s.current },
    { key: "payloads.versions", icon: "list", compact: true, when: () => s.type !== "url", action: () => pickVersion(s).then(v => v && rerender()) },
    { key: "common.edit", icon: "edit", compact: true, action: () => editSource(all, s).then(rerender) }
  ];
  const kv = [
    el("dt", { text: t("payloads.type") }), el("dd", { text: t(TYPE_KEYS[s.type] || "payloads.type_github") }),
    el("dt", { text: t("payloads.source") }), el("dd", {}, [sourcePicker(s, all, rerender), el("div", { class: "mono", text: where })]),
    el("dt", { text: t("payloads.installed") }), el("dd", {}, [
      consoleCopy(s) && consoleCopy(s).version ? el("span", { class: "mono ver-installed", text: consoleCopy(s).version }) : null,
      el("span", { text: s.current ? s.current.version + " · " + UI.bytes(s.current.size)
        : consoleCopy(s) ? (consoleCopy(s).version ? " · " : "") + t("payloads.on_console")
        : s.running === true ? t("payloads.on_console") : t("payloads.not_installed") }),
      upd ? el("span", { text: " → " }) : null,
      upd ? UI.badge(s.latest, "warn") : null
    ])
  ];
  const loaded = s.loader || (s.on_console && !s.current ? s.on_console : null);
  if (loaded) kv.push(el("dt", { text: t("payloads.file") }), el("dd", { class: "mono", text: loaded.path + (loaderStale(s) && loaded.version ? " · " + loaded.version : "") }));
  const state = stateBadge(s);
  if (state) kv.push(el("dt", { text: t("payloads.state") }), el("dd", {}, state));
  if (s.kind === "files") kv.push(el("dt", { text: t("payloads.dest") }), el("dd", { class: "mono", text: s.dest }));
  if (s.previous) kv.push(el("dt", { text: t("payloads.previous") }), el("dd", { text: s.previous.version }));
  if (s.latest) kv.push(el("dt", { text: t("payloads.latest") }), el("dd", { text: s.latest === "url" ? t("payloads.direct_url") : s.latest }));
  if (s.check_error) kv.push(el("dt", { text: t("payloads.check_error") }), el("dd", { text: UI.errorText({ key: s.check_error }) }));
  const saveFlag = (key, input, after) => {
    const body = { id: s.id };
    body[key] = input.checked;
    return API.post("/api/payloads/source", body).then(() => {
      s[key] = input.checked;
      UI.toast(t("common.saved"), "ok");
      if (after) return after();
    }).catch(e => {
      input.checked = !input.checked;
      UI.toast(UI.errorText(e), "error");
    });
  };
  const auto = UI.toggle(s.auto_update, { "aria-label": t("payloads.auto_this") });
  auto.addEventListener("change", () => saveFlag("auto_update", auto));
  const exp = s.type === "github" ? UI.toggle(!!s.experimental, { "aria-label": t("payloads.experimental") }) : null;
  if (exp) exp.addEventListener("change", () => saveFlag("experimental", exp, () => API.runJob("/api/payloads/check").then(rerender)));
  const onBoot = s.kind !== "files" ? UI.toggle((ctx.config.autoload || []).some(x => x.id === s.id || (s.group && all.some(y => y.id === x.id && y.group === s.group))), { "aria-label": t("payloads.autoload_this") }) : null;
  if (onBoot) onBoot.addEventListener("change", () => Flows.autoloadSwitch(s.id, s.name, onBoot.checked).then(ok => {
    if (!ok) {
      onBoot.checked = !onBoot.checked;
      return null;
    }
    UI.toast(t("common.saved"), "ok");
    return App.reload();
  }).catch(e => {
    onBoot.checked = !onBoot.checked;
    UI.toast(UI.errorText(e), "error");
  }));
  const ghOff = s.experimental && !((ctx.status && ctx.status.github) || {}).linked;
  const badges = [
    payloadGroup(s) === "loaded" ? stateBadge(s) || UI.badge(t("payloads.loaded"), "ok") : null,
    held ? UI.badge(t("payloads.held"), "warn") : null,
    needsGh || ghOff ? UI.badge(t("github.required"), "warn")
      : s.kind === "files" && s.current ? UI.badge(t("payloads.up_to_date"), "ok") : null
  ].filter(Boolean);
  const quick = items.find(it => !it.compact && it.key !== "payloads.apply" && it.key !== "payloads.held_use" && (!it.when || it.when(ctx)));
  const notes = s.notes ? el("details", { class: "notes" }, [el("summary", { text: t("payloads.notes") }), el("pre", { class: "code", text: s.notes })]) : null;
  const card = UI.card(s.group && all.filter(x => x.group === s.group).length > 1 ? s.group : s.name, [
    held ? el("p", { class: "notice notice-warn", text: t("payloads.held_info") }) : null,
    el("dl", { class: "kv" }, kv),
    notes,
    s.config ? configBlock(s, ctx, config) : null,
    el("label", { class: "field field-inline flag mt" }, [el("span", { text: t("payloads.auto_this") }), auto]),
    onBoot ? el("label", { class: "field field-inline flag mt-sm" }, [el("span", { text: t("payloads.autoload_this") }), onBoot]) : null,
    exp ? el("label", { class: "field field-inline flag mt-sm" }, [el("span", { text: t("payloads.experimental") }), exp]) : null
  ], { icon: s.kind === "files" ? "archive" : "chip", key: s.group || s.id, actions: UI.menu(items.filter(it => it !== quick), ctx, { small: true }) });
  card.dataset.source = s.id;
  const named = card.querySelector("h2").textContent.match(/^(.+?) \(([^()]+)\)$/);
  if (quick && !onConsole(s)) quick.variant = null;
  return UI.fold(card, {
    id: "source-" + (s.group || s.id),
    title: named ? named[1] : null,
    sub: [named && named[2], consoleVersion(s) || (onConsole(s) ? t("payloads.on_console") : "")].filter(Boolean).join(" · "),
    badges,
    quick: quick ? UI.menu([quick], ctx, { small: true }) : null
  });
}

function versionItem(v, close, newest) {
  const el = UI.el;
  const stamp = v.date ? Math.floor(Date.parse(v.date) / 1000) : 0;
  const run = v.experimental ? String(v.version).match(/^(\d+)(?:-([0-9a-f]{7}))?/) : null;
  const label = run ? t("payloads.build_n", { n: run[1] }) + (run[2] ? " · " + run[2] : "") : v.version;
  let text = (v.notes || "").replace(/\r/g, "").replace(/^#{1,6}\s*/gm, "").replace(/\*\*([^*]+)\*\*/g, "$1").replace(/__([^_]+)__/g, "$1")
    .replace(/`([^`]+)`/g, "$1").replace(/\[([^\]]+)\]\([^)]+\)/g, "$1").replace(/\n{3,}/g, "\n\n").trim();
  let heading = v.title && v.title !== v.version ? v.title : "";
  const first = text.split("\n")[0].trim().toLowerCase();
  if (first && (first === heading.toLowerCase() || first.endsWith(String(v.version).toLowerCase()))) text = text.slice(text.indexOf("\n") + 1 || text.length).trim();
  if (run && !heading && text) {
    const cut = text.indexOf("\n");
    heading = cut < 0 ? text : text.slice(0, cut).trim();
    text = cut < 0 ? "" : text.slice(cut + 1).trim();
  }
  const badges = [
    v.current ? UI.badge(t("payloads.installed"), "ok") : null,
    v.experimental ? UI.badge(t("payloads.test_build"), "warn") : null,
    v.prerelease ? UI.badge(t("payloads.prerelease_badge"), "info") : null
  ].filter(Boolean);
  const meta = [v.branch, stamp ? UI.ago(stamp) : ""].filter(Boolean).join(" · ");
  const notes = text;
  const body = notes ? el("div", { class: "ver-notes", text: notes }) : null;
  const more = notes ? el("button", { type: "button", class: "ver-more", text: t("payloads.more") }) : null;
  const item = el("article", { class: "ver" + (v.current ? " ver-current" : "") }, [
    el("div", { class: "ver-head" }, [
      el("div", { class: "ver-main" }, [
        el("div", { class: "ver-title" }, [el("span", { text: label })].concat(badges)),
        heading ? el("div", { class: "ver-heading", text: heading }) : null,
        meta ? el("div", { class: "ver-meta", text: meta }) : null
      ]),
      v.current ? null : UI.button(t("payloads.install"), () => close(v.ref), { small: true, icon: "download", variant: newest ? "primary" : undefined })
    ]),
    body,
    more
  ]);
  if (more) {
    requestAnimationFrame(() => {
      if (body.scrollHeight <= body.clientHeight + 2) more.remove();
    });
    more.addEventListener("click", () => {
      const open = item.classList.toggle("open");
      more.textContent = t(open ? "payloads.less" : "payloads.more");
    });
  }
  return item;
}

async function pickVersion(s) {
  const el = UI.el;
  const res = await API.runJob("/api/payloads/versions", { id: s.id });
  const list = ((res && res.versions) || []).slice().sort((a, b) => (Date.parse(b.date) || 0) - (Date.parse(a.date) || 0));
  const base = consoleVersion(s);
  const older = v => !v.current && !!base && !v.experimental && cmpVer(v.version, base) < 0;
  const ref = await UI.dialog({
    title: t("payloads.versions_title", { name: s.name }),
    wide: true,
    body: close => {
      if (!list.length) return UI.empty(t("payloads.no_versions"));
      const newer = list.filter(v => !older(v));
      const old = list.filter(older);
      const first = newer.find(v => !v.current);
      const box = el("div", { class: "vers" }, newer.length ? newer.map(v => versionItem(v, close, v === first)) : [UI.empty(t("payloads.no_newer", { v: base }))]);
      if (old.length) {
        const more = UI.button(t("payloads.show_older", { n: old.length }), () => {
          more.parentNode.remove();
          old.forEach(v => box.appendChild(versionItem(v, close, false)));
        }, { small: true, variant: "ghost", icon: "down" });
        box.appendChild(el("div", { class: "menu" }, more));
      }
      return box;
    }
  });
  if (!ref) return false;
  const done = await installJob(s, { id: s.id, version: ref });
  UI.toast(t("payloads.updated", { name: s.name }), "ok");
  await offerRestart(s, done);
  return true;
}

function stripSource(x) {
  return {
    id: x.id, name: x.name, type: x.type, kind: x.kind, repo: x.repo, branch: x.branch, artifact: x.artifact,
    group: x.group || "", picked: !!x.picked,
    asset: x.asset, member: x.member, dest: x.dest, url: x.url, prerelease: x.prerelease, experimental: !!x.experimental, auto_update: x.auto_update,
    kernel: x.kernel, role: x.role, procs: x.procs || [], ports: x.ports || [], config: x.config || "",
    web_port: x.web_port || 0, web_path: x.web_path || "/"
  };
}

function loadPayload(s) {
  return Flows.loadPayload(s.id, s.name);
}

async function update(s) {
  const res = await installJob(s, { id: s.id });
  if (res && res.changed === false) UI.toast(t("payloads.unchanged"), "info");
  else UI.toast(t("payloads.updated", { name: s.name }), "ok");
  if (res && res.sha256) await shaDialog(Object.assign({}, s, { current: Object.assign({}, s.current || {}, { sha256: res.sha256 }) }));
  await offerRestart(s, res);
}

function offerRestart(s, res) {
  if (!res || res.changed === false) return null;
  if (res.reloaded) UI.toast(t("payloads.reloaded", { name: s.name }), "ok");
  if (res.autoload_held) {
    UI.toast(t("payloads.held_info"), "info");
    return null;
  }
  if (s.role === "kernel" && res.console_pending) return applyToLoader(s, res.console_pending);
  return res.reboot || (s.role === "kernel" && res.console_copy) ? Flows.restart("console") : null;
}

async function useHeld(s) {
  if (loaderStale(s) && (await Flows.runBoot("/api/payloads/apply", { id: s.id }, s.name)) === Flows.DECLINED) return false;
  if (!loaderStale(s) && !(await Flows.autoloadSwitch(s.id, s.name, true))) return false;
  UI.toast(t("payloads.applied", { name: s.name }), "ok");
  return true;
}

async function applyToLoader(s, path) {
  if (!(await UI.confirm(t("payloads.apply_title", { name: s.name }), t("payloads.apply_message", { path }), "payloads.apply", "primary"))) return false;
  if ((await Flows.runBoot("/api/payloads/apply", { id: s.id }, s.name)) === Flows.DECLINED) return false;
  UI.toast(t("payloads.applied", { name: s.name }), "ok");
  if (s.role === "kernel") await Flows.restart("console");
  return true;
}

function loaderStale(s) {
  return !!(s.current && s.loader && s.loader.sha256 && s.loader.sha256 !== s.current.sha256);
}

async function rollback(s) {
  const ok = await UI.confirm(t("payloads.rollback_title"), t("payloads.rollback_message", { name: s.name, v: s.previous.version }), "payloads.rollback", "primary");
  if (!ok) return;
  const res = await API.runJob("/api/payloads/rollback", { id: s.id });
  UI.toast(t("payloads.rolled_back", { name: s.name }), "ok");
  await offerRestart(s, res);
}

function shaDialog(s) {
  return UI.dialog({
    title: t("payloads.sha_title", { name: s.name }),
    body: [UI.el("p", { class: "muted", text: t("payloads.sha256") }), UI.el("pre", { class: "code", text: s.current.sha256 })]
  });
}

async function addSource() {
  const link = UI.input("", { type: "url", autocapitalize: "off", autocomplete: "off", spellcheck: "false", placeholder: "https://github.com/…", "aria-label": t("payloads.link") });
  const submit = async () => {
    const value = link.value.trim();
    if (!value) return false;
    let res = await API.runJob("/api/payloads/add", { link: value });
    if (res && res.choose) {
      const file = await pickFile(res.choose);
      if (!file) return false;
      res = await API.runJob("/api/payloads/add", { link: value, file });
    }
    UI.toast(t("payloads.added", { name: res.name }), "ok");
    return true;
  };
  return UI.dialog({
    title: t("payloads.add"),
    body: close => {
      let busy = false;
      link.addEventListener("keydown", async ev => {
        if (ev.key !== "Enter" || ev.isComposing || busy) return;
        ev.preventDefault();
        busy = true;
        try {
          if (await submit()) close(true);
        } catch (e) {
          UI.toast(UI.errorText(e), "error");
        }
        busy = false;
      });
      return UI.field(t("payloads.link"), link);
    },
    actions: [{ key: "common.cancel", value: false }, { key: "payloads.add", variant: "primary", icon: "plus", run: submit }]
  });
}

function pickFile(names) {
  return UI.dialog({
    title: t("payloads.which_file"),
    body: close => UI.el("div", { class: "stack file-picks" }, names.map(n => UI.button(n, () => close(n)))),
    actions: [{ key: "common.cancel", value: null }]
  });
}

async function editSource(all, src) {
  const el = UI.el;
  const id = UI.input(src.id, { disabled: true });
  const name = UI.input(src.name);
  const type = UI.select(Object.keys(TYPE_KEYS).map(k => ({ value: k, label: t(TYPE_KEYS[k]) })), src.type);
  const kind = UI.select([{ value: "payload", label: t("payloads.kind_payload") }, { value: "files", label: t("payloads.kind_files") }], src.kind || "payload");
  const txt = (v, ph) => UI.input(v || "", { autocapitalize: "off", spellcheck: "false", placeholder: ph || "" });
  const repo = txt(src.repo, "owner/repo");
  const asset = txt(src.asset, "*.elf");
  const branch = txt(src.branch, "main");
  const artifact = txt(src.artifact, "Payload");
  const member = txt(src.member, "*.elf");
  const dest = txt(src.dest, "/data/…");
  const url = UI.input(src.url, { autocapitalize: "off", spellcheck: "false", type: "url", placeholder: "https://" });
  const role = UI.select(Object.keys(ROLE_KEYS).map(r => ({ value: r, label: t(ROLE_KEYS[r]) })), src.role && src.role !== "files" ? src.role : "oneshot");
  const procs = txt((src.procs || []).join(", "), "name.elf");
  const ports = txt((src.ports || []).join(", "), "9021");
  const config = txt(src.config, "/data/…");
  const pre = UI.toggle(src.prerelease, { "aria-label": t("payloads.prerelease") });
  const auto = UI.toggle(src.auto_update, { "aria-label": t("payloads.auto_this") });
  const inline = (key, node) => el("label", { class: "field field-inline" }, [el("span", { text: t(key) }), node]);
  const repoField = UI.field(t("payloads.repo"), repo);
  const preField = inline("payloads.prerelease", pre);
  const ghFields = el("div", {}, [UI.field(t("payloads.asset"), asset)]);
  const ciFields = el("div", {}, [UI.field(t("payloads.branch"), branch), UI.field(t("payloads.artifact"), artifact)]);
  const urlFields = el("div", {}, [UI.field(t("payloads.url"), url)]);
  const destField = UI.field(t("payloads.dest"), dest);
  const runFields = el("div", {}, [UI.field(t("payloads.role"), role), UI.field(t("payloads.procs"), procs), UI.field(t("payloads.ports"), ports), UI.field(t("payloads.config"), config)]);
  const sync = () => {
    repoField.hidden = type.value === "url";
    ghFields.hidden = type.value !== "github";
    preField.hidden = type.value !== "github";
    ciFields.hidden = type.value !== "actions";
    urlFields.hidden = type.value !== "url";
    destField.hidden = kind.value !== "files";
    runFields.hidden = kind.value === "files";
  };
  type.addEventListener("change", sync);
  kind.addEventListener("change", sync);
  sync();
  const collect = () => ({
    id: src.id, name: name.value.trim() || src.id, type: type.value, kind: kind.value,
    repo: repo.value.trim(), branch: branch.value.trim(), artifact: artifact.value.trim() || "Payload",
    asset: asset.value.trim() || "*.elf", member: member.value.trim(), dest: dest.value.trim(), url: url.value.trim(),
    prerelease: pre.checked, auto_update: auto.checked,
    role: kind.value === "files" ? "files" : role.value, kernel: kind.value !== "files" && role.value === "kernel",
    procs: kind.value === "files" ? [] : list(procs.value), ports: kind.value === "files" ? [] : list(ports.value).map(Number), config: kind.value === "files" ? "" : config.value.trim()
  });
  const list = v => v.split(",").map(x => x.trim()).filter(Boolean);
  const save = async list => {
    await API.post("/api/payloads/sources", list.map(stripSource));
    UI.toast(t("common.saved"), "ok");
  };
  const latest = () => (PAYLOAD_SOURCES.length ? PAYLOAD_SOURCES : all);
  const actions = [
    { key: "common.cancel", value: false },
    {
      key: "common.delete", variant: "danger", icon: "trash", run: async () => {
        if (!(await UI.confirm(t("payloads.remove_title"), t("payloads.remove_message", { name: src.name }), "common.delete", "danger"))) return false;
        await save(latest().filter(x => x.id !== src.id));
        return true;
      }
    },
    {
      key: "common.save", variant: "primary", run: async () => {
        const next = collect();
        await save(latest().map(x => (x.id === src.id ? Object.assign({}, x, next, { picked: x.picked, experimental: x.experimental }) : x)));
        return true;
      }
    }
  ];
  const advanced = el("details", { class: "notes" }, [el("summary", { text: t("payloads.advanced") }),
    UI.field(t("payloads.id"), id), UI.field(t("payloads.type"), type), UI.field(t("payloads.kind"), kind),
    repoField, ghFields, ciFields, urlFields, UI.field(t("payloads.member"), member), destField, runFields]);
  return UI.dialog({
    title: t("payloads.edit_title", { name: src.name }),
    body: [UI.field(t("payloads.name"), name), inline("payloads.auto_this", auto), preField, advanced],
    actions
  });
}

function tileCard(tile, ctx, rerender) {
  const state = !tile.installed ? { key: "payloads.tile_missing", kind: "info" } : tile.current ? { key: "payloads.tile_installed", kind: "ok" } : { key: "payloads.tile_stale", kind: "warn" };
  const run = (path, method, done) => API.runJob(path, undefined, null, method).then(r => { UI.toast(t(r && r.browser ? "payloads.tile_saving" : done), "ok"); rerender(); }).catch(e => UI.toast(UI.errorText(e), "error"));
  return UI.card(t("payloads.tile_title"), [UI.row(t("app.name"), tile.title_id, UI.badge(t(state.key), state.kind))], {
    icon: "home",
    actions: UI.menu([
      { key: tile.installed ? "payloads.tile_refresh" : "payloads.tile_add", icon: tile.installed ? "refresh" : "plus", variant: tile.installed && tile.current ? null : "primary", action: () => run("/api/system/tile", "POST", "payloads.tile_added") },
      {
        key: "common.remove", icon: "trash", variant: "danger", when: () => tile.installed,
        action: async () => {
          if (await UI.confirm(t("payloads.tile_remove_title"), t("payloads.tile_remove_message"), "common.remove", "danger")) await run("/api/system/tile", "DELETE", "payloads.tile_removed");
        }
      }
    ], ctx)
  });
}

function relapseCard(sources, autoload, ctx, rerender) {
  const el = UI.el;
  let items = (ctx.config.autoload || []).map(x => ({ id: x.id, delay_ms: x.delay_ms }));
  const list = el("div", { class: "stack" });
  const add = UI.select(sources.map(s => ({ value: s.id, label: s.name })), sources.length ? sources[0].id : "");
  const nameOf = id => (sources.find(s => s.id === id) || { name: id === "ps5-tools" ? t("app.name") : id }).name;
  const edited = () => UI.dirty(list);
  const change = fn => {
    fn();
    edited();
    Motion.flip(list, draw);
  };
  const draw = () => {
    UI.clear(list);
    if (!items.length) list.appendChild(UI.empty(t("autoload.empty"), "rocket"));
    const seen = {};
    items.forEach((it, i) => {
      seen[it.id] = (seen[it.id] || 0) + 1;
      const delay = UI.input(String(it.delay_ms), { type: "number", min: "0", max: "60000", step: "500", inputmode: "numeric", "aria-label": t("autoload.delay"), class: "input delay-input", "data-k": "delay" });
      delay.addEventListener("change", () => {
        it.delay_ms = Math.max(0, Math.min(60000, parseInt(delay.value, 10) || 0));
        edited();
      });
      const installed = sources.some(s => s.id === it.id && s.current) || (it.id === "ps5-tools" && ctx.status.self_elf);
      const btn = (key, icon, fn, opts) => {
        const b = UI.button(t(key), () => change(fn), Object.assign({ small: true, icon }, opts));
        b.dataset.k = key;
        return b;
      };
      list.appendChild(UI.row(nameOf(it.id), installed ? t("autoload.delay_after") : t("payloads.not_installed"), [
        delay,
        btn("common.up", "up", () => items.splice(i - 1, 0, items.splice(i, 1)[0]), { disabled: i === 0 }),
        btn("common.down", "down", () => items.splice(i + 1, 0, items.splice(i, 1)[0]), { disabled: i === items.length - 1 }),
        btn("common.remove", "trash", () => items.splice(i, 1), { variant: "danger" })
      ], { class: "row-wrap", key: it.id + "#" + seen[it.id] }));
    });
  };
  draw();
  const persist = () => API.post("/api/config", { autoload: items }).then(c => {
    ctx.config = c;
    UI.clean(list);
  });
  const current = autoload.exists
    ? [el("p", { class: "muted", text: t("autoload.current", { path: autoload.path }) }), el("pre", { class: "code", text: autoload.text })]
    : el("p", { class: "muted", text: t("autoload.none") });
  return UI.card(t("autoload.title"), [
    autoload.override ? el("p", { class: "notice notice-warn", text: t("autoload.override", { path: autoload.override }) }) : null,
    autoload.entries && autoload.entries.length ? el("p", { class: "notice", text: t("autoload.entries", { entries: autoload.entries.map(e => ({ webkit: "WebKit", bdjb: "BD-JB" })[e.entry] || e.entry).join(", ") }) }) : null,
    list,
    el("div", { class: "split mt-md" }, [
      el("div", { class: "grow" }, add),
      UI.button(t("autoload.add"), () => {
        if (add.value && items.length < 8) change(() => items.push({ id: add.value, delay_ms: 0 }));
      }, { icon: "plus" })
    ]),
    el("div", { class: "mt" }, current)
  ], {
    icon: "rocket",
    actions: UI.menu([
      { key: "common.save", icon: "check", action: () => persist().then(() => {
        UI.toast(t("common.saved"), "ok");
        rerender();
      }) },
      { key: "autoload.setup", icon: "rocket", variant: "primary", action: () => persist().then(() => Flows.relapseSetup()).then(ok => ok && rerender()) },
      {
        key: "autoload.self", icon: "plus", when: () => !(autoload.exists && /^\s*ps5-tools\.elf\s*$/m.test(autoload.text)),
        action: () => API.runJob("/api/autoload/self").then(() => { UI.toast(t("autoload.done"), "ok"); rerender(); }).catch(e => UI.toast(UI.errorText(e), "error"))
      }
    ], ctx)
  });
}
