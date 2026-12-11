"use strict";

(function () {
  var status = document.getElementById("status");
  var fill = document.getElementById("fill");
  var cache = window.applicationCache;
  var finished = false;
  var loaded = 0;

  function say(key, vars) {
    status.textContent = L.t(key, vars);
  }

  function fail(why) {
    if (finished) return;
    finished = true;
    say("launcher.save_failed");
    var text = String(why && why.message || why || "unknown") + " status=" + (cache ? cache.status : "none") + " files=" + loaded;
    fetch("/failed?why=" + encodeURIComponent(text), { cache: "no-store" }).catch(function () {});
    probe([8, 128, 384, 768], []);
  }

  function probe(sizes, results) {
    if (!sizes.length) {
      fetch("/failed?why=" + encodeURIComponent("probe " + results.join(" ")), { cache: "no-store" }).catch(function () {});
      return;
    }
    var kb = sizes[0];
    var frame = document.createElement("iframe");
    frame.style.display = "none";
    function onMessage(e) {
      var m = String(e.data).split(" ");
      if (m[0] !== "probe" || Number(m[1]) !== kb) return;
      window.removeEventListener("message", onMessage);
      frame.parentNode.removeChild(frame);
      results.push(kb + ":" + m[2]);
      probe(sizes.slice(1), results);
    }
    window.addEventListener("message", onMessage);
    frame.src = "/probe/page?s=" + kb;
    document.body.appendChild(frame);
  }

  function done() {
    if (finished) return;
    fetch(L.base + "__complete__", { cache: "no-store" }).then(function (r) {
      return r.text();
    }).then(function (marker) {
      if (marker.trim() !== L.version) throw new Error("marker " + marker.trim().slice(0, 20));
      return fetch("/cached?v=" + encodeURIComponent(L.version), { cache: "no-store" });
    }).then(function (r) {
      if (!r.ok) throw new Error("cached " + r.status);
      finished = true;
      fill.style.width = "100%";
      say("launcher.saved");
    }).catch(fail);
  }

  if (!cache) {
    fail("no appcache");
    return;
  }
  say("launcher.saving", { p: 0 });
  cache.addEventListener("progress", function (e) {
    loaded = e.loaded || loaded + 1;
    if (!e.lengthComputable || !e.total) return;
    var p = Math.round(e.loaded * 100 / e.total);
    fill.style.width = p + "%";
    say("launcher.saving", { p: p });
  });
  cache.addEventListener("cached", done);
  cache.addEventListener("noupdate", done);
  cache.addEventListener("updateready", function () {
    try { cache.swapCache(); } catch (e) {}
    done();
  });
  cache.addEventListener("error", function () {
    if (finished) return;
    if (location.search.indexOf("retry=1") < 0) {
      finished = true;
      setTimeout(function () {
        location.replace(location.pathname + (location.search ? location.search + "&" : "?") + "retry=1");
      }, 1500);
      return;
    }
    fail("error");
  });
  cache.addEventListener("obsolete", function () { fail("obsolete"); });
  if (cache.status === cache.IDLE) done();
})();
