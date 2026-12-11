"use strict";

const Accounts = (() => {
  const el = UI.el;

  function googleCard(ctx) {
    const body = !ctx.configured ? el("p", { class: "muted", text: t("saves.setup_message") })
      : ctx.linked ? el("p", { text: t("accounts.google_linked") })
      : el("p", { class: "muted", text: t("saves.signin_message") });
    return UI.card(t("accounts.google"), body, {
      icon: "cloud",
      badge: ctx.linked ? { text: t("status.linked"), kind: "ok" } : { text: t(ctx.configured ? "status.not_linked" : "status.not_configured"), kind: "warn" },
      actions: UI.menu([
        { key: "saves.signin", icon: "link", variant: "primary", when: c => c.configured && !c.linked, action: () => Flows.googleSignIn() },
        { key: "saves.signout", icon: "logout", variant: "danger", when: c => c.linked, action: () => Flows.signOut() }
      ], ctx)
    });
  }

  function githubCard(ctx) {
    const gh = ctx.github || {};
    const body = gh.linked
      ? el("p", { text: t("github.signed_in_as", { login: gh.login || "GitHub" }) })
      : el("p", { class: "muted", text: t("github.why") });
    return UI.card(t("github.title"), body, {
      icon: "branch",
      badge: gh.linked ? { text: t("status.linked"), kind: "ok" } : null,
      actions: UI.menu([
        { key: "github.signin", icon: "link", variant: "primary", when: () => !gh.linked && gh.client_id_set, action: () => Flows.githubSignIn() },
        { key: "github.use_token", icon: "key", when: () => !gh.linked, action: () => Flows.githubToken() },
        { key: "github.signout", icon: "logout", variant: "danger", when: () => gh.linked, action: () => Flows.githubSignOut() }
      ], ctx)
    });
  }

  function webCard(ctx) {
    const acct = ctx.account || {};
    const locked = !!(ctx.config && ctx.config.web_auth && acct.set);
    return UI.card(t("accounts.web"), el("dl", { class: "kv" }, [
      el("dt", { text: t("servers.address") }), el("dd", { class: "mono", text: location.origin }),
      el("dt", { text: t("account.username") }), el("dd", { text: acct.set ? acct.user : t("account.missing") }),
      el("dt", { text: t("servers.web_login") }), el("dd", { text: locked ? t("common.on") : t("common.off") })
    ]), {
      icon: "lock",
      actions: UI.menu([
        { key: "login.logout", icon: "logout", variant: "danger", when: () => locked, action: () => App.logout() },
        { key: "nav.servers", icon: "server", when: () => !locked, action: () => App.show("servers") }
      ], ctx)
    });
  }

  function thumb(r) {
    const initials = (r.name || r.title).split(/\s+/).filter(Boolean).slice(0, 2).map(w => w[0]).join("").toUpperCase();
    const box = el("span", { class: "thumb thumb-fallback", text: initials });
    const img = el("img", { class: "thumb", alt: "", loading: "lazy", src: "/api/icon?title=" + encodeURIComponent(r.title) });
    img.addEventListener("load", () => box.replaceWith(img));
    return box;
  }

  async function recentCard(ctx, limit) {
    let list = [];
    try {
      list = (await API.get("/api/cloud/recent?limit=" + limit)).recent;
    } catch (e) {
      list = [];
    }
    const rows = list.map(r => UI.row(r.name, [r.user, UI.ago(r.when), r.error ? UI.errorText({ key: r.error }) : UI.bytes(r.size)].join(" · "),
      r.error ? UI.badge(t("recent.failed"), "err") : r.live ? UI.badge(t("recent.live"), "info") : null, { media: thumb(r), class: "row-keep" }));
    return UI.card(t("recent.title"), rows.length ? rows : UI.empty(t("recent.none")), {
      icon: "restore",
      actions: UI.menu([{ key: "home.open_saves", icon: "cloud", when: () => ctx.linked && limit < 40, action: () => App.show("saves") }], ctx)
    });
  }

  return { googleCard, githubCard, webCard, recentCard };
})();
