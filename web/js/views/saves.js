"use strict";

App.register({
  id: "saves",
  key: "nav.saves",
  icon: "cloud",
  async render(root, ctx, life) {
    const el = UI.el;
    const cloud = (ctx.status && ctx.status.cloud) || {};
    const cfg = ctx.config || {};

    if (!ctx.configured) {
      root.appendChild(UI.card(t("saves.setup_title"), el("p", { text: t("saves.setup_message") }), {
        icon: "cloud",
        actions: UI.menu([{ key: "home.configure_cloud", icon: "settings", variant: "primary", action: () => App.show("settings") }], ctx)
      }));
      return;
    }

    if (!ctx.linked) {
      root.appendChild(UI.card(t("saves.signin_title"), el("p", { text: t("saves.signin_message") }), {
        icon: "link",
        actions: UI.menu([{ key: "saves.signin", icon: "link", variant: "primary", action: () => Flows.googleSignIn() }], ctx)
      }));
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
        el("dt", { text: t("saves.next_run") }), el("dd", { text: cloud.enabled ? UI.when(cloud.next_due) : t("common.off") }),
        cloud.pending ? el("dt", { text: t("saves.pending") }) : null,
        cloud.pending ? el("dd", { text: t("saves.pending_n", { n: cloud.pending }) }) : null
      ])
    ], {
      icon: "cloud",
      badge: { text: t("status.linked"), kind: "ok" },
      actions: UI.menu([
        { key: "saves.backup_now", icon: "upload", variant: "primary", action: () => Flows.backup().then(() => App.reload({ keepFocus: true })) },
        { key: "saves.signout", icon: "logout", variant: "danger", action: () => Flows.signOut() }
      ], ctx)
    });

    const listHost = el("div", { class: "stack" }, UI.empty(t("saves.scanning")));
    const recent = await Accounts.recentCard(ctx, 40);
    if (!life.isCurrent()) return;
    root.appendChild(el("div", { class: "grid" }, [autoCard, recent]));
    root.appendChild(el("h2", { class: "section-title", text: t("saves.local_title") }));
    root.appendChild(listHost);

    let scan;
    try {
      scan = await API.runJob("/api/saves/scan");
    } catch (e) {
      if (!life.isCurrent()) return;
      UI.clear(listHost).appendChild(UI.empty(UI.errorText(e)));
      return;
    }
    if (!life.isCurrent()) return;
    UI.clear(listHost);
    if (!scan.users.length) {
      listHost.appendChild(UI.empty(t("saves.no_users")));
      return;
    }
    scan.users.forEach(u => listHost.appendChild(userCard(u, ctx)));
    Nav.focusFirst(root);
  }
});

function titleStatus(tt) {
  if (tt.running) return UI.badge(t("saves.running"), "warn");
  if (!tt.backed_up) return UI.badge(t("saves.never"), "info");
  if (tt.changed) return UI.badge(t("saves.changed"), "warn");
  return UI.badge(t("saves.up_to_date"), "ok");
}

function titleThumb(id) {
  const img = UI.el("img", { class: "thumb", alt: "", loading: "lazy", src: "/api/icon?title=" + encodeURIComponent(id) });
  img.addEventListener("error", () => {
    img.style.visibility = "hidden";
  });
  return img;
}

function userName(u) {
  return u.homebrew ? t("saves.homebrew_title") : u.name;
}

function userCard(u, ctx) {
  const el = UI.el;
  const rows = u.titles.length ? u.titles.map(tt => {
    const items = [
      { key: "saves.backup", icon: "upload", action: () => Flows.backup(u.id, tt.title, true).then(() => App.reload({ keepFocus: true })), disabledWhen: () => tt.running },
      { key: "saves.restore_latest", icon: "restore", action: () => Flows.restore(u.id, tt.title, "", tt.name), disabledWhen: () => tt.running || !tt.backed_up },
      { key: "saves.versions", icon: "list", action: () => versionsDialog(u, tt.title, tt.name) }
    ];
    const sub = [tt.title, u.homebrew ? null : (tt.ps4 ? t("saves.ps4") : t("saves.ps5")), UI.bytes(tt.size), tt.backed_up ? t("saves.backed_up_at", { when: UI.when(tt.backed_up) }) : null].filter(Boolean).join(" · ");
    return UI.row(tt.name, sub, [titleStatus(tt), UI.menu(items, ctx, { small: true })], { media: titleThumb(tt.title) });
  }) : UI.empty(t(u.homebrew ? "saves.no_homebrew" : "saves.no_saves"));
  return UI.card(userName(u), rows, {
    icon: "folder",
    actions: UI.menu([
      { key: "saves.backup_user", icon: "upload", action: () => Flows.backup(u.id, "", false).then(() => App.reload({ keepFocus: true })) },
      { key: "saves.browse_cloud", icon: "cloud", action: () => cloudTitlesDialog(u) }
    ], ctx, { small: true })
  });
}

async function cloudTitlesDialog(u) {
  const el = UI.el;
  const host = el("div", { class: "stack" }, UI.empty(t("common.loading")));
  let load = null;
  const pick = Dests.picker(App.ctx, () => load());
  const p = UI.dialog({ title: t("saves.cloud_titles", { user: userName(u) }), body: el("div", { class: "stack" }, [pick.node, host]), wide: true });
  load = async () => {
    const dest = pick.value();
    UI.clear(host).appendChild(UI.empty(t("common.loading")));
    try {
      const res = await API.runJob("/api/cloud/list", { user: u.id, dest });
      UI.clear(host);
      const folders = res.items.filter(i => i.folder);
      if (!folders.length) host.appendChild(UI.empty(t("saves.no_cloud")));
      folders.forEach(f => host.appendChild(UI.row(f.name, null, UI.button(t("saves.versions"), () => versionsDialog(u, f.name, f.name, res.dest || dest), { small: true, icon: "list" }))));
      Nav.focusFirst(UI.topDialog());
    } catch (e) {
      UI.clear(host).appendChild(UI.empty(UI.errorText(e)));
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
  let dest = pick.value();
  const load = async () => {
    dest = pick.value();
    const res = await API.runJob("/api/cloud/list", { user: u.id, title, dest: dest || "" });
    UI.clear(host);
    const files = res.items.filter(i => !i.folder);
    if (!files.length) host.appendChild(UI.empty(t("saves.no_versions")));
    files.forEach(f => {
      host.appendChild(UI.row(f.name, [UI.bytes(f.size), f.created ? new Date(f.created).toLocaleString(I18N.lang) : ""].join(" · "), UI.menu([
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
