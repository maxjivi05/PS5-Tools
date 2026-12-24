"use strict";

(function () {
  var status = null;
  var open = null;

  function panel(done) {
    if (open) return;
    var css = document.createElement("link");
    css.rel = "stylesheet";
    css.href = "/app/style.css";
    document.head.appendChild(css);
    if (done) {
      ["tlgBar", "tlgTerm", "inkjet", "console", "elnino"].forEach(function (id) {
        var node = document.getElementById(id);
        if (node) node.hidden = true;
      });
    }
    var box = document.createElement("main");
    box.className = "box chain-done";
    var title = document.createElement("h1");
    title.textContent = "PS5-Tools";
    status = document.createElement("p");
    status.className = "status";
    status.setAttribute("role", "status");
    var actions = document.createElement("div");
    actions.className = "actions";
    open = document.createElement("button");
    open.className = "primary";
    open.type = "button";
    open.hidden = true;
    actions.appendChild(open);
    box.appendChild(title);
    box.appendChild(status);
    box.appendChild(actions);
    document.body.appendChild(box);
  }

  function say(key) {
    var node = status || document.getElementById("status");
    if (node) node.textContent = L.t(key);
  }

  function finish(fresh) {
    panel(true);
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

  Net.loaderUp().then(function (up) {
    if (up) return finish(false);
    say("launcher.jailbreaking");
    window.PS5T_CHAIN();
    return Net.wait(15000).then(function () {
      return Net.poll(Net.loaderUp, 285000, 2000);
    }).then(function (ok) {
      if (ok) return finish(true);
      panel(false);
      say("launcher.jb_failed_14");
      return null;
    });
  });
})();
