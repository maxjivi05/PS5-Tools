"use strict";

const GAME_PLACES = { internal: "games.place_internal", m2: "games.place_m2", usb: "games.place_usb" };

App.register({
  id: "games",
  key: "nav.games",
  icon: "gamepad",
  async render(root, ctx, life) {
    const el = UI.el;
    const host = el("div", { class: "stack" }, UI.empty(t("games.scanning")));
    root.appendChild(host);
    let scan;
    try {
      scan = await API.runJob("/api/games/scan");
    } catch (e) {
      if (!life.isCurrent()) return;
      UI.clear(host).appendChild(UI.empty(UI.errorText(e)));
      return;
    }
    if (!life.isCurrent()) return;
    UI.clear(host);
    root.insertBefore(el("div", { class: "stats" }, scan.storage.map(s => {
      const low = s.total && s.free / s.total < 0.1;
      return el("div", { class: "stat-tile stat-" + (low ? "warn" : "info") }, [
        UI.icon("folder"),
        el("span", { class: "stat" }, [
          el("span", { class: "stat-value", text: UI.bytes(s.free) }),
          el("span", { class: "stat-label", text: t("games.free_on", { place: t(GAME_PLACES[s.id]) }) })
        ])
      ]);
    })), host);
    if (!scan.games.length) {
      host.appendChild(UI.empty(t("games.none")));
      return;
    }
    scan.storage.forEach(s => {
      const list = scan.games.filter(g => g.place === s.id);
      if (!list.length) return;
      host.appendChild(UI.card(t(GAME_PLACES[s.id]), list.map(g => gameRow(g, ctx)), {
        icon: "folder",
        badge: { text: t("games.count", { n: list.length }), kind: "info" }
      }));
    });
    Nav.focusFirst(root);
  }
});

function gameRow(g, ctx) {
  const sub = [g.title, g.ps4 ? t("saves.ps4") : t("saves.ps5"), UI.bytes(g.size)].join(" · ");
  const items = [{ key: "games.uninstall", icon: "trash", variant: "danger", action: () => uninstallGame(g), disabledWhen: () => g.running || g.mounted }];
  const badges = [g.running ? UI.badge(t("saves.running"), "warn") : null, g.mounted ? UI.badge(t("games.mounted"), "info") : null];
  return UI.row(g.name, sub, badges.concat(UI.menu(items, ctx, { small: true })).filter(Boolean),
    { media: titleThumb(g.title) });
}

async function uninstallGame(g) {
  const ok = await UI.confirm(t("games.uninstall_title", { name: g.name }), t("games.uninstall_message", { name: g.name }), "games.uninstall", "danger");
  if (!ok) return;
  await API.runJob("/api/games/uninstall", { title: g.title });
  UI.toast(t("games.uninstalled", { name: g.name }), "ok");
  await App.reload({ keepFocus: true });
}
