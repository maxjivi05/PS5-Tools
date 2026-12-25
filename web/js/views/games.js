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
  topics: ["games", "places", "saves", "payloads", "ingame"],
  skeleton: { label: "games.scanning", stats: 2, stack: [6, 4] },
  async render(root, ctx, life) {
    const el = UI.el;
    let scan;
    let framegen;
    let lossless;
    let ingame;
    try {
      [scan, framegen, lossless, ingame] = await Promise.all([Games.scan(), API.get("/api/framegen"), API.get("/api/lossless"), Ingame.load()]);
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
    if (!Transfer.onConsole()) {
      root.appendChild(UI.card(t("transfer.card"), el("p", { class: "muted", text: t("transfer.card_text") }), {
        icon: "download", key: "install",
        actions: UI.menu([{ key: "transfer.pick", icon: "upload", variant: "primary", action: () => Transfer.pick() }], ctx)
      }));
    }
    const mods = new Map(framegen.games.map(g => [g.title, g]));
    const host = el("div", { class: "stack" });
    root.appendChild(el("div", { class: "stack" }, [host, Lossless.card(lossless)]));
    if (scan.games.some(g => !g.ps4)) host.appendChild(Ingame.card(ingame));
    if (!scan.games.length) {
      host.appendChild(UI.empty(t("games.none"), "gamepad"));
      return;
    }
    scan.storage.forEach(s => {
      const list = scan.games.filter(g => g.place === s.id);
      if (!list.length) return;
      host.appendChild(UI.card(t(GAME_PLACES[s.id]), list.map(g => gameRow(g, ctx, mods.get(g.title), ingame)), {
        icon: "folder",
        key: s.id,
        badge: { text: t("games.count", { n: list.length }), kind: "info" }
      }));
    });
  }
});

function gameRow(g, ctx, framegen, ingame) {
  const sub = [g.title, g.ps4 ? t("saves.ps4") : t("saves.ps5"), UI.bytes(g.size)].join(" · ");
  const items = [
    { key: "framegen.title", icon: "frames", action: () => framegenDialog(g), when: () => !!framegen },
    { key: "ingame.title", icon: "gamepad", action: () => Ingame.open(g.title, g.name), when: () => !g.ps4 },
    { key: "games.uninstall", icon: "trash", variant: "danger", action: () => uninstallGame(g), disabledWhen: () => g.running || g.mounted }
  ];
  const badges = [framegen && framegen.options.some(o => o.active) ? UI.badge(t("framegen.loaded"), "ok") : null, g.running ? UI.badge(t("saves.running"), "warn") : null, g.mounted ? UI.badge(t("games.mounted"), "info") : null, Ingame.badge(ingame, g.title)];
  return UI.row(g.name, sub, badges.concat(UI.menu(items, ctx, { small: true, squeeze: true })).filter(Boolean),
    { media: UI.thumb(g.title, g.name), key: g.title, class: framegen || !g.ps4 ? "" : "row-keep" });
}

async function uninstallGame(g) {
  const ok = await UI.confirm(t("games.uninstall_title", { name: g.name }), t("games.uninstall_message", { name: g.name }), "games.uninstall", "danger");
  if (!ok) return;
  await API.runJob("/api/games/uninstall", { title: g.title });
  UI.toast(t("games.uninstalled", { name: g.name }), "ok");
}

async function framegenDialog(g) {
  const load = () => API.get("/api/framegen?title=" + encodeURIComponent(g.title)).then(r => r.games[0]);
  let game = await load();
  return UI.dialog({
    title: t("framegen.dialog_title", { name: g.name }),
    body: close => {
      const host = UI.el("div", { class: "stack" });
      const draw = () => {
        UI.clear(host);
        game.options.forEach(o => host.appendChild(framegenOption(g, game, o, run)));
      };
      const run = async fn => {
        try {
          if (await fn()) close(true);
        } catch (e) {
          game = await load();
          draw();
          Nav.focusFirst(host);
          throw e;
        }
      };
      draw();
      return host;
    }
  });
}

function framegenOption(g, game, o, run) {
  const el = UI.el;
  const state = o.active ? { text: t("framegen.loaded"), kind: "ok" } : o.ready ? { text: t(o.preferred ? "framegen.recommended" : "framegen.ready"), kind: "info" } : { text: t("framegen.blocked"), kind: "warn" };
  const issues = o.checks.filter(c => c.state !== "ok" && !(o.active && (c.check === "closed" || c.check === "conflict")));
  const consoles = [o.base ? t("saves.ps5") : null, o.pro ? t("framegen.ps5_pro") : null].filter(Boolean);
  const target = { title: g.title, id: o.id };
  return UI.card(o.name, [
    issues.map(c => el("p", { class: "notice" + (c.state === "fail" ? " notice-warn" : ""), text: UI.errorText({ key: c.reason }) })),
    el("dl", { class: "kv kv-gap" }, [
      el("dt", { text: t("framegen.author") }), el("dd", { text: o.author }),
      el("dt", { text: t("framegen.project") }), el("dd", {}, el("a", { class: "mono", href: o.url, target: "_blank", rel: "noopener", text: o.url.replace("https://", "") })),
      el("dt", { text: t("framegen.game_version") }), el("dd", { text: game.version || "–" }),
      el("dt", { text: t("framegen.needs_version") }), el("dd", { text: o.versions.join(", ") }),
      el("dt", { text: t("framegen.consoles") }), el("dd", { text: consoles.join(", ") }),
      el("dt", { text: t("framegen.requirements") })
    ]),
    el("ul", { class: "needs" }, o.needs.map(k => el("li", { text: t(k) })))
  ], {
    icon: "frames", key: o.id, badge: state,
    actions: UI.menu([
      { key: o.installed ? "framegen.run" : "framegen.download_start", icon: "play", variant: "primary", when: () => !o.active, disabledWhen: () => !o.ready, action: () => run(() => startFramegen(target, o)) },
      { key: "payloads.stop", icon: "x", variant: "danger", when: () => o.active, action: () => run(() => stopPayload(o, "/api/framegen/stop", target)) }
    ], {})
  });
}

async function startFramegen(target, o) {
  await API.runJob("/api/framegen/start", target);
  UI.toast(t("framegen.started", { name: o.name }), "ok");
  return true;
}
