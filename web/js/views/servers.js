"use strict";

App.register({
  id: "servers",
  more: true,
  topics: ["toolbox", "remote", "auth", "config"],
  skeleton: { grid: [3, 5, 5, 3, 4] },
  key: "nav.servers",
  icon: "server",
  async render(root, ctx, life) {
    const el = UI.el;
    const [tb, rs] = await Promise.all([
      API.get("/api/toolbox").catch(() => ctx.toolbox || {}),
      API.get("/api/remote").catch(() => ({}))
    ]);
    if (!life.isCurrent()) return;
    const acct = ctx.account || {};
    const host = location.hostname || "PS5";
    const rerender = () => App.reload();

    const accountCard = UI.card(t("account.title"), acct.set
      ? el("dl", { class: "kv" }, [el("dt", { text: t("account.username") }), el("dd", { text: acct.user })])
      : el("p", { class: "muted", text: t("account.none") }), {
      icon: "key",
      badge: acct.set ? { text: t("account.ready"), kind: "ok" } : { text: t("account.missing"), kind: "warn" },
      actions: UI.menu([
        { key: acct.set ? "account.change" : "account.create", icon: "key", variant: acct.set ? undefined : "primary", action: () => editAccount(acct).then(ok => ok && rerender()) },
        { key: "account.remove", icon: "trash", variant: "danger", when: () => acct.set, action: () => removeAccount().then(ok => ok && rerender()) }
      ], ctx)
    });

    const ENABLE = { ftp: "servers.enable_ftp", ssh: "servers.enable_ssh" };
    const TITLE = { ftp: "servers.ftp", ssh: "servers.ssh" };
    const server = (kind, icon, scheme) => {
      const s = tb[kind] || {};
      const enabledKey = kind + "_enabled";
      const portKey = kind + "_port";
      const on = UI.toggle(ctx.config[enabledKey], { "aria-label": t(ENABLE[kind]), disabled: !acct.set });
      const port = UI.input(String(ctx.config[portKey]), { type: "number", min: "1024", max: "65535", inputmode: "numeric" });
      const save = async () => {
        const body = {};
        body[enabledKey] = on.checked;
        body[portKey] = Number(port.value) || ctx.config[portKey];
        ctx.config = await API.post("/api/config", body);
        UI.clean(port);
        UI.toast(t("common.saved"), "ok");
        rerender();
      };
      on.addEventListener("change", () => save().catch(e => {
        on.checked = !on.checked;
        UI.toast(UI.errorText(e), "error");
      }));
      const state = s.running ? { text: t("servers.running", { n: s.clients || 0 }), kind: "ok live" }
        : s.error ? { text: t("servers.error"), kind: "err" }
        : { text: t("common.off"), kind: "info" };
      const kv = [
        el("dt", { text: t("servers.address") }), el("dd", { class: "mono", text: scheme + "://" + host + ":" + (s.port || ctx.config[portKey]) })
      ];
      if (acct.set) kv.push(el("dt", { text: t("account.username") }), el("dd", { class: "mono", text: acct.user }));
      if (s.fingerprint) kv.push(el("dt", { text: t("servers.fingerprint") }), el("dd", { class: "mono", text: s.fingerprint }));
      if (s.error) kv.push(el("dt", { text: t("servers.last_error") }), el("dd", { text: UI.errorText({ key: s.error }) }));
      return UI.card(t(TITLE[kind]), [
        el("label", { class: "field field-inline" }, [el("span", { text: t(ENABLE[kind]) }), on]),
        acct.set ? null : el("p", { class: "muted", text: t("servers.needs_account") }),
        el("dl", { class: "kv kv-gap" }, kv),
        el("div", { class: "split" }, [el("div", { class: "grow" }, UI.field(t("servers.port"), port))])
      ], { icon, key: kind, badge: state, actions: UI.menu([{ key: "common.save", icon: "check", action: save }], ctx, { small: true }) });
    };

    const webAuth = UI.toggle(ctx.config.web_auth, { "aria-label": t("servers.web_login"), disabled: !acct.set });
    webAuth.addEventListener("change", () => API.post("/api/config", { web_auth: webAuth.checked }).then(c => {
      ctx.config = c;
      UI.toast(t("common.saved"), "ok");
    }).catch(e => {
      webAuth.checked = !webAuth.checked;
      UI.toast(UI.errorText(e), "error");
    }));
    const webCard = UI.card(t("servers.web"), [
      el("label", { class: "field field-inline" }, [el("span", { text: t("servers.web_login") }), webAuth]),
      el("dl", { class: "kv" }, [el("dt", { text: t("servers.address") }), el("dd", { class: "mono", text: location.origin })])
    ], {
      icon: "lock",
      actions: UI.menu([{ key: "login.logout", icon: "logout", when: () => ctx.config.web_auth && acct.set, action: () => App.logout() }], ctx, { small: true })
    });

    const REMOTE_STATE = {
      running: { key: "remote.state_running", kind: "ok live" },
      "needs-login": { key: "remote.state_login", kind: "warn" },
      "wait-approval": { key: "remote.state_approval", kind: "warn" },
      connecting: { key: "remote.state_connecting", kind: "info" },
      backoff: { key: "remote.state_connecting", kind: "info" },
      paused: { key: "remote.state_paused", kind: "info" },
      "signed-out": { key: "remote.state_signed_out", kind: "warn" }
    };
    const remoteOn = UI.toggle(ctx.config.remote_enabled, { "aria-label": t("remote.enable") });
    const remoteName = UI.input(ctx.config.remote_hostname || "", { autocapitalize: "off", spellcheck: "false", maxlength: "63" });
    const saveRemote = async () => {
      ctx.config = await API.post("/api/config", { remote_enabled: remoteOn.checked, remote_hostname: remoteName.value.trim() || "ps5-tools" });
      UI.clean(remoteName);
      UI.toast(t("common.saved"), "ok");
      if (remoteOn.checked) {
        const st = await API.get("/api/remote").catch(() => ({}));
        if (st.state !== "running") await Flows.remoteSignIn();
      }
      rerender();
    };
    remoteOn.addEventListener("change", () => saveRemote().catch(e => {
      remoteOn.checked = !remoteOn.checked;
      UI.toast(UI.errorText(e), "error");
    }));
    const rstate = REMOTE_STATE[rs.state];
    const remoteBadge = !ctx.config.remote_enabled ? { text: t("common.off"), kind: "info" }
      : rstate ? { text: t(rstate.key), kind: rstate.kind } : { text: t("remote.state_connecting"), kind: "info" };
    const rkv = [];
    if (rs.ip) rkv.push(el("dt", { text: t("remote.address") }), el("dd", { class: "mono", text: "http://" + rs.ip + ":" + ctx.config.http_port }));
    if (rs.name) rkv.push(el("dt", { text: t("remote.device") }), el("dd", { class: "mono", text: rs.name }));
    if (Array.isArray(rs.peers) && rs.state === "running") {
      const peerState = p => t(p.connected ? "remote.peer_connected" : p.online ? "remote.peer_online" : "remote.peer_offline");
      rkv.push(el("dt", { text: t("remote.devices") }), el("dd", {}, rs.peers.length
        ? rs.peers.map(p => el("div", { text: String(p.name || p.ip).split(".")[0] + " · " + peerState(p) }))
        : [el("span", { class: "muted", text: t("remote.devices_none") })]));
    }
    const remoteCard = UI.card(t("remote.title"), [
      el("label", { class: "field field-inline" }, [el("span", { text: t("remote.enable") }), remoteOn]),
      rkv.length ? el("dl", { class: "kv kv-gap" }, rkv) : null,
      UI.field(t("remote.name"), remoteName)
    ], {
      icon: "globe",
      badge: remoteBadge,
      actions: UI.menu([
        { key: "common.save", icon: "check", action: () => saveRemote().catch(e => UI.toast(UI.errorText(e), "error")) },
        { key: "remote.sign_in", icon: "key", when: () => ctx.config.remote_enabled && rs.state !== "running", action: () => Flows.remoteSignIn().then(rerender) },
        { key: "remote.sign_out", icon: "logout", variant: "danger", when: () => ctx.config.remote_enabled && rs.state === "running", action: async () => {
          if (!(await UI.confirm(t("remote.sign_out"), t("remote.sign_out_message"), "remote.sign_out", "danger"))) return;
          await API.post("/api/remote/logout");
          rerender();
        } }
      ], ctx, { small: true })
    });

    root.appendChild(el("div", { class: "grid" }, [accountCard, server("ftp", "folder", "ftp"), server("ssh", "terminal", "sftp"), webCard, remoteCard]));
  }
});

