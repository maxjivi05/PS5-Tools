"use strict";

(function () {
  var id = decodeURIComponent(location.hash.slice(1)) || new URLSearchParams(location.search).get("m");
  var method = L.methods.filter(function (m) { return m.id === id && m.payload; })[0] || L.methods[0];
  window.LOADER_CONFIG = { ELFLDR_ELF: "shared/" + L.elfldr };
  window.STANDALONE = {
    title: "PS5-Tools " + L.version + " · " + method.name,
    modular: true,
    payloads: [{ name: "launch.js", url: "payloads/launch.js", args: [method.payload] }]
  };
  document.getElementById("status").textContent = L.t("launcher.jailbreaking");
})();
