"use strict";

const Saves = (() => {
  let cache = null;

  async function scan() {
    const key = ["saves", "cloud", "config"].map(API.topic).join(".");
    if (cache && cache.key === key) return cache.result;
    const result = await API.runJob("/api/saves/scan");
    cache = { key, result };
    return result;
  }

  return { scan };
})();

App.register({
  id: "saves",
  key: "nav.saves",
  icon: "cloud",
  topics: ["cloud", "saves", "config"],
  skeleton: c => c.ready ? { label: "saves.scanning", grid: [6, 3, 5], stack: [5] } : { grid: [3, 4] },
  async render(root, ctx, life) {
    const el = UI.el;
    const cloud = (ctx.status && ctx.status.cloud) || {};
    const cfg = ctx.config || {};

    const destsCard = () => Dests.card(ctx, () => App.reload());

    if (!ctx.ready) {
      root.appendChild(el("div", { class: "grid" }, [Accounts.googleCard(ctx), destsCard()]));
      return;
    }

    const enabled = UI.toggle(cloud.enabled, { "aria-label": t("saves.auto") });
    const playing = UI.toggle(cfg.backup_while_playing !== false, { "aria-label": t("saves.while_playing") });
    const homebrew = UI.toggle(!!cfg.backup_homebrew, { "aria-label": t("saves.homebrew") });
    const interval = UI.select([5, 10, 15, 30, 60, 120, 240, 360, 720, 1440].map(n => ({ value: n, label: t("saves.every", { n }) })), cfg.backup_interval_min);
    const keep = UI.select([1, 2, 3, 5, 10, 20, 50].map(n => ({ value: n, label: t("saves.keep_n", { n }) })), cfg.keep_versions);
    const saveSettings = async () => {
      await API.post("/api/config", { backup_enabled: enabled.checked, backup_while_playing: playing.checked, backup_homebrew: homebrew.checked, backup_interval_min: Number(interval.value), keep_versions: Number(keep.value) });
      UI.toast(t("common.saved"), "ok");
      await App.refresh();
    };
    const showSaved = () => {
      const now = ctx.config || cfg;
      enabled.checked = !!((ctx.status && ctx.status.cloud) || cloud).enabled;
      playing.checked = now.backup_while_playing !== false;
      homebrew.checked = !!now.backup_homebrew;
      interval.value = String(now.backup_interval_min);
      keep.value = String(now.keep_versions);
    };
    [enabled, playing, homebrew, interval, keep].forEach(n => n.addEventListener("change", () => saveSettings().catch(e => {
      showSaved();
      UI.toast(UI.errorText(e), "error");
    })));

    const autoCard = UI.card(t("saves.auto_title"), [
      el("label", { class: "field field-inline" }, [el("span", { text: t("saves.auto") }), enabled]),
      el("label", { class: "field field-inline" }, [el("span", { text: t("saves.while_playing") }), playing]),
      el("label", { class: "field field-inline" }, [el("span", { text: t("saves.homebrew") }), homebrew]),
      UI.field(t("saves.interval"), interval),
      UI.field(t("saves.keep"), keep),
      el("dl", { class: "kv" }, [
        el("dt", { text: t("saves.last_run") }), el("dd", { text: UI.when(cloud.last_run) }),
        el("dt", { text: t("saves.next_run") }), el("dd", { text: cloud.enabled ? UI.when(cloud.next_due, true) : t("common.off") }),
        cloud.pending ? el("dt", { text: t("saves.pending") }) : null,
        cloud.pending ? el("dd", { text: t("saves.pending_n", { n: cloud.pending }) }) : null
      ])
    ], {
      icon: "cloud",
      actions: UI.menu([
        { key: "saves.backup_now", icon: "upload", variant: "primary", action: () => Flows.backup() }
      ], ctx)
    });

    const [recent, scan] = await Promise.all([
      Accounts.recentCard(ctx, 40),
      Saves.scan().catch(e => ({ error: e }))
    ]);
    if (!life.isCurrent()) return;
    const failing = Flows.backupNotice(cloud, true);
    if (failing) root.appendChild(failing);
    root.appendChild(el("div", { class: "grid" }, [autoCard, destsCard(), recent]));
    root.appendChild(el("h2", { class: "section-title", text: t("saves.local_title") }));
    const listHost = el("div", { class: "stack" });
    root.appendChild(listHost);
    if (scan.error) {
      listHost.appendChild(UI.empty(UI.errorText(scan.error), "info"));
      return;
    }
    if (!scan.users.length) {
      listHost.appendChild(UI.empty(t("saves.no_users"), "folder"));
      return;
    }
    scan.users.forEach(u => listHost.appendChild(userCard(u, ctx)));
  }
});

function titleStatus(tt) {
  if (tt.running) return UI.badge(t("saves.running"), "warn");
  if (!tt.backed_up) return UI.badge(t("saves.never"), "info");
  if (tt.changed) return UI.badge(t("saves.changed"), "warn");
  return UI.badge(t("saves.up_to_date"), "ok");
}

