#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, free_port

PASS = 0
TOPICS = ["jobs", "config", "cloud", "saves", "games", "payloads", "fs", "places", "toolbox", "remote", "github", "auth", "ingame"]


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def changes(c, since=0, boot="", wait=None):
    q = "/api/changes?since=%d" % since
    if boot:
        q += "&boot=" + boot
    if wait is not None:
        q += "&wait=%d" % wait
    t = time.time()
    r = c.get(q)
    return r, time.time() - t


def settle(c):
    r, _ = changes(c)
    for _ in range(20):
        nxt, took = changes(c, r["seq"], r["boot"], 1200)
        if nxt["seq"] == r["seq"]:
            return nxt
        r = nxt
    raise AssertionError("change feed never went quiet")


class Waiter(threading.Thread):
    def __init__(self, c, since, boot, wait=20000):
        super().__init__(daemon=True)
        self.c, self.since, self.boot, self.wait = c, since, boot, wait
        self.result = None
        self.took = None
        self.start()

    def run(self):
        self.result, self.took = changes(self.c, self.since, self.boot, self.wait)


def follow(c, got, boot, topic, since):
    for _ in range(10):
        if not got or got["topics"][topic] > since:
            return got
        got, _ = changes(c, got["seq"], boot, 5000)
    return got


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-changes-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    cfgdir = os.path.join(root, "data", "ps5-tools")
    os.makedirs(cfgdir)
    elf = ElfSink()
    threading.Thread(target=elf.serve_forever, daemon=True).start()
    port = free_port()
    with open(os.path.join(cfgdir, "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "elfldr_port": elf.server_address[1]}, f)
    log = open(os.path.join(work, "server.log"), "w")
    env = dict(os.environ, PS5T_ROOT=root, PS5T_LAUNCHER_PORT=str(free_port()))
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    try:
        for _ in range(100):
            try:
                st = c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)
        for k in ("version", "platform", "console", "elfldr", "self_elf", "language", "busy", "running", "cloud", "github", "toolbox", "account"):
            check(k in st, "status still carries %s" % k)
        check(st["running_names"] == [] and st["running"] == [], "running titles come with their names")
        check(isinstance(c.get("/api/jobs"), list), "job list unchanged")
        check("http_port" in c.get("/api/config"), "config unchanged")

        first, took = changes(c)
        check(took < 2 and len(first["boot"]) == 16 and first["seq"] >= 1, "first call answers at once %s" % first)
        check(sorted(first["topics"]) == sorted(TOPICS), "every topic is listed %s" % sorted(first["topics"]))
        check(isinstance(first["jobs"], list) and first["waited"] is False, "first call carries the job list")
        again, _ = changes(c)
        check(again["boot"] == first["boot"], "boot id is stable within a run")

        quiet = settle(c)
        seq = quiet["seq"]
        r, took = changes(c, seq, quiet["boot"], 1500)
        check(r["seq"] == seq and r["waited"] is True and 1.2 <= took < 5 and "jobs" not in r, "long-poll times out cleanly %s %.2f" % (r, took))

        r, took = changes(c, seq, "0123456789abcdef", 20000)
        check(took < 2 and r["boot"] == quiet["boot"] and r["waited"] is False and "jobs" in r, "another boot id answers at once")
        r, took = changes(c, seq + 1000, quiet["boot"], 20000)
        check(took < 2 and r["waited"] is False, "a sequence from the future answers at once")

        w = Waiter(c, seq, quiet["boot"])
        time.sleep(0.6)
        code, _ = c.post("/api/config", {"keep_versions": 3})
        check(code == 200, "config saved")
        w.join(10)
        r = follow(c, w.result, quiet["boot"], "config", seq)
        check(r and r["seq"] > seq and r["topics"]["config"] > seq and w.took < 4, "config save ends the long-poll early %s" % r)
        check(r["topics"]["fs"] <= seq and r["topics"]["games"] <= seq, "unrelated topics stay put %s" % r["topics"])
        seq = r["seq"]

        st1 = c.get("/api/status")["cloud"]["next_due"]
        time.sleep(1.2)
        st2 = c.get("/api/status")["cloud"]["next_due"]
        check(st1 == st2, "next backup time does not jitter %d %d" % (st1, st2))

        w = Waiter(c, seq, quiet["boot"])
        code, body = c.post("/api/games/scan")
        check(code == 202, "scan queued")
        jid = body["job"]
        w.join(10)
        got = w.result
        for _ in range(10):
            if not got or (got["topics"]["jobs"] > seq and any(j["id"] == jid for j in got.get("jobs", []))):
                break
            got, _ = changes(c, got["seq"], quiet["boot"], 5000)
        check(w.result and got and got["topics"]["jobs"] > seq and any(j["id"] == jid for j in got["jobs"]),
              "a queued job ends the long-poll and the job list comes along %s" % got)
        done = None
        cur = got
        for _ in range(40):
            if any(j["id"] == jid and j["state"] == "done" for j in cur.get("jobs", [])):
                done = cur
                break
            cur, _ = changes(c, cur["seq"], quiet["boot"], 5000)
        check(done is not None, "the finished job is reported through the feed")
        seq = settle(c)["seq"]

        w = Waiter(c, seq, quiet["boot"])
        code, _ = c.post("/api/fs/mkdir", {"path": "/data/live-test"})
        check(code == 200, "folder made")
        w.join(10)
        got = follow(c, w.result, quiet["boot"], "fs", seq)
        check(got and got["topics"]["fs"] > seq, "file changes move the fs topic %s" % got)
        seq = settle(c)["seq"]

        src = [s for s in c.get("/api/payloads")["sources"] if s["type"] == "github"][0]
        w = Waiter(c, seq, quiet["boot"])
        code, body = c.post("/api/payloads/source", {"id": src["id"], "auto_update": not src["auto_update"]})
        check(code == 200 and [s for s in body["sources"] if s["id"] == src["id"]][0]["auto_update"] == (not src["auto_update"]),
              "one source flag is saved on its own")
        w.join(10)
        got = follow(c, w.result, quiet["boot"], "payloads", seq)
        check(got and got["topics"]["payloads"] > seq, "a source change moves the payloads topic")
        others = {s["id"]: s["auto_update"] for s in c.get("/api/payloads")["sources"] if s["id"] != src["id"]}
        check(others == {s["id"]: s["auto_update"] for s in body["sources"] if s["id"] != src["id"]}, "other sources untouched")
        check(c.post("/api/payloads/source", {"id": "nope", "auto_update": True})[0] == 404, "unknown source rejected")
        check(c.post("/api/payloads/source", {"id": src["id"]})[0] == 400, "a patch without a flag is rejected")
        check(c.post("/api/payloads/source", {"id": src["id"], "picked": True})[0] in (200, 400), "picking answers")
        seq = settle(c)["seq"]

        held = [Waiter(c, seq, quiet["boot"], 15000) for _ in range(12)]
        time.sleep(0.8)
        r, took = changes(c, seq, quiet["boot"], 15000)
        check(r["waited"] is False and took < 2, "waiters past the cap answer at once")
        t = time.time()
        check(c.get("/api/status")["ok"] is True and time.time() - t < 2, "normal requests are served while long-polls wait")
        c.post("/api/config", {"keep_versions": 2})
        for h in held:
            h.join(10)
        check(all(h.result and h.result["topics"]["config"] > seq for h in held), "every waiter wakes on a change")
        seq = settle(c)["seq"]

        w = Waiter(c, seq, quiet["boot"])
        time.sleep(0.5)
        t = time.time()
        proc.terminate()
        proc.wait(timeout=10)
        check(time.time() - t < 8, "shutdown does not wait for long-polls")
        w.join(5)
        print("e2e changes: %d checks passed" % PASS)
    except AssertionError as e:
        print("e2e changes FAILED: %s (after %d checks)" % (e, PASS))
        log.flush()
        os.system("tail -30 %s" % os.path.join(work, "server.log"))
        sys.exit(1)
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except Exception:
                proc.kill()


if __name__ == "__main__":
    main()
