#!/usr/bin/env python3
import http.client
import json
import os
import sys
import threading
import time
import urllib.parse


class Sender:
    def __init__(self, host, port, path, workers=4, on_give=None):
        self.host, self.port, self.path = host, port, path
        self.size = os.path.getsize(path)
        self.sent = 0
        self.asked = []
        self.on_give = on_give
        self.stop = False
        self.error = None
        self.lock = threading.Lock()
        self.id = self.call("POST", "/api/pkg/open", {"name": os.path.basename(path), "size": self.size})["id"]
        self.threads = [threading.Thread(target=self.work, daemon=True) for _ in range(workers)]
        for t in self.threads:
            t.start()

    def call(self, method, path, body=None, raw=None):
        c = http.client.HTTPConnection(self.host, self.port, timeout=60)
        data = raw if raw is not None else json.dumps(body).encode() if body is not None else None
        c.request(method, path, data, {"X-PS5T": "1"})
        r = c.getresponse()
        text = r.read()
        c.close()
        out = json.loads(text) if text else {}
        out["http"] = r.status
        return out

    def work(self):
        try:
            with open(self.path, "rb") as f:
                while not self.stop:
                    w = self.call("GET", "/api/pkg/want?id=%d" % self.id)
                    if w.get("closed") or w["http"] != 200:
                        return
                    if "off" not in w:
                        continue
                    f.seek(w["off"])
                    data = f.read(w["len"])
                    with self.lock:
                        self.asked.append(w["off"])
                    if self.on_give and not self.on_give(w):
                        continue
                    self.call("PUT", "/api/pkg/give?id=%d&off=%d" % (self.id, w["off"]), raw=data)
                    with self.lock:
                        self.sent += len(data)
        except Exception as e:
            self.error = e

    def info(self):
        return self.call("GET", "/api/pkg/info?id=%d" % self.id)

    def install(self):
        return self.call("POST", "/api/pkg/install?id=%d" % self.id, {})

    def job(self, job):
        return self.call("GET", "/api/jobs?id=%d" % job)


def main():
    url = urllib.parse.urlsplit(sys.argv[1])
    s = Sender(url.hostname, url.port, sys.argv[2])
    start = time.time()
    info = s.info()
    print(json.dumps(info, ensure_ascii=False), "%.2f s" % (time.time() - start), flush=True)
    if len(sys.argv) < 4 or sys.argv[3] != "install":
        return
    r = s.install()
    last = ""
    while "job" in r:
        j = s.job(r["job"])
        line = "%s %s%% %s %s %s MB/s, sent %.0f MB" % (j["state"], j["pct"], j["msg"], j["error"], round(j.get("rate", 0) / 1e6, 1), s.sent / 1e6)
        if line != last:
            print("%5.0f s  %s" % (time.time() - start, line), flush=True)
            last = line
        if j["state"] in ("done", "failed", "cancelled"):
            print(json.dumps(j.get("result")), "blocks", len(s.asked), "distinct", len(set(s.asked)), "first", [o >> 21 for o in s.asked[:24]])
            break
        time.sleep(2)
    else:
        print(r)


if __name__ == "__main__":
    main()