async function editAccount(acct) {
  const user = UI.input(acct.user || "", { autocomplete: "username", autocapitalize: "off", spellcheck: "false" });
  const current = UI.input("", { type: "password", autocomplete: "current-password" });
  const pass = UI.input("", { type: "password", autocomplete: "new-password" });
  const again = UI.input("", { type: "password", autocomplete: "new-password" });
  const ok = await UI.dialog({
    title: t(acct.set ? "account.change" : "account.create"),
    body: [
      UI.field(t("account.username"), user),
      acct.set ? UI.field(t("account.current"), current) : null,
      UI.field(t("account.password"), pass),
      UI.field(t("account.repeat"), again),
      UI.el("p", { class: "muted", text: t("account.rules") })
    ],
    actions: [{ key: "common.cancel", value: false }, { key: "common.save", variant: "primary", run: async () => {
      if (pass.value !== again.value) {
        UI.toast(t("account.mismatch"), "error");
        return false;
      }
      await API.post("/api/auth/account", { user: user.value.trim(), password: pass.value, current: current.value });
      return true;
    } }]
  });
  if (ok) UI.toast(t("common.saved"), "ok");
  return ok;
}

async function removeAccount() {
  const current = UI.input("", { type: "password", autocomplete: "current-password" });
  const ok = await UI.dialog({
    title: t("account.remove"),
    body: [UI.el("p", { text: t("account.remove_message") }), UI.field(t("account.current"), current)],
    actions: [{ key: "common.cancel", value: false }, { key: "account.remove", variant: "danger", run: async () => {
      await API.post("/api/auth/clear", { current: current.value });
      return true;
    } }]
  });
  if (ok) UI.toast(t("account.removed"), "ok");
  return ok;
}
