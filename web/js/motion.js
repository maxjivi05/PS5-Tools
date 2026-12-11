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

  function skeleton() {
    const el = UI.el;
    const line = w => el("span", { class: "sk-line", style: "width:" + w + "%" });
    const card = n => el("div", { class: "card sk-card" }, [el("div", { class: "sk-head" }, [el("span", { class: "sk-dot" }), line(40)]),
      el("div", { class: "sk-body" }, Array.from({ length: n }, (_, i) => line(90 - i * 12)))]);
    return el("div", { class: "page sk" }, el("div", { class: "grid" }, [card(4), card(3), card(5), card(2)]));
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

  function countUp(root) {
    if (reduced()) return;
    root.querySelectorAll(".stat-value, [data-count]").forEach(n => {
      const m = /^(.*?)(\d+(?:\.\d+)?)(.*)$/.exec(n.textContent);
      if (!m) return;
      const target = parseFloat(m[2]);
      const decimals = (m[2].split(".")[1] || "").length;
      const start = performance.now();
      const dur = 700;
      const step = now => {
        const p = Math.min(1, (now - start) / dur);
        const e = 1 - Math.pow(1 - p, 3);
        n.textContent = m[1] + (target * e).toFixed(decimals) + m[3];
        if (p < 1) requestAnimationFrame(step);
      };
      requestAnimationFrame(step);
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

  return { swap, skeleton, indicator, countUp, retitle, init, reduced, setPointer };
})();
