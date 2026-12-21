#!/usr/bin/env python3
import json
import os
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port

PASS = 0
MAGIC = 0x3147493554355350
DATA_AT = 0x20000
DATA_BYTES = 0x10000
FROM = [0x7000000000 + i * 64 for i in range(4)]
HOOKS = ("sceAgcDcbSetFlip", "sceVideoOutRegisterBuffers2", "scePadRead", "scePadReadState")
CALLS = ("sceAgcCbNop", "sceKernelAllocateDirectMemory", "sceKernelMapDirectMemory", "sceKernelReleaseDirectMemory",
         "sceKernelAvailableDirectMemorySize", "sceKernelGetDirectMemorySize")
INBOX_AT = 16 + 10 * 8 + 8
INBOX = struct.Struct("<4I8I6i2I")
OUTBOX = struct.Struct("<4I8I6IQ8I")
SLOTS = [DATA_AT + 0x18, DATA_AT + 0x4000, DATA_AT + 0x8008, DATA_AT + 0xfff8]


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def fnv(data):
    h = 2166136261
    for b in data:
        h = (h ^ b) * 16777619 & 0xffffffff
    return h or 1


def until(fn, what, seconds=15):
    end = time.time() + seconds
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(0.05)
    raise AssertionError("timed out: " + what)


class Game:
    def __init__(self, root, pid, title, age=0, skip=(), notes=()):
        self.root, self.pid, self.title = root, pid, title
        self.dir = os.path.join(root, "ingame")
        os.makedirs(self.dir, exist_ok=True)
        self.mem = os.path.join(self.dir, "%d.mem" % pid)
        body = bytearray(DATA_AT + DATA_BYTES)
        for at, v in zip(SLOTS, FROM):
            struct.pack_into("<Q", body, at, v)
        with open(self.mem, "wb") as f:
            f.write(body)
        lines = ["title " + title, "started %d" % ((time.time() - age) * 1000), "data %d" % DATA_AT, "data_bytes %d" % DATA_BYTES]
        lines += ["%s %d" % (n, a) for n, a in zip(HOOKS, FROM) if n not in skip]
        lines += ["%s %d" % (n, 0x7100000000 + i * 64) for i, n in enumerate(CALLS)]
        self.lines = lines
        self.note(*notes)

    def note(self, *notes):
        path = os.path.join(self.dir, "%d.txt" % self.pid)
        with open(path + ".new", "w") as f:
            f.write("\n".join(self.lines + list(notes)) + "\n")
        os.replace(path + ".new", path)

    def start(self, others=()):
        with open(os.path.join(self.root, "proc.list"), "w") as f:
            f.write("".join("%d %s\n" % x for x in [(self.pid, "eboot.bin")] + list(others)))
        os.makedirs(os.path.join(self.root, "mnt", "sandbox", self.title + "_000"))

    def close(self):
        os.unlink(os.path.join(self.root, "proc.list"))
        os.rmdir(os.path.join(self.root, "mnt", "sandbox", self.title + "_000"))

    def read(self, at, n):
        with open(self.mem, "rb") as f:
            f.seek(at)
            return f.read(n)

    def slots(self):
        return [struct.unpack("<Q", self.read(at, 8))[0] for at in SLOTS]

    def shared(self):
        base = ((DATA_AT + DATA_BYTES + 0x3fff) & ~0x3fff) + 0x4000
        head = struct.unpack("<QIIIIIIIIII", self.read(base, 48))
        return base, head, base + head[5]

    def inbox(self):
        _, _, at = self.shared()
        raw = self.read(at + INBOX_AT, INBOX.size)
        v = INBOX.unpack(raw)
        return v if v[-1] == fnv(raw[:-4]) else None

    def say(self, seq, state, revision, settings, why=0, width=3840, height=2160, fmt=0x8000000022000000):
        _, _, at = self.shared()
        raw = OUTBOX.pack(seq, state, why, revision, *settings, 0, 1, 600, 500, width, height, fmt, 3, 100, 9, 9, 9, 9, 0, 0)
        raw = raw[:-4] + struct.pack("<I", fnv(raw[:-4]))
        out = at + INBOX_AT + INBOX.size
        out += -out % 8
        with open(self.mem, "r+b") as f:
            f.seek(out)
            f.write(raw)


