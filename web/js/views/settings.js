"use strict";

App.register({
  id: "settings",
  more: true,
  key: "nav.settings",
  icon: "settings",
  async render(root, ctx) {
    const el = UI.el;
    const c = ctx.config;
    const lang = UI.select([{ value: "auto", label: t("settings.lang_auto") }].concat(I18N.LANGS.map(l => ({ value: l.id, label: l.name }))), c.language);
    const clientId = UI.input(c.gdrive_client_id, { autocapitalize: "off", spellcheck: "false" });
    const clientSecret = UI.input("", { type: "password", autocomplete: "off", placeholder: c.gdrive_client_secret_set ? t("settings.secret_saved") : "" });
    const ps4 = UI.toggle(c.include_ps4, { "aria-label": t("settings.include_ps4") });
    const host = UI.input(c.elfldr_host, { autocapitalize: "off", spellcheck: "false" });
    const port = UI.input(String(c.elfldr_port), { type: "number", min: "1", max: "65535", inputmode: "numeric" });
    const ownGoogle = !!(c.gdrive_client_id || c.gdrive_client_secret_set);
    const googleFields = ownGoogle || !(c.gdrive_builtin || (ctx.status.cloud || {}).phone_signin);
    const ghClient = UI.input(c.github_client_id || "", { autocapitalize: "off", spellcheck: "false" });
    const httpPort = UI.input(String(c.http_port), { type: "number", min: "1024", max: "65535", inputmode: "numeric" });

    const save = async () => {
      const body = {
        language: lang.value,
        include_ps4: ps4.checked,
        elfldr_host: host.value.trim(),
        elfldr_port: Number(port.value) || 9021,
        http_port: Number(httpPort.value) || 8090
      };
      if (googleFields && !c.gdrive_builtin) body.gdrive_client_id = clientId.value.trim();
      if (!c.github_builtin) body.github_client_id = ghClient.value.trim();
      if (googleFields && clientSecret.value.trim()) body.gdrive_client_secret = clientSecret.value.trim();
      const langChanged = lang.value !== c.language;
      const portChanged = body.http_port !== c.http_port;
      await API.post("/api/config", body);
      if (langChanged) await I18N.load(lang.value);
      UI.toast(portChanged ? t("settings.restart_needed") : t("common.saved"), "ok");
      await App.reload();
    };

    root.appendChild(el("div", { class: "grid" }, [
      UI.card(t("settings.general"), [UI.field(t("settings.language"), lang), UI.field(t("settings.http_port"), httpPort)], { icon: "settings" }),
      Dests.card(ctx),
      UI.card(t("settings.cloud"), [
        googleFields && !c.gdrive_builtin ? UI.field(t("settings.client_id"), clientId) : null,
        googleFields && !c.gdrive_builtin ? UI.field(t("settings.client_secret"), clientSecret) : null,
        el("label", { class: "field field-inline" }, [el("span", { text: t("settings.include_ps4") }), ps4])
      ], { icon: "cloud" }),
      UI.card(t("settings.elfldr"), [UI.field(t("settings.elfldr_host"), host), UI.field(t("settings.elfldr_port"), port)], { icon: "chip" }),
      c.github_builtin ? null : UI.card(t("github.title"), [UI.field(t("settings.github_client_id"), ghClient)], { icon: "branch" })
    ].filter(Boolean)));
    root.appendChild(el("div", { class: "menu", style: "margin-top:16px" }, UI.button(t("common.save"), save, { variant: "primary", icon: "edit" })));
    root.appendChild(el("h2", { class: "section-title", text: t("accounts.title") }));
    root.appendChild(el("div", { class: "grid" }, [Accounts.googleCard(ctx), Accounts.githubCard(ctx), Accounts.webCard(ctx)]));
  }
});
