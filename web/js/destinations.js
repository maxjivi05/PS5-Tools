"use strict";

const Dests = (() => {
  const el = UI.el;
  const TYPES = ["gdrive", "smb", "ftp", "sftp", "usb"];
  const ICONS = { gdrive: "cloud", smb: "folder", ftp: "server", sftp: "lock", usb: "usb" };

  function typeLabel(type) {
    return t("provider." + type);
  }

  function usable(ctx) {
    return ((ctx.status && ctx.status.cloud || {}).destinations || []).filter(d => d.enabled && (d.type !== "gdrive" || d.linked));
  }

  function label(d) {
    return d.name || d.host || typeLabel(d.type);
  }

  function detail(d) {
    if (d.type === "gdrive") return d.linked ? t("status.linked") : t("status.not_linked");
    if (d.type === "usb") return [typeLabel(d.type), "/" + (d.path || "")].join(" · ");
    const where = d.type === "smb" ? d.host + "/" + d.share : d.host + (d.port ? ":" + d.port : "");
    return [typeLabel(d.type), where + (d.path ? "/" + d.path : "")].join(" · ");
  }

  function strip(d) {
    const o = { id: d.id, type: d.type, name: d.name || "", enabled: !!d.enabled, host: d.host || "", port: Number(d.port) || 0, share: d.share || "", path: d.path || "", user: d.user || "", domain: d.domain || "" };
    if (typeof d.password === "string") o.password = d.password;
    return o;
  }

  async function save(list) {
    const r = await API.post("/api/backup/destinations", { destinations: list.map(strip) });
    return r.destinations;
  }

  function card(ctx, onChange) {
    let list = ((ctx.status.cloud || {}).destinations || []).slice();
    let confirmed = list;
    let issued = 0;
    let inflight = 0;
    let chain = Promise.resolve();
    const host = el("div", { class: "stack dests" });
    let box = null;
    const mark = () => {
      if (!box) return;
      if (inflight) box.dataset.liveKeep = "1";
      else delete box.dataset.liveKeep;
      box.dataset.sig = UI.hash(list.map(strip));
    };
    const commit = next => {
      const id = ++issued;
      list = next;
      inflight++;
      mark();
      Motion.flip(host, draw);
      const run = chain.then(() => save(next));
      chain = run.catch(() => null);
      return run.then(saved => {
        inflight--;
        confirmed = saved;
        if (id === issued) {
          list = saved;
          Motion.flip(host, draw);
          if (onChange) onChange(list);
        }
        mark();
      }, e => {
        inflight--;
        if (id === issued) {
          list = confirmed;
          Motion.flip(host, draw);
        }
        mark();
        throw e;
      });
    };
    const move = (i, by) => {
      const next = list.slice();
      const [d] = next.splice(i, 1);
      next.splice(i + by, 0, d);
      return commit(next);
    };
    const draw = () => {
      UI.clear(host);
      if (!list.length) host.appendChild(UI.empty(t("dests.none"), "upload"));
      list.forEach((d, i) => {
        const on = UI.toggle(d.enabled, { "aria-label": t("dests.enabled"), "data-k": "on" });
        on.addEventListener("change", () => commit(list.map((x, k) => k === i ? Object.assign({}, x, { enabled: on.checked }) : x)).catch(e => UI.toast(UI.errorText(e), "error")));
        const order = el("span", { class: "dest-order", text: String(i + 1) });
        const up = UI.iconButton("up", t("dests.move_up"), () => move(i, -1), { disabled: i === 0 });
        const down = UI.iconButton("down", t("dests.move_down"), () => move(i, 1), { disabled: i === list.length - 1 });
        const edt = UI.iconButton("edit", t("common.edit"), () => edit(d, () => list, commit));
        up.dataset.k = "up";
        down.dataset.k = "down";
        edt.dataset.k = "edit";
        host.appendChild(UI.row(label(d), detail(d), [up, down, edt, on], {
          key: d.id,
          class: "dest-row" + (d.enabled ? "" : " dest-off"),
          media: el("div", { class: "dest-media" }, [UI.icon(ICONS[d.type] || "cloud"), order])
        }));
      });
      mark();
    };
    draw();
    box = UI.card(t("dests.title"), host, {
      icon: "upload",
      actions: UI.menu([{ key: "dests.add", icon: "plus", variant: "primary", disabledWhen: () => list.length >= 8, action: () => edit(null, () => list, commit) }], ctx)
    });
    mark();
    return box;
  }

  function form(d, list) {
    const taken = new Set(list.filter(x => !d || x.id !== d.id).map(x => x.type));
    const types = TYPES.filter(x => x !== "gdrive" || !taken.has("gdrive") || (d && d.type === "gdrive"));
    const type = UI.select(types.map(x => ({ value: x, label: typeLabel(x) })), d ? d.type : types.find(x => x !== "gdrive") || types[0], d ? { disabled: "" } : {});
    const name = UI.input(d ? d.name : "", { maxlength: "60" });
    const hostIn = UI.input(d ? d.host : "", { autocapitalize: "off", spellcheck: "false", placeholder: "192.168.1.20" });
    const port = UI.input(d && d.port ? String(d.port) : "", { type: "number", min: "1", max: "65535", inputmode: "numeric" });
    const share = UI.input(d ? d.share : "", { autocapitalize: "off", spellcheck: "false" });
    const path = UI.input(d ? d.path : "", { autocapitalize: "off", spellcheck: "false" });
    const user = UI.input(d ? d.user : "", { autocapitalize: "off", spellcheck: "false", autocomplete: "off" });
    const domain = UI.input(d ? d.domain : "", { autocapitalize: "off", spellcheck: "false" });
    const pass = UI.input("", { type: "password", autocomplete: "new-password", placeholder: d && d.has_password ? t("settings.secret_saved") : "" });
    const result = el("div", { class: "dest-test", role: "status" });
    const fields = {
      name: UI.field(t("dests.name"), name),
      host: UI.field(t("dests.host"), hostIn),
      port: UI.field(t("dests.port"), port),
      share: UI.field(t("dests.share"), share),
      path: UI.field(t("dests.folder"), path),
      user: UI.field(t("dests.user"), user),
      pass: UI.field(t("dests.password"), pass),
      domain: UI.field(t("dests.domain"), domain),
      gdrive: el("p", { class: "muted", text: t("dests.gdrive_hint") })
    };
    const show = () => {
      const ty = type.value;
      const net = ty !== "gdrive";
      fields.gdrive.hidden = net;
      const usb = ty === "usb";
      ["host", "port", "user", "pass"].forEach(k => { fields[k].hidden = !net || usb; });
      fields.path.hidden = !net;
      fields.share.hidden = ty !== "smb";
      fields.domain.hidden = ty !== "smb";
      const def = { smb: 445, ftp: 21, sftp: 22 }[ty];
      port.placeholder = def ? String(def) : "";
      path.placeholder = usb ? "/mnt/usb0" : "";
      result.textContent = "";
      result.className = "dest-test";
    };
    type.addEventListener("change", show);
    show();
    const value = () => {
      const o = Object.assign({}, d || {}, {
        type: type.value,
        name: name.value.trim(),
        host: hostIn.value.trim(),
        port: Number(port.value) || 0,
        share: share.value.trim(),
        path: path.value.trim(),
        user: user.value.trim(),
        domain: domain.value.trim(),
        enabled: d ? d.enabled : true
      });
      if (pass.value) o.password = pass.value;
      else delete o.password;
      return o;
    };
    const test = async () => {
      result.className = "dest-test busy";
      result.textContent = t("dests.testing");
      try {
        await API.runJob("/api/backup/destinations/test", strip(value()));
        result.className = "dest-test ok";
        result.textContent = t("dests.test_ok");
      } catch (e) {
        result.className = "dest-test bad";
        result.textContent = UI.errorText(e);
      }
    };
    const body = el("div", { class: "stack" }, [
      UI.field(t("dests.type"), type),
      fields.gdrive, fields.name,
      el("div", { class: "dest-pair dest-hostport" }, [fields.host, fields.port]),
      el("div", { class: "dest-pair" }, [fields.share, fields.path]),
      el("div", { class: "dest-pair" }, [fields.user, fields.pass]),
      fields.domain,
      el("div", { class: "menu" }, UI.button(t("dests.test"), test, { icon: "check", small: true })),
      result
    ]);
    return { body, value };
  }

  async function edit(d, current, commit) {
    const f = form(d, current());
    const actions = [{ key: "common.cancel", value: null }];
    if (d) {
      actions.unshift({
        key: "common.remove", variant: "danger", icon: "trash", run: async () => {
          if (!(await UI.confirm(t("dests.remove_title"), t("dests.remove_message", { name: label(d) }), "common.remove", "danger"))) return false;
          await commit(current().filter(x => x.id !== d.id));
          return true;
        }
      });
    }
    actions.push({
      key: "common.save", variant: "primary", icon: "check", run: async () => {
        const v = f.value();
        if (!v.id) v.id = "new";
        await commit(d ? current().map(x => x.id === d.id ? v : x) : current().concat([v]));
        UI.toast(t("common.saved"), "ok");
        return true;
      }
    });
    await UI.dialog({ title: t(d ? "dests.edit" : "dests.add"), body: f.body, actions });
  }

  function picker(ctx, onChange) {
    const list = usable(ctx);
    if (list.length < 2) return { node: null, value: () => (list[0] || {}).id || "" };
    const s = UI.select(list.map(d => ({ value: d.id, label: label(d) })), list[0].id, { "aria-label": t("dests.title") });
    s.addEventListener("change", () => onChange(s.value));
    return { node: UI.field(t("dests.source"), s), value: () => s.value };
  }

  return { card, picker, label, usable };
})();