def stage(binary, name, outcome):
    work = tempfile.mkdtemp(prefix="ps5t-ingame-%s-" % name, dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    data = os.path.join(root, "data", "ps5-tools")
    os.makedirs(data)
    os.makedirs(os.path.join(root, "mnt", "sandbox"))
    port = free_port()
    with open(os.path.join(data, "config.json"), "w") as f:
        json.dump({"http_port": port, "elfldr_port": free_port()}, f)
    with open(os.path.join(data, "ingame.json"), "w") as f:
        json.dump({"enabled": True, "games": {"PPSA01234": {"on": True}}}, f)
    with open(os.path.join(work, "server.log"), "w") as log:
        proc = subprocess.Popen(["%s-%s" % (binary, name)], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
    try:
        c = Client(port)
        g = Game(root, 100, "PPSA01234", notes=("no_answer 1",) if outcome == "test build, getpid" else ())
        before = g.read(0, DATA_AT + DATA_BYTES)
        g.start()

        def session():
            try:
                return c.get("/api/ingame").get("session")
            except OSError:
                return None

        if outcome:
            s = until(lambda: (session() or {}).get("state") == "refused" and session(), name)
            check(s["detail"] == outcome, "%s: %s" % (name, s))
            check(g.read(0, DATA_AT + DATA_BYTES + 1) == before, "%s leaves the game's memory alone" % name)
        else:
            until(lambda: g.slots() != FROM and g.inbox() and g.inbox()[0] > 2, name)
            check(g.slots() != FROM, "hooks are in")
            time.sleep(1.5)
            check(g.inbox()[1] == 0, "but the module stays off")
    finally:
        proc.terminate()
        proc.wait(timeout=20)


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-ingame-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    data = os.path.join(root, "data", "ps5-tools")
    os.makedirs(data)
    os.makedirs(os.path.join(root, "mnt", "sandbox"))
    port = free_port()
    with open(os.path.join(data, "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "de", "elfldr_port": free_port()}, f)
    log = open(os.path.join(work, "server.log"), "w")

    def boot():
        p = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
        c = Client(port)
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)
        return p, c

    proc, c = boot()

    def get():
        return c.get("/api/ingame")

    def session():
        return get().get("session")

    def post(body, want=200):
        code, r = c.post("/api/ingame", body)
        check(code == want, "post %s: %s %s" % (body, code, r))
        return r

    try:
        r = get()
        check(r["enabled"] is False and r["games"] == {} and "session" not in r, "off by default: %s" % r)
        check(r["defaults"] == {"hud": True, "position": "bottom", "opacity": 80, "size": 100, "shortcut": "l3_r3", "hold_ms": 1000,
                                "readings": ["fps", "graph", "low1", "cpu", "cpu_temp", "soc_temp"]}, "defaults: %s" % r["defaults"])
        post({"title": "CUSA00001", "on": True}, 400)
        post({"title": "../../etc", "on": True}, 400)
        post({"title": "NPXS40000", "on": True}, 400)
        r = post({"defaults": {"opacity": 9999, "size": 3, "position": "left", "readings": ["fps", "nope", 4], "hold_ms": 1010}})
        check(r["defaults"]["opacity"] == 100 and r["defaults"]["size"] == 80 and r["defaults"]["position"] == "bottom" and
              r["defaults"]["readings"] == ["fps"] and r["defaults"]["hold_ms"] == 1000, "values are kept in range: %s" % r["defaults"])
        post({"defaults": {"opacity": 60, "size": 100}})

        g = Game(root, 100, "PPSA01234")
        g.start()
        post({"title": "PPSA01234", "on": True})
        time.sleep(1)
        check(session() is None and g.slots() == FROM, "global switch off leaves the game alone")
        g.close()
        post({"enabled": True, "title": "PPSA01234", "on": False})
        g.start()
        time.sleep(1)
        check(session() is None and g.slots() == FROM, "a game that is not enabled is left alone")
        g.close()
        post({"title": "PPSA01234", "on": True})

        g = Game(root, 101, "PPSA01234", age=60)
        g.start()
        s = until(session, "late session")
        check(s["state"] == "refused" and s["why"] == "ingame.why_late" and g.slots() == FROM, "too late: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")

        g = Game(root, 102, "PPSA01234")
        g.start(others=[(55, "ps5-fg-ng.elf")])
        s = until(session, "other mod session")
        check(s["why"] == "ingame.why_other_mod" and s["detail"] == "ps5-fg-ng" and g.slots() == FROM, "other mod: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")

        g = Game(root, 103, "PPSA01234", skip=("scePadRead",))
        g.start()
        s = until(lambda: (session() or {}).get("state") == "refused" and session(), "missing symbol", 25)
        check(s["why"] == "ingame.why_symbols" and s["detail"] == "scePadRead" and g.slots() == FROM, "missing symbol: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")

        g = Game(root, 105, "PPSA01234", notes=("no_attach_yet 1",))
        g.start()
        until(lambda: (session() or {}).get("state") == "loading", "loading")
        post({"title": "PPSA01234", "on": False})
        until(lambda: session() is None, "switched off while loading")
        g.note()
        time.sleep(1.5)
        check(g.slots() == FROM and session() is None, "nothing is loaded after that")
        g.close()
        post({"title": "PPSA01234", "on": True})

        g = Game(root, 106, "PPSA01234", age=17, notes=("no_attach_yet 1",))
        g.start()
        s = until(lambda: (session() or {}).get("state") == "refused" and session(), "too late while waiting")
        check(s["why"] == "ingame.why_late" and g.slots() == FROM, "the 20 seconds count on every try: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")

        blocked = os.path.join(data, "ingame-session.json")
        if os.path.exists(blocked):
            os.unlink(blocked)
        os.mkdir(blocked)
        g = Game(root, 107, "PPSA01234")
        g.start()
        v = until(lambda: g.slots() != FROM and g.inbox(), "loaded")
        check(v[1] == 0, "off while the session is not saved")
        time.sleep(1.5)
        check(g.inbox()[1] == 0, "still off")
        os.rmdir(blocked)
        until(lambda: g.inbox() and g.inbox()[1] == 1, "on once it is saved")
        g.close()
        until(lambda: session() is None, "session ends")

        kept = os.path.join(data, "ingame.json")
        with open(kept) as f:
            text = f.read()
        os.unlink(kept)
        os.mkdir(kept)
        old = get()
        post({"enabled": False, "title": "PPSA09999", "on": True, "defaults": {"opacity": 30}}, 500)
        check(get() == old, "a failed save changes nothing")
        os.rmdir(kept)
        with open(kept, "w") as f:
            f.write(text)

        g = Game(root, 104, "PPSA01234")
        g.start()
        until(lambda: (session() or {}).get("state") == "waiting", "loaded")
        until(lambda: g.inbox() and g.inbox()[1] == 1, "switched on after loading")
        base, head, at = g.shared()
        check(head[0] == MAGIC and g.slots() == [base + head[i] for i in (7, 8, 9, 10)], "hooks point into the module")
        check(struct.unpack("<QIIQ", g.read(at, 24))[3] == FROM[0], "the real function is kept")
        v = until(g.inbox, "inbox")
        check(v[1] == 1 and v[2] == 1 and v[4 + 3] == 60 and v[4 + 1] == 1, "language and settings reach the module: %s" % (v,))
        v = until(lambda: g.inbox() and g.inbox()[12] == 41 and g.inbox(), "sensors")
        check(v[13] == 62 and v[15] == 2230, "sensor values")
        settings = list(v[4:12])

        g.say(1, 1, v[3], settings)
        s = until(lambda: session()["state"] == "ready" and session(), "ready")
        check(s["width"] == 3840 and s["height"] == 2160, "resolution shown")

        post({"title": "PPSA01234", "settings": {"position": "top"}})
        v2 = until(lambda: g.inbox() and g.inbox()[3] == v[3] + 1 and g.inbox(), "web change arrives")
        check(v2[4 + 2] == 0 and v2[4 + 3] == 60, "position changed, the rest kept")
        settings = list(v2[4:12])
        settings[4] = 130
        g.say(2, 1, v2[3] + 1, settings)
        until(lambda: get()["games"]["PPSA01234"].get("settings", {}).get("size") == 130, "menu change shows in the web interface")
        with open(os.path.join(data, "ingame.json")) as f:
            check(json.load(f)["games"]["PPSA01234"]["settings"]["size"] == 130, "menu change is saved")
        check(get()["defaults"]["size"] == 100, "the defaults stay")

        moved = c.get("/api/changes?since=0")
        check("ingame" in moved["topics"], "ingame is a live topic")

        proc.terminate()
        proc.wait(timeout=20)
        proc, c = boot()
        until(lambda: (session() or {}).get("state") == "ready", "found again after a restart")
        check(g.shared()[0] == base and len(open(g.mem, "rb").read()) == os.path.getsize(g.mem), "not loaded twice")
        post({"title": "PPSA01234", "settings": None})
        v3 = until(lambda: g.inbox() and g.inbox()[4 + 4] == 100 and g.inbox(), "back to the defaults")
        check(v3[3] > v2[3] + 1 and "settings" not in get()["games"]["PPSA01234"], "newer revision: %s" % (v3,))
        post({"enabled": False})
        until(lambda: g.inbox() and g.inbox()[1] == 0, "switched off")
        post({"enabled": True})
        until(lambda: g.inbox() and g.inbox()[1] == 1, "switched on")
        g.say(3, 2, v3[3], list(v3[4:12]), why=2, fmt=0x8100070421000000)
        s = until(lambda: session()["state"] == "refused" and session(), "refused by the module")
        check(s["why"] == "ingame.why_format" and s["detail"] == "8100070421000000", "why: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")
    finally:
        proc.terminate()
        proc.wait(timeout=20)
        log.close()
    stage(binary, "attach", "test build, passed")
    stage(binary, "step", "test build, passed")
    stage(binary, "step", "test build, getpid")
    stage(binary, "hooks", "")
    print("e2e_ingame: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
