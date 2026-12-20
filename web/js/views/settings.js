"use strict";

App.register({
  id: "settings",
  more: true,
  key: "nav.settings",
  icon: "settings",
  topics: ["config", "cloud", "github", "auth"],
  skeleton: { grid: [3, 4, 4, 3], stack: [3] },
  async render(root, ctx) {
    const el = UI.el;
    const c = ctx.config;
    const lang = UI.select([{ value: "auto", label: t("settings.lang_auto") }].concat(I18N.LANGS.map(l => ({ value: l.id, label: l.name }))), c.language);
    const clientId = UI.input(c.gdrive_client_id, { autocapitalize: "off", spellcheck: "false" });
    const clientSecret = UI.input("", { type: "password", autocomplete: "off", placeholder: c.gdrive_client_secret_set ? t("settings.secret_saved") : "" });
    const ps4 = UI.toggle(c.include_ps4, { "aria-label": t("settings.include_ps4") });
    const host = UI.input(c.elfldr_host, { autocapitalize: "off", spellcheck: "false" });
    const port = UI.input(String(c.elfldr_port), { type: "number", min: "1", max: "65535", inputmode: "numeric" });
    const googleFields = !c.gdrive_builtin;
    const ghClient = UI.input(c.github_client_id || "", { autocapitalize: "off", spellcheck: "false" });
    const awake = UI.select([
      { value: "0", label: t("common.off") },
      { value: "1", label: t("settings.keep_awake_jobs") },
      { value: "2", label: t("settings.keep_awake_always") }
    ], String(c.keep_awake === undefined ? 2 : c.keep_awake));
    const httpPort = UI.input(String(c.http_port), { type: "number", min: "1024", max: "65535", inputmode: "numeric" });

    const store = async (body, node) => {
      const portChanged = body.http_port !== undefined && body.http_port !== c.http_port;
      await API.post("/api/config", body);
      UI.clean(node);
      UI.toast(portChanged ? t("settings.restart_needed") : t("common.saved"), "ok");
      await App.reload();
    };
    const saveItem = (body, node) => ({ key: "common.save", icon: "check", action: () => store(body(), node) });

    lang.addEventListener("change", () => {
      const pick = lang.value;
      API.post("/api/config", { language: pick })
        .then(() => App.applyLanguage(pick))
        .then(() => {
          UI.toast(t("common.saved"), "ok");
          return App.reload();
        })
        .catch(e => {
          lang.value = c.language;
          UI.toast(UI.errorText(e), "error");
        });
    });
    awake.addEventListener("change", () => API.post("/api/config", { keep_awake: Number(awake.value) }).then(() => {
      UI.toast(t("common.saved"), "ok");
      return App.reload();
    }).catch(e => {
      awake.value = String(c.keep_awake);
      UI.toast(UI.errorText(e), "error");
    }));
    ps4.addEventListener("change", () => API.post("/api/config", { include_ps4: ps4.checked }).then(() => {
      UI.toast(t("common.saved"), "ok");
      return App.reload();
    }).catch(e => {
      ps4.checked = !ps4.checked;
      UI.toast(UI.errorText(e), "error");
    }));

    const general = UI.card(t("settings.general"), [UI.field(t("settings.language"), lang), UI.field(t("settings.keep_awake"), awake), UI.field(t("settings.http_port"), httpPort)], {
      icon: "settings",
      actions: UI.menu([saveItem(() => ({ http_port: Number(httpPort.value) || 8090 }), httpPort)], ctx, { small: true })
    });
    const cloud = UI.card(t("settings.cloud"), [
      googleFields ? UI.field(t("settings.client_id"), clientId) : null,
      googleFields ? UI.field(t("settings.client_secret"), clientSecret) : null,
      el("label", { class: "field field-inline" }, [el("span", { text: t("settings.include_ps4") }), ps4])
    ], {
      icon: "cloud",
      actions: googleFields ? UI.menu([saveItem(() => {
        const body = { gdrive_client_id: clientId.value.trim() };
        if (clientSecret.value.trim()) body.gdrive_client_secret = clientSecret.value.trim();
        return body;
      }, clientId)], ctx, { small: true }) : null
    });
    const elfldr = UI.card(t("settings.elfldr"), [UI.field(t("settings.elfldr_host"), host), UI.field(t("settings.elfldr_port"), port)], {
      icon: "chip",
      actions: UI.menu([saveItem(() => ({ elfldr_host: host.value.trim(), elfldr_port: Number(port.value) || 9021 }), host)], ctx, { small: true })
    });
    const github = c.github_builtin ? null : UI.card(t("github.title"), [UI.field(t("settings.github_client_id"), ghClient)], {
      icon: "branch",
      key: "github-client",
      actions: UI.menu([saveItem(() => ({ github_client_id: ghClient.value.trim() }), ghClient)], ctx, { small: true })
    });

    root.appendChild(el("div", { class: "grid" }, [general, Dests.card(ctx, () => App.refresh()), cloud, elfldr, github].filter(Boolean)));
    root.appendChild(el("h2", { class: "section-title", text: t("accounts.title") }));
    root.appendChild(el("div", { class: "grid" }, [Accounts.googleCard(ctx), Accounts.githubCard(ctx), Accounts.webCard(ctx)]));
  }
});
