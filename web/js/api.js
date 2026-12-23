"use strict";

const API = (() => {
  async function request(method, path, body, signal) {
    const opts = { method, headers: { "X-PS5T": "1" }, cache: "no-store" };
    if (signal) opts.signal = signal;
    if (body !== undefined) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(body);
    }
    let r;
    try {
      r = await fetch(path, opts);
    } catch (e) {
      throw new ApiError("error.offline");
    }
    let data = null;
    try {
      data = await r.json();
    } catch (e) {
      data = null;
    }
    if (r.status === 401 && data && data.error === "error.login_required" && !path.startsWith("/api/auth")) location.reload();
    if (!r.ok) throw new ApiError((data && data.error) || "error.unknown");
    return data;
  }

  class ApiError extends Error {
    constructor(key) {
      super(key);
      this.key = key;
    }
  }

  const get = path => request("GET", path);
  const post = (path, body) => request("POST", path, body === undefined ? {} : body);
  const del = path => request("DELETE", path);
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  const DONE = ["done", "failed", "cancelled"];
  const FALLBACK_MS = 5000;
  const HOLD_MS = 40000;

  const jobFns = new Set();
  const topicFns = new Set();
  const stateFns = new Set();
  const watched = new Map();
  const feed = { seq: 0, boot: "", topics: {}, up: true, started: false };

  function onJobs(fn) {
    jobFns.add(fn);
    return () => jobFns.delete(fn);
  }

  function onTopics(fn) {
    topicFns.add(fn);
    return () => topicFns.delete(fn);
  }

  function onState(fn) {
    stateFns.add(fn);
    return () => stateFns.delete(fn);
  }

  function finish(id, w, j) {
    if (watched.get(id) !== w) return;
    watched.delete(id);
    clearInterval(w.timer);
    if (j.result !== undefined) {
      w.resolve(j);
      return;
    }
    get("/api/jobs?id=" + id).then(full => w.resolve(full || j), () => w.resolve(j));
  }

  function deliver(jobs) {
    jobFns.forEach(fn => fn(jobs));
    for (const [id, w] of Array.from(watched)) {
      const j = jobs.find(x => x.id === id);
      if (j && DONE.includes(j.state)) finish(id, w, j);
      else if (j && w.onProgress) w.onProgress(j);
    }
  }

  function setUp(up) {
    if (feed.up === up) return;
    feed.up = up;
    stateFns.forEach(fn => fn(up));
  }

  function emit(moved, why) {
    if (moved.size) topicFns.forEach(fn => fn(moved, why));
  }

  function take(r) {
    if (feed.boot && r.boot !== feed.boot) {
      feed.boot = r.boot;
      feed.seq = r.seq;
      feed.topics = r.topics || {};
      for (const [id, w] of Array.from(watched)) finish(id, w, { id, state: "failed", error: "error.unknown", result: null });
      if (r.jobs) deliver(r.jobs);
      emit(new Set(["*"]), "boot");
      return;
    }
    const first = !feed.boot;
    const since = feed.seq;
    const topics = r.topics || {};
    const moved = new Set(first ? [] : Object.keys(topics).filter(k => topics[k] > since));
    feed.boot = r.boot;
    feed.seq = r.seq;
    feed.topics = topics;
    if (r.jobs) deliver(r.jobs);
    emit(moved, "change");
  }

  async function pull() {
    const q = "/api/changes?since=" + feed.seq + (feed.boot ? "&boot=" + feed.boot : "");
    const ctl = typeof AbortController === "function" ? new AbortController() : null;
    const kill = ctl ? setTimeout(() => ctl.abort(), HOLD_MS) : 0;
    try {
      return await request("GET", q, undefined, ctl ? ctl.signal : undefined);
    } catch (e) {
      e.aborted = !!(ctl && ctl.signal.aborted);
      throw e;
    } finally {
      clearTimeout(kill);
    }
  }

  async function loop() {
    let fails = 0;
    for (;;) {
      let r;
      const before = feed.seq;
      try {
        r = await pull();
      } catch (e) {
        if (e.aborted) continue;
        fails++;
        if (e.key === "error.offline") setUp(false);
        await sleep(Math.min(5000, 1000 * fails));
        continue;
      }
      fails = 0;
      setUp(true);
      take(r);
      if (!r.waited && r.seq === before) await sleep(3000);
    }
  }

  function start() {
    if (feed.started) return;
    feed.started = true;
    loop();
  }

  function topic(name) {
    return feed.topics[name] || 0;
  }

  function watch(id, onProgress) {
    return new Promise(resolve => {
      const w = { resolve, onProgress, timer: 0 };
      watched.set(id, w);
      w.timer = setInterval(() => {
        get("/api/jobs?id=" + id).then(j => {
          if (!j) finish(id, w, { state: "failed", error: "error.unknown", result: null });
          else if (DONE.includes(j.state)) finish(id, w, j);
          else if (w.onProgress && !feed.started) w.onProgress(j);
        }, () => null);
      }, feed.started ? FALLBACK_MS : 800);
    });
  }

  async function runJob(path, body, onProgress, method) {
    const r = method === "DELETE" ? await del(path) : await post(path, body);
    const job = await watch(r.job, onProgress);
    if (job.state !== "done") throw new ApiError(job.error || (job.state === "cancelled" ? "error.cancelled" : "error.unknown"));
    return job.result;
  }

  function put(path, file, onProgress) {
    let x = null;
    const p = new Promise((resolve, reject) => {
      x = new XMLHttpRequest();
      x.open("PUT", path);
      x.setRequestHeader("X-PS5T", "1");
      x.setRequestHeader("Content-Type", "application/octet-stream");
      x.upload.onprogress = ev => {
        if (onProgress && ev.lengthComputable) onProgress(ev.loaded / ev.total * 100);
      };
      x.onload = () => {
        let data = null;
        try {
          data = JSON.parse(x.responseText);
        } catch (e) {
          data = null;
        }
        if (x.status >= 200 && x.status < 300) resolve(data);
        else reject(new ApiError((data && data.error) || "error.upload_failed"));
      };
      x.onerror = () => reject(new ApiError("error.upload_failed"));
      x.onabort = () => reject(new ApiError("error.cancelled"));
      x.send(file);
    });
    p.abort = () => {
      if (x) x.abort();
    };
    return p;
  }

  function upload(dir, file, overwrite, onProgress) {
    return put("/api/fs/upload?dir=" + encodeURIComponent(dir) + "&name=" + encodeURIComponent(file.name) + (overwrite ? "&overwrite=1" : ""), file, onProgress);
  }

  return { get, post, put, del, runJob, watch, onJobs, onTopics, onState, start, topic, upload, ApiError };
})();
