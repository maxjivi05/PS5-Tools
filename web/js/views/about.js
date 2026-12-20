"use strict";

let aboutCredits = null;

App.register({
  id: "about",
  more: true,
  key: "nav.about",
  icon: "info",
  topics: [],
  skeleton: { grid: [4, 8] },
  async render(root, ctx, life) {
    const el = UI.el;
    if (!aboutCredits) aboutCredits = fetch("/credits.json", { cache: "no-cache" }).then(r => r.json()).catch(e => {
      aboutCredits = null;
      throw e;
    });
    const credits = (await aboutCredits).slice();
    if (!life.isCurrent()) return;
    credits.sort((a, b) => a.name.localeCompare(b.name, "en", { sensitivity: "base" }));
    const lic = c => (c.license.startsWith("credit.") ? t(c.license) : c.license);
    const list = credits.map(c => UI.row(c.name, [c.author, t(c.role), lic(c)].join(" · "), el("a", { href: c.url, target: "_blank", rel: "noopener", class: "mono", text: c.url.replace("https://", "") })));
    root.appendChild(el("div", { class: "grid" }, [
      UI.card(t("app.name"), [
        el("p", { text: t("about.tagline") }),
        el("dl", { class: "kv" }, [
          el("dt", { text: t("home.version") }), el("dd", { text: ctx.status.version }),
          el("dt", { text: t("about.license") }), el("dd", { text: "GPL-3.0-or-later" })
        ])
      ], { icon: "info", actions: UI.menu([{ key: "about.show_log", icon: "list", action: showLog }], ctx) }),
      UI.card(t("about.credits"), el("div", { class: "credits" }, list), { icon: "list" })
    ]));
  }
});

async function showLog() {
  const lines = await API.get("/api/log");
  return UI.dialog({ title: t("about.log"), wide: true, body: UI.el("pre", { class: "code", text: lines.join("\n") || t("about.log_empty") }) });
}
