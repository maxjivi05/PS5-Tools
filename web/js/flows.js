"use strict";

const Flows = (() => {
  const el = UI.el;

  const ISSUES = "https://github.com/maxjivi05/PS5-Tools/issues/new?template=bug_report.yml";

  function appBridge() {
    const app = window.PS5ToolsApp;
    return app && typeof app.openDeviceLogin === "function" ? app : null;
  }

  function openPage(url, code) {
    if (document.documentElement.classList.contains("console")) return null;
    const app = appBridge();
    if (app) return el("button", { class: "btn btn-primary", type: "button", "data-nav": "", onclick: () => app.openDeviceLogin(url, code) }, [UI.icon("link"), el("span", { text: t("signin.open_page") })]);
    return el("a", { class: "btn btn-primary", href: url, target: "_blank", rel: "noopener", "data-nav": "" }, [UI.icon("link"), el("span", { text: t("signin.open_page") })]);
  }

  async function signIn(opts) {
    const o = Object.assign({ link: "/api/cloud/link", status: "/api/cloud/status", title: "signin.title", done: "signin.done" }, opts || {});
    const r = await API.post(o.link);
    const jobId = r.job;
    let finished = false;
    let timer = null;
    const box = el("div", { class: "signin" }, el("p", { class: "muted", text: t("signin.waiting_code") }));
    const result = API.watch(jobId).then(j => {
      finished = true;
      return j;
    });
    const update = async () => {
      timer = null;
      if (finished) return;
      let st = null;
      try {
        st = await API.get(o.status);
      } catch (e) {
        st = null;
      }
      if (st && st.link && !box.dataset.code) {
        box.dataset.code = st.link.user_code;
        UI.clear(box);
        const url = st.link.verification_url;
        box.appendChild(QR.svg(url, t("signin.qr_label")));
        const remaining = el("p", { class: "muted" });
        const tick = () => {
          const left = Math.max(0, st.link.expires - Math.floor(Date.now() / 1000));
          remaining.textContent = t("signin.expires_in", { min: Math.ceil(left / 60) });
        };
        tick();
        box.appendChild(el("div", { class: "signin-steps" }, [
          el("p", { text: t("signin.step_scan") }),
          el("p", { class: "mono", text: url }),
          openPage(url, st.link.user_code),
          el("p", { text: t("signin.step_code") }),
          el("div", { class: "code-big", text: st.link.user_code, "data-nav": "", tabindex: "0" }),
          remaining
        ]));
        box._tick = setInterval(tick, 15000);
        if (appBridge()) appBridge().openDeviceLogin(url, st.link.user_code);
      }
      if (!finished) timer = setTimeout(update, 1500);
    };
    update();
    const dialogDone = UI.dialog({
      title: t(o.title),
      body: box,
      wide: true,
      actions: [{ key: "common.cancel", value: "cancel", icon: "x" }],
      onClose: () => {
        if (timer) clearTimeout(timer);
        if (box._tick) clearInterval(box._tick);
      }
    });
    const winner = await Promise.race([result.then(j => ({ job: j })), dialogDone.then(v => ({ closed: v }))]);
    if (winner.closed !== undefined) {
      if (!finished) await API.post("/api/jobs/cancel", { id: jobId }).catch(() => null);
      return false;
    }
    UI.closeTopDialog();
    if (winner.job.state === "done") {
      UI.toast(t(o.done), "ok");
      await App.reload();
      return true;
    }
    UI.toast(UI.errorText({ key: winner.job.error }), "error");
    return false;
  }

  function phoneCode() {
    return new Promise(resolve => {
      window.__ps5tGoogle = (code, error) => {
        window.__ps5tGoogle = null;
        resolve({ code, error });
      };
      window.PS5ToolsApp.googleSignIn();
    });
  }

  async function googleSignIn() {
    const st = await API.get("/api/cloud/status");
    const cfg = await API.get("/api/config");
    const device = !!(cfg.gdrive_client_id && cfg.gdrive_client_secret_set);
    const app = window.PS5ToolsApp;
    if (st.phone_signin && app && (typeof app.googleReady !== "function" || app.googleReady())) {
      const r = await phoneCode();
      if (!r.code) {
        if (r.error !== "cancelled") UI.toast(t("error.phone_signin"), "error");
        return false;
      }
      await API.runJob("/api/cloud/link-code", { code: r.code });
      UI.toast(t("signin.done"), "ok");
      await App.reload();
      return true;
    }
    if (device) return signIn();
    const go = await UI.dialog({
      title: t("signin.title"),
      body: el("p", { text: t(st.phone_signin ? "signin.need_client_or_app" : "error.no_client_id") }),
      actions: [{ key: "common.cancel", value: false }, { key: "home.configure_cloud", value: true, variant: "primary", icon: "settings" }]
    });
    if (go) App.show("settings");
    return false;
  }

  async function signOut() {
    if (!(await UI.confirm(t("signout.title"), t("signout.message"), "signout.confirm", "danger"))) return;
    await API.runJob("/api/cloud/unlink");
    UI.toast(t("signout.done"), "ok");
    await App.reload();
  }

  async function backup(user, title, force) {
    const res = await API.runJob("/api/cloud/backup", { user: user || "", title: title || "", force: !!force });
    const up = (res && res.uploaded) ? res.uploaded.length : 0;
    const skipped = (res && res.skipped_running) ? res.skipped_running.length : 0;
    UI.toast(skipped ? t("backup.done_skipped", { n: up, s: skipped }) : t("backup.done", { n: up }), "ok");
    return res;
  }

  const DECLINED = {};

  async function runConfirmed(path, body, guard, onProgress) {
    try {
      return await API.runJob(path, body, onProgress);
    } catch (e) {
      if (!e || ![].concat(guard.error).includes(e.key)) throw e;
      if (!(await UI.confirm(guard.title, guard.message || t(e.key), guard.ok, "danger"))) return DECLINED;
      return await API.runJob(path, Object.assign({}, body, guard.retry), onProgress);
    }
  }

  async function restore(user, title, fileId, label, dest) {
    const app = user === "homebrew";
    const name = label || title;
    const ok = await UI.confirm(t(app ? "restore.homebrew_title" : "restore.title"), t(app ? "restore.homebrew_message" : "restore.message", { title: name }), "restore.confirm", "danger");
    if (!ok) return false;
    const res = await runConfirmed("/api/cloud/restore", { user, title, file_id: fileId || "", dest: dest || "" }, {
      error: "error.save_other_user", title: t("restore.other_title"), message: t("restore.other_message", { title: name }),
      ok: "restore.confirm", retry: { other_user: true }
    });
    if (res === DECLINED) return false;
    UI.toast(t("restore.done", { title: name }), "ok");
    return true;
  }

  async function sendGuarded(path, body, name, done) {
    const res = await runConfirmed(path, body, {
      error: "error.already_loaded_this_boot", title: t("payloads.reload_title"), message: t("payloads.reload_message", { name }),
      ok: "payloads.load", retry: { force: true }
    });
    if (res === DECLINED) return false;
    UI.toast(t(done || "payloads.sent", { name }), "ok");
    return true;
  }

  function loadPayload(id, name) {
    return sendGuarded("/api/payloads/load", { id }, name || id);
  }

  async function relapseSetup() {
    const preview = await API.get("/api/autoload/preview");
    if (!preview.ok) {
      const msg = preview.missing ? t("autoload.missing", { id: preview.missing }) : UI.errorText({ key: preview.error });
      UI.toast(msg, "error");
      return false;
    }
    const ok = await UI.dialog({
      title: t("autoload.confirm_title"),
      body: [el("p", { text: t("autoload.confirm_message") }), el("pre", { class: "code", text: preview.text })],
      actions: [{ key: "common.cancel", value: false }, { key: "autoload.write", value: true, variant: "primary", icon: "rocket" }]
    });
    if (!ok) return false;
    if ((await runBoot("/api/autoload/setup", {}, "kstuff")) === DECLINED) return false;
    UI.toast(t("autoload.done"), "ok");
    return true;
  }

  function runBoot(path, body, name, onProgress) {
    return runConfirmed(path, body, {
      error: ["error.kernel_unproven", "error.kernel_crashed"], title: t("guard.boot_title", { name }), ok: "guard.boot_add", retry: { confirm: true }
    }, onProgress);
  }

  async function autoloadSwitch(id, name, on) {
    return (await runBoot("/api/autoload/toggle", { id, on }, name)) !== DECLINED;
  }

  function guardNotice(state, rerender) {
    const n = state && state.notice;
    if (!n) return null;
    const suspect = n.kind === "suspect";
    const act = (key, action, icon) => UI.button(t(key), () => API.runJob("/api/guard", { action }).then(rerender), { small: true, icon });
    return el("div", { class: "notice notice-warn split", "data-key": "guard" }, [
      el("span", { class: "grow", text: t(suspect ? "guard.suspect" : n.removed ? "guard.removed" : "guard.crashed", { name: [n.name, n.version].filter(Boolean).join(" ") }) }),
      suspect ? act("guard.take_off", "remove", "trash") : n.removed ? act("guard.put_back", "restore", "undo") : null,
      act(suspect ? "guard.keep" : "guard.dismiss", "dismiss", suspect ? "check" : "x")
    ]);
  }

  function backupNotice(cloud, onSaves) {
    if (!cloud || !cloud.failing_since) return null;
    return el("div", { class: "notice notice-warn split", "data-key": "backup-failing" }, [
      el("span", { class: "grow", text: t("saves.failing_since", { when: UI.when(cloud.failing_since) }) + " " + UI.errorText({ key: cloud.last_error }) }),
      onSaves ? null : UI.button(t("saves.open"), () => App.show("saves"), { small: true, icon: "cloud" })
    ]);
  }

  function githubSignIn() {
    return signIn({ link: "/api/github/link", status: "/api/github", title: "github.signin_title", done: "github.signed_in" });
  }

  async function githubToken() {
    const tok = UI.input("", { type: "password", autocomplete: "off", autocapitalize: "off", spellcheck: "false", placeholder: "ghp_…" });
    const ok = await UI.dialog({
      title: t("github.token_title"),
      body: [UI.el("p", { class: "muted", text: t("github.token_hint") }), UI.field(t("github.token_label"), tok)],
      actions: [
        { key: "common.cancel", value: false },
        { key: "common.save", variant: "primary", run: async () => {
          await API.runJob("/api/github/token", { token: tok.value.trim() });
          return true;
        } }
      ]
    });
    if (ok) {
      UI.toast(t("github.signed_in"), "ok");
      await App.reload();
    }
  }

  async function githubSignOut() {
    if (!(await UI.confirm(t("github.signout_title"), t("github.signout_message"), "signout.confirm", "danger"))) return;
    await API.post("/api/github/unlink");
    UI.toast(t("signout.done"), "ok");
    await App.reload();
  }

  async function restart(kind) {
    const self = kind === "self";
    const ok = await UI.confirm(t(self ? "restart.self_title" : "restart.console_title"), t(self ? "restart.self_message" : "restart.console_message"),
      self ? "restart.self" : "restart.console", self ? "primary" : "danger");
    if (!ok) return false;
    const boot = () => fetch("/api/changes?wait=0", { cache: "no-store" }).then(r => (r.ok ? r.json() : { boot: r.status === 401 ? "" : null })).then(r => r.boot, () => null);
    const before = self ? await boot() : null;
    await API.post(self ? "/api/system/restart" : "/api/system/reboot");
    if (!self) {
      UI.toast(t("restart.console_done"), "ok");
      return true;
    }
    UI.toast(t("restart.self_wait"), "info");
    await new Promise(r => setTimeout(r, 2500));
    for (let i = 0; i < 60; i++) {
      const now = await boot();
      if (now !== null && now !== before) break;
      await new Promise(r => setTimeout(r, 500));
    }
    location.reload();
    return true;
  }

  async function remoteSignIn() {
    const box = el("div", { class: "signin" }, el("p", { class: "muted", text: t("remote.waiting_link") }));
    let timer = null;
    let closed = false;
    let shown = "";
    let resolveDone;
    const done = new Promise(r => { resolveDone = r; });
    const poll = async () => {
      timer = null;
      let st = null;
      try {
        st = await API.get("/api/remote");
      } catch (e) {
        st = null;
      }
      if (closed) return;
      if (st && st.state === "running") {
        resolveDone(true);
        return;
      }
      if (st && st.login_url && st.login_url !== shown) {
        shown = st.login_url;
        UI.clear(box);
        box.appendChild(QR.svg(shown, t("signin.qr_label")));
        box.appendChild(el("div", { class: "signin-steps" }, [
          el("p", { text: t("remote.step_open") }),
          el("p", { class: "mono", text: shown }),
          openPage(shown)
        ]));
      }
      timer = setTimeout(poll, 1500);
    };
    poll();
    const dialogDone = UI.dialog({
      title: t("remote.sign_in"),
      body: box,
      wide: true,
      actions: [{ key: "common.cancel", value: false, icon: "x" }],
      onClose: () => {
        closed = true;
        if (timer) clearTimeout(timer);
        timer = null;
      }
    });
    const ok = await Promise.race([done, dialogDone.then(() => false)]);
    if (timer) clearTimeout(timer);
    if (ok) {
      UI.closeTopDialog();
      UI.toast(t("remote.connected"), "ok");
    }
    return ok;
  }

  async function saveLogs() {
    const path = "/api/debug/export";
    const app = window.PS5ToolsApp;
    if (app && typeof app.shareFile === "function") {
      const shared = new Promise(resolve => { window.__ps5tShared = resolve; });
      app.shareFile(path);
      if (!(await shared)) throw new API.ApiError("debug.share_failed");
      return;
    }
    const link = el("a", { href: path, download: "" });
    let blob = "";
    if (!app) {
      const r = await fetch(path, { cache: "no-store" }).catch(() => null);
      if (!r || !r.ok) throw new API.ApiError("debug.share_failed");
      const name = /filename="([^"]+)"/.exec(r.headers.get("Content-Disposition") || "");
      blob = URL.createObjectURL(await r.blob());
      link.href = blob;
      link.download = name ? name[1] : "PS5-Tools-logs.zip";
    }
    document.body.appendChild(link);
    link.click();
    link.remove();
    if (blob) setTimeout(() => URL.revokeObjectURL(blob), 60000);
    UI.toast(t("debug.saved"), "ok");
  }

  async function shareLogs() {
    if (document.documentElement.classList.contains("console")) {
      const { url } = await API.get("/api/debug");
      if (!url) throw new API.ApiError("error.offline");
      return UI.dialog({
        title: t("debug.share"),
        wide: true,
        body: el("div", { class: "signin" }, [
          QR.svg(url, t("signin.qr_label")),
          el("div", { class: "signin-steps" }, [el("p", { text: t("debug.address") }), el("p", { class: "mono", text: url })])
        ])
      });
    }
    const go = await UI.dialog({
      title: t("debug.share"),
      body: [
        el("p", { text: t("debug.private") }),
        el("a", { class: "btn", href: ISSUES, target: "_blank", rel: "noopener", "data-nav": "" }, [UI.icon("link"), el("span", { text: t("debug.report") })])
      ],
      actions: [{ key: "common.cancel", value: false }, { key: "debug.share", value: true, variant: "primary", icon: "upload" }]
    });
    if (go === true) await saveLogs();
  }

  return { shareLogs, signIn, googleSignIn, githubSignIn, githubToken, githubSignOut, signOut, backup, restore, loadPayload, relapseSetup, autoloadSwitch, runBoot, DECLINED, guardNotice, backupNotice, restart, remoteSignIn, sendGuarded };
})();