function userName(u) {
  return u.homebrew ? t("saves.homebrew_title") : u.name;
}

function userCard(u, ctx) {
  const el = UI.el;
  const rows = u.titles.length ? u.titles.map(tt => {
    const items = [
      { key: "saves.backup", icon: "upload", action: () => Flows.backup(u.id, tt.title, true), disabledWhen: () => tt.running },
      { key: "saves.restore_latest", icon: "restore", action: () => Flows.restore(u.id, tt.title, "", tt.name), disabledWhen: () => tt.running || !tt.backed_up },
      { key: "saves.versions", icon: "list", action: () => versionsDialog(u, tt.title, tt.name) }
    ];
    const sub = [tt.title, u.homebrew ? null : (tt.ps4 ? t("saves.ps4") : t("saves.ps5")), UI.bytes(tt.size), tt.backed_up ? t("saves.backed_up_at", { when: UI.when(tt.backed_up).replace(/^./, c => c.toLocaleLowerCase(I18N.lang)) }) : null].filter(Boolean).join(" · ");
    return UI.row(tt.name, sub, [titleStatus(tt), UI.menu(items, ctx, { small: true, squeeze: true })], { media: UI.thumb(tt.title, tt.name), key: tt.title });
  }) : UI.empty(t(u.homebrew ? "saves.no_homebrew" : "saves.no_saves"), "folder");
  return UI.card(userName(u), rows, {
    icon: "folder",
    key: u.id,
    actions: UI.menu([
      { key: "saves.backup_user", icon: "upload", action: () => Flows.backup(u.id, "", false) },
      { key: "saves.browse_cloud", icon: "cloud", action: () => cloudTitlesDialog(u) }
    ], ctx, { small: true })
  });
}

async function cloudTitlesDialog(u) {
  const el = UI.el;
  const host = el("div", { class: "stack" }, UI.empty(t("common.loading")));
  let load = null;
  let turn = 0;
  const pick = Dests.picker(App.ctx, () => load());
  const p = UI.dialog({ title: t("saves.cloud_titles", { user: userName(u) }), body: el("div", { class: "stack" }, [pick.node, host]), wide: true });
  load = async () => {
    const dest = pick.value();
    const mine = ++turn;
    UI.clear(host).appendChild(UI.empty(t("common.loading")));
    try {
      const res = await API.runJob("/api/cloud/list", { user: u.id, dest });
      if (mine !== turn || !host.isConnected) return;
      UI.clear(host);
      const folders = res.items.filter(i => i.folder);
      if (!folders.length) host.appendChild(UI.empty(t("saves.no_cloud")));
      folders.forEach(f => host.appendChild(UI.row(f.name, null, UI.button(t("saves.versions"), () => versionsDialog(u, f.name, f.name, res.dest || dest), { small: true, icon: "list" }), { media: UI.thumb(f.name, f.name), key: f.name })));
      Nav.focusFirst(UI.topDialog());
    } catch (e) {
      if (mine === turn) UI.clear(host).appendChild(UI.empty(UI.errorText(e)));
    }
  };
  await load();
  return p;
}

async function versionsDialog(u, title, label, fixed) {
  const el = UI.el;
  const host = el("div", { class: "stack" }, UI.empty(t("common.loading")));
  let run = null;
  const pick = fixed ? { node: null, value: () => fixed } : Dests.picker(App.ctx, () => run());
  const p = UI.dialog({ title: t("saves.versions_of", { title: label }), body: el("div", { class: "stack" }, [pick.node, host]), wide: true });
  let turn = 0;
  const load = async () => {
    const dest = pick.value();
    const mine = ++turn;
    const res = await API.runJob("/api/cloud/list", { user: u.id, title, dest: dest || "" }).catch(e => {
      if (mine === turn) throw e;
      return null;
    });
    if (mine !== turn || !host.isConnected) return;
    UI.clear(host);
    const files = res.items.filter(i => !i.folder);
    if (!files.length) host.appendChild(UI.empty(t("saves.no_versions")));
    files.forEach(f => {
      host.appendChild(UI.row(f.name, [UI.bytes(f.size), f.created ? UI.when(Date.parse(f.created) / 1000) : ""].join(" · "), UI.menu([
        { key: "saves.restore", icon: "restore", variant: "primary", action: () => Flows.restore(u.id, title, f.id, label, dest) },
        {
          key: "common.delete", icon: "trash", variant: "danger", action: async () => {
            if (!(await UI.confirm(t("saves.delete_title"), t("saves.delete_message", { name: f.name }), "common.delete", "danger"))) return;
            await API.runJob("/api/cloud/delete", { file_id: f.id, dest: dest || "" });
            UI.toast(t("common.deleted"), "ok");
            await load();
          }
        }
      ], App.ctx, { small: true })));
    });
    Nav.focusFirst(UI.topDialog());
  };
  run = async () => {
    UI.clear(host).appendChild(UI.empty(t("common.loading")));
    try {
      await load();
    } catch (e) {
      UI.clear(host).appendChild(UI.empty(UI.errorText(e)));
    }
  };
  await run();
  return p;
}
