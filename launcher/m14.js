"use strict";

(function () {
  var status = document.getElementById("status");
  var open = document.getElementById("open");

  function say(key) {
    status.textContent = L.t(key);
  }

  function finish(fresh) {
    say("launcher.starting");
    return Net.startApp(fresh).then(function (up) {
      if (!up) {
        say("launcher.start_failed");
        return;
      }
      say("launcher.running");
      open.textContent = L.t("launcher.open");
      open.addEventListener("click", function () { Net.openApp(fresh); });
      open.hidden = false;
      open.focus();
    });
  }

  function exploit() {
    window.PAIR_VARIANT = "1700";
    window.POC_SCRIPT = "payload.probe757.js";
    window.APNG_PROBE = false;
    window.APNG_GROOM = false;
    var script = document.createElement("script");
    script.src = "src/main.js";
    script.async = false;
    document.body.appendChild(script);
  }

  Net.loaderUp().then(function (up) {
    if (up) return finish(false);
    say("launcher.jailbreaking");
    exploit();
    return Net.wait(15000).then(function () {
      return Net.poll(Net.loaderUp, 105000, 2000);
    }).then(function (ok) {
      if (!ok) {
        say("launcher.jb_failed");
        return null;
      }
      return finish(true);
    });
  });
})();
