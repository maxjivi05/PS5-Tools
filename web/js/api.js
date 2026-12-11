"use strict";

const API = (() => {
  async function request(method, path, body) {
    const opts = { method, headers: { "X-PS5T": "1" }, cache: "no-store" };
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

  const listeners = new Set();
  const watched = new Map();
  let timer = null;

  function onJobs(fn) {
    listeners.add(fn);
    return () => listeners.delete(fn);
  }

  async function poll() {
    timer = null;
    let jobs = [];
    try {
      jobs = await get("/api/jobs");
    } catch (e) {
      jobs = null;
    }
    if (jobs) {
      listeners.forEach(fn => fn(jobs));
      for (const [id, w] of watched) {
        const j = jobs.find(x => x.id === id);
        if (j && ["done", "failed", "cancelled"].includes(j.state)) {
          watched.delete(id);
          get("/api/jobs?id=" + id).then(full => w.resolve(full || j), () => w.resolve(j));
        } else if (j && w.onProgress) {
          w.onProgress(j);
        }
      }
    }
    const active = jobs && jobs.some(j => j.state === "running" || j.state === "queued");
    if (watched.size || active || listeners.size) schedule(watched.size || active ? 800 : 4000);
  }

  function schedule(ms) {
    if (timer) clearTimeout(timer);
    timer = setTimeout(poll, ms);
  }

  function watch(id, onProgress) {
    return new Promise(resolve => {
      watched.set(id, { resolve, onProgress });
      schedule(300);
    });
  }

  async function runJob(path, body, onProgress, method) {
    const r = method === "DELETE" ? await del(path) : await post(path, body);
    const job = await watch(r.job, onProgress);
    if (job.state !== "done") throw new ApiError(job.error || (job.state === "cancelled" ? "error.cancelled" : "error.unknown"));
    return job.result;
  }

  function upload(dir, file, overwrite, onProgress) {
    return new Promise((resolve, reject) => {
      const x = new XMLHttpRequest();
      const q = "dir=" + encodeURIComponent(dir) + "&name=" + encodeURIComponent(file.name) + (overwrite ? "&overwrite=1" : "");
      x.open("PUT", "/api/fs/upload?" + q);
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
      x.send(file);
    });
  }

  return { get, post, del, runJob, watch, onJobs, upload, poll: () => schedule(0), ApiError };
})();
