"use strict";

App.register({
  id: "discfix",
  more: true,
  key: "nav.discfix",
  icon: "usb",
  when: c => c.discfix,
  skeleton: { stack: [4] },
  async render(root, ctx) {
    const el = UI.el;
    const cfgHost = ((ctx.config && ctx.config.elfldr_host) || "").trim();
    const prefill = /^\d{1,3}(\.\d{1,3}){3}$/.test(cfgHost) && !/^(127\.|0\.0\.0\.0$)/.test(cfgHost) ? cfgHost : "";
    const state = { step: 1, ip: prefill, net: null, fw: "13.20", confirmed: false, autoChecked: false };

    const rerender = () => {
      UI.clear(root);
      root.appendChild(build());
    };

    const stepDots = () => el("div", { class: "discfix-steps" },
      [1, 2, 3].map(n => el("span", {
        class: "discfix-dot" + (n === state.step ? " on" : n < state.step ? " done" : ""),
        "aria-hidden": "true"
      })));

    const kv = (label, value, mono) =>
      UI.row(label, "", el("span", { class: "discfix-val" + (mono ? " mono" : ""), text: value }), { key: label });

    function stepNetwork() {
      const ipInput = UI.input(state.ip, {
        placeholder: "192.168.1.50",
        autocapitalize: "off",
        spellcheck: "false",
        inputmode: "decimal",
        "aria-label": t("discfix.ps5_ip")
      });
      const out = el("div", { class: "discfix-net" });

      const show = net => {
        state.net = net;
        state.ip = net.ps5_ip;
        const r = net.recommended;
        UI.clear(out);
        if (net.firmware && !net.firmwares.includes(net.firmware)) {
          out.appendChild(el("p", { class: "err", text: t("discfix.error.firmware", { fw: net.firmware }) }));
          return;
        }
        if (net.rights === "missing") {
          out.appendChild(el("p", { class: "err", text: t("discfix.error.rights") }));
          return;
        }
        if (net.firmware) state.fw = net.firmware;
        const fw = UI.select(net.firmwares.map(v => ({ value: v, label: v })), state.fw, { "aria-label": t("discfix.firmware") });
        fw.addEventListener("change", () => { state.fw = fw.value; });
        out.appendChild(UI.row(t("discfix.firmware"), "", fw, { key: "fw" }));
        out.appendChild(el("p", { class: "muted", text: t("discfix.manual_intro") }));
        out.appendChild(el("p", { text: t("discfix.manual_path") }));
        out.appendChild(el("div", { class: "card-inset" }, [
          kv(t("discfix.ip"), r.ip, true),
          kv(t("discfix.subnet"), r.subnet_mask, true),
          kv(t("discfix.gateway"), r.gateway, true),
          kv(t("discfix.dns"), t("discfix.dns_keep"), false)
        ]));
        out.appendChild(el("p", { class: "muted small", text: t("discfix.manual_note") }));
        if (net.rights === "ask") out.appendChild(el("p", { text: t("discfix.rights_note") }));
        const chk = el("input", { type: "checkbox", id: "discfix-confirm", class: "chk" });
        chk.checked = state.confirmed;
        chk.addEventListener("change", () => {
          state.confirmed = chk.checked;
          next.disabled = !chk.checked;
        });
        out.appendChild(el("label", { class: "discfix-confirm", for: "discfix-confirm" },
          [chk, el("span", { text: t("discfix.manual_done") })]));
        const next = UI.button(t("discfix.continue"), () => {
          if (!state.confirmed) return;
          state.step = 2;
          rerender();
        }, { variant: "primary", icon: "play", disabled: !state.confirmed });
        out.appendChild(el("div", { class: "menu" }, [next]));
      };

      const doCheck = async ip => {
        if (!ip) return;
        state.ip = ip;
        const r = await API.get("/api/discfix?ps5_ip=" + encodeURIComponent(ip));
        if (!r || r.error || !r.netinfo) {
          UI.clear(out);
          out.appendChild(el("p", { class: "err", text: t(r && r.error ? r.error : "discfix.error.netinfo") }));
          return;
        }
        show(r.netinfo);
      };

      const check = UI.button(t("discfix.check"), () => doCheck(ipInput.value.trim()), { variant: "primary", icon: "globe" });

      if (state.net) {
        show(state.net);
      } else if (state.ip && !state.autoChecked) {
        state.autoChecked = true;
        doCheck(state.ip);
      }

      return el("div", {}, [
        el("p", { text: t("discfix.net_intro") }),
        UI.row(t("discfix.ps5_ip"), "", el("div", { class: "discfix-ipbar" }, [ipInput, check]), { key: "ip" }),
        out
      ]);
    }

    function stepRun() {
      const bar = el("div", { class: "discfix-bar" }, el("span", { class: "discfix-fill" }));
      const fill = bar.firstChild;
      const label = el("p", { class: "discfix-status muted", text: t("discfix.run_ready") });
      const back = UI.button(t("discfix.back"), () => { state.step = 1; rerender(); }, { icon: "undo" });
      const start = UI.button(t("discfix.start"), async () => {
        back.disabled = true;
        label.textContent = t("discfix.progress.starting");
        try {
          await API.runJob("/api/discfix/run", { ps5_ip: state.ip, mac: state.net ? state.net.ps5_mac : "", firmware: state.fw }, j => {
            if (typeof j.progress === "number") fill.style.width = Math.max(2, j.progress) + "%";
            if (j.msg && I18N.has(j.msg)) label.textContent = t(j.msg);
          });
          fill.style.width = "100%";
          state.step = 3;
          rerender();
        } catch (e) {
          back.disabled = false;
          fill.style.width = "0%";
          label.textContent = UI.errorText(e);
          label.classList.add("err");
        }
      }, { variant: "primary", icon: "rocket" });

      return el("div", {}, [
        el("p", { text: t("discfix.run_intro") }),
        el("ol", { class: "discfix-list" }, [
          el("li", { text: t("discfix.run_s1") }),
          el("li", { text: t("discfix.run_s2") }),
          el("li", { text: t("discfix.run_s3") })
        ]),
        bar,
        label,
        el("div", { class: "menu" }, [back, start])
      ]);
    }

    function stepDone() {
      return el("div", { class: "discfix-done" }, [
        el("p", { class: "ok-line" }, [UI.icon("check"), el("span", { text: t("discfix.done_title") })]),
        el("p", { text: t("discfix.done_body") }),
        el("p", { class: "muted small", text: t("discfix.done_note") }),
        el("div", { class: "menu" }, [
          UI.button(t("discfix.again"), () => { state.step = 1; state.confirmed = false; rerender(); }, { icon: "refresh" })
        ])
      ]);
    }

    function build() {
      const body = state.step === 1 ? stepNetwork() : state.step === 2 ? stepRun() : stepDone();
      return UI.card(t("discfix.title"), el("div", { class: "discfix" }, [stepDots(), body]), {
        icon: "usb",
        key: "discfix",
        badge: { text: t("discfix.badge"), kind: "warn" }
      });
    }

    root.appendChild(build());
  }
});
