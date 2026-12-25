"use strict";

const App = (() => {
  const views = [];
  const ctx = { status: null, config: null, console: false, linked: false, configured: false, ready: false, elfldr: false, running: [] };
  let currentId = null;
  let renderToken = 0;

  const JOB_LABELS = {
    "backup": "jobtype.backup",
    "restore": "jobtype.restore",
    "cloud.list": "jobtype.cloud_list",
    "cloud.delete": "jobtype.cloud_delete",
    "cloud.link": "jobtype.cloud_link",
    "cloud.unlink": "jobtype.cloud_unlink",
    "saves.scan": "jobtype.saves_scan",
    "games.scan": "jobtype.games_scan",
    "games.uninstall": "jobtype.games_uninstall",
    "games.install": "jobtype.games_install",
    "games.store": "jobtype.games_store",
    "games.fetch": "jobtype.games_fetch",
    "framegen.start": "jobtype.framegen_start",
    "lossless.convert": "jobtype.lossless_convert",
    "payloads.check": "jobtype.payloads_check",
    "payloads.add": "payloads.add",
    "payloads.update": "jobtype.payloads_update",
    "payloads.rollback": "jobtype.payloads_rollback",
    "payloads.load": "jobtype.payloads_load",
    "autoload.setup": "jobtype.autoload_setup",
    "autoload.self": "jobtype.autoload_self",
    "boot.autoload": "jobtype.autoload_setup",
    "tile.install": "jobtype.tile_install",
    "tile.remove": "jobtype.tile_remove",
    "discfix.run": "discfix.title",
    "payloads.versions": "jobtype.payloads_versions",
    "payloads.auto": "jobtype.payloads_auto",
    "payloads.guard": "jobtype.autoload_setup",
    "payloads.refresh": "jobtype.autoload_setup",
    "payloads.setup": "setup.title",
    "payloads.boot_autoload": "jobtype.payloads_boot_autoload",
    "payloads.send": "jobtype.payloads_load",
    "payloads.apply": "jobtype.autoload_setup",
    "cloud.test": "job.testing",
    "payloads.stop": "jobtype.payloads_stop",
    "payloads.config": "jobtype.payloads_config",
    "github.link": "jobtype.github_link",
    "github.token": "jobtype.github_link",
    "fs.delete": "jobtype.fs_delete",
    "fs.copy": "jobtype.fs_copy",
    "fs.move": "jobtype.fs_move",
    "fs.extract": "jobtype.fs_extract",
    "fs.compress": "jobtype.fs_compress"
  };

  const PASSIVE_JOBS = new Set(["games.scan", "saves.scan", "cloud.list", "payloads.versions", "payloads.check", "payloads.add"]);
  const CTX_TOPICS = ["config", "cloud", "github", "toolbox", "auth", "saves", "payloads"];
  const LIVE_DEBOUNCE = 150;
  const LIVE_RETRY = 400;

  function register(view) {
    views.push(view);
  }

  async function refresh() {
    const [status, config] = await Promise.all([API.get("/api/status"), API.get("/api/config")]);
    ctx.status = status;
    ctx.config = config;
    ctx.console = !!status.console;
    ctx.elfldr = !!status.elfldr;
    ctx.discfix = !!status.discfix;
    ctx.running = status.running || [];
    ctx.runningNames = status.running_names || ctx.running;
    ctx.linked = !!(status.cloud && status.cloud.linked);
    ctx.configured = !!(status.cloud && status.cloud.configured);
    ctx.ready = Dests.usable(ctx).length > 0;
    ctx.github = status.github || {};
    const q = new URLSearchParams(location.search);
    document.documentElement.classList.toggle("console", q.get("tv") === "1" || /PlayStation/i.test(navigator.userAgent));
    ctx.toolbox = status.toolbox || {};
    ctx.account = status.account || {};
    return ctx;
  }

  function visibleViews() {
    return views.filter(v => !v.when || v.when(ctx));
  }

  function locked() {
    const acct = ctx.account || {};
    return !!(ctx.config && ctx.config.web_auth && acct.set);
  }

  function renderFoot() {
    const foot = document.getElementById("side-foot");
    const acct = ctx.account || {};
    const sig = locked() ? acct.user + "|" + I18N.lang : "";
    if (foot.dataset.sig === sig) return;
    foot.dataset.sig = sig;
    UI.clear(foot);
    if (!sig) return;
    foot.appendChild(UI.el("div", { class: "who" }, [UI.icon("lock"), UI.el("span", { text: acct.user })]));
    foot.appendChild(UI.button(t("login.logout"), logout, { icon: "logout", variant: "ghost", small: true }));
  }

  function renderTabs() {
    const tabs = document.getElementById("tabs");
    const list = visibleViews();
    const sig = list.map(v => v.id).join(",") + "|" + I18N.lang;
    if (tabs.dataset.sig !== sig) {
      kept.clear();
      tabs.querySelectorAll(".tab").forEach(n => n.remove());
      const tab = (id, key, icon, cls, onclick) => UI.el("button", {
        type: "button",
        class: "tab" + cls,
        role: "tab",
        "data-view": id,
        "aria-label": t(key),
        onclick
      }, [UI.icon(icon), UI.el("span", { text: t(key) })]);
      list.forEach(v => tabs.appendChild(tab(v.id, v.key, v.icon, v.more ? " tab-extra" : "", () => show(v.id))));
      const extra = list.filter(v => v.more);
      if (extra.length) tabs.appendChild(tab("", "nav.more", "more", " tab-more", () => showMore(extra)));
      tabs.dataset.sig = sig;
    }
    const inMore = !!(list.find(v => v.id === currentId) || {}).more;
    tabs.querySelectorAll(".tab").forEach(n => n.setAttribute("aria-selected", (n.classList.contains("tab-more") ? inMore : n.dataset.view === currentId) ? "true" : "false"));
    Motion.indicator(tabs);
  }

  function showMore(extra) {
    UI.dialog({
      title: t("nav.more"),
      body: close => UI.el("div", { class: "more-list" }, extra.map(v => UI.el("button", {
        type: "button",
        class: "more-item" + (v.id === currentId ? " on" : ""),
        onclick: () => {
          close(null);
          show(v.id);
        }
      }, [UI.icon(v.icon), UI.el("span", { text: t(v.key) })])).concat(locked() ? [UI.el("button", {
        type: "button",
        class: "more-item more-out",
        onclick: () => {
          close(null);
          logout();
        }
      }, [UI.icon("logout"), UI.el("span", { text: t("login.logout") })])] : []))
    });
  }

  let prevIndex = 0;
  const kept = new Map();
  const ENTER_MS = 420;

  function settle(since) {
    const wait = ENTER_MS - (performance.now() - since);
    return wait > 0 && !Motion.reduced() ? new Promise(r => setTimeout(r, wait)) : Promise.resolve();
  }

  let opening = 0;

  async function show(id, opts) {
    opening++;
    try {
      return await draw(id, opts || {});
    } finally {
      opening--;
    }
  }

  function failCard(e) {
    return UI.card(t("error.title"), UI.el("p", { text: UI.errorText(e) }), {
      icon: "info",
      key: "error",
      actions: UI.menu([{ key: "common.retry", icon: "refresh", variant: "primary", action: () => reload() }], ctx)
    });
  }

  async function renderView(view, token) {
    const page = UI.el("div", { class: "page" });
    const actions = UI.el("div", { class: "menu-host" });
    try {
      await view.render(page, ctx, {
        isCurrent: () => token === renderToken,
        actions: node => {
          if (token === renderToken && node) actions.appendChild(node);
        }
      });
    } catch (e) {
      if (token === renderToken) page.appendChild(failCard(e));
    }
    return { page, actions: Array.from(actions.childNodes) };
  }

  function livePage() {
    const host = document.getElementById("view");
    return Array.from(host.children).find(n => !n.classList.contains("page-leave")) || null;
  }

  function apply(view, fresh) {
    const host = document.getElementById("view");
    const pa = document.getElementById("page-actions");
    const old = livePage();
    if (!old) {
      host.replaceChildren(fresh.page);
      pa.replaceChildren(...fresh.actions);
      kept.set(view.id, { page: fresh.page, actions: fresh.actions, stale: false });
      return;
    }
    const st = Motion.patch(old, fresh.page);
    const box = UI.el("div");
    fresh.actions.forEach(n => box.appendChild(n));
    const sa = Motion.patch(pa, box);
    kept.set(view.id, { page: old, actions: Array.from(pa.childNodes), stale: false });
    if (st.held || sa.held) holdOn();
  }

  async function draw(id, o) {
    const list = visibleViews();
    const view = list.find(v => v.id === id) || list[0];
    const switching = currentId !== view.id;
    const index = list.indexOf(view);
    const dir = switching ? (index >= prevIndex ? 1 : -1) : 0;
    prevIndex = index;
    currentId = view.id;
    renderTabs();
    renderFoot();
    if (location.hash !== "#" + view.id) history.replaceState(null, "", "#" + view.id);
    const token = ++renderToken;
    const host = document.getElementById("view");
    const pa = document.getElementById("page-actions");
    const retitle = () => Motion.retitle(document.getElementById("page-title"), t(view.key));
    document.title = t(view.key) + " · " + t("app.name");
    if (!switching) {
      retitle();
      const fresh = await renderView(view, token);
      if (token === renderToken) apply(view, fresh);
      return;
    }
    const cached = kept.get(view.id);
    if (cached) {
      retitle();
      pa.replaceChildren(...cached.actions);
      Motion.swap(host, cached.page, dir);
      if (!cached.stale) return;
      const shownAt = performance.now();
      const fresh = await renderView(view, token);
      if (token !== renderToken) return;
      await settle(shownAt);
      if (token !== renderToken) return;
      apply(view, fresh);
      return;
    }
    let skeletonShown = false;
    const skel = setTimeout(() => {
      if (token !== renderToken) return;
      skeletonShown = true;
      retitle();
      Motion.swap(host, Motion.skeleton(typeof view.skeleton === "function" ? view.skeleton(ctx) : view.skeleton), dir);
    }, 140);
    const fresh = await renderView(view, token);
    clearTimeout(skel);
    if (token !== renderToken) return;
    retitle();
    kept.set(view.id, { page: fresh.page, actions: fresh.actions, stale: false });
    pa.replaceChildren(...fresh.actions);
    pa.classList.remove("actions-in");
    void pa.offsetWidth;
    pa.classList.add("actions-in");
    Motion.swap(host, fresh.page, skeletonShown ? 0 : dir);
    if (skeletonShown) fresh.page.classList.add("page-fade");
    Motion.countUp(fresh.page);
    if (!o.keepFocus) Nav.focusFirst(fresh.page);
  }

  let offline = false;
  let shownPref = null;
  const queue = new Set();
  let liveTimer = 0;
  let liveBusy = false;
  let liveAgain = false;
  let holdTimer = 0;
  let waiters = [];

  function interacting() {
    if (UI.topDialog()) return true;
    const host = document.getElementById("view");
    const a = document.activeElement;
    if (a && host.contains(a) && a.matches("input:not([type=checkbox]):not([type=radio]), textarea, [contenteditable], select[data-open]")) return true;
    return !!document.querySelector('[aria-expanded="true"]:not(.fold-toggle)');
  }

  function hits(view, moved) {
    return moved.has("*") || (view.topics || []).some(x => moved.has(x));
  }

  function schedule(ms) {
    if (!liveTimer) liveTimer = setTimeout(runLive, ms);
  }

  function want(topics) {
    topics.forEach(x => queue.add(x));
    schedule(LIVE_DEBOUNCE);
  }

  function holdOn() {
    if (holdTimer) return;
    const check = () => {
      holdTimer = 0;
      const page = livePage();
      if (page && page.querySelector(".busy, [data-live-keep], [data-dirty], select[data-open]")) {
        holdTimer = setTimeout(check, 600);
        return;
      }
      want(["~"]);
    };
    holdTimer = setTimeout(check, 600);
  }

  function flush() {
    const w = waiters;
    waiters = [];
    w.forEach(r => r());
  }

  async function runLive() {
    liveTimer = 0;
    if (!currentId || !queue.size) {
      flush();
      return;
    }
    if (liveBusy) {
      liveAgain = true;
      return;
    }
    if (opening || document.hidden || interacting()) {
      flush();
      if (!document.hidden) schedule(LIVE_RETRY);
      return;
    }
    const moved = new Set(queue);
    queue.clear();
    liveBusy = true;
    try {
      if (moved.has("*") || moved.has("!") || CTX_TOPICS.some(x => moved.has(x))) {
        try {
          await refresh();
        } catch (e) {
          moved.forEach(x => queue.add(x));
          return;
        }
        if (await syncLanguage()) moved.add("~");
        renderTabs();
        renderFoot();
      }
      kept.forEach((k, id) => {
        const v = views.find(x => x.id === id);
        if (id !== currentId && v && hits(v, moved)) k.stale = true;
      });
      const view = visibleViews().find(v => v.id === currentId);
      if (!view) {
        await show("home");
        return;
      }
      if (!(moved.has("~") || hits(view, moved))) return;
      const mine = kept.get(view.id);
      if (mine) mine.stale = true;
      const token = ++renderToken;
      const fresh = await renderView(view, token);
      if (token !== renderToken) return;
      if (interacting()) {
        queue.add("~");
        schedule(LIVE_RETRY);
        return;
      }
      apply(view, fresh);
    } finally {
      liveBusy = false;
      flush();
      if (liveAgain || queue.size) {
        liveAgain = false;
        schedule(LIVE_DEBOUNCE);
      }
    }
  }

  async function syncLanguage() {
    const pref = (ctx.config && ctx.config.language) || "auto";
    if (pref === shownPref) return false;
    await applyLanguage(pref);
    return true;
  }

  async function applyLanguage(pref) {
    await loadText(pref).catch(() => null);
    shownPref = pref;
    document.getElementById("brand-name").textContent = t("app.name");
    renderHints();
    renderTabs();
    renderFoot();
    const view = visibleViews().find(v => v.id === currentId);
    if (view) {
      document.title = t(view.key) + " · " + t("app.name");
      Motion.retitle(document.getElementById("page-title"), t(view.key));
    }
    jobbar.id = 0;
    renderJobbar(lastJobs);
    const bar = document.getElementById("offline-bar");
    if (bar) bar.lastChild.textContent = t("error.offline");
  }

  function reload() {
    return new Promise(resolve => {
      waiters.push(resolve);
      queue.add("~");
      queue.add("!");
      schedule(0);
    });
  }

  function setOffline(off) {
    if (off === offline) return;
    offline = off;
    document.documentElement.classList.toggle("offline", off);
    let bar = document.getElementById("offline-bar");
    if (off && !bar && !window.PS5ToolsApp) {
      bar = UI.el("div", { id: "offline-bar", class: "offline-bar", role: "status" }, [UI.icon("globe"), UI.el("span", { text: t("error.offline") })]);
      document.body.appendChild(bar);
    } else if (!off && bar) {
      bar.classList.add("out");
      setTimeout(() => bar.remove(), Motion.reduced() ? 0 : 220);
    }
  }

  async function onTopics(moved, why) {
    if (why === "boot") {
      let st = null;
      try {
        st = await API.get("/api/status");
      } catch (e) {
        st = null;
      }
      if (st && ctx.status && st.version !== ctx.status.version) {
        location.reload();
        return;
      }
    }
    want(moved);
  }

  function startLive() {
    shownPref = (ctx.config && ctx.config.language) || "auto";
    API.onTopics(onTopics);
    API.onState(up => setOffline(!up));
    document.addEventListener("visibilitychange", () => {
      if (!document.hidden && queue.size) schedule(0);
    });
    API.start();
  }

  async function loadText(pref) {
    for (let i = 0; ; i++) {
      try {
        return await I18N.load(pref);
      } catch (e) {
        if (i >= 20) throw e;
        await new Promise(r => setTimeout(r, 500));
      }
    }
  }

  function step(delta) {
    if (UI.topDialog()) return;
    const list = visibleViews();
    const i = Math.max(0, list.findIndex(v => v.id === currentId));
    const next = list[(i + delta + list.length) % list.length];
    show(next.id).then(() => {
      const tab = document.querySelector('.tab[aria-selected="true"]');
      if (tab) tab.focus();
    });
  }

  const jobbar = { id: 0, title: null, msg: null, prog: null, list: null, cancel: null };
  let lastJobs = [];
  let jobsBox = null;

  function jobText(j) {
    return { label: t(JOB_LABELS[j.type] || "jobtype.generic"), msg: I18N.has(j.msg) ? t(j.msg, { detail: j.detail }) : "" };
  }

  function cancelJob(id) {
    return API.post("/api/jobs/cancel", { id });
  }

  function jobRow(j) {
    const tx = jobText(j);
    const p = UI.progress(j.pct);
    const row = UI.row(tx.label, tx.msg || " ", UI.button(t("common.cancel"), () => cancelJob(j.id), { small: true, variant: "ghost", icon: "x" }), { key: "job-" + j.id, class: "job-row" });
    row.querySelector(".row-main").appendChild(p);
    row._p = p;
    return row;
  }

  function drawJobsBox(active) {
    if (!jobsBox) return;
    if (!active.length) {
      const top = UI.topDialog();
      if (top && top.contains(jobsBox)) UI.closeTopDialog();
      return;
    }
    Motion.flip(jobsBox, () => {
      const rows = new Map(Array.from(jobsBox.children).map(n => [n.dataset.key, n]));
      const want = active.map(j => {
        const r = rows.get("job-" + j.id) || jobRow(j);
        const tx = jobText(j);
        r.querySelector(".row-title").textContent = tx.label;
        r.querySelector(".row-sub").textContent = tx.msg || " ";
        if (r._p) r._p.set(j.pct);
        return r;
      });
      Array.from(jobsBox.children).forEach(n => {
        if (!want.includes(n)) n.remove();
      });
      want.forEach((r, i) => {
        if (jobsBox.children[i] !== r) jobsBox.insertBefore(r, jobsBox.children[i] || null);
      });
    });
  }

  function showJobs() {
    jobsBox = UI.el("div", { class: "stack jobs-list" });
    drawJobsBox(lastJobs);
    UI.dialog({ title: t("jobs.title"), body: jobsBox, wide: true, onClose: () => { jobsBox = null; } });
  }

  function renderJobbar(jobs) {
    const bar = document.getElementById("jobbar");
    const active = jobs.filter(j => (j.state === "running" || j.state === "queued") && !PASSIVE_JOBS.has(j.type));
    lastJobs = active;
    drawJobsBox(active);
    const root = document.documentElement;
    if (!active.length) {
      root.classList.remove("has-jobbar");
      if (bar.hidden || bar.classList.contains("out")) return;
      const had = bar.contains(document.activeElement);
      bar.classList.add("out");
      setTimeout(() => {
        if (!bar.classList.contains("out")) return;
        bar.hidden = true;
        bar.classList.remove("out");
        UI.clear(bar);
        jobbar.id = 0;
        if (had) Nav.focusFirst();
      }, Motion.reduced() ? 0 : 200);
      return;
    }
    const j = active[active.length - 1];
    bar.classList.remove("out");
    if (jobbar.id !== j.id || bar.hidden) {
      const focus = bar.contains(document.activeElement) ? document.activeElement.dataset.k : null;
      jobbar.id = j.id;
      jobbar.title = UI.el("div", { class: "jobbar-title" });
      jobbar.msg = UI.el("div", { class: "muted jobbar-msg" });
      jobbar.prog = UI.progress(j.pct);
      jobbar.list = UI.iconButton("list", t("jobs.title"), showJobs, { variant: "ghost" });
      jobbar.list.dataset.k = "list";
      jobbar.cancel = UI.button(t("common.cancel"), () => cancelJob(j.id), { small: true, variant: "ghost", icon: "x" });
      jobbar.cancel.dataset.k = "cancel";
      UI.clear(bar).append(UI.el("div", { class: "jobbar-main" }, [jobbar.title, jobbar.msg, jobbar.prog]), jobbar.list, jobbar.cancel);
      bar.hidden = false;
      if (focus) {
        const back = focus === "list" && active.length > 1 ? jobbar.list : jobbar.cancel;
        back.focus({ preventScroll: true });
      }
    }
    const tx = jobText(j);
    const title = active.length > 1 ? t("jobs.count", { label: tx.label, n: active.length - 1 }) : tx.label;
    if (jobbar.title.textContent !== title) jobbar.title.textContent = title;
    if (jobbar.msg.textContent !== tx.msg) jobbar.msg.textContent = tx.msg;
    jobbar.msg.hidden = !tx.msg;
    jobbar.prog.set(j.pct);
    jobbar.list.hidden = active.length < 2;
    root.classList.add("has-jobbar");
    root.style.setProperty("--jobbar-h", bar.offsetHeight + "px");
  }

  function renderHints() {
    const key = (glyph, cls) => UI.el("span", { class: "key" + (cls ? " " + cls : ""), text: glyph });
    UI.clear(document.getElementById("hints")).append(
      UI.el("span", { class: "hint" }, [key("L1", "key-shoulder"), key("R1", "key-shoulder"), UI.el("span", { text: t("hint.pages") })]),
      UI.el("span", { class: "hint-grow" }),
      UI.el("span", { class: "hint" }, [key("\u2715", "key-glyph"), UI.el("span", { text: t("hint.select") })]),
      UI.el("span", { class: "hint" }, [key("\u25CB", "key-glyph key-circle"), UI.el("span", { text: t("hint.back") })])
    );
  }

  function login() {
    return new Promise(resolve => {
      const app = document.getElementById("app");
      app.hidden = true;
      const user = UI.input("", { autocomplete: "username", autocapitalize: "off", spellcheck: "false" });
      const pass = UI.input("", { type: "password", autocomplete: "current-password" });
      const submit = async () => {
        await API.post("/api/auth/login", { user: user.value.trim(), password: pass.value });
        wrap.remove();
        app.hidden = false;
        resolve();
      };
      pass.addEventListener("keydown", ev => {
        if (ev.key === "Enter") submit().catch(e => UI.toast(UI.errorText(e), "error"));
      });
      const wrap = UI.el("div", { class: "login" }, [UI.el("div", { class: "brand login-brand" }, [UI.el("img", { src: "/img/icon.svg", alt: "", width: "44", height: "44" }), UI.el("span", { text: t("app.name") })]), UI.card(t("login.title"), [
        UI.field(t("account.username"), user),
        UI.field(t("account.password"), pass),
        UI.button(t("login.submit"), submit, { variant: "primary", icon: "lock" })
      ], { icon: "lock" })]);
      document.body.insertBefore(wrap, app);
      Nav.focusFirst(wrap);
    });
  }

  async function logout() {
    await API.post("/api/auth/logout");
    location.reload();
  }

  async function start() {
    let pref = "auto";
    let auth = null;
    try {
      auth = await API.get("/api/auth");
    } catch (e) {
      auth = null;
    }
    await loadText(pref);
    Motion.init();
    if (auth && auth.required && !auth.session) {
      Nav.init({ back: () => null, prevTab: () => null, nextTab: () => null });
      await login();
    }
    let loaded = true;
    try {
      await refresh();
      pref = ctx.config.language;
    } catch (e) {
      loaded = false;
      pref = "auto";
    }
    if (pref !== "auto") await loadText(pref);
    document.getElementById("brand-name").textContent = t("app.name");
    renderHints();
    Nav.init({ back: () => back(), prevTab: () => step(-1), nextTab: () => step(1) });
    API.onJobs(renderJobbar);
    const hash = location.hash.replace("#", "");
    await show(hash || "home");
    startLive();
    if (!loaded) want(["*"]);
    window.addEventListener("hashchange", () => show(location.hash.replace("#", "")));
    window.__ps5tBack = () => back();
  }

  function back() {
    if (UI.closeTopDialog()) return true;
    const a = document.activeElement;
    if (a && (a.tagName === "INPUT" || a.tagName === "TEXTAREA" || a.tagName === "SELECT")) {
      a.blur();
      return true;
    }
    const view = visibleViews().find(v => v.id === currentId);
    if (view && typeof view.back === "function" && view.back()) return true;
    const tab = document.querySelector('.tab[aria-selected="true"]');
    const pointer = document.documentElement.classList.contains("pointer-mode");
    if (tab && !pointer && document.activeElement !== tab && tab.offsetParent !== null) {
      tab.focus();
      return true;
    }
    if (currentId && currentId !== "home") {
      show("home").then(() => {
        const t0 = document.querySelector('.tab[aria-selected="true"]');
        if (t0 && !pointer) t0.focus();
      });
      return true;
    }
    return false;
  }

  return { register, start, show, reload, refresh, locked, logout, back, applyLanguage, ctx, JOB_LABELS };
})();
