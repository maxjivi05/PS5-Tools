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
    return el("div", { class: "menu" + (o.vertical ? " menu-v" : "") },
      visible.map(it => {
        const disabled = it.disabledWhen ? it.disabledWhen(ctx) : false;
        if (it.compact) return iconButton(it.icon, t(it.key, it.args), () => it.action(ctx), { disabled, variant: it.variant });
        return button(t(it.key, it.args), () => it.action(ctx), { icon: it.icon, variant: it.variant, small: o.small, disabled });
      }));
  }

  function card(title, body, opts) {
    const o = opts || {};
    return el("section", { class: "card" + (o.class ? " " + o.class : "") }, [
      title ? el("header", { class: "card-head" }, [
        o.icon ? icon(o.icon) : null,
        el("h2", { text: title }),
        o.badge ? badge(o.badge.text, o.badge.kind) : null
      ]) : null,
      el("div", { class: "card-body" }, body),
      o.actions ? el("footer", { class: "card-foot" }, o.actions) : null
    ]);
  }

  function badge(text, kind) {
    return el("span", { class: "badge badge-" + (kind || "info"), text });
  }

  function field(label, input) {
    return el("label", { class: "field" }, [el("span", { class: "field-label", text: label }), input]);
  }

  function input(value, attrs) {
    return el("input", Object.assign({ class: "input", value: value === undefined ? "" : value }, attrs || {}));
  }

  function select(options, value, attrs) {
    const s = el("select", Object.assign({ class: "input" }, attrs || {}),
      options.map(o => el("option", { value: o.value, text: o.label })));
    s.value = String(value);
    return s;
  }

  function toggle(checked, attrs) {
    const i = el("input", Object.assign({ type: "checkbox", class: "toggle" }, attrs || {}));
    i.checked = !!checked;
    return i;
  }

  function row(main, sub, right, opts) {
    const o = opts || {};
    return el("div", { class: "row" + (o.class ? " " + o.class : "") }, [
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
      const box = el("div", { class: "dialog" + (opts.wide ? " dialog-wide" : ""), role: "dialog", "aria-modal": "true", "aria-label": opts.title },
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

  function when(ts) {
    if (!ts) return t("common.never");
    const d = new Date(ts * 1000);
    return d.toLocaleString(I18N.lang);
  }

  function empty(message) {
    return el("p", { class: "empty", text: message });
  }

  return { el, clear, icon, button, iconButton, menu, card, badge, field, input, select, toggle, row, progress, stages, dialog, confirm, toast, errorText, bytes, when, ago, empty, closeTopDialog, topDialog };
})();
