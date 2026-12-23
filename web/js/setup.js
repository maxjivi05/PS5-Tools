"use strict";

const Setup = (() => {
  const el = UI.el;
  const STEPS = [
    { msg: "job.checking", label: "stage.check" },
    { msg: "job.downloading", label: "stage.download" },
    { msg: "job.installing", label: "stage.install" }
  ];
  const GOALS = { apps: "setup.goal_apps", games: "setup.goal_games", none: "setup.goal_none" };
  const REASONS = { trusted: "setup.kstuff_why", unproven: "setup.kstuff_unproven", test: "setup.kstuff_test" };
  const CHECKS = {
    kstuff: { ok: "payloads.loaded", not_loaded: "setup.not_loaded", missing: "payloads.not_installed", unknown: "setup.no_kstuff" },
    smp: { ok: "payloads.running", not_loaded: "setup.not_loaded", missing: "payloads.not_installed" },
    smp_config: { broken: "setup.smp_broken" },
    backpork: { conflict: "setup.backpork" },
    mounter: { conflict: "setup.mounter" },
    smp_open: { warn: "setup.smp_open" },
    smp_password: { warn: "setup.no_password" },
    kstuff_other: { conflict: "setup.other_kstuff" }
  };

  const LABELS = {
    ok: ["ok", "setup.ok"], not_loaded: ["warn", "setup.warn"], warn: ["warn", "setup.warn"], missing: ["err", "setup.missing"],
    unknown: ["err", "setup.missing"], conflict: ["err", "setup.problem"], broken: ["err", "setup.problem"]
  };

  const goalOf = (state, id) => state.goals.find(g => g.id === id);
  const ready = state => !!state.goal && state.checks.every(c => c.state === "ok" || c.state === "warn");
  const firmware = state => state.firmware || t("setup.unknown");

  function switchRow(choice, key, title, sub) {
    const sw = UI.toggle(choice[key], { "aria-label": title });
    sw.addEventListener("change", () => { choice[key] = sw.checked; });
    return UI.row(title, sub, sw, { key, class: "row-keep" });
  }

  function defaults(state) {
    const k = state.kstuff;
    const safe = !!k && k.trust === "trusted";
    return {
      kstuff: !!k && k.trust !== "test" || !!k && k.installed,
      smp: true,
      boot_kstuff: !!k && (k.listed || (safe && !k.installed)),
      boot_smp: state.smp.listed || !state.smp.installed,
      bind: state.smp.can_bind && state.smp.new,
      fix_kstuff: true,
      fix_backpork: true,
      fix_mounter: true
    };
  }

  function plan(state, id, choice, ctx, redraw) {
    const goal = goalOf(state, id);
    const k = state.kstuff;
    const rows = [];
    if (state.early) rows.push(el("div", { class: "notice notice-warn", text: t("setup.early", { fw: firmware(state) }) }));
    const version = x => x.installed ? [x.name, x.version].filter(Boolean).join(" ") : x.name;
    if (goal.kstuff && k) {
      const why = t(REASONS[k.trust], { fw: firmware(state) });
      rows.push(k.own ? UI.row(version(k), t("payloads.installed"), null, { key: "kstuff" }) : switchRow(choice, "kstuff", version(k), why));
      if (!k.own) rows.push(switchRow(choice, "boot_kstuff", t("setup.boot", { name: "kstuff" })));
    } else if (goal.kstuff) {
      rows.push(el("div", { class: "notice notice-warn", text: t("setup.no_kstuff_fw", { fw: firmware(state) }) }));
    }
    if (goal.smp) {
      rows.push(switchRow(choice, "smp", version(state.smp), t(state.early ? "setup.smp_early" : "setup.smp_why", { fw: firmware(state) })));
      rows.push(switchRow(choice, "boot_smp", t("setup.boot", { name: state.smp.label })));
      if (goal.kstuff && state.order.first === state.smp.id) rows.push(el("p", { class: "muted setup-order", text: t("setup.order", { n: state.order.wait_ms / 1000 }) }));
      if (state.smp.can_bind) rows.push(switchRow(choice, "bind", t("setup.bind"), t("setup.bind_why", { port: state.smp.port })));
      else if (!state.smp.local) rows.push(el("div", { class: "notice notice-warn", text: t("setup.bind_why", { port: state.smp.port }) }));
      if ((state.smp.can_bind || (state.smp.local && state.smp.id === state.order.first)) && !App.locked()) rows.push(noPassword(ctx, redraw));
      if (state.backpork) rows.push(switchRow(choice, "fix_backpork", t("setup.stop", { name: "BackPork" }), t("setup.backpork", { name: state.smp.label })));
    }
    if (goal.smp && state.mounter) rows.push(switchRow(choice, "fix_mounter", t("setup.stop", { name: state.mounter }), t("setup.mounter", { name: state.smp.label, other: state.mounter })));
    if (goal.kstuff && state.others.length) rows.push(switchRow(choice, "fix_kstuff", t("setup.fix_kstuff", { name: state.others.join(", ") }), t("setup.other_kstuff")));
    return rows;
  }

  function noPassword(ctx, redraw) {
    const set = async () => {
      const acct = ctx.account || {};
      if (!acct.set && !(await editAccount(acct))) return;
      await API.post("/api/config", { web_auth: true });
      await App.refresh();
      redraw();
    };
    return el("div", { class: "notice notice-warn split" }, [
      el("span", { class: "grow", text: t("setup.no_password") }),
      UI.button(t("setup.set_password"), set, { small: true, icon: "key" })
    ]);
  }

  function bothOnBoot(state, choice) {
    const k = state.kstuff;
    return choice.smp && choice.boot_smp && !!k && (k.own ? k.listed : choice.kstuff && choice.boot_kstuff);
  }

  async function apply(state, id, choice, host) {
    const goal = goalOf(state, id);
    const body = Object.assign({}, choice, { goal: id, fix_kstuff: choice.fix_kstuff && goal.kstuff && state.others.length > 0, fix_backpork: choice.fix_backpork && goal.smp && state.backpork, fix_mounter: choice.fix_mounter && goal.smp && !!state.mounter });
    const tracker = UI.stages(STEPS);
    host.replaceChildren(tracker.node);
    try {
      const res = await Flows.runBoot("/api/setup", body, "kstuff", j => tracker.set(j.msg, j.pct));
      if (res === Flows.DECLINED) {
        host.replaceChildren();
        return false;
      }
      await tracker.finish();
      return true;
    } catch (e) {
      await tracker.fail();
      host.replaceChildren();
      throw e;
    }
  }

  async function loadNow(ctx) {
    const state = await API.get("/api/setup");
    const goal = goalOf(state, state.goal);
    const smp = goal.smp && state.smp.installed && !state.smp.loaded;
    const kstuff = goal.kstuff && state.kstuff && state.kstuff.installed && !state.kstuff.own && !state.kstuff.loaded;
    const names = [smp ? state.smp.name : null, kstuff ? state.kstuff.name : null].filter(Boolean);
    if (!names.length || !ctx.elfldr) return;
    if (!(await UI.confirm(t("setup.load_title"), names.join(", "), "payloads.load", "primary"))) return;
    if (smp && !(await Flows.loadPayload(state.smp.id, state.smp.name))) return;
    if (smp && kstuff) await new Promise(r => setTimeout(r, state.order.wait_ms));
    if (kstuff) await Flows.loadPayload(state.kstuff.id, state.kstuff.name);
  }

  async function open(state, ctx, rerender) {
    const choice = defaults(state);
    const list = el("div", { class: "setup-plan" });
    const host = el("div");
    let id = state.goal || "apps";
    const picks = state.goals.map(g => UI.button(t(GOALS[g.id]), () => {
      id = g.id;
      draw();
    }));
    const showOrder = () => {
      const line = list.querySelector(".setup-order");
      if (line) line.hidden = !bothOnBoot(state, choice);
    };
    list.addEventListener("change", showOrder);
    const draw = () => {
      picks.forEach((b, i) => {
        const on = state.goals[i].id === id;
        b.classList.toggle("btn-primary", on);
        b.setAttribute("aria-pressed", String(on));
      });
      list.replaceChildren(...plan(state, id, choice, ctx, draw));
      showOrder();
    };
    draw();
    const done = await UI.dialog({
      title: t("setup.title"),
      wide: true,
      body: [el("div", { class: "stack setup-goals" }, picks), list, host],
      actions: [{ key: "common.cancel", value: false }, { key: "setup.apply", variant: "primary", icon: "check", run: () => apply(state, id, choice, host) }]
    });
    if (!done) return;
    UI.toast(t("setup.done"), "ok");
    await rerender();
    await loadNow(ctx);
  }

  function checkRow(state, c) {
    const [kind, label] = LABELS[c.state];
    const name = c.what.startsWith("kstuff") ? "kstuff" : c.what === "backpork" ? "BackPork" : c.what === "mounter" ? state.mounter : state.smp.label;
    const item = c.what === "kstuff" ? state.kstuff : c.what === "smp" ? state.smp : null;
    const load = c.state === "not_loaded" && item && item.installed && !item.own;
    return UI.row(name, t(CHECKS[c.what][c.state], { port: state.smp.port, name: state.smp.label, other: state.mounter }), load
      ? UI.button(t("payloads.load"), () => Flows.loadPayload(item.id, item.name), { small: true, icon: "play" })
      : UI.badge(t(label), kind), { key: c.what, class: "row-keep" });
  }

  function card(state, ctx, rerender) {
    const page = state.smp.proxy && state.smp.loaded && !window.PS5ToolsApp
      ? el("a", { class: "btn btn-sm", href: "http://" + location.hostname + ":" + state.smp.proxy + "/", target: "_blank", rel: "noopener", "data-nav": "" }, [UI.icon("link"), el("span", { text: t("setup.open_smp") })])
      : null;
    return UI.card(t("setup.title"), state.checks.length ? el("div", {}, state.checks.map(c => checkRow(state, c))) : null, {
      icon: "rocket",
      key: "setup",
      badge: state.goal && state.checks.length ? { text: t(ready(state) ? "setup.ready" : "setup.not_ready"), kind: ready(state) ? "ok" : "warn" } : null,
      actions: el("div", { class: "menu" }, [
        UI.button(t(state.goal ? "setup.change" : "setup.start"), () => API.get("/api/setup").then(s => open(s, ctx, rerender)).then(rerender), { small: true, variant: state.goal ? "" : "primary", icon: "rocket" }),
        page
      ])
    });
  }

  return { card };
})();
