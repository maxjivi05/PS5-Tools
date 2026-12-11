"use strict";

window.Net = (function () {
  var APP = "http://127.0.0.1:8090/";
  var LOADER = "http://127.0.0.1:9021";

  function wait(ms) {
    return new Promise(function (ok) { setTimeout(ok, ms); });
  }

  function reach(url, ms) {
    return new Promise(function (ok) {
      var timer = setTimeout(function () { ok(false); }, ms);
      fetch(url, { mode: "no-cors", cache: "no-store" }).then(
        function () { clearTimeout(timer); ok(true); },
        function () { clearTimeout(timer); ok(false); });
    });
  }

  function appUp() {
    return reach(APP + "api/status", 1500);
  }

  function loaderUp() {
    return reach(LOADER + "/", 1500);
  }

  function poll(test, ms, gap) {
    var end = Date.now() + ms;
    function again() {
      return test().then(function (up) {
        if (up || Date.now() > end) return up;
        return wait(gap).then(again);
      });
    }
    return again();
  }

  function startApp(autoload) {
    var url = LOADER + L.self + "?pipe=0" + (autoload ? "&args=--autoload" : "");
    return reach(url, 5000).then(function () {
      return poll(appUp, 20000, 700);
    }).then(function (up) {
      if (up) location.replace(APP + (autoload ? "?jb=1" : ""));
      return up;
    });
  }

  return { APP: APP, wait: wait, appUp: appUp, loaderUp: loaderUp, poll: poll, startApp: startApp };
})();
