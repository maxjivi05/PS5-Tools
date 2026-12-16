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
    "payloads.check": "jobtype.payloads_check",
    "payloads.update": "jobtype.payloads_update",
    "payloads.rollback": "jobtype.payloads_rollback",
    "payloads.load": "jobtype.payloads_load",
    "autoload.setup": "jobtype.autoload_setup",
    "autoload.self": "jobtype.autoload_self",
    "boot.autoload": "jobtype.autoload_setup",
    "tile.install": "jobtype.tile_install",
    "tile.remove": "jobtype.tile_remove",
    "payloads.versions": "jobtype.payloads_versions",
    "payloads.auto": "jobtype.payloads_auto",
    "payloads.boot_autoload": "jobtype.payloads_boot_autoload",
    "payloads.send": "jobtype.payloads_load",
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

  function register(view) {
    views.push(view);
  }

  async function refresh() {
    const [status, config] = await Promise.all([API.get("/api/status"), API.get("/api/config")]);
    ctx.status = status;
    ctx.config = config;
    ctx.console = !!status.console;
    ctx.elfldr = !!status.elfldr;
    ctx.running = status.running || [];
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

  function renderFoot() {
    const foot = UI.clear(document.getElementById("side-foot"));
    const acct = ctx.account || {};
    if (!(ctx.config && ctx.config.web_auth && acct.set)) return;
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
      }, [UI.icon(v.icon), UI.el("span", { text: t(v.key) })])))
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
    if (opts && opts.live) return draw(id, opts);
    opening++;
    try {
      return await draw(id, opts);
    } finally {
      opening--;
    }
  }

  async function draw(id, opts) {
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
    const page = UI.el("div", { class: "page" });
    const actions = UI.el("div", { class: "menu-host" });
    const retitle = () => Motion.retitle(document.getElementById("page-title"), t(view.key));
    if (!switching) retitle();
    document.title = t(view.key) + " · " + t("app.name");
    const pa = document.getElementById("page-actions");
    const cached = switching ? kept.get(view.id) : null;
    let shownAt = 0;
    if (cached) {
      retitle();
      pa.replaceChildren(...cached.actions);
      Motion.swap(host, cached.page, dir);
      shownAt = performance.now();
    }
    let skeletonShown = false;
    const skel = switching && !cached ? setTimeout(() => {
      if (token !== renderToken) return;
      skeletonShown = true;
      retitle();
      Motion.swap(host, Motion.skeleton(), dir);
    }, 140) : null;
    try {
      await view.render(page, ctx, {
        isCurrent: () => token === renderToken,
        actions: node => {
          if (token === renderToken && node) actions.appendChild(node);
        }
      });
    } catch (e) {
      if (token === renderToken) page.appendChild(UI.card(t("error.title"), UI.el("p", { text: UI.errorText(e) })));
    }
    clearTimeout(skel);
    if (token !== renderToken) return;
    if (cached) {
      await settle(shownAt);
      if (token !== renderToken) return;
    }
    retitle();
    const fresh = Array.from(actions.childNodes);
    if (opts && opts.live) {
      swapLive(host, page, pa, fresh);
      kept.set(view.id, { page: host.firstElementChild, actions: Array.from(pa.childNodes) });
      return;
    }
    kept.set(view.id, { page, actions: fresh });
    const focusWasInside = host.contains(document.activeElement);
    pa.replaceChildren(...fresh);
    if (cached) {
      const y = window.scrollY;
      host.replaceChildren(page);
      window.scrollTo(0, y);
      if (focusWasInside && !(opts && opts.keepFocus)) Nav.focusFirst(page);
      return;
    }
    if (switching) {
      pa.classList.remove("actions-in");
      void pa.offsetWidth;
      pa.classList.add("actions-in");
    }
    Motion.swap(host, page, skeletonShown ? 0 : dir);
    if (skeletonShown) page.classList.add("page-fade");
    if (switching) Motion.countUp(page);
    if (!(opts && opts.keepFocus)) Nav.focusFirst(page);
  }

  const FOCUSABLE = "button, input, select, textarea, a[href], [data-nav]";

  function swapLive(host, page, pa, fresh) {
    const old = host.firstElementChild;
    const sameActions = pa.childNodes.length === fresh.length && fresh.every((n, i) => n.outerHTML === pa.childNodes[i].outerHTML);
    if (old && old.innerHTML === page.innerHTML && sameActions) return;
    const active = document.activeElement;
    const inPage = old && old.contains(active);
    const index = inPage ? Array.from(old.querySelectorAll(FOCUSABLE)).indexOf(active) : -1;
    const y = window.scrollY;
    page.className = old ? old.className.replace(/\bpage-fade\b/, "").trim() : page.className;
    host.replaceChildren(page);
    if (!sameActions) pa.replaceChildren(...fresh);
    window.scrollTo(0, y);
    if (index >= 0) {
      const target = page.querySelectorAll(FOCUSABLE)[index];
      if (target) target.focus({ preventScroll: true });
    }
  }

  const PASSIVE_JOBS = new Set(["games.scan", "saves.scan", "cloud.list", "payloads.versions", "payloads.check"]);
  const LIVE_MS = 5000;
  let liveSig = "";
  let liveRunning = false;
  let liveForce = false;
  let liveAt = 0;
  let offline = false;
  let activeJobs = new Map();
  let shownLang = null;

  function signature() {
    return JSON.stringify([Object.assign({}, ctx.status, { busy: 0 }), ctx.config]);
  }

  function interacting() {
    if (UI.topDialog()) return true;
    const host = document.getElementById("view");
    const a = document.activeElement;
    if (a && host.contains(a) && a.matches("input:not([type=checkbox]):not([type=radio]), textarea, select, [contenteditable]")) return true;
    return !!document.querySelector('[aria-expanded="true"]');
  }

  async function live(force) {
    if (force) liveForce = true;
    if (liveRunning || opening || document.hidden || !currentId) return;
    liveRunning = true;
    try {
      try {
        await refresh();
      } catch (e) {
        offline = true;
        return;
      }
      const sig = signature();
      const view = visibleViews().find(v => v.id === currentId);
      const due = !!(view && view.liveMs && performance.now() - liveAt >= view.liveMs);
      if (!(liveForce || offline || due || sig !== liveSig)) return;
      if (interacting() || opening) return;
      liveForce = false;
      offline = false;
      liveSig = sig;
      liveAt = performance.now();
      const lang = ctx.config && ctx.config.language;
      if (lang && lang !== shownLang) {
        await loadText(lang).catch(() => null);
        shownLang = lang;
        document.getElementById("brand-name").textContent = t("app.name");
        renderHints();
      }
      await show(currentId, { keepFocus: true, live: true });
    } finally {
      liveRunning = false;
    }
  }

  function watchJobs(jobs) {
    const now = new Map(jobs.filter(j => j.state === "running" || j.state === "queued").map(j => [j.id, j.type]));
    let finished = false;
    activeJobs.forEach((type, id) => {
      if (!now.has(id) && !PASSIVE_JOBS.has(type)) finished = true;
    });
    activeJobs = now;
    if (finished) live(true);
  }

  function startLive() {
    shownLang = ctx.config && ctx.config.language;
    liveSig = signature();
    liveAt = performance.now();
    API.onJobs(watchJobs);
    setInterval(() => live(false), LIVE_MS);
    document.addEventListener("visibilitychange", () => {
      if (!document.hidden) live(true);
    });
  }

  function repaintAfterJailbreak() {
    const q = new URLSearchParams(location.search);
    if (!q.has("jb")) return;
    q.delete("jb");
    history.replaceState(null, "", location.pathname + (q.toString() ? "?" + q : "") + location.hash);
    setTimeout(() => location.reload(), 1200);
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

  async function reload(opts) {
    await refresh().catch(() => null);
    await show(currentId, opts);
  }

  function step(delta) {
    const list = visibleViews();
    const i = Math.max(0, list.findIndex(v => v.id === currentId));
    const next = list[(i + delta + list.length) % list.length];
    show(next.id).then(() => {
      const tab = document.querySelector('.tab[aria-selected="true"]');
      if (tab) tab.focus();
    });
  }

  function renderJobbar(jobs) {
    const bar = document.getElementById("jobbar");
    const active = jobs.filter(j => j.state === "running" || j.state === "queued");
    if (!active.length) {
      bar.hidden = true;
      UI.clear(bar);
      return;
    }
    const j = active[active.length - 1];
    bar.hidden = false;
    UI.clear(bar);
    const label = t(JOB_LABELS[j.type] || "jobtype.generic");
    const msg = I18N.has(j.msg) ? t(j.msg, { detail: j.detail }) : "";
    const p = UI.progress(j.pct);
    bar.appendChild(UI.el("div", { class: "stack grow", style: "flex:1;gap:4px" }, [
      UI.el("div", { text: active.length > 1 ? t("jobs.count", { label, n: active.length }) : label }),
      msg ? UI.el("div", { class: "muted", text: msg }) : null,
      p
    ]));
    bar.appendChild(UI.button(t("common.cancel"), () => API.post("/api/jobs/cancel", { id: j.id }), { small: true, variant: "ghost", icon: "x" }));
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
    try {
      await refresh();
      pref = ctx.config.language;
    } catch (e) {
      pref = "auto";
    }
    if (pref !== "auto") await loadText(pref);
    document.getElementById("brand-name").textContent = t("app.name");
    renderHints();
    Nav.init({ back: () => {
      const tab = document.querySelector('.tab[aria-selected="true"]');
      if (tab) tab.focus();
    }, prevTab: () => step(-1), nextTab: () => step(1) });
    API.onJobs(renderJobbar);
    API.poll();
    const hash = location.hash.replace("#", "");
    await show(hash || "home");
    repaintAfterJailbreak();
    startLive();
    window.addEventListener("hashchange", () => show(location.hash.replace("#", "")));
    window.__ps5tBack = () => {
      if (UI.closeTopDialog()) return true;
      if (currentId && currentId !== "home") {
        show("home");
        return true;
      }
      return false;
    };
  }

  return { register, start, show, reload, refresh, logout, ctx, JOB_LABELS };
})();
