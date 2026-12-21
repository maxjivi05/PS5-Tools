"use strict";

const Lossless = (() => {
  const MAX = 64 * 1024 * 1024;
  const FILES = /\.(dll|ngp)$/i;
  let picker = null;

  async function done() {
    await App.reload();
    UI.toast(t("lossless.imported"), "ok");
  }

  async function send(file) {
    if (!file) return;
    if (file.size > MAX) throw { key: "lossless.too_large" };
    const box = Files.transfer(t("lossless.importing"));
    box.label.textContent = t("files.uploading_name", { name: file.name, size: UI.bytes(file.size) });
    const up = API.put("/api/lossless", file, p => box.tick(file.size * p / 100, file.size));
    box.cancelled.then(() => up.abort());
    try {
      await up;
    } finally {
      await box.close();
    }
    await done();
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
    await API.post("/api/lossless/import", { path });
    await done();
  }

  async function remove() {
    if (!(await UI.confirm(t("lossless.remove_title"), t("lossless.remove_message"), "common.remove", "danger"))) return;
    await API.del("/api/lossless");
    await App.reload();
  }

  function card(s) {
    const el = UI.el;
    const onConsole = document.documentElement.classList.contains("console");
    const versions = [s.lsfg4 ? "LSFG 4" : null, s.lsfg3 ? "LSFG 3.1" : null].filter(Boolean);
    const badge = s.console_ready ? { text: t("framegen.ready"), kind: "ok" } : s.imported ? { text: t("lossless.imported"), kind: "info" } : { text: t("lossless.not_imported"), kind: "warn" };
    const node = UI.card(t("lossless.title"), [
      s.reason ? el("p", { class: "notice", text: t(s.reason) }) : null,
      s.files.map(f => UI.row(f.name, [f.version, UI.bytes(f.size)].filter(Boolean).join(" · "))),
      versions.length ? el("dl", { class: "kv kv-gap" }, [el("dt", { text: t("lossless.holds") }), el("dd", { text: versions.join(", ") })]) : null,
      s.imported || s.console_ready ? null : el("p", { class: "muted", text: t("lossless.where") })
    ], {
      icon: "frames", key: "lossless", badge,
      actions: UI.menu([
        { key: s.files.length > 1 ? "lossless.replace" : "lossless.import", icon: "upload", variant: "primary", when: () => !onConsole, action: pick },
        { key: "lossless.from_files", icon: "folder", action: () => App.show("files") },
        { key: "common.remove", icon: "trash", variant: "danger", when: () => s.imported || s.console_ready || s.reason === "lossless.reason_pack", action: remove }
      ], {})
    });
    Files.dropzone(node, t("lossless.drop"), items => attempt(items[0].file));
    return node;
  }

  return { card, importPath, accepts: name => FILES.test(name) };
})();
