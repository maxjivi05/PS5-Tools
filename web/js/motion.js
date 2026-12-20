"use strict";

const Motion = (() => {
  const reduced = () => window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  const LEAVE_MS = 140;
  const LEAD = [0.62, 700];
  const TRAIL = [0.78, 360];
  const FOLLOW = [1, 2400];
  const TRAIL_DELAY = 40;
  const TRACK_MAX = 2000;
  const STILL_MS = 120;

  function Glide(node, measure) {
    const edges = ["l", "t", "r", "b"].reduce((o, k) => (o[k] = { x: 0, v: 0, to: 0, z: 1, k: 2400, wait: 0 }, o), {});
    let placed = false;
    let raf = 0;
    let last = 0;
    let trackUntil = 0;
    let stillSince = 0;
    let target = null;

    function draw() {
      node.style.transform = "translate(" + edges.l.x + "px," + edges.t.x + "px)";
      node.style.width = Math.max(0, edges.r.x - edges.l.x) + "px";
      node.style.height = Math.max(0, edges.b.x - edges.t.x) + "px";
    }

    function aim(e, value, spec, wait) {
      e.to = value;
      e.z = spec[0];
      e.k = spec[1];
      e.wait = wait || 0;
    }

    function axis(a, b, from0, from1, to0, to1) {
      const delta = (to0 + to1) / 2 - (from0 + from1) / 2;
      if (Math.abs(delta) < 2) {
        aim(a, to0, FOLLOW);
        aim(b, to1, FOLLOW);
      } else if (delta > 0) {
        aim(b, to1, LEAD);
        aim(a, to0, TRAIL, TRAIL_DELAY);
      } else {
        aim(a, to0, LEAD);
        aim(b, to1, TRAIL, TRAIL_DELAY);
      }
    }

    function snap(r) {
      edges.l.x = edges.l.to = r.left;
      edges.t.x = edges.t.to = r.top;
      edges.r.x = edges.r.to = r.right;
      edges.b.x = edges.b.to = r.bottom;
      for (const k in edges) edges[k].v = 0;
      placed = true;
      draw();
    }

    function step(now) {
      raf = 0;
      const dt = Math.min(0.034, (now - (last || now)) / 1000) || 0.016;
      last = now;
      let tracking = target && now < trackUntil;
      if (tracking) {
        const r = measure(target);
        if (r) {
          const moved = Math.abs(r.left - edges.l.to) > 0.5 || Math.abs(r.right - edges.r.to) > 0.5 ||
            Math.abs(r.top - edges.t.to) > 0.5 || Math.abs(r.bottom - edges.b.to) > 0.5;
          if (moved) {
            edges.l.to = r.left;
            edges.r.to = r.right;
            edges.t.to = r.top;
            edges.b.to = r.bottom;
            stillSince = now;
          } else if (now - stillSince > STILL_MS) {
            tracking = false;
            trackUntil = 0;
          }
        }
      }
      let busy = tracking;
      for (const k in edges) {
        const e = edges[k];
        if (e.wait > 0) {
          e.wait -= dt * 1000;
          busy = true;
          continue;
        }
        const c = 2 * e.z * Math.sqrt(e.k);
        const n = 4;
        const h = dt / n;
        for (let i = 0; i < n; i++) {
          e.v += (-e.k * (e.x - e.to) - c * e.v) * h;
          e.x += e.v * h;
        }
        if (Math.abs(e.x - e.to) < 0.3 && Math.abs(e.v) < 4) {
          e.x = e.to;
          e.v = 0;
        } else {
          busy = true;
        }
      }
      draw();
      if (busy) raf = requestAnimationFrame(step);
      else last = 0;
    }

    function run(trackMs) {
      if (trackMs) {
        const now = performance.now();
        trackUntil = Math.max(trackUntil, now + trackMs);
        stillSince = now;
      }
      if (!raf) raf = requestAnimationFrame(step);
    }

    function to(el, instant) {
      target = el;
      const r = measure(el);
      if (!r) return;
      if (!placed || instant || reduced()) {
        snap(r);
        run(TRACK_MAX);
        return;
      }
      axis(edges.l, edges.r, edges.l.x, edges.r.x, r.left, r.right);
      axis(edges.t, edges.b, edges.t.x, edges.b.x, r.top, r.bottom);
      run(TRACK_MAX);
    }

    function follow(trackMs) {
      if (!target) return;
      for (const k in edges) {
        edges[k].z = FOLLOW[0];
        edges[k].k = FOLLOW[1];
      }
      run(trackMs || 200);
    }

    function reset() {
      placed = false;
      target = null;
    }

    return { to, follow, reset, get target() { return target; } };
  }

  function revive(page) {
    page.classList.remove("page-leave", "page-enter", "page-fade");
    page.style.top = "";
    page.removeAttribute("aria-hidden");
    page.inert = false;
    return page;
  }

  function swap(host, next, dir) {
    revive(next);
    stagger(next);
    const old = Array.from(host.children);
    if (!dir || reduced() || !old.length) {
      host.replaceChildren(next);
      if (dir) next.classList.add("page-fade");
      return;
    }
    const y = window.scrollY;
    old.forEach(n => {
      n.classList.remove("page-enter", "page-fade");
      n.classList.add("page-leave");
      n.style.top = -y + "px";
      n.setAttribute("aria-hidden", "true");
      n.inert = true;
      setTimeout(() => {
        if (n.classList.contains("page-leave")) n.remove();
      }, LEAVE_MS);
    });
    window.scrollTo(0, 0);
    next.classList.add("page-enter");
    host.appendChild(next);
  }

  function stagger(page) {
    let i = 0;
    const items = page.querySelectorAll(":scope > .stats > *, :scope > .grid > *, :scope > .grid-2 > *, :scope > .card, :scope > .section-title, :scope > .stack > *");
    items.forEach(n => {
      if (i > 9) return;
      n.style.setProperty("--i", String(i));
      n.querySelectorAll(".row, .file").forEach((r, j) => {
        if (j > 7) return;
        r.style.setProperty("--i0", String(i));
        r.style.setProperty("--j", String(j));
      });
      i++;
    });
  }

  function skeleton(spec) {
    const el = UI.el;
    const sp = spec || { grid: [4, 3, 5, 2] };
    const line = w => el("span", { class: "sk-line", style: "width:" + Math.max(20, w) + "%" });
    const card = n => el("div", { class: "card sk-card" }, [el("div", { class: "sk-head" }, [el("span", { class: "sk-dot" }), line(40)]),
      el("div", { class: "sk-body" }, Array.from({ length: n }, (_, i) => line(90 - i * 12)))]);
    const tile = () => el("div", { class: "stat-tile sk-card" }, [el("span", { class: "sk-dot sk-dot-lg" }), el("span", { class: "sk-body sk-tile" }, [line(60), line(40)])]);
    return el("div", { class: "page sk" }, [
      sp.label ? el("p", { class: "sk-label", text: t(sp.label) }) : null,
      sp.stats ? el("div", { class: "stats" }, Array.from({ length: sp.stats }, tile)) : null,
      sp.grid ? el("div", { class: "grid" }, sp.grid.map(card)) : null,
      sp.grid2 ? el("div", { class: "grid-2" }, sp.grid2.map(card)) : null,
      sp.stack ? el("div", { class: "stack" }, sp.stack.map(card)) : null
    ]);
  }

  const EASE = "cubic-bezier(.2,.8,.2,1)";
  const FOCUSABLE = "button:not([disabled]), input:not([disabled]), select:not([disabled]), textarea:not([disabled]), a[href], [data-nav]";
  const HELD = "[data-dirty], [data-live-keep], .busy, select[data-open]";
  const LAYOUT = ".page, .grid, .grid-2, .stats, .menu-host, .page-actions, .page > .stack";

  function animate(n, frames, opts) {
    if (reduced() || typeof n.animate !== "function") return null;
    return n.animate(frames, Object.assign({ easing: EASE }, opts));
  }

  function unstagger(root) {
    root.classList.remove("page-enter", "page-fade");
    root.querySelectorAll('[style*="--i"], [style*="--j"]').forEach(n => {
      n.style.removeProperty("--i");
      n.style.removeProperty("--i0");
      n.style.removeProperty("--j");
      if (!n.getAttribute("style")) n.removeAttribute("style");
    });
  }

  function focusKey(n, root) {
    const parts = [];
    for (let p = n; p && p !== root; p = p.parentElement) if (p.dataset && p.dataset.key) parts.push(p.dataset.key);
    const own = n.dataset.k || n.getAttribute("aria-label") || n.tagName + ":" + (n.textContent || "").trim().slice(0, 60);
    return parts.reverse().join("/") + "|" + own;
  }

  function focusables(root) {
    return Array.from(root.querySelectorAll(FOCUSABLE)).filter(n => !n.closest("[hidden], [inert], .page-leave"));
  }

  function keyedFocus(root) {
    const seen = {};
    return focusables(root).map(n => {
      const k = focusKey(n, root);
      seen[k] = (seen[k] || 0) + 1;
      return { n, k: k + "#" + seen[k] };
    });
  }

  function remember(root) {
    const a = document.activeElement;
    if (!a || a === document.body || !root.contains(a)) return null;
    const list = keyedFocus(root);
    const at = list.findIndex(x => x.n === a);
    const row = a.closest("[data-key]");
    return { node: a, key: at >= 0 ? list[at].k : focusKey(a, root), index: at, row: row && row !== root ? focusKey(row, root) : null };
  }

  function restore(root, mem) {
    if (!mem) return;
    if (mem.node.isConnected && root.contains(mem.node) && !mem.node.closest("[inert]") && !mem.node.disabled) {
      if (document.activeElement !== mem.node) mem.node.focus({ preventScroll: true });
      return;
    }
    const list = keyedFocus(root);
    let hit = list.find(x => x.k === mem.key);
    if (!hit && mem.row) {
      const prefix = mem.row.split("|")[0];
      hit = list.find(x => prefix && x.k.split("|")[0] === prefix);
    }
    if (!hit && list.length && mem.index >= 0) hit = list[Math.min(mem.index, list.length - 1)];
    if (hit) hit.n.focus({ preventScroll: true });
  }

  function keyOf(n) {
    if (n.dataset && n.dataset.key) return "k:" + n.dataset.key;
    return "t:" + n.tagName + "." + String(n.className && n.className.baseVal === undefined ? n.className : "").split(" ")[0];
  }

  function keysOf(nodes) {
    const seen = {};
    return nodes.map(n => {
      const k = keyOf(n);
      seen[k] = (seen[k] || 0) + 1;
      return k + "#" + seen[k];
    });
  }

  function forms(n) {
    return n.matches("input, select, textarea") ? [n] : Array.from(n.querySelectorAll("input, select, textarea"));
  }

  function same(a, b) {
    if (!a.isEqualNode(b)) return false;
    const fa = forms(a);
    const fb = forms(b);
    return fa.length === fb.length && fa.every((x, i) => x.value === fb[i].value && x.checked === fb[i].checked);
  }

  function held(n) {
    return n.matches(HELD) || !!n.querySelector(HELD);
  }

  function rects(root, base, out) {
    const kids = Array.from(root.children);
    keysOf(kids).forEach((k, i) => {
      const n = kids[i];
      const path = base + "/" + k;
      out.set(path, n.getBoundingClientRect());
      if (n.matches(LAYOUT)) rects(n, path, out);
    });
    return out;
  }

  function slide(root, base, before, skip) {
    const kids = Array.from(root.children);
    keysOf(kids).forEach((k, i) => {
      const n = kids[i];
      if (skip.has(n)) return;
      const path = base + "/" + k;
      const was = before.get(path);
      if (was) {
        const now = n.getBoundingClientRect();
        const dx = was.left - now.left;
        const dy = was.top - now.top;
        if (Math.abs(dx) > 1 || Math.abs(dy) > 1) {
          animate(n, [{ transform: "translate(" + dx + "px," + dy + "px)" }, { transform: "none" }], { duration: 320 });
          return;
        }
      }
      if (n.matches(LAYOUT)) slide(n, path, before, skip);
    });
  }

  function countFrom(oldNode, newNode) {
    const from = Array.from(oldNode.querySelectorAll(".stat-value, [data-count]"));
    Array.from(newNode.querySelectorAll(".stat-value, [data-count]")).forEach((n, i) => {
      const o = from[i];
      if (!o) return;
      const a = /^(.*?)(\d+(?:\.\d+)?)(.*)$/.exec(o.textContent);
      const b = /^(.*?)(\d+(?:\.\d+)?)(.*)$/.exec(n.textContent);
      if (!a || !b || a[2] === b[2] || a[1] !== b[1] || a[3] !== b[3]) return;
      count(n, parseFloat(a[2]), b);
    });
  }

  function exit(n) {
    n.inert = true;
    n.setAttribute("aria-hidden", "true");
    const h = n.offsetHeight;
    const a = animate(n, [
      { opacity: 1, height: h + "px", transform: "none" },
      { opacity: 0, height: "0px", marginTop: "0px", marginBottom: "0px", paddingTop: "0px", paddingBottom: "0px", transform: "scale(.98)" }
    ], { duration: 160 });
    if (!a) {
      n.remove();
      return;
    }
    n.style.overflow = "hidden";
    a.onfinish = () => n.remove();
  }

  function patchList(op, np, st) {
    const olds = Array.from(op.children);
    const news = Array.from(np.children);
    const byKey = new Map();
    keysOf(olds).forEach((k, i) => byKey.set(k, olds[i]));
    const used = new Set();
    const out = keysOf(news).map((k, i) => {
      const n = news[i];
      const o = byKey.get(k);
      if (!o) {
        st.entered.push(n);
        return n;
      }
      used.add(o);
      if (held(o)) {
        st.held = true;
        return o;
      }
      if (same(o, n)) return o;
      if (o.matches(LAYOUT) && o.tagName === n.tagName && o.className === n.className) {
        patchList(o, n, st);
        return o;
      }
      st.replaced.push([o, n]);
      o.replaceWith(n);
      return n;
    });
    const gone = olds.filter(o => !used.has(o));
    gone.forEach(o => {
      if (held(o)) {
        st.held = true;
        const at = olds.indexOf(o);
        const prev = olds.slice(0, at).reverse().find(x => out.includes(x));
        out.splice(prev ? out.indexOf(prev) + 1 : 0, 0, o);
      }
    });
    const leaving = new Set(gone.filter(o => !out.includes(o)));
    let cursor = op.firstElementChild;
    out.forEach(n => {
      while (cursor && leaving.has(cursor)) cursor = cursor.nextElementSibling;
      if (cursor === n) {
        cursor = cursor.nextElementSibling;
        return;
      }
      op.insertBefore(n, cursor);
    });
    leaving.forEach(o => st.gone.push(o));
  }

  function patch(oldRoot, newRoot) {
    unstagger(oldRoot);
    const mem = remember(oldRoot);
    const before = rects(oldRoot, "", new Map());
    const st = { entered: [], replaced: [], gone: [], held: false };
    patchList(oldRoot, newRoot, st);
    const fresh = new Set(st.entered.concat(st.gone));
    slide(oldRoot, "", before, fresh);
    st.entered.forEach(n => animate(n, [{ opacity: 0, transform: "translateY(10px)" }, { opacity: 1, transform: "none" }], { duration: 280 }));
    st.replaced.forEach(([o, n]) => countFrom(o, n));
    restore(oldRoot, mem);
    st.gone.forEach(exit);
    if (ring && ring.classList.contains("on")) ringGlide.follow(360);
    return st;
  }

  function flip(host, render) {
    const mem = remember(host);
    const before = new Map();
    host.querySelectorAll("[data-key]").forEach(n => before.set(n.dataset.key, n.getBoundingClientRect().top));
    render();
    restore(host, mem);
    host.querySelectorAll("[data-key]").forEach(n => {
      const was = before.get(n.dataset.key);
      if (was === undefined) {
        animate(n, [{ opacity: 0, transform: "scale(.97)" }, { opacity: 1, transform: "none" }], { duration: 260 });
        return;
      }
      const dy = was - n.getBoundingClientRect().top;
      if (dy) animate(n, [{ transform: "translateY(" + dy + "px)" }, { transform: "none" }], { duration: 320 });
    });
    if (ring && ring.classList.contains("on")) ringGlide.follow(360);
  }

  function slideIn(host, next, dir) {
    const old = Array.from(host.children);
    old.forEach(n => {
      n.inert = true;
      n.classList.add("slide-out");
      if (!reduced()) {
        n.style.setProperty("--dir", String(dir || 0));
        setTimeout(() => n.remove(), LEAVE_MS);
      } else {
        n.remove();
      }
    });
    next.style.setProperty("--dir", String(dir || 0));
    next.classList.add("slide-in");
    host.appendChild(next);
  }

  const glides = new WeakMap();

  function indicator(tabs) {
    let g = glides.get(tabs);
    if (!g) {
      const node = UI.el("span", { class: "glide", "aria-hidden": "true" });
      tabs.prepend(node);
      g = { node, glide: Glide(node, el => el.isConnected ? { left: el.offsetLeft, top: el.offsetTop, right: el.offsetLeft + el.offsetWidth, bottom: el.offsetTop + el.offsetHeight } : null) };
      glides.set(tabs, g);
    }
    const sel = Array.from(tabs.querySelectorAll('.tab[aria-selected="true"]')).find(n => n.offsetParent !== null);
    if (!sel) return;
    const first = !g.node.classList.contains("on");
    requestAnimationFrame(() => {
      g.glide.to(sel, first);
      g.node.classList.add("on");
    });
  }

  function count(n, from, m) {
    if (reduced()) return;
    const target = parseFloat(m[2]);
    const decimals = (m[2].split(".")[1] || "").length;
    const start = performance.now();
    const dur = 700;
    const step = now => {
      const p = Math.min(1, (now - start) / dur);
      const e = 1 - Math.pow(1 - p, 3);
      n.textContent = m[1] + (from + (target - from) * e).toFixed(decimals) + m[3];
      if (p < 1) requestAnimationFrame(step);
    };
    requestAnimationFrame(step);
  }

  function countUp(root) {
    root.querySelectorAll(".stat-value, [data-count]").forEach(n => {
      const m = /^(.*?)(\d+(?:\.\d+)?)(.*)$/.exec(n.textContent);
      if (m) count(n, 0, m);
    });
  }

  function ripple(ev) {
    const host = ev.target.closest(".btn, .stat-tile, .file-open, .place, .crumb");
    if (!host || host.disabled || reduced()) return;
    const r = host.getBoundingClientRect();
    const size = Math.max(r.width, r.height) * 2.2;
    const x = (ev.clientX || r.left + r.width / 2) - r.left - size / 2;
    const y = (ev.clientY || r.top + r.height / 2) - r.top - size / 2;
    const s = UI.el("span", { class: "ripple", style: "width:" + size + "px;height:" + size + "px;left:" + x + "px;top:" + y + "px" });
    host.appendChild(s);
    setTimeout(() => s.remove(), 650);
  }

  function retitle(node, text) {
    if (node.textContent === text) return;
    node.textContent = text;
    node.classList.remove("title-in");
    void node.offsetWidth;
    node.classList.add("title-in");
  }

  let ring = null;
  let ringGlide = null;
  let pointer = false;
  const OUT = 3;

  function rectOf(el) {
    if (!el || !el.isConnected) return null;
    const r = el.getBoundingClientRect();
    if (!r.width && !r.height) return null;
    return { left: r.left - OUT, top: r.top - OUT, right: r.right + OUT, bottom: r.bottom + OUT };
  }

  function ringFor(el) {
    if (!ring) return;
    const show = !pointer && el && el !== document.body && el.matches("button, input, select, textarea, a[href], [data-nav]") && !el.closest(".page-leave");
    document.documentElement.classList.toggle("glide-focus", !pointer);
    if (!show) {
      ring.classList.remove("on");
      ringGlide.reset();
      return;
    }
    const radius = parseFloat(getComputedStyle(el).borderRadius) || 10;
    ring.style.borderRadius = Math.min(radius + OUT, 999) + "px";
    const wasOn = ring.classList.contains("on");
    ringGlide.to(el, !wasOn);
    ring.classList.add("on");
  }

  function setPointer(on) {
    if (pointer === on) return;
    pointer = on;
    document.documentElement.classList.toggle("pointer-mode", on);
    ringFor(on ? null : document.activeElement);
  }

  function onScroll() {
    if (ring && ring.classList.contains("on")) ringGlide.follow(250);
  }

  function onHead() {
    const head = document.querySelector(".page-head");
    if (head) head.classList.toggle("scrolled", window.scrollY > 4);
  }

  function init() {
    ring = UI.el("div", { class: "focus-ring", "aria-hidden": "true" });
    document.body.appendChild(ring);
    ringGlide = Glide(ring, rectOf);
    document.addEventListener("pointerdown", ripple, { passive: true });
    let mx = -1;
    let my = -1;
    document.addEventListener("mousemove", ev => {
      const real = mx >= 0 && (Math.abs(ev.screenX - mx) > 2 || Math.abs(ev.screenY - my) > 2);
      mx = ev.screenX;
      my = ev.screenY;
      if (real) setPointer(true);
    }, { passive: true });
    document.addEventListener("pointerdown", () => setPointer(true), { passive: true });
    document.addEventListener("keydown", () => setPointer(false), true);
    window.addEventListener("gamepadconnected", () => setPointer(false));
    document.addEventListener("focusin", ev => ringFor(ev.target));
    window.addEventListener("focus", () => ringFor(document.activeElement));
    document.addEventListener("focusout", () => setTimeout(() => {
      if (document.activeElement === document.body || !document.activeElement) ringFor(null);
    }, 60));
    window.addEventListener("scroll", () => { onScroll(); onHead(); }, { passive: true, capture: true });
    window.addEventListener("resize", () => {
      const tabs = document.getElementById("tabs");
      if (tabs) indicator(tabs);
      onScroll();
    });
  }

  return { swap, skeleton, indicator, countUp, retitle, init, reduced, setPointer, patch, flip, slideIn, animate };
})();
