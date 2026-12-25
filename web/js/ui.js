"use strict";

if (!Element.prototype.replaceChildren) {
  Element.prototype.replaceChildren = function (...nodes) {
    while (this.firstChild) this.removeChild(this.firstChild);
    nodes.forEach(n => this.appendChild(typeof n === "string" ? document.createTextNode(n) : n));
  };
}

const UI = (() => {
  function el(tag, attrs, children) {
    const n = document.createElement(tag);
    if (attrs) {
      for (const k of Object.keys(attrs)) {
        const v = attrs[k];
        if (v === undefined || v === null || v === false) continue;
        if (k === "class") n.className = v;
        else if (k === "text") n.textContent = v;
        else if (k.startsWith("on") && typeof v === "function") n.addEventListener(k.slice(2), v);
        else if (k === "dataset") Object.assign(n.dataset, v);
        else n.setAttribute(k, v === true ? "" : v);
      }
    }
    append(n, children);
    return n;
  }

  function append(n, children) {
    if (children === undefined || children === null || children === false) return;
    if (Array.isArray(children)) children.forEach(c => append(n, c));
    else n.appendChild(children instanceof Node ? children : document.createTextNode(String(children)));
  }

  function clear(n) {
    while (n.firstChild) n.removeChild(n.firstChild);
    return n;
  }

  function icon(name) {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("class", "icon");
    svg.setAttribute("aria-hidden", "true");
    const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
    use.setAttribute("href", "#i-" + name);
    svg.appendChild(use);
    return svg;
  }

  function button(label, onClick, opts) {
    const o = opts || {};
    const b = el("button", {
      type: "button",
      class: "btn" + (o.variant ? " btn-" + o.variant : "") + (o.small ? " btn-sm" : ""),
      disabled: o.disabled,
      title: o.title
    }, [o.icon ? icon(o.icon) : null, el("span", { text: label })]);
    b.addEventListener("click", async ev => {
      ev.preventDefault();
      if (b.disabled || b.dataset.busy) return;
      b.dataset.busy = "1";
      b.classList.add("busy");
      try {
        await onClick(ev);
      } catch (e) {
        toast(errorText(e), "error");
      } finally {
        delete b.dataset.busy;
        b.classList.remove("busy");
      }
    });
    return b;
  }

  function ago(ts) {
    const s = Math.max(0, Math.floor(Date.now() / 1000) - ts);
    if (s < 90) return t("time.just_now");
    if (s < 3600) return t("time.min_ago", { n: Math.round(s / 60) });
    if (s < 86400) return t("time.h_ago", { n: Math.round(s / 3600) });
    if (s < 86400 * 30) return t("time.d_ago", { n: Math.round(s / 86400) });
    return new Date(ts * 1000).toLocaleDateString(I18N.lang);
  }

  function iconButton(name, title, onClick, opts) {
    const o = opts || {};
    const b = button("", onClick, { icon: name, small: true, title, disabled: o.disabled, variant: o.variant });
    b.setAttribute("aria-label", title);
    b.classList.add("btn-icon");
    return b;
  }

  function menu(items, ctx, opts) {
    const o = opts || {};
    const visible = items.filter(it => !it.when || it.when(ctx));
    if (!visible.length) return null;
    return el("div", { class: "menu" + (o.vertical ? " menu-v" : "") + (o.squeeze ? " menu-squeeze" : "") },
      visible.map(it => {
        const disabled = it.disabledWhen ? it.disabledWhen(ctx) : false;
        const label = t(it.key, it.args);
        const b = it.compact ? iconButton(it.icon, label, () => it.action(ctx), { disabled, variant: it.variant })
          : button(label, () => it.action(ctx), { icon: it.icon, variant: it.variant, small: o.small, disabled });
        b.dataset.k = it.key;
        if (o.squeeze && !it.compact) {
          b.setAttribute("aria-label", label);
          b.title = label;
        }
        return b;
      }));
  }

  function card(title, body, opts) {
    const o = opts || {};
    const key = o.key || title;
    return el("section", { class: "card" + (o.class ? " " + o.class : ""), "data-key": key || null }, [
      title ? el("header", { class: "card-head" }, [
        o.icon ? icon(o.icon) : null,
        el("h2", { text: title }),
        o.badge ? badge(o.badge.text, o.badge.kind) : null
      ]) : null,
      el("div", { class: "card-body" }, body),
      o.actions ? el("footer", { class: "card-foot" }, o.actions) : null
    ]);
  }

  const folds = (() => {
    try {
      return JSON.parse(localStorage.getItem("ps5t.folds")) || {};
    } catch (e) {
      return {};
    }
  })();

  function fold(node, opts) {
    const o = opts || {};
    const id = o.id || node.dataset.key;
    const head = node.querySelector(":scope > .card-head");
    const title = head.querySelector("h2");
    const open = folds[id] === true;
    const panel = el("div", { class: "fold-panel", id: "fold-" + id.replace(/[^\w-]/g, "_") }, Array.from(node.children).filter(n => n !== head));
    const meta = [o.sub ? el("span", { class: "fold-sub", text: o.sub }) : null].concat(o.badges || Array.from(head.querySelectorAll(":scope > .badge"))).filter(Boolean);
    const flip = () => setFold(node, toggle.getAttribute("aria-expanded") !== "true", id);
    const toggle = el("button", { type: "button", class: "fold-toggle", "aria-expanded": String(open), "aria-controls": panel.id, onclick: flip }, [
      head.querySelector(":scope > .icon"),
      el("span", { class: "fold-text" }, [
        el("span", { class: "fold-title", text: o.title || title.textContent }),
        meta.length ? el("span", { class: "fold-meta" }, meta) : null
      ])
    ]);
    toggle.dataset.k = "fold";
    title.replaceChildren(toggle);
    head.replaceChildren(...[title, o.quick, el("span", { class: "fold-arrow", "aria-hidden": "true", onclick: flip }, icon("down"))].filter(Boolean));
    panel.hidden = !open;
    node.classList.add("card-fold");
    if (open) node.classList.add("fold-open");
    node.appendChild(panel);
    return node;
  }

  function setFold(node, open, id) {
    const panel = node.querySelector(":scope > .fold-panel");
    const from = panel.hidden ? 0 : panel.offsetHeight;
    folds[id] = open;
    try {
      localStorage.setItem("ps5t.folds", JSON.stringify(folds));
    } catch (e) {
      folds[id] = open;
    }
    node.querySelector(".fold-toggle").setAttribute("aria-expanded", String(open));
    node.classList.toggle("fold-open", open);
    if (panel.foldAnim) panel.foldAnim.cancel();
    panel.hidden = false;
    const full = panel.offsetHeight;
    const anim = Motion.animate(panel, [{ height: from + "px", opacity: full ? from / full : 0 }, { height: (open ? full : 0) + "px", opacity: open ? 1 : 0 }], { duration: open ? 280 : 200 });
    panel.foldAnim = anim;
    if (!anim) {
      panel.hidden = !open;
      return;
    }
    panel.dataset.liveKeep = "1";
    anim.onfinish = () => {
      panel.foldAnim = null;
      delete panel.dataset.liveKeep;
      panel.hidden = !open;
    };
  }

  function badge(text, kind) {
    return el("span", { class: "badge badge-" + (kind || "info"), text });
  }

  function field(label, input) {
    return el("label", { class: "field" }, [el("span", { class: "field-label", text: label }), input]);
  }

  function dirty(node) {
    const host = node && node.closest ? node.closest(".card") : null;
    if (host) host.dataset.dirty = "1";
  }

  function clean(node) {
    const host = node && node.closest ? node.closest(".card") : null;
    if (host) delete host.dataset.dirty;
  }

  function input(value, attrs) {
    const n = el("input", Object.assign({ class: "input", value: value === undefined ? "" : value }, attrs || {}));
    n.addEventListener("input", () => dirty(n));
    return n;
  }

  function select(options, value, attrs) {
    const s = el("select", Object.assign({ class: "input" }, attrs || {}),
      options.map(o => el("option", { value: o.value, text: o.label })));
    s.value = String(value);
    const open = () => { s.dataset.open = "1"; };
    const shut = () => { delete s.dataset.open; };
    s.addEventListener("pointerdown", open);
    s.addEventListener("keydown", ev => {
      if (ev.key === "Enter" || ev.key === " ") open();
    });
    s.addEventListener("change", shut);
    s.addEventListener("blur", shut);
    return s;
  }

  function toggle(checked, attrs) {
    const i = el("input", Object.assign({ type: "checkbox", class: "toggle" }, attrs || {}));
    i.checked = !!checked;
    return i;
  }

  function stats(tiles) {
    const list = tiles.filter(Boolean);
    const box = el("div", { class: "stats stats-" + list.length }, list);
    box.style.setProperty("--n", String(list.length));
    return box;
  }

  function row(main, sub, right, opts) {
    const o = opts || {};
    const key = o.key || main;
    return el("div", { class: "row" + (o.class ? " " + o.class : ""), "data-key": key || null }, [
      o.media || null,
      el("div", { class: "row-main" }, [el("div", { class: "row-title", text: main }), sub ? el("div", { class: "row-sub", text: sub }) : null]),
      right ? el("div", { class: "row-right" }, right) : null
    ]);
  }

  function progress(pct) {
    const bar = el("div", { class: "progress-bar" });
    const wrap = el("div", { class: "progress", role: "progressbar", "aria-valuemin": "0", "aria-valuemax": "100" }, bar);
    const set = p => {
      wrap.classList.toggle("indet", p < 0);
      bar.style.width = p < 0 ? "" : Math.max(0, Math.min(100, p)) + "%";
      wrap.setAttribute("aria-valuenow", String(p));
    };
    set(pct === undefined || pct === null ? 0 : pct);
    wrap.set = set;
    return wrap;
  }

  function stages(steps) {
    const items = steps.map(st => {
      const dot = el("span", { class: "stage-dot" }, [icon("check"), icon("x")]);
      return { st, node: el("li", { class: "stage" }, [dot, el("span", { class: "stage-label", text: t(st.label) })]) };
    });
    const fill = el("div", { class: "stages-fill" });
    const pct = el("span", { class: "stages-pct" });
    const node = el("div", { class: "stages", role: "status", "aria-live": "polite" }, [
      el("ol", { class: "stages-list" }, [el("div", { class: "stages-track" }, fill)].concat(items.map(i => i.node))),
      pct
    ]);
    let at = -1;
    const mark = idx => {
      items.forEach((it, k) => {
        it.node.classList.toggle("done", k < idx);
        it.node.classList.toggle("active", k === idx);
      });
      const span = Math.max(1, items.length - 1);
      fill.style.width = Math.min(100, Math.max(0, idx) / span * 100) + "%";
    };
    const set = (msg, p) => {
      const idx = items.findIndex(it => it.st.msg === msg);
      if (idx > at) {
        at = idx;
        mark(at);
      }
      pct.textContent = p > 0 && p < 100 ? Math.round(p) + "%" : "";
    };
    const settle = (cls, ms) => new Promise(resolve => {
      node.classList.add(cls);
      setTimeout(resolve, window.Motion && Motion.reduced() ? 0 : ms);
    });
    const finish = () => {
      at = items.length;
      mark(at);
      pct.textContent = "";
      return settle("stages-ok", 900);
    };
    const fail = () => {
      items.forEach((it, k) => it.node.classList.toggle("failed", k === Math.max(0, at)));
      pct.textContent = "";
      return settle("stages-bad", 700);
    };
    mark(-1);
    return { node, set, finish, fail };
  }

  let dialogStack = [];

  function dialog(opts) {
    return new Promise(resolve => {
      const prevFocus = document.activeElement;
      const root = document.getElementById("dialogs");
      let done = false;
      const close = value => {
        if (done) return;
        done = true;
        dialogStack = dialogStack.filter(d => d.node !== wrap);
        wrap.classList.add("closing");
        wrap.inert = true;
        setTimeout(() => wrap.remove(), window.Motion && Motion.reduced() ? 0 : 200);
        if (opts.onClose) opts.onClose(value);
        if (prevFocus && document.body.contains(prevFocus)) prevFocus.focus();
        else Nav.focusFirst();
        resolve(value);
      };
      const actions = (opts.actions || [{ key: "common.close", value: null }]).map(a =>
        button(t(a.key), async () => {
          if (a.run) {
            const r = await a.run();
            if (r === false) return;
            close(r === undefined ? a.value : r);
          } else {
            close(a.value);
          }
        }, { variant: a.variant, icon: a.icon }));
      const body = typeof opts.body === "function" ? opts.body(close) : opts.body;
      const box = el("div", { class: "dialog" + (opts.wide ? " dialog-wide" : "") + (opts.class ? " " + opts.class : ""), role: "dialog", "aria-modal": "true", "aria-label": opts.title },
        [el("h2", { class: "dialog-title", text: opts.title }), el("div", { class: "dialog-body" }, body), el("div", { class: "dialog-actions" }, actions)]);
      const wrap = el("div", { class: "dialog-backdrop" }, box);
      wrap.addEventListener("click", ev => {
        if (ev.target === wrap) close(null);
      });
      root.appendChild(wrap);
      dialogStack.push({ node: wrap, close });
      Nav.focusFirst(box);
    });
  }

  function closeTopDialog() {
    const top = dialogStack[dialogStack.length - 1];
    if (top) {
      top.close(null);
      return true;
    }
    return false;
  }

  function topDialog() {
    const top = dialogStack[dialogStack.length - 1];
    return top ? top.node : null;
  }

  function confirm(title, message, okKey, variant) {
    return dialog({
      title,
      body: el("p", { text: message }),
      actions: [
        { key: "common.cancel", value: false },
        { key: okKey || "common.ok", value: true, variant: variant || "primary" }
      ]
    }).then(v => v === true);
  }

  function toast(message, kind) {
    const root = document.getElementById("toasts");
    const n = el("div", { class: "toast toast-" + (kind || "info"), role: "status", text: message });
    root.appendChild(n);
    setTimeout(() => n.classList.add("out"), 3600);
    setTimeout(() => n.remove(), 4200);
  }

  function errorText(e) {
    const key = e && e.key ? e.key : "error.unknown";
    return I18N.has(key) ? t(key) : t("error.unknown");
  }

  function bytes(n) {
    if (!n) return t("common.bytes", { n: 0 });
    const units = ["common.bytes", "common.kb", "common.mb", "common.gb"];
    let i = 0;
    let v = n;
    while (v >= 1024 && i < units.length - 1) {
      v /= 1024;
      i++;
    }
    return t(units[i], { n: i ? v.toFixed(1) : v });
  }

  function until(ts) {
    const s = ts - Math.floor(Date.now() / 1000);
    if (s < 90) return t("time.soon");
    if (s < 3600) return t("time.in_min", { n: Math.round(s / 60) });
    if (s < 86400) return t("time.in_h", { n: Math.round(s / 3600) });
    return t("time.in_d", { n: Math.round(s / 86400) });
  }

  function when(ts, future) {
    if (!ts) return t("common.never");
    if (document.documentElement.classList.contains("console")) return future ? until(ts) : ago(ts);
    return new Date(ts * 1000).toLocaleString(I18N.lang);
  }

  function empty(message, iconName) {
    return el("div", { class: "empty" + (iconName ? " empty-icon" : "") }, [iconName ? icon(iconName) : null, el("span", { text: message })]);
  }

  const thumbs = new Map();

  function initials(name) {
    return String(name || "").split(/\s+/).filter(Boolean).slice(0, 2).map(w => w[0]).join("").toUpperCase();
  }

  function thumb(title, name) {
    const box = el("span", { class: "thumb thumb-fallback", text: initials(name || title) });
    const known = thumbs.get(title);
    if (known === false) return box;
    const img = el("img", { class: "thumb-art", alt: "", src: "/api/icon?title=" + encodeURIComponent(title) });
    const show = () => {
      thumbs.set(title, true);
      box.classList.add("has-art");
    };
    if (known === true) box.classList.add("has-art");
    img.addEventListener("load", show);
    img.addEventListener("error", () => {
      thumbs.set(title, false);
      box.classList.remove("has-art");
      img.remove();
    });
    box.appendChild(img);
    if (img.complete && img.naturalWidth) show();
    return box;
  }


  function hash(v) {
    const str = typeof v === "string" ? v : JSON.stringify(v);
    let h = 5381;
    for (let i = 0; i < str.length; i++) h = ((h << 5) + h + str.charCodeAt(i)) | 0;
    return (h >>> 0).toString(36);
  }

  function list(items) {
    try {
      if (window.Intl && typeof Intl.ListFormat === "function") return new Intl.ListFormat(I18N.lang, { style: "long", type: "conjunction" }).format(items);
    } catch (e) {
      return items.join(", ");
    }
    return items.join(", ");
  }

  return { el, clear, icon, button, iconButton, menu, card, fold, stats, badge, field, input, select, toggle, row, progress, stages, dialog, confirm, toast, errorText, bytes, when, ago, empty, thumb, list, hash, dirty, clean, closeTopDialog, topDialog };
})();
