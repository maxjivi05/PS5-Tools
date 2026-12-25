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
    let pcs;
    try {
      [scan, framegen, lossless, ingame, pcs] = await Promise.all([Games.scan(), API.get("/api/framegen"), API.get("/api/lossless"), Ingame.load(), API.get("/api/pc/list").then(r => r.pcs)]);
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
    const mods = new Map(framegen.games.map(g => [g.title, g]));
    const host = el("div", { class: "stack" });
    root.appendChild(el("div", { class: "stack" }, [host, Lossless.card(lossless)]));
    if (Transfer.onConsole()) {
      if (!pcs.length) host.appendChild(UI.card(t("moves.card"), el("p", { class: "muted", text: t("moves.no_pc") }), { icon: "folder", key: "moves" }));
    } else {
      host.appendChild(UI.card(t("transfer.card"), [el("p", { class: "muted", text: t("transfer.card_text") }), pcs.length ? null : el("p", { class: "muted", text: t("moves.no_pc") })], {
        icon: "download", key: "install",
        actions: UI.menu([{ key: "transfer.pick", icon: "upload", variant: "primary", action: () => Transfer.pick() }], ctx)
      }));
    }
    if (scan.games.some(g => !g.ps4)) host.appendChild(Ingame.card(ingame));
    pcs.forEach(p => host.appendChild(pcCard(p, scan, ctx)));
    if (!scan.games.length) {
      host.appendChild(UI.empty(t("games.none"), "gamepad"));
      return;
    }
    scan.storage.forEach(s => {
      const list = scan.games.filter(g => g.place === s.id);
      if (!list.length) return;
      host.appendChild(UI.card(t(GAME_PLACES[s.id]), list.map(g => gameRow(g, ctx, mods.get(g.title), ingame, pcs)), {
        icon: "folder",
        key: s.id,
        badge: { text: t("games.count", { n: list.length }), kind: "info" }
      }));
    });
  }
});

function gameRow(g, ctx, framegen, ingame, pcs) {
  const sub = [g.title, g.ps4 ? t("saves.ps4") : t("saves.ps5"), UI.bytes(g.size)].join(" · ");
  const items = [
    { key: "framegen.title", icon: "frames", action: () => framegenDialog(g), when: () => !!framegen },
    { key: "ingame.title", icon: "gamepad", action: () => Ingame.open(g.title, g.name), when: () => !g.ps4 },
    { key: "moves.to_pc", icon: "folder", action: () => storeGame(g, pcs), when: () => !!g.move && pcs.some(p => p.folders.length), disabledWhen: () => g.running },
    { key: "games.uninstall", icon: "trash", variant: "danger", action: () => uninstallGame(g), disabledWhen: () => g.running || g.mounted }
  ];
  const badges = [framegen && framegen.options.some(o => o.active) ? UI.badge(t("framegen.loaded"), "ok") : null, g.running ? UI.badge(t("saves.running"), "warn") : null, g.mounted ? UI.badge(t("games.mounted"), "info") : null, Ingame.badge(ingame, g.title)];
  return UI.row(g.name, sub, badges.concat(UI.menu(items, ctx, { small: true, squeeze: true })).filter(Boolean),
    { media: UI.thumb(g.title, g.name), key: g.title, class: framegen || !g.ps4 ? "" : "row-keep" });
}

function pcCard(pc, scan, ctx) {
  const here = new Set(scan.games.map(g => g.title));
  const rows = pc.games.map(g => {
    const sub = [g.title, g.type === "file" ? t("moves.package_file") : g.ps4 ? t("saves.ps4") : t("saves.ps5"), g.version, UI.bytes(g.size)].filter(Boolean).join(" · ");
    const right = [g.title && here.has(g.title) ? UI.badge(t("moves.on_console"), "ok") : null, UI.menu([
      { key: "transfer.install", icon: "download", variant: "primary", action: () => fetchGame(g, pc, here.has(g.title)), disabledWhen: () => pc.busy }
    ], ctx, { small: true, squeeze: true })].filter(Boolean);
    return UI.row(g.name, sub, right, { media: UI.thumb(g.title, g.name), key: g.key });
  });
  return UI.card(t("moves.pc_games", { name: pc.name }), rows.length ? rows : UI.empty(t("moves.pc_empty"), "folder"), {
    icon: "folder", key: "pc-" + pc.id, badge: { text: t("moves.connected"), kind: "ok" }
  });
}

function movable(place) {
  return place.folder.free > place.size;
}

async function storeGame(g, pcs) {
  const el = UI.el;
  const places = [];
  pcs.forEach(p => p.folders.forEach(f => places.push({ pc: p, folder: f, size: g.size })));
  const at = Math.max(0, places.findIndex(movable));
  const pick = UI.select(places.map((p, i) => ({ value: String(i), label: p.pc.name + " · " + p.folder.name })), String(at));
  const free = UI.toggle(!g.mounted, { disabled: g.mounted });
  const space = el("p", { class: "muted" });
  const show = () => {
    const p = places[Number(pick.value)];
    space.className = movable(p) ? "muted" : "notice notice-warn";
    space.textContent = t("moves.space", { need: UI.bytes(g.size), free: UI.bytes(p.folder.free) });
  };
  pick.addEventListener("change", show);
  show();
  const chosen = await UI.dialog({
    title: t("moves.title", { name: g.name }),
    body: [
      UI.field(t("moves.where"), pick), space,
      UI.field(t("moves.free_up"), free),
      el("p", { class: "muted", text: t(g.mounted ? "moves.mounted" : "moves.safe") })
    ],
    actions: [{ key: "common.cancel", value: null }, { key: "moves.start", variant: "primary", icon: "upload", run: () => {
      const p = places[Number(pick.value)];
      if (!movable(p)) return false;
      return { place: p, remove: free.checked };
    } }]
  });
  if (!chosen) return;
  await Transfer.move({
    title: t("moves.title", { name: g.name }), name: g.name, size: g.size, from: "gamepad", to: "folder",
    path: "/api/games/store", body: { pc: chosen.place.pc.id, folder: chosen.place.folder.id || chosen.place.folder.name, title: g.title, remove: chosen.remove },
    done: r => t(r.removed ? "moves.moved" : "moves.copied", { name: g.name, size: UI.bytes(r.bytes) })
  });
}

async function fetchGame(g, pc, here) {
  if (here && !(await UI.confirm(t("moves.again_title", { name: g.name }), t("moves.again_message"), "transfer.install"))) return;
  await Transfer.move({
    title: t("moves.from_pc", { name: pc.name }), name: g.name, size: g.size, from: "folder", to: "gamepad", art: g.title ? "/api/icon?title=" + encodeURIComponent(g.title) : null,
    path: "/api/games/fetch", body: { pc: pc.id, key: g.key },
    done: r => t(r.tile === false ? "moves.tile_waits" : "transfer.installed", { name: g.name })
  });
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
