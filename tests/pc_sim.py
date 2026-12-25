#!/usr/bin/env python3
import hashlib
import http.client
import json
import os
import shutil
import sys
import threading
import time
import urllib.parse
from concurrent.futures import ThreadPoolExecutor

MANIFEST = "ps5-tools-game.json"
BLOCK = 8 << 20


class Pc:
    def __init__(self, host, port, folder, ident="test-computer-0001"):
        self.host, self.port, self.folder, self.id = host, port, folder, ident
        self.stop = False
        self.break_copy = False
        self.log = []
        self.started = set()
        self.deaf = 0
        os.makedirs(folder, exist_ok=True)
        self.hello()
        self.thread = threading.Thread(target=self.loop, daemon=True)
        self.thread.start()

    def call(self, method, path, body=None, raw=None):
        c = http.client.HTTPConnection(self.host, self.port, timeout=100)
        data = raw if raw is not None else json.dumps(body).encode() if body is not None else None
        c.request(method, path, data, {"X-PS5T": "1"})
        r = c.getresponse()
        text = r.read()
        c.close()
        return dict(json.loads(text), http=r.status)

    def games(self):
        out = []
        for name in sorted(os.listdir(self.folder)):
            path = os.path.join(self.folder, name)
            m = os.path.join(path, MANIFEST)
            if os.path.isfile(m) and not name.endswith(".part"):
                g = json.load(open(m))
                out.append({"key": name, "folder": "Games", "title": g["title"], "name": g["name"], "version": g["version"], "type": g["type"], "ps4": g["ps4"],
                            "size": sum(f["size"] for f in g["files"]), "manifest": os.path.getsize(m)})
            elif name.endswith(".pkg"):
                out.append({"key": name, "folder": "Games", "title": "", "name": name, "version": "", "type": "file", "ps4": False, "size": os.path.getsize(path), "manifest": 0})
        return out

    def hello(self):
        free = shutil.disk_usage(self.folder)
        return self.call("POST", "/api/pc/hello", {"id": self.id, "name": "Test PC", "os": "linux", "folders": [{"name": "Games", "free": free.free, "total": free.total}], "games": self.games()})

    def loop(self):
        while not self.stop:
            try:
                r = self.call("GET", "/api/pc/poll?id=" + self.id)
                if r["http"] == 404:
                    self.hello()
                elif "task" in r:
                    if self.deaf > 0:
                        self.deaf -= 1
                        continue
                    self.report(r, state="working", done=0)
                    if r["task"] in self.started:
                        continue
                    self.started.add(r["task"])
                    threading.Thread(target=self.run, args=(r,), daemon=True).start()
            except OSError:
                time.sleep(1)

    def run(self, task):
        self.log.append((task["kind"], task.get("what")))
        if task["kind"] == "serve":
            self.serve(task)
        else:
            self.store(task)
            self.hello()

    def report(self, task, **kw):
        return self.call("POST", "/api/pc/report", dict(kw, id=self.id, task=task["task"]))["next"]

    def store(self, task):
        name = "%s [%s]" % (task["name"].replace("/", "_"), task["title"])
        final, part = os.path.join(self.folder, name), os.path.join(self.folder, name + ".part")
        os.makedirs(part)
        done, start, lock = [0], time.time(), threading.Lock()

        def piece(f, off, size):
            c = http.client.HTTPConnection(self.host, self.port, timeout=100)
            c.request("GET", "/api/fs/download?path=" + urllib.parse.quote(f["path"]), headers={"Range": "bytes=%d-%d" % (off, off + size - 1)} if size else {})
            r = c.getresponse()
            with open(os.path.join(part, f["rel"]), "r+b") as out:
                out.seek(off)
                while True:
                    data = r.read(1 << 18)
                    if not data:
                        break
                    out.write(data)
                    with lock:
                        done[0] += len(data)
            c.close()

        jobs = []
        for f in task["files"]:
            path = os.path.join(part, f["rel"])
            os.makedirs(os.path.dirname(path), exist_ok=True)
            open(path, "wb").close()
            jobs += [(f, o, min(BLOCK, f["size"] - o)) for o in range(0, f["size"], BLOCK)]
        with ThreadPoolExecutor(4) as pool:
            futures = [pool.submit(piece, *j) for j in jobs]
            while not all(x.done() for x in futures):
                if self.report(task, state="working", done=done[0], rate=int(done[0] / max(0.5, time.time() - start))) == "drop":
                    for x in futures:
                        x.cancel()
                    pool.shutdown(cancel_futures=True)
                    shutil.rmtree(part)
                    return
                time.sleep(0.3)
            [x.result() for x in futures]
        if self.break_copy:
            with open(os.path.join(part, task["files"][0]["rel"]), "r+b") as f:
                f.write(b"\0broken\0")
        whole = hashlib.sha256()
        for f in task["files"]:
            with open(os.path.join(part, f["rel"]), "rb") as fh:
                f["sha256"] = hashlib.file_digest(fh, "sha256").hexdigest()
            whole.update((f["sha256"] + "\n").encode())
        manifest = {k: task[k] for k in ("title", "name", "version", "type", "ps4", "source")}
        manifest["files"] = [{k: f[k] for k in ("rel", "size", "sha256")} for f in task["files"]]
        json.dump(manifest, open(os.path.join(part, MANIFEST), "w"))
        self.report(task, state="done", done=task["size"], digest=whole.hexdigest())
        while True:
            n = self.report(task, done=task["size"])
            if n == "keep":
                os.rename(part, final)
                self.hello()
                self.report(task, done=-1)
                return
            if n == "drop":
                shutil.rmtree(part)
                return
            time.sleep(0.3)

    def serve(self, task):
        base = os.path.join(self.folder, task["key"])
        if task["what"] == "manifest":
            paths = [os.path.join(base, MANIFEST)]
        elif task["what"] == "file":
            paths = [os.path.join(base, task["file"]) if task["file"] else base]
        else:
            paths = [os.path.join(base, f["rel"]) for f in json.load(open(os.path.join(base, MANIFEST)))["files"]]
        spans, at = [], 0
        for p in paths:
            n = os.path.getsize(p)
            spans.append((at, n, p))
            at += n

        def read(off, size):
            out = b""
            for start, n, p in spans:
                if off < start + n and off + size > start:
                    a = max(off, start)
                    with open(p, "rb") as f:
                        f.seek(a - start)
                        out += f.read(min(off + size, start + n) - a)
            return out

        def work():
            while True:
                w = self.call("GET", "/api/pkg/want?id=%d" % task["session"])
                if w.get("closed") or w["http"] != 200:
                    return
                if "off" in w:
                    self.call("PUT", "/api/pkg/give?id=%d&off=%d" % (task["session"], w["off"]), raw=read(w["off"], w["len"]))

        workers = [threading.Thread(target=work, daemon=True) for _ in range(4)]
        [t.start() for t in workers]
        [t.join() for t in workers]

    def job(self, path, body, seconds=60, show=False):
        r = self.call("POST", path, dict(body, pc=self.id))
        if "job" not in r:
            return r
        end, last = time.time() + seconds, 0
        while time.time() < end:
            j = self.call("GET", "/api/jobs?id=%d" % r["job"])
            if show and (time.time() - last > 5 or j["state"] in ("done", "failed")):
                last = time.time()
                print("  %s %s%% %s %s %.1f MB/s" % (j["state"], j["pct"], j["msg"], j["error"], j.get("rate", 0) / 1e6), flush=True)
            if j["state"] in ("done", "failed", "cancelled"):
                return j
            time.sleep(0.2)
        raise AssertionError("still running: %s" % j)


def main():
    url = urllib.parse.urlsplit(sys.argv[1])
    pc = Pc(url.hostname, url.port, sys.argv[2])
    start = time.time()
    if sys.argv[3] == "store":
        print(pc.job("/api/games/store", {"title": sys.argv[4], "folder": "Games", "remove": "remove" in sys.argv}, 900, True))
    elif sys.argv[3] == "fetch":
        print(pc.job("/api/games/fetch", {"key": sys.argv[4]}, 900, True))
    print("%.0f s" % (time.time() - start), [g["key"] for g in pc.games()])


if __name__ == "__main__":
    main()
