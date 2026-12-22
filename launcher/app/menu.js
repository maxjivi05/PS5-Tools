"use strict";

(function () {
  var $ = function (id) { return document.getElementById(id); };
  var match = /PlayStation 5\/(\d+\.\d+)/.exec(navigator.userAgent);
  var query = new URLSearchParams(location.search);
  var fwText = match ? match[1] : query.get("fw");
  var fw = fwText ? parseFloat(fwText) : 0;
  var methods = L.methods.filter(function (m) { return !fw || (fw >= m.min && fw <= m.max); });
  var jb = $("jb");
  var open = $("open");
  var pick = $("method");

  var main = null;
  var from = null;
  var moved = false;

  function lead(button) {
    main = button;
    button.focus();
  }

  document.addEventListener("mousemove", function (e) {
    if (!from) from = [e.clientX, e.clientY];
    else if (Math.abs(e.clientX - from[0]) + Math.abs(e.clientY - from[1]) > 4) moved = true;
  });

  document.addEventListener("click", function (e) {
    if (moved || !main || main.hidden || main.disabled || e.target.closest("button, select, label, a")) return;
    main.click();
  });

  function say(key, vars) {
    $("status").textContent = key ? L.t(key, vars) : "";
  }

  function busy(on) {
    jb.disabled = on;
    open.disabled = on;
    pick.disabled = on;
  }

  function cached() {
    return fetch(L.base + "__complete__", { cache: "no-store" }).then(function (r) {
      return r.text();
    }).then(function (marker) {
      return marker.trim() === L.version;
    }, function () { return false; });
  }

  function showMethods() {
    methods.forEach(function (m) {
      var o = document.createElement("option");
      o.value = m.id;
      o.textContent = m.name + " · " + m.min.toFixed(2) + "–" + m.max.toFixed(2) + (m.experimental ? " · " + L.t("launcher.experimental") : "");
      pick.appendChild(o);
    });
    $("pick-label").textContent = L.t("launcher.method");
    $("pick").hidden = methods.length < 2;
    if (methods.length === 1 && methods[0].experimental) $("fw").textContent += " · " + L.t("launcher.experimental");
  }

  jb.textContent = L.t("launcher.jailbreak");
  open.textContent = L.t("launcher.open");
  $("fw").textContent = fwText ? L.t("launcher.firmware", { v: fwText }) : "";
  say("launcher.checking");
  busy(true);

  jb.addEventListener("click", function () {
    busy(true);
    var id = pick.value || methods[0].id;
    var chosen = methods.filter(function (m) { return m.id === id; })[0] || methods[0];
    location.href = L.base + (chosen.page || "jailbreak.html#" + encodeURIComponent(chosen.id));
  });

  open.addEventListener("click", function () {
    busy(true);
    say("launcher.starting");
    Net.startApp(false).then(function (up) {
      if (up) {
        Net.openApp(false);
        return;
      }
      say("launcher.start_failed");
      busy(false);
    });
  });

  Net.appUp().then(function (up) {
    if (up) {
      location.replace(Net.APP);
      return null;
    }
    return Promise.all([Net.loaderUp(), cached()]);
  }).then(function (state) {
    if (!state) return;
    var jailbroken = state[0];
    jb.hidden = false;
    open.hidden = false;
    if (jailbroken) {
      jb.hidden = true;
      open.className = "primary";
      say("launcher.jailbroken");
      busy(false);
      lead(open);
      return;
    }
    open.disabled = true;
    if (!methods.length) {
      jb.hidden = true;
      say("launcher.unsupported", { v: fwText });
      return;
    }
    if (!state[1]) {
      jb.hidden = true;
      say("launcher.not_saved");
      return;
    }
    showMethods();
    say("launcher.not_jailbroken");
    jb.disabled = false;
    pick.disabled = false;
    lead(jb);
  });
})();
