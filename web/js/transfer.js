"use strict";

const Transfer = (() => {
  const WORKERS = 3;
  const RETRIES = 5;
  const ORDER = { game: 0, update: 1, extra: 2 };
  const KINDS = { game: "transfer.kind_game", update: "transfer.kind_update", extra: "transfer.kind_extra" };
  let busy = 0;
  let picker = null;

  const onConsole = () => document.documentElement.classList.contains("console");
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  window.addEventListener("beforeunload", ev => {
    if (!busy) return;
    ev.preventDefault();
    ev.returnValue = "";
  });

  function left(seconds) {
    if (!isFinite(seconds) || seconds < 0) return "";
    if (seconds < 90) return t("transfer.left_s", { n: Math.max(1, Math.round(seconds)) });
    if (seconds < 5400) return t("transfer.left_min", { n: Math.round(seconds / 60) });
    return t("transfer.left_h", { n: (seconds / 3600).toFixed(1) });
  }

  function open(title, opts) {
    const o = Object.assign({ from: "globe", to: "gamepad" }, opts || {});
    const el = UI.el;
    const bar = UI.progress(0);
    const label = el("p", { class: "transfer-label" });
    const pct = el("span", { class: "transfer-pct", text: "0%" });
    const stats = [el("span"), el("span"), el("span")];
    const target = el("span", { class: "transfer-end" }, UI.icon(o.to));
    const scene = el("div", { class: "transfer-scene", "aria-hidden": "true" }, [
      el("span", { class: "transfer-end" }, UI.icon(o.from)),
      el("span", { class: "transfer-path" }, [el("i"), el("i"), el("i"), el("i")]),
      target
    ]);
    const seen = [];
    let shown = true;
    let cancel = null;
    const cancelled = new Promise(resolve => { cancel = resolve; });
    const actions = [{ key: "common.cancel", value: "cancel", icon: "x" }];
    if (o.background) actions.push({ key: "transfer.hide", value: "hide", variant: "primary" });
    const dlg = UI.dialog({ title, class: "transfer", body: [scene, el("div", { class: "transfer-head" }, [label, pct]), bar, el("div", { class: "upload-stats" }, stats)], actions }).then(v => {
      if (shown && (v === "cancel" || !o.background)) cancel();
      shown = false;
    });
    const speed = done => {
      const now = Date.now();
      seen.push([now, done]);
      while (seen.length > 2 && now - seen[0][0] > 5000) seen.shift();
      const span = now - seen[0][0];
      return span > 400 ? Math.max(0, (done - seen[0][1]) * 1000 / span) : 0;
    };
    const tick = (done, total, rate) => {
      const p = total ? done / total * 100 : 0;
      const v = rate === undefined ? speed(done) : rate;
      bar.set(p);
      pct.textContent = Math.floor(p) + "%";
      scene.classList.toggle("idle", !v);
      stats[0].textContent = t("files.progress_of", { done: UI.bytes(done), total: UI.bytes(total) });
      stats[1].textContent = v ? t("files.speed", { speed: UI.bytes(v) }) : "";
      stats[2].textContent = v && done < total ? left((total - done) / v) : "";
    };
    const art = url => {
      if (url) UI.clear(target).appendChild(el("img", { src: url, alt: "" }));
    };
    const close = ok => {
      if (!shown) return dlg;
      shown = false;
      scene.classList.add(ok ? "arrived" : "idle");
      return sleep(ok && !Motion.reduced() ? 700 : 0).then(() => {
        UI.closeTopDialog();
        return dlg;
      });
    };
    return { label, tick, art, close, cancelled };
  }

  async function serve(file, id, state) {
    let failures = 0;
    while (!state.stop) {
      try {
        const want = await API.get("/api/pkg/want?id=" + id);
        if (want.closed) return;
        if (want.off !== undefined) await API.put("/api/pkg/give?id=" + id + "&off=" + want.off, file.slice(want.off, want.off + want.len));
        failures = 0;
      } catch (e) {
        if (e.key === "error.not_found" || ++failures > RETRIES) return;
        await sleep(500 * failures);
      }
    }
  }

  async function session(source, run) {
    const file = source instanceof File ? source : null;
    const r = await API.post("/api/pkg/open", file ? { name: file.name, size: file.size } : { path: source });
    const state = { stop: false };
    const workers = file ? Array.from({ length: WORKERS }, () => serve(file, r.id, state)) : [];
    busy += file ? 1 : 0;
    try {
      return await run(r.id);
    } finally {
      state.stop = true;
      busy -= file ? 1 : 0;
      await API.post("/api/pkg/close?id=" + r.id).catch(() => null);
      await Promise.all(workers);
    }
  }

  function inspect(source) {
    return session(source, async id => {
      const info = await API.get("/api/pkg/info?id=" + id);
      if (info.icon) {
        const r = await fetch("/api/pkg/icon?id=" + id).catch(() => null);
        if (r && r.ok) info.art = URL.createObjectURL(await r.blob());
      }
      return Object.assign(info, { source });
    }).catch(e => ({ source, name: source instanceof File ? source.name : source.split("/").pop(), error: e.key || "error.unknown", size: source.size || 0 }));
  }

  function itemRow(it) {
    const kind = it.error ? "" : t(KINDS[it.kind]);
    const sub = it.error ? UI.errorText({ key: it.error }) : [kind, it.version, UI.bytes(it.size)].filter(Boolean).join(" · ");
    const badge = it.error ? UI.badge(t("transfer.skipped"), "err")
      : it.running ? UI.badge(t("saves.running"), "warn")
        : it.installed && it.kind === "game" ? UI.badge(t("transfer.replaces"), "warn") : null;
    const media = it.art ? UI.el("img", { class: "thumb", src: it.art, alt: "" }) : UI.thumb(it.title || "", it.name);
    return UI.row(it.name, sub, badge ? [badge] : null, { media, key: it.name + it.size });
  }

  async function review(items) {
    const good = items.filter(i => !i.error);
    const need = good.reduce((n, i) => n + i.size, 0);
    const free = good.length ? good[0].free : 0;
    const full = need > free;
    const body = [UI.el("div", { class: "stack" }, items.map(itemRow))];
    if (good.length) body.push(UI.el("p", { class: full ? "notice notice-warn" : "muted", text: t(full ? "transfer.too_big" : "transfer.space", { need: UI.bytes(need), free: UI.bytes(free) }) }));
    const actions = [{ key: "common.cancel", value: false }];
    if (good.length && !full) actions.push({ key: "transfer.install", value: true, variant: "primary", icon: "download" });
    return (await UI.dialog({ title: t("transfer.title"), wide: true, body, actions })) === true ? good : [];
  }

  function follow(box, id, name) {
    box.cancelled.then(() => API.post("/api/jobs/cancel", { id }).catch(() => null));
    return API.watch(id, j => {
      box.label.textContent = I18N.has(j.msg) ? t(j.msg, { detail: name }) : name;
      if (j.total) box.tick(j.done, j.total, j.rate);
    }).then(job => {
      if (job.state !== "done") throw new API.ApiError(job.error || "error.unknown");
      return job.result;
    });
  }

  async function move(o) {
    const box = open(o.title, { from: o.from, to: o.to, background: true });
    box.label.textContent = o.name;
    if (o.art) box.art(o.art);
    let ok = false;
    try {
      const r = await API.post(o.path, o.body);
      const res = await follow(box, r.job, o.name);
      box.label.textContent = o.name;
      box.tick(o.size, o.size, 0);
      ok = true;
      UI.toast(o.done(res), "ok");
    } catch (e) {
      UI.toast(o.name + ": " + UI.errorText(e), e.key === "error.cancelled" ? "info" : "error");
    }
    await box.close(ok);
    await App.reload();
  }

  async function installOne(it, n, count) {
    const box = open(count > 1 ? t("transfer.title_n", { n, count }) : t("transfer.title"), { from: it.source instanceof File ? "upload" : "folder", background: true });
    box.label.textContent = it.name;
    box.art(it.art);
    let ok = false;
    try {
      await session(it.source, async id => {
        const r = await API.post("/api/pkg/install?id=" + id);
        await follow(box, r.job, it.name);
      });
      box.tick(it.size, it.size, 0);
      ok = true;
      UI.toast(t("transfer.installed", { name: it.name }), "ok");
    } catch (e) {
      UI.toast(it.name + ": " + UI.errorText(e), e.key === "error.cancelled" ? "info" : "error");
    }
    await box.close(ok);
    return ok;
  }

  async function install(sources) {
    const items = [];
    for (const s of sources) items.push(await inspect(s));
    items.sort((a, b) => (ORDER[a.kind] || 0) - (ORDER[b.kind] || 0));
    try {
      const list = await review(items);
      for (let i = 0; i < list.length; i++) if (!(await installOne(list[i], i + 1, list.length))) break;
      if (list.length) await App.reload();
    } finally {
      items.forEach(i => i.art && URL.revokeObjectURL(i.art));
    }
  }

  function pick() {
    if (!picker) {
      picker = UI.el("input", { type: "file", multiple: "", hidden: "" });
      picker.addEventListener("change", () => {
        const files = Array.from(picker.files || []);
        picker.value = "";
        if (files.length) install(files).catch(e => UI.toast(UI.errorText(e), "error"));
      });
      document.body.appendChild(picker);
    }
    picker.click();
  }

  return { open, install, move, pick, onConsole };
})();
