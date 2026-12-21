"use strict";

const GAME_PLACES = { internal: "games.place_internal", m2: "games.place_m2", usb: "games.place_usb" };

const Games = (() => {
  let cache = null;

  async function scan() {
    const key = ["games", "places", "saves"].map(API.topic).join(".");
    if (cache && cache.key === key) return cache.result;
    const result = await API.runJob("/api/games/scan");
    cache = { key, result };
    return result;
  }

  return { scan };
})();

App.register({
  id: "games",
  key: "nav.games",
  icon: "gamepad",
  topics: ["games", "places", "saves", "ingame"],
  skeleton: { label: "games.scanning", stats: 2, stack: [6, 4] },
  async render(root, ctx, life) {
    const el = UI.el;
    let scan;
    let ingame;
    try {
      scan = await Games.scan();
      ingame = await Ingame.load();
    } catch (e) {
      if (!life.isCurrent()) return;
      root.appendChild(UI.empty(UI.errorText(e), "info"));
      return;
    }
    if (!life.isCurrent()) return;
    root.appendChild(UI.stats(scan.storage.map(s => {
      const low = s.total && s.free / s.total < 0.1;
      return el("div", { class: "stat-tile stat-" + (low ? "warn" : "info"), "data-key": s.id }, [
        UI.icon("folder"),
        el("span", { class: "stat" }, [
          el("span", { class: "stat-value", text: UI.bytes(s.free) }),
          el("span", { class: "stat-label", text: t("games.free_on", { place: t(GAME_PLACES[s.id]) }) })
        ])
      ]);
    })));
    const host = el("div", { class: "stack" });
    root.appendChild(host);
    if (scan.games.some(g => !g.ps4)) host.appendChild(Ingame.card(ingame));
    if (!scan.games.length) {
      host.appendChild(UI.empty(t("games.none"), "gamepad"));
      return;
    }
    scan.storage.forEach(s => {
      const list = scan.games.filter(g => g.place === s.id);
      if (!list.length) return;
      host.appendChild(UI.card(t(GAME_PLACES[s.id]), list.map(g => gameRow(g, ctx, ingame)), {
        icon: "folder",
        key: s.id,
        badge: { text: t("games.count", { n: list.length }), kind: "info" }
      }));
    });
  }
});

function gameRow(g, ctx, ingame) {
  const sub = [g.title, g.ps4 ? t("saves.ps4") : t("saves.ps5"), UI.bytes(g.size)].join(" · ");
  const items = [
    { key: "ingame.title", icon: "gamepad", action: () => Ingame.open(g.title, g.name), when: () => !g.ps4 },
    { key: "games.uninstall", icon: "trash", variant: "danger", action: () => uninstallGame(g), disabledWhen: () => g.running || g.mounted }
  ];
  const badges = [g.running ? UI.badge(t("saves.running"), "warn") : null, g.mounted ? UI.badge(t("games.mounted"), "info") : null, Ingame.badge(ingame, g.title)];
  return UI.row(g.name, sub, badges.concat(UI.menu(items, ctx, { small: true, squeeze: true })).filter(Boolean),
    { media: UI.thumb(g.title, g.name), key: g.title });
}

async function uninstallGame(g) {
  const ok = await UI.confirm(t("games.uninstall_title", { name: g.name }), t("games.uninstall_message", { name: g.name }), "games.uninstall", "danger");
  if (!ok) return;
  await API.runJob("/api/games/uninstall", { title: g.title });
  UI.toast(t("games.uninstalled", { name: g.name }), "ok");
}
