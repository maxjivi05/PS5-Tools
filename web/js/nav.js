"use strict";

const Nav = (() => {
  const FOCUSABLE = "button:not([disabled]), input:not([disabled]), select:not([disabled]), textarea:not([disabled]), a[href], [data-nav]";
  const handlers = { back: null, prevTab: null, nextTab: null };
  const REPEAT_DELAY = 380;
  const REPEAT_RATE = 120;
  let padState = {};
  let rafId = 0;

  function scope() {
    return UI.topDialog() || document.querySelector(".login") || document.getElementById("app");
  }

  function candidates(root) {
    return Array.from(root.querySelectorAll(FOCUSABLE)).filter(n => {
      if (n.closest("[hidden]")) return false;
      const r = n.getBoundingClientRect();
      return r.width > 0 && r.height > 0;
    });
  }

  function focusFirst(root) {
    const list = candidates(root || scope());
    const preferred = list.find(n => n.dataset.autofocus !== undefined) || list.find(n => !n.closest(".tabs")) || list[0];
    if (preferred) {
      preferred.focus({ preventScroll: true });
      reveal(preferred);
    }
  }

  function reveal(n) {
    if (n && n.scrollIntoView) n.scrollIntoView({ block: "nearest", inline: "nearest" });
  }

  function move(dir) {
    if (window.Motion) Motion.setPointer(false);
    const root = scope();
    const list = candidates(root);
    const cur = document.activeElement;
    if (!cur || !root.contains(cur) || cur === document.body) {
      focusFirst(root);
      return;
    }
    const a = cur.getBoundingClientRect();
    const ax = a.left + a.width / 2;
    const ay = a.top + a.height / 2;
    let best = null;
    let bestScore = Infinity;
    for (const n of list) {
      if (n === cur) continue;
      const b = n.getBoundingClientRect();
      const bx = b.left + b.width / 2;
      const by = b.top + b.height / 2;
      let primary;
      let cross;
      if (dir === "left") {
        primary = a.left - b.right;
        cross = Math.max(0, Math.max(a.top, b.top) - Math.min(a.bottom, b.bottom)) ? Math.abs(ay - by) : 0;
      } else if (dir === "right") {
        primary = b.left - a.right;
        cross = Math.max(0, Math.max(a.top, b.top) - Math.min(a.bottom, b.bottom)) ? Math.abs(ay - by) : 0;
      } else if (dir === "up") {
        primary = a.top - b.bottom;
        cross = Math.max(0, Math.max(a.left, b.left) - Math.min(a.right, b.right)) ? Math.abs(ax - bx) : 0;
      } else {
        primary = b.top - a.bottom;
        cross = Math.max(0, Math.max(a.left, b.left) - Math.min(a.right, b.right)) ? Math.abs(ax - bx) : 0;
      }
      if (primary < -2) continue;
      const score = Math.max(0, primary) + cross * 2;
      if (score < bestScore) {
        bestScore = score;
        best = n;
      }
    }
    if (best) {
      best.focus({ preventScroll: true });
      reveal(best);
    }
  }

  function activate() {
    const cur = document.activeElement;
    if (!cur || cur === document.body) return;
    if (cur.tagName === "INPUT" && cur.type === "checkbox") {
      cur.click();
    } else if (cur.tagName === "INPUT" || cur.tagName === "TEXTAREA") {
      cur.focus();
    } else if (cur.tagName === "SELECT") {
      cur.dataset.open = "1";
      try { cur.showPicker(); } catch (e) { cur.click(); }
    } else {
      cur.click();
    }
  }

  function back() {
    if (UI.closeTopDialog()) return;
    const cur = document.activeElement;
    if (cur && (cur.tagName === "INPUT" || cur.tagName === "TEXTAREA" || cur.tagName === "SELECT")) {
      cur.blur();
      return;
    }
    if (handlers.back) handlers.back();
  }

  function isTextEntry(n) {
    return n && ((n.tagName === "INPUT" && !["checkbox", "radio", "button"].includes(n.type)) || n.tagName === "TEXTAREA");
  }

  function onKey(ev) {
    const cur = document.activeElement;
    const typing = isTextEntry(cur);
    const map = { ArrowUp: "up", ArrowDown: "down", ArrowLeft: "left", ArrowRight: "right" };
    if (map[ev.key]) {
      if (typing && (ev.key === "ArrowLeft" || ev.key === "ArrowRight")) return;
      ev.preventDefault();
      move(map[ev.key]);
    } else if (ev.key === "Enter" && cur && cur.tagName === "SELECT") {
      ev.preventDefault();
      activate();
    } else if (ev.key === "Escape" || (ev.key === "Backspace" && !typing)) {
      ev.preventDefault();
      back();
    } else if ((ev.key === "PageUp" || ev.key === "[") && !typing && handlers.prevTab) {
      ev.preventDefault();
      handlers.prevTab();
    } else if ((ev.key === "PageDown" || ev.key === "]") && !typing && handlers.nextTab) {
      ev.preventDefault();
      handlers.nextTab();
    }
  }

  const BUTTONS = { 0: activate, 1: back, 4: () => handlers.prevTab && handlers.prevTab(), 5: () => handlers.nextTab && handlers.nextTab(), 12: () => move("up"), 13: () => move("down"), 14: () => move("left"), 15: () => move("right") };

  function pollPads(ts) {
    rafId = 0;
    const pads = navigator.getGamepads ? Array.from(navigator.getGamepads()).filter(Boolean) : [];
    for (const pad of pads) {
      const axes = pad.axes || [];
      const virtual = {
        12: axes[1] < -0.6,
        13: axes[1] > 0.6,
        14: axes[0] < -0.6,
        15: axes[0] > 0.6
      };
      for (const idx of Object.keys(BUTTONS)) {
        const b = pad.buttons[idx];
        const pressed = (b && b.pressed) || virtual[idx] === true;
        const key = pad.index + ":" + idx;
        const st = padState[key];
        if (pressed && !st) {
          padState[key] = { next: ts + REPEAT_DELAY };
          BUTTONS[idx]();
        } else if (pressed && st && idx >= 12 && ts >= st.next) {
          st.next = ts + REPEAT_RATE;
          BUTTONS[idx]();
        } else if (!pressed && st) {
          delete padState[key];
        }
      }
    }
    if (pads.length) rafId = requestAnimationFrame(pollPads);
  }

  function startPads() {
    if (!rafId) rafId = requestAnimationFrame(pollPads);
  }

  let started = false;

  function init(opts) {
    Object.assign(handlers, opts || {});
    if (started) return;
    started = true;
    document.addEventListener("keydown", onKey);
    const padClass = () => document.documentElement.classList.toggle("pad", !!navigator.getGamepads && Array.from(navigator.getGamepads()).some(Boolean));
    window.addEventListener("gamepadconnected", () => {
      padClass();
      startPads();
    });
    window.addEventListener("gamepaddisconnected", () => {
      padState = {};
      padClass();
    });
    padClass();
    if (navigator.getGamepads && Array.from(navigator.getGamepads()).some(Boolean)) startPads();
  }

  return { init, focusFirst, move };
})();
