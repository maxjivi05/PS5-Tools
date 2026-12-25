"use strict";

const Lossless = (() => {
  const MAX = 64 * 1024 * 1024;
  const FILES = /\.(dll|ngp)$/i;
  let picker = null;

  function converted(res) {
    if (res && res.running) UI.toast(t("lossless.next_start"), "info");
  }

  async function done(s) {
    if (s.convert.job) API.watch(s.convert.job).then(j => converted(j.result));
    await App.reload();
    UI.toast(t("lossless.imported"), "ok");
  }

  async function send(file) {
    if (!file) return;
    if (file.size > MAX) throw { key: "lossless.too_large" };
    const box = Transfer.open(t("lossless.importing"), { from: "upload" });
    box.label.textContent = t("files.uploading_name", { name: file.name, size: UI.bytes(file.size) });
    const up = API.put("/api/lossless", file, p => box.tick(file.size * p / 100, file.size));
    box.cancelled.then(() => up.abort());
    let res;
    try {
      res = await up;
    } finally {
      await box.close();
    }
    await done(res);
  }

  const attempt = file => send(file).catch(e => UI.toast(UI.errorText(e), "error"));

  function pick() {
    if (!picker) {
      picker = UI.el("input", { type: "file", accept: ".dll,.ngp", hidden: "" });
      picker.addEventListener("change", () => {
        const file = picker.files[0];
        picker.value = "";
        attempt(file);
      });
      document.body.appendChild(picker);
    }
    picker.click();
  }

  async function importPath(path) {
    await done(await API.post("/api/lossless/import", { path }));
  }

  async function remove() {
    if (!(await UI.confirm(t("lossless.remove_title"), t("lossless.remove_message"), "common.remove", "danger"))) return;
    await API.del("/api/lossless");
    await App.reload();
  }

  const MODELS = { "3.1-fast": () => t("lossless.model_31_fast"), "3.1": () => "LSFG 3.1", "4": () => "LSFG 4" };
  const percent = n => (n / 100).toLocaleString(I18N.lang, { style: "percent" });

  async function convert(model, flow) {
    try {
      converted(await API.runJob("/api/lossless/convert", { model, flow: Number(flow) }));
    } catch (e) {
      UI.toast(UI.errorText(e), "error");
    }
    await App.reload();
  }

  function badge(s) {
    const state = s.convert.state;
    if (state === "converting") return { text: t("lossless.converting"), kind: "info" };
    if (state === "failed") return { text: t("lossless.failed"), kind: "err" };
    if (s.console_ready) return { text: t("framegen.ready"), kind: "ok" };
    return s.imported ? { text: t("lossless.imported"), kind: "info" } : { text: t("lossless.not_imported"), kind: "warn" };
  }

  function choices(c) {
    if (!c.models.length) return null;
    const model = UI.select(c.models.map(m => ({ value: m, label: MODELS[m]() })), c.model, { "aria-label": t("lossless.model") });
    const flow = UI.select(c.flows.map(n => ({ value: String(n), label: percent(n) })), String(c.flow), { "aria-label": t("lossless.flow") });
    const save = () => convert(model.value, flow.value);
    model.addEventListener("change", save);
    flow.addEventListener("change", save);
    return [UI.field(t("lossless.model"), model), UI.field(t("lossless.flow"), flow)];
  }

  function card(s) {
    const el = UI.el;
    const c = s.convert;
    const retry = c.state === "failed";
    const idle = c.models.length > 0 && (retry || (!c.pack && c.state !== "converting"));
    const note = retry ? UI.errorText({ key: c.error }) : c.state === "converting" || !s.reason ? "" : t(s.reason);
    const onConsole = document.documentElement.classList.contains("console");
    const versions = [s.lsfg4 ? "LSFG 4" : null, s.lsfg3 ? "LSFG 3.1" : null].filter(Boolean);
    const node = UI.card(t("lossless.title"), [
      note ? el("p", { class: "notice" + (retry ? " notice-warn" : ""), text: note }) : null,
      s.files.map(f => UI.row(f.name, [f.version, UI.bytes(f.size)].filter(Boolean).join(" · "))),
      versions.length || s.console_ready ? el("dl", { class: "kv kv-gap" }, [
        versions.length ? [el("dt", { text: t("lossless.holds") }), el("dd", { text: versions.join(", ") })] : null,
        s.console_ready ? [el("dt", { text: t("lossless.pack") }), el("dd", { text: c.pack ? MODELS[c.pack.model]() + " · " + percent(c.pack.flow) : t("lossless.own_pack") })] : null
      ]) : null,
      choices(c),
      s.imported || s.console_ready ? null : el("p", { class: "muted", text: t("lossless.where") })
    ], {
      icon: "frames", key: "lossless", badge: badge(s),
      actions: UI.menu([
        { key: retry ? "common.retry" : "lossless.convert", icon: "refresh", variant: "primary", when: () => idle, action: () => convert(c.model, c.flow) },
        { key: s.files.length > 1 ? "lossless.replace" : "lossless.import", icon: "upload", variant: idle ? "" : "primary", when: () => !onConsole, action: pick },
        { key: "lossless.from_files", icon: "folder", action: () => App.show("files") },
        { key: "common.remove", icon: "trash", variant: "danger", when: () => s.imported || s.console_ready || s.reason === "lossless.reason_pack", action: remove }
      ], {})
    });
    Files.dropzone(node, t("lossless.drop"), items => attempt(items[0].file));
    return node;
  }

  return { card, importPath, accepts: name => FILES.test(name) };
})();
