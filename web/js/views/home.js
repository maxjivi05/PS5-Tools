"use strict";

App.register({
  id: "home",
  liveMs: 15000,
  key: "nav.home",
  icon: "home",
  async render(root, ctx, life) {
    const el = UI.el;
    const st = ctx.status || {};
    const cloud = st.cloud || {};
    const tb = ctx.toolbox || {};
    const [payloads, places, recent] = await Promise.all([
      API.get("/api/payloads").catch(() => ({ sources: [] })),
      API.get("/api/fs/places").catch(() => ({ places: [] })),
      Accounts.recentCard(ctx, 5)
    ]);
    if (!life.isCurrent()) return;
    const installed = payloads.sources.filter(s => s.current);
    const updates = installed.filter(s => s.latest && s.latest !== "url" && s.latest !== s.current.version);
    const storage = places.places.find(p => p.path === "/data") || places.places[0];
    const running = ["ftp", "ssh"].filter(k => tb[k] && tb[k].running).length;

    const stat = (icon, value, label, kind, go) => el("button", { type: "button", class: "stat-tile stat-" + kind, onclick: go }, [
      UI.icon(icon),
      el("span", { class: "stat" }, [el("span", { class: "stat-value", text: value }), el("span", { class: "stat-label", text: label })])
    ]);
    const app = window.PS5ToolsApp;
    if (app && typeof app.hasRemotePlay === "function" && app.hasRemotePlay()) {
      root.appendChild(el("div", { class: "play-hero" }, UI.button(t("home.remote_play"), () => app.remotePlay(), { icon: "gamepad", variant: "primary" })));
    }
    root.appendChild(el("div", { class: "stats" }, [
      stat("chip", ctx.elfldr ? t("status.online") : t("status.offline"), t("home.elfldr"), ctx.elfldr ? "ok" : "err", () => App.show("payloads")),
      stat("cloud", ctx.linked ? (cloud.enabled ? t("saves.every", { n: cloud.interval_min }) : t("common.off")) : t("status.not_linked"), t("saves.auto"),
        ctx.linked ? "ok" : "warn", () => App.show("saves")),
      stat("download", updates.length ? String(updates.length) : t("payloads.up_to_date"), t("home.updates"), updates.length ? "warn" : "ok", () => App.show("payloads")),
      stat("server", t("home.servers_n", { n: running }), t("nav.servers"), running ? "ok" : "info", () => App.show("servers")),
      storage && storage.total ? stat("folder", UI.bytes(storage.free), t("home.free_space"), storage.free / storage.total < 0.1 ? "warn" : "info", () => App.show("files")) : null
    ]));

    const quick = installed.filter(s => s.loadable).map(s => ({
      key: "home.load_named", args: { name: s.name }, icon: "play", action: () => Flows.loadPayload(s.id, s.name), when: c => c.elfldr
    }));
    quick.push({ key: "payloads.update_all", args: { n: updates.length }, icon: "download", variant: "primary", when: () => updates.length > 0,
      action: () => App.show("payloads") });
    quick.push({ key: "home.relapse_setup", icon: "rocket", when: () => installed.length > 0, action: () => Flows.relapseSetup() });
    const payloadBody = installed.length
      ? installed.map(s => UI.row(s.name, t("payloads.installed_version", { v: s.current.version }),
        updates.includes(s) ? UI.badge(t("payloads.update_available"), "warn") : UI.badge(t("payloads.up_to_date"), "ok")))
      : UI.empty(t("home.no_payloads"));
    const payloadCard = UI.card(t("home.payloads"), payloadBody, { icon: "chip", actions: UI.menu(quick, ctx, { small: true }) });

    const backupCard = UI.card(t("home.cloud"), el("dl", { class: "kv" }, [
      el("dt", { text: t("saves.last_run") }), el("dd", { text: UI.when(cloud.last_run) }),
      cloud.enabled && ctx.linked ? el("dt", { text: t("saves.next_run") }) : null,
      cloud.enabled && ctx.linked ? el("dd", { text: UI.when(cloud.next_due) }) : null,
      cloud.last_error ? el("dt", { text: t("saves.last_error") }) : null,
      cloud.last_error ? el("dd", { text: UI.errorText({ key: cloud.last_error }) }) : null
    ]), {
      icon: "cloud",
      actions: UI.menu([
        { key: "home.configure_cloud", icon: "settings", action: () => App.show("settings"), when: c => !c.configured },
        { key: "saves.signin", icon: "link", variant: "primary", action: () => Flows.googleSignIn(), when: c => c.configured && !c.linked },
        { key: "saves.backup_now", icon: "upload", variant: "primary", action: () => Flows.backup().then(() => App.reload({ keepFocus: true })), when: c => c.linked }
      ], ctx, { small: true })
    });

    const srv = k => (tb[k] && tb[k].running ? UI.badge(t("servers.running", { n: tb[k].clients || 0 }), "ok live") : UI.badge(t("common.off"), "info"));
    const toolsCard = UI.card(t("home.toolbox"), el("dl", { class: "kv" }, [
      el("dt", { text: t("servers.ftp") }), el("dd", {}, srv("ftp")),
      el("dt", { text: t("servers.ssh") }), el("dd", {}, srv("ssh")),
      el("dt", { text: t("home.web_address") }), el("dd", { class: "mono", text: location.origin })
    ]), {
      icon: "server",
      actions: UI.menu([
        { key: "nav.files", icon: "folder", action: () => App.show("files") },
        { key: "nav.servers", icon: "server", action: () => App.show("servers") }
      ], ctx, { small: true })
    });

    const system = UI.card(t("home.system"), el("dl", { class: "kv" }, [
      el("dt", { text: t("home.version") }), el("dd", { text: st.version || "" }),
      el("dt", { text: t("home.platform") }), el("dd", { text: ctx.console ? t("home.platform_ps5") : t("home.platform_host") }),
      el("dt", { text: t("home.running") }), el("dd", { text: ctx.running.length ? ctx.running.join(", ") : t("home.none") })
    ]), { icon: "info" });

    root.appendChild(el("div", { class: "grid" }, [recent, backupCard, payloadCard, toolsCard, system]));
  }
});
