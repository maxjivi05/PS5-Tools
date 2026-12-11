"use strict";

const Files = (() => {
  const state = { cwd: "/data", selected: new Set(), clip: null };
  const TEXT_MAX = 512 * 1024;
  const ARCHIVE = /\.(zip|7z|rar|tar|tgz|tbz2|txz|gz|xz|bz2|lzma|zst|cab|iso|cpio)$/i;
  const LOADABLE = /\.(elf|bin)$/i;

  const join = (dir, name) => (dir === "/" ? "" : dir) + "/" + name;
  const parent = p => (p.lastIndexOf("/") > 0 ? p.slice(0, p.lastIndexOf("/")) : "/");
  const baseName = p => p.slice(p.lastIndexOf("/") + 1) || "/";

  function crumbs(path, go) {
    const el = UI.el;
    const parts = path.split("/").filter(Boolean);
    const nodes = [el("button", { type: "button", class: "crumb", text: "/", onclick: () => go("/") })];
    let acc = "";
    parts.forEach(p => {
      acc += "/" + p;
      const target = acc;
      nodes.push(el("span", { class: "crumb-sep", text: "›" }));
      nodes.push(el("button", { type: "button", class: "crumb", text: p, onclick: () => go(target) }));
    });
    return el("nav", { class: "crumbs", "aria-label": t("files.path") }, nodes);
  }

  async function askName(title, value, okKey) {
    const inp = UI.input(value || "", { autocapitalize: "off", spellcheck: "false" });
    return UI.dialog({
      title,
      body: UI.field(t("files.name"), inp),
      actions: [{ key: "common.cancel", value: null }, { key: okKey || "common.ok", variant: "primary", run: () => inp.value.trim() || false }]
    });
  }

  async function job(path, body, done) {
    const res = await API.runJob(path, body);
    if (done) UI.toast(t(done, { n: res && res.files }), "ok");
    return res;
  }

  async function viewText(path, refresh) {
    const res = await API.get("/api/fs/read?path=" + encodeURIComponent(path));
    if (res.binary) {
      UI.toast(t("files.binary"), "info");
      return;
    }
    const area = UI.el("textarea", { class: "input", spellcheck: "false", "aria-label": baseName(path) });
    area.value = res.text;
    const saved = await UI.dialog({
      title: baseName(path),
      wide: true,
      body: area,
      actions: [{ key: "common.close", value: false }, { key: "common.save", variant: "primary", icon: "edit", run: async () => {
        await API.post("/api/fs/write", { path, text: area.value });
        return true;
      } }]
    });
    if (saved) {
      UI.toast(t("common.saved"), "ok");
      refresh();
    }
  }

  async function showArchive(path) {
    const res = await API.get("/api/fs/archive?path=" + encodeURIComponent(path));
    const rows = res.entries.slice(0, 500).map(e => UI.row(e.name, e.dir ? t("files.folder") : UI.bytes(e.size)));
    return UI.dialog({
      title: t("files.archive_title", { name: baseName(path), format: res.format }),
      wide: true,
      body: rows.length ? UI.el("div", {}, rows) : UI.empty(t("files.empty"))
    });
  }

  function entryMenu(e, path, ctx, refresh) {
    const isText = !e.dir && e.size <= TEXT_MAX;
    const isArchive = !e.dir && ARCHIVE.test(e.name);
    return [
      { key: "files.open", icon: "folder", when: () => e.dir, action: () => true },
      { key: "files.download", icon: "download", when: () => !e.dir, action: () => {
        const a = UI.el("a", { href: "/api/fs/download?path=" + encodeURIComponent(path), download: e.name });
        document.body.appendChild(a);
        a.click();
        a.remove();
      } },
      { key: "files.edit", icon: "edit", when: () => isText && !isArchive, action: () => viewText(path, refresh) },
      { key: "files.browse_archive", icon: "eye", when: () => isArchive, action: () => showArchive(path) },
      { key: "files.extract_here", icon: "archive", when: () => isArchive, action: () => job("/api/fs/extract", { path, to: parent(path) }, "files.extracted").then(refresh) },
      { key: "files.extract_folder", icon: "archive", when: () => isArchive, action: () => {
        const dest = join(parent(path), e.name.replace(ARCHIVE, "").replace(/\.tar$/i, ""));
        return job("/api/fs/extract", { path, to: dest }, "files.extracted").then(refresh);
      } },
      { key: "files.send", icon: "play", when: c => LOADABLE.test(e.name) && c.elfldr, action: () => Flows.sendGuarded("/api/fs/sendelf", { path }, e.name, "files.sent") },
      { key: "files.copy", icon: "copy", action: () => { state.clip = { mode: "copy", paths: [path] }; UI.toast(t("files.copied", { n: 1 }), "info"); refresh(); } },
      { key: "files.cut", icon: "cut", action: () => { state.clip = { mode: "move", paths: [path] }; UI.toast(t("files.cut_done", { n: 1 }), "info"); refresh(); } },
      { key: "files.rename", icon: "edit", action: async () => {
        const name = await askName(t("files.rename"), e.name, "files.rename");
        if (!name || name === e.name) return;
        await API.post("/api/fs/rename", { from: path, to: join(parent(path), name) });
        refresh();
      } },
      { key: "files.compress", icon: "archive", action: () => compress([path], refresh) },
      { key: "common.delete", icon: "trash", variant: "danger", action: () => remove([path], refresh) }
    ];
  }

  async function compress(paths, refresh) {
    const fmt = UI.select(["zip", "7z", "tar.gz", "tar.xz"].map(f => ({ value: f, label: f })), "zip");
    const name = UI.input(paths.length === 1 ? baseName(paths[0]) : t("files.archive_default"), { autocapitalize: "off", spellcheck: "false" });
    const ok = await UI.dialog({
      title: t("files.compress"),
      body: [UI.field(t("files.name"), name), UI.field(t("files.format"), fmt)],
      actions: [{ key: "common.cancel", value: false }, { key: "files.compress", variant: "primary", value: true }]
    });
    if (!ok) return;
    const to = join(parent(paths[0]), name.value.trim() + "." + fmt.value);
    await job("/api/fs/compress", { paths, to, format: fmt.value }, "files.compressed");
    refresh();
  }

  async function remove(paths, refresh) {
    const msg = paths.length === 1 ? t("files.delete_one", { name: baseName(paths[0]) }) : t("files.delete_many", { n: paths.length });
    if (!(await UI.confirm(t("files.delete_title"), msg, "common.delete", "danger"))) return;
    await job("/api/fs/delete", { paths }, null);
    state.selected.clear();
    UI.toast(t("files.deleted"), "ok");
    refresh();
  }

  async function paste(refresh) {
    const c = state.clip;
    if (!c) return;
    await job(c.mode === "move" ? "/api/fs/move" : "/api/fs/copy", { paths: c.paths, to: state.cwd }, c.mode === "move" ? "files.moved" : "files.pasted");
    if (c.mode === "move") state.clip = null;
    refresh();
  }

  async function ensureDirs(base, rels) {
    const dirs = new Set();
    rels.forEach(r => {
      const parts = r.split("/").slice(0, -1);
      for (let i = 1; i <= parts.length; i++) dirs.add(parts.slice(0, i).join("/"));
    });
    for (const d of Array.from(dirs).sort((x, y) => x.length - y.length)) {
      try {
        await API.post("/api/fs/mkdir", { path: join(base, d) });
      } catch (e) {
        if (e.key !== "error.exists") throw e;
      }
    }
  }

  async function uploadFiles(items, refresh) {
    const el = UI.el;
    const list = items.map(x => (x instanceof File ? { file: x, rel: x.webkitRelativePath || x.name } : x));
    const total = list.reduce((n, x) => n + x.file.size, 0) || 1;
    const bar = UI.progress(0);
    const label = el("p", { class: "muted" });
    const left = el("span");
    const right = el("span");
    let cancelled = false;
    const dlg = UI.dialog({ title: t("files.uploading"), body: [label, bar, el("div", { class: "upload-stats" }, [left, right])],
      actions: [{ key: "common.close", value: null }] }).then(() => {
      cancelled = true;
    });
    const base = state.cwd;
    const started = Date.now();
    let done = 0;
    let ok = 0;
    const tick = cur => {
      const bytes = done + cur;
      bar.set(bytes / total * 100);
      const secs = Math.max(0.5, (Date.now() - started) / 1000);
      left.textContent = t("files.progress_of", { done: UI.bytes(bytes), total: UI.bytes(total) });
      right.textContent = t("files.speed", { speed: UI.bytes(bytes / secs) });
    };
    try {
      await ensureDirs(base, list.map(x => x.rel));
    } catch (e) {
      UI.toast(UI.errorText(e), "error");
    }
    for (const x of list) {
      if (cancelled) break;
      const rel = x.rel.split("/");
      const dir = rel.length > 1 ? join(base, rel.slice(0, -1).join("/")) : base;
      const f = x.file;
      label.textContent = t("files.uploading_name", { name: x.rel, size: UI.bytes(f.size) });
      const send = ow => API.upload(dir, f, ow, p => tick(f.size * p / 100));
      try {
        await send(false);
        ok++;
      } catch (e) {
        if (e.key === "error.exists" && (await UI.confirm(t("files.overwrite_title"), t("files.overwrite_message", { name: x.rel }), "files.overwrite", "danger"))) {
          await send(true).then(() => ok++, err => UI.toast(x.rel + ": " + UI.errorText(err), "error"));
        } else if (e.key !== "error.exists") {
          UI.toast(x.rel + ": " + UI.errorText(e), "error");
        }
      }
      done += f.size;
      tick(0);
    }
    if (!cancelled) UI.closeTopDialog();
    await dlg;
    if (ok) UI.toast(t("files.uploaded", { n: ok }), "ok");
    refresh();
  }

  function readEntry(entry, prefix, out) {
    return new Promise(resolve => {
      if (entry.isFile) {
        entry.file(f => {
          out.push({ file: f, rel: prefix + f.name });
          resolve();
        }, () => resolve());
        return;
      }
      const reader = entry.createReader();
      const all = [];
      const next = () => reader.readEntries(async batch => {
        if (!batch.length) {
          for (const e of all) await readEntry(e, prefix + entry.name + "/", out);
          resolve();
          return;
        }
        all.push(...batch);
        next();
      }, () => resolve());
      next();
    });
  }

  function dropzone(node, refresh) {
    node.classList.add("dropzone");
    node.dataset.drop = t("files.drop_here");
    let depth = 0;
    node.addEventListener("dragenter", ev => {
      ev.preventDefault();
      depth++;
      node.classList.add("drag");
    });
    node.addEventListener("dragover", ev => ev.preventDefault());
    node.addEventListener("dragleave", () => {
      if (--depth <= 0) {
        depth = 0;
        node.classList.remove("drag");
      }
    });
    node.addEventListener("drop", async ev => {
      ev.preventDefault();
      depth = 0;
      node.classList.remove("drag");
      const out = [];
      const entries = Array.from(ev.dataTransfer.items || []).map(i => i.webkitGetAsEntry && i.webkitGetAsEntry()).filter(Boolean);
      if (entries.length) for (const e of entries) await readEntry(e, "", out);
      else Array.from(ev.dataTransfer.files || []).forEach(f => out.push({ file: f, rel: f.name }));
      if (out.length) uploadFiles(out, refresh);
    });
  }

  async function render(root, ctx, life) {
    const el = UI.el;
    const refresh = () => App.reload({ keepFocus: true });
    const go = p => {
      state.cwd = p;
      state.selected.clear();
      App.reload();
    };
    const [places, listing] = await Promise.all([
      API.get("/api/fs/places").catch(() => ({ places: [] })),
      API.get("/api/fs/list?path=" + encodeURIComponent(state.cwd)).catch(e => ({ error: e }))
    ]);
    if (!life.isCurrent()) return;

    const mkPicker = folder => {
      const p = el("input", Object.assign({ type: "file", multiple: "", hidden: "" }, folder ? { webkitdirectory: "" } : {}));
      p.addEventListener("change", () => {
        const files = Array.from(p.files || []);
        p.value = "";
        if (files.length) uploadFiles(files, refresh);
      });
      root.appendChild(p);
      return p;
    };
    const picker = mkPicker(false);
    const folderPicker = mkPicker(true);

    life.actions(UI.menu([
      { key: "files.up", icon: "up", when: () => state.cwd !== "/", action: () => go(parent(state.cwd)) },
      { key: "files.new_folder", icon: "plus", action: async () => {
        const name = await askName(t("files.new_folder"), "", "common.ok");
        if (!name) return;
        await API.post("/api/fs/mkdir", { path: join(state.cwd, name) });
        refresh();
      } },
      { key: "files.upload_folder", icon: "folder", action: () => folderPicker.click() },
      { key: "files.upload", icon: "upload", variant: "primary", action: () => picker.click() },
      { key: "files.paste_n", args: { n: state.clip ? state.clip.paths.length : 0 }, icon: "paste", when: () => !!state.clip, action: () => paste(refresh) }
    ], ctx));

    const placeList = el("div", { class: "places" }, places.places.map(p => el("button", {
      type: "button",
      class: "place",
      "aria-current": state.cwd === p.path || state.cwd.startsWith(p.path + "/") ? "true" : "false",
      onclick: () => go(p.path)
    }, [UI.icon(p.key === "places.usb" ? "archive" : p.path === "/" ? "server" : "folder"), el("span", { class: "place-main" }, [
      el("span", { text: p.key === "places.usb" ? t(p.key, { n: p.path.slice(-1) }) : t(p.key) }),
      el("span", { class: "place-sub", text: p.total ? t("files.free_of", { free: UI.bytes(p.free), total: UI.bytes(p.total) }) : p.path })
    ])])));

    const body = [crumbs(state.cwd, go)];
    if (listing.error) {
      body.push(UI.empty(UI.errorText(listing.error)));
    } else if (!listing.entries.length) {
      body.push(UI.empty(t("files.empty")));
    } else {
      body.push(el("div", { class: "files" }, listing.entries.map(e => {
        const path = join(listing.path, e.name);
        const check = el("input", { type: "checkbox", class: "check", "aria-label": t("files.select_name", { name: e.name }) });
        check.checked = state.selected.has(path);
        const row = el("div", { class: "file" + (check.checked ? " selected" : "") });
        check.addEventListener("change", () => {
          if (check.checked) state.selected.add(path);
          else state.selected.delete(path);
          row.classList.toggle("selected", check.checked);
          drawSel();
        });
        const open = el("button", { type: "button", class: "file-open" + (e.dir ? " is-dir" : "") }, [
          UI.icon(e.dir ? "folder" : ARCHIVE.test(e.name) ? "archive" : "file"),
          el("span", { class: "file-name", text: e.name }),
          el("span", { class: "file-meta", text: e.dir ? "" : UI.bytes(e.size) }),
          el("span", { class: "file-meta", text: new Date(e.mtime * 1000).toLocaleDateString(I18N.lang) })
        ]);
        open.addEventListener("click", async () => {
          if (e.dir) {
            go(path);
            return;
          }
          await UI.dialog({
            title: e.name,
            body: close => [
              el("p", { class: "muted mono", text: path + " · " + UI.bytes(e.size) }),
              UI.menu(entryMenu(e, path, ctx, refresh).map(it => Object.assign({}, it, { action: c => {
                close(null);
                return it.action(c);
              } })), ctx, { vertical: true })
            ]
          });
        });
        row.appendChild(check);
        row.appendChild(open);
        return row;
      })));
      if (listing.truncated) body.push(UI.empty(t("files.truncated")));
    }

    const selbar = el("div", { class: "selbar" });
    const drawSel = () => {
      UI.clear(selbar);
      const n = state.selected.size;
      selbar.hidden = n === 0;
      if (!n) return;
      const paths = Array.from(state.selected);
      selbar.appendChild(el("span", { class: "grow", style: "flex:1", text: t("files.selected_n", { n }) }));
      selbar.appendChild(UI.menu([
        { key: "files.copy", icon: "copy", action: () => { state.clip = { mode: "copy", paths }; state.selected.clear(); UI.toast(t("files.copied", { n }), "info"); refresh(); } },
        { key: "files.cut", icon: "cut", action: () => { state.clip = { mode: "move", paths }; state.selected.clear(); UI.toast(t("files.cut_done", { n }), "info"); refresh(); } },
        { key: "files.compress", icon: "archive", action: () => compress(paths, refresh) },
        { key: "common.delete", icon: "trash", variant: "danger", action: () => remove(paths, refresh) },
        { key: "files.clear", icon: "x", variant: "ghost", action: () => { state.selected.clear(); refresh(); } }
      ], ctx, { small: true }));
    };
    drawSel();
    body.push(selbar);

    const browser = UI.card(null, body);
    dropzone(browser, refresh);
    root.appendChild(el("div", { class: "grid-2" }, [
      UI.card(t("files.places"), placeList, { icon: "server" }),
      browser
    ]));
  }

  return { render };
})();

App.register({
  id: "files",
  liveMs: 15000,
  more: true,
  key: "nav.files",
  icon: "folder",
  render: (root, ctx, life) => Files.render(root, ctx, life)
});
