#!/usr/bin/env python3
import json
import os
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port

PASS = 0
MAGIC = 0x3147493554355350
CODE_AT = 0x10000
CODE_BYTES = 0x8000
CODE_USED = 0x5a07
DATA_AT = 0x20000
DATA_BYTES = 0x10000
FROM = [0x7000000000 + i * 64 for i in range(4)]
HOOKS = ("sceAgcDcbSetFlip", "sceVideoOutRegisterBuffers2", "scePadRead", "scePadReadState")
CALLS = ("sceAgcCbNop", "sceKernelAllocateDirectMemory", "sceKernelMapDirectMemory", "sceKernelReleaseDirectMemory",
         "sceKernelAvailableDirectMemorySize", "sceKernelGetDirectMemorySize", "sceKernelMunmap", "sceKernelUsleep", "sceVideoOutSetFlipRate",
         "sceVideoOutIsFlipPending", "sceVideoOutGetFlipStatus", "sceKernelMapFlexibleMemory")
STUB = os.path.join("build", "host", "ingame", "stub.bin")
STUB_MARK = 0x5a5a425453474900
STUB_VALUES = ("original", "enter", "base", "code", "data_at", "data", "gate", "token", "alloc", "map", "unmap", "release", "size", "sleep", "flex")
GATE = struct.Struct("<Q4I")
WAITING, LEFT, ENTERED = 1, 2, 3
TAKEN, GO, LEAVE = 1, 2, 3
INBOX_AT = 16 + 14 * 8 + 8
INBOX = struct.Struct("<4I10I6i6Q24I4I")
OUTBOX = struct.Struct("<4I10I6IQ16IQ2I")
FG_CALLS = ("sceKernelMunmap", "sceVideoOutGetVblankStatus", "sceVideoOutGetResolutionStatus",
            "sceVideoOutSubmitFlip", "scePthreadCreate", "sceKernelUsleep")
ADDRESS = {n: 0x7100000000 + i * 64 for i, n in enumerate(dict.fromkeys(CALLS + FG_CALLS))}
BINARY_STAGE = {"hooks": 5, "buffers": 1, "jump": 2, "copy": 3, "generate": 4}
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
    def __init__(self, root, pid, title, age=0, skip=(), notes=(), registers=True, slots=FROM):
        self.root, self.pid, self.title, self.registers = root, pid, title, registers
        self.running, self.entered, self.module = None, False, ()
        self.dir = os.path.join(root, "ingame")
        os.makedirs(self.dir, exist_ok=True)
        self.mem = os.path.join(self.dir, "%d.mem" % pid)
        body = bytearray(DATA_AT + DATA_BYTES)
        body[CODE_AT:CODE_AT + CODE_USED] = b"\xc3" * CODE_USED
        for at, v in zip(SLOTS, slots):
            struct.pack_into("<Q", body, at, v)
        with open(self.mem, "wb") as f:
            f.write(body)
        lines = ["title " + title, "started %d" % ((time.time() - age) * 1000), "data %d" % DATA_AT, "data_bytes %d" % DATA_BYTES,
                 "code %d" % CODE_AT, "code_bytes %d" % CODE_BYTES]
        lines += ["%s %d" % (n, a) for n, a in zip(HOOKS, FROM) if n not in skip]
        lines += ["%s %d" % (n, at) for n, at in ADDRESS.items()]
        self.lines = lines
        self.note(*notes)

    def stub(self):
        at = self.slots()[1]
        if at == FROM[1]:
            return None
        with open(STUB, "rb") as f:
            blank = f.read()
        code = self.read(at, len(blank))
        return {name: struct.unpack_from("<Q", code, blank.index(struct.pack("<Q", STUB_MARK + i)))[0] for i, name in enumerate(STUB_VALUES)}

    def write(self, at, data):
        with open(self.mem, "r+b") as f:
            f.seek(at)
            f.write(data)

    def gate(self, at):
        return GATE.unpack(self.read(at, GATE.size).ljust(GATE.size, b"\0"))

    def register(self):
        v = self.stub()
        if not v or not v["code"]:
            return
        self.module = ("module %d" % v["base"], "module_code %d" % v["code"], "module_data %d" % (v["base"] + v["data_at"]), "module_data_bytes %d" % v["data"])
        self.note()
        self.write(v["gate"], GATE.pack(v["token"], WAITING, 0, 0, 0))
        end = time.time() + 5
        while time.time() < end and self.gate(v["gate"])[3] not in (GO, LEAVE):
            time.sleep(0.005)
        self.entered = self.gate(v["gate"])[3] == GO
        self.write(v["gate"], GATE.pack(v["token"], ENTERED if self.entered else LEFT, 0, self.gate(v["gate"])[3], 0))
        if not self.entered:
            self.module = ()
            self.note()

    def play(self, stop):
        while not stop.wait(0.02):
            if self.registers and not self.entered and self.slots()[1] != FROM[1]:
                self.register()

    def note(self, *notes):
        path = os.path.join(self.dir, "%d.txt" % self.pid)
        with open(path + ".new", "w") as f:
            f.write("\n".join(self.lines + list(self.module) + list(notes)) + "\n")
        os.replace(path + ".new", path)

    def start(self, others=()):
        with open(os.path.join(self.root, "proc.list"), "w") as f:
            f.write("".join("%d %s\n" % x for x in [(self.pid, "eboot.bin")] + list(others)))
        os.makedirs(os.path.join(self.root, "mnt", "sandbox", self.title + "_000"))
        self.running = threading.Event()
        self.player = threading.Thread(target=self.play, args=(self.running,), daemon=True)
        self.player.start()

    def close(self):
        self.running.set()
        self.player.join()
        os.unlink(os.path.join(self.root, "proc.list"))
        os.rmdir(os.path.join(self.root, "mnt", "sandbox", self.title + "_000"))

    def read(self, at, n):
        with open(self.mem, "rb") as f:
            f.seek(at)
            return f.read(n)

    def slots(self):
        return [struct.unpack("<Q", self.read(at, 8))[0] for at in SLOTS]

    def shared(self):
        base = int(self.module[0].split()[1]) if self.module else 0
        head = struct.unpack("<QIIIIIIIIII", self.read(base, 48))
        return base, head, base + head[5]

    def inbox(self):
        _, _, at = self.shared()
        raw = self.read(at + INBOX_AT, INBOX.size)
        v = INBOX.unpack(raw)
        return v if v[-1] == fnv(raw[:-4]) else None

    def say(self, seq, state, revision, settings, why=0, width=3840, height=2160, fmt=0x8000000022000000, fg=(0,) * 9, pack_at=0):
        _, _, at = self.shared()
        raw = OUTBOX.pack(seq, state, why, revision, *settings, 0, 1, 600, 500, width, height, fmt, 3, 100, 9, 9, 9, 9, 0, *fg, pack_at, 0, 0)
        raw = raw[:-4] + struct.pack("<I", fnv(raw[:-4]))
        out = at + INBOX_AT + INBOX.size
        out += -out % 8
        with open(self.mem, "r+b") as f:
            f.seek(out)
            f.write(raw)


def synthetic(w, h):
    def shader(binds, table):
        head = 64 + 8 * len(binds)
        head += -head % 16
        raw = struct.pack("<16I", 0x3153474e, head, 64, 32, 8, 8, 1, 0, 0, 0, 1, 0, table, 2, len(binds), 0)
        raw += b"".join(struct.pack("<BBHI", *b) for b in binds)
        return raw.ljust(head, b"\0") + b"\1" * 64
    real, added = shader([(1, 4, 32, 0)], 32), shader([(0, 1, 16, 0), (1, 2, 48, 16), (2, 2, 48, 64), (3, 4, 32, 112)], 144)
    body = bytearray(2048)
    parts = {
        96: struct.pack("<HHBBH", 64, 64, 2, 0, 0) + b"".join(struct.pack("<HHBBH", w, h, 0, role, 0) for role in (1, 3, 2)),
        160: struct.pack("<4I", 512, len(real), 768, len(added)),
        192: b"".join(struct.pack("<BBHII", i % 2, i // 2, 0, i, 1) for i in range(4)),
        256: struct.pack("<4HI", 0, 8, 8, 1, 0) + struct.pack("<4HI", 1, 8, 8, 4, 1) + struct.pack("<4HI", 0, 8, 8, 1, 5) + struct.pack("<4HI", 1, 8, 8, 4, 6),
        320: 2 * (struct.pack("<4B2H", 1, 2, 0, 0, 0, 0) + struct.pack("<4B2H", 0, 0, 0, 0, 0, 0) + struct.pack("<4B2H", 1, 1, 0, 0, 1, 0) +
                  struct.pack("<4B2H", 2, 1, 0, 0, 2, 0) + struct.pack("<4B2H", 3, 2, 0, 0, 3, 0)),
        512: real, 768: added,
    }
    for at, raw in parts.items():
        body[at:at + len(raw)] = raw
    head = [0x3150474e, 96, len(body), 0, w, h, 2, 4, 96, 2, 160, 4, 192, 4, 256, 10, 320, 16, 416, 4, 0, 0, 0, 0]
    struct.pack_into("<24I", body, 0, *head)
    struct.pack_into("<I", body, 12, fnv(body[:12] + b"\0\0\0\0" + body[16:]))
    return bytes(body)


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
        g = Game(root, 100, "PPSA01234")
        before = g.read(0, DATA_AT + DATA_BYTES)
        g.start()

        def session():
            try:
                return c.get("/api/ingame").get("session")
            except OSError:
                return None

        if outcome:
            s = until(lambda: (session() or {}).get("state") == "refused" and session(), name, 25)
            check(s["detail"] == outcome, "%s: %s" % (name, s))
            check(g.slots() == FROM and not g.entered, "%s leaves the imports as they were" % name)
            check(name not in ("stop", "space") or g.read(0, DATA_AT + DATA_BYTES + 1) == before, "%s leaves the game's memory alone" % name)
            time.sleep(1.2)
            with open(os.path.join(data, "ps5-tools.log")) as f:
                said = f.read()
            check("imports found 1 1 1 1" in said and "ms after the start: running" in said, "%s says what it saw" % name)
            check(name == "stop" or "longest free run" in said, "%s says how much code space is free" % name)
        else:
            until(lambda: g.entered and g.inbox() and g.inbox()[0] > 2, name)
            check(g.slots() != FROM, "hooks are in")
            time.sleep(1.5)
            check(g.inbox()[1] == (0 if name == "hooks" else 1) and g.inbox()[50] == BINARY_STAGE[name], "%s: %s" % (name, g.inbox()))
    finally:
        proc.terminate()
        proc.wait(timeout=20)


def firmware(binary, version, blocked):
    work = tempfile.mkdtemp(prefix="ps5t-ingame-fw-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    data = os.path.join(root, "data", "ps5-tools")
    os.makedirs(data)
    os.makedirs(os.path.join(root, "mnt", "sandbox"))
    port = free_port()
    with open(os.path.join(root, "firmware"), "w") as f:
        f.write(version)
    with open(os.path.join(data, "config.json"), "w") as f:
        json.dump({"http_port": port, "elfldr_port": free_port()}, f)
    with open(os.path.join(data, "ingame.json"), "w") as f:
        json.dump({"enabled": True, "games": {"PPSA01234": {"on": True}}}, f)
    with open(os.path.join(work, "server.log"), "w") as log:
        proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
    try:
        c = Client(port)
        g = Game(root, 100, "PPSA01234")
        before = g.read(0, DATA_AT + DATA_BYTES)
        g.start()

        def state():
            try:
                return c.get("/api/ingame")
            except OSError:
                return {}

        if not blocked:
            until(lambda: g.entered and g.inbox(), "loaded on " + version)
            check("blocked" not in state(), "firmware %s is not blocked" % version)
            return
        s = until(lambda: state().get("session") and state(), "firmware " + version)
        check(s["blocked"] == "ingame.why_firmware" and s["firmware"] == version, "said before a game runs: %s" % s)
        check(s["session"]["state"] == "refused" and s["session"]["why"] == "ingame.why_firmware" and s["session"]["detail"] == version, "firmware %s: %s" % (version, s))
        time.sleep(1.5)
        check(g.read(0, DATA_AT + DATA_BYTES) == before and not g.entered, "the game's memory is left alone on " + version)
        g.close()
        until(lambda: "session" not in state(), "session ends")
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

    def boot(early="0"):
        p = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root, PS5T_INGAME_EARLY_MS=early), stdout=log, stderr=subprocess.STDOUT)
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
                                "fg": False, "fg_model": "3.1-fast", "fg_target": "2x", "readings": ["fps", "graph", "low1", "cpu", "cpu_temp", "soc_temp"]}, "defaults: %s" % r["defaults"])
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

        g = Game(root, 105, "PPSA01234", notes=("no_stop_yet 1",))
        g.start()
        until(lambda: (session() or {}).get("state") == "loading", "loading")
        post({"title": "PPSA01234", "on": False})
        until(lambda: session() is None, "switched off while loading")
        g.note()
        time.sleep(1.5)
        check(g.slots() == FROM and session() is None, "nothing is loaded after that")
        g.close()
        post({"title": "PPSA01234", "on": True})

        g = Game(root, 108, "PPSA01234", registers=False)
        g.start()
        until(lambda: g.stub(), "waits for the game")
        check(session()["state"] == "loading" and g.slots()[0] == FROM[0] and g.slots()[2:] == FROM[2:], "only one import is changed at first")
        post({"title": "PPSA01234", "on": False})
        until(lambda: g.slots() == FROM and session() is None, "switched off while waiting: the import is put back")
        post({"title": "PPSA01234", "on": True})
        until(lambda: g.stub(), "waits again")
        proc.terminate()
        proc.wait(timeout=20)
        check(g.slots() == FROM, "the import is put back when PS5-Tools ends")
        proc, c = boot()
        until(lambda: g.stub(), "waits after a restart")
        g.registers = True
        until(lambda: g.entered, "loaded in the end")
        g.close()
        until(lambda: session() is None, "session ends")

        g = Game(root, 109, "PPSA01234", slots=FROM[:2] + [0] + FROM[3:])
        g.start()
        until(lambda: g.entered, "a game without scePadRead")
        check(g.slots()[2] == 0, "no import is made up")
        g.close()
        until(lambda: session() is None, "session ends")

        g = Game(root, 106, "PPSA01234", age=17, notes=("no_stop_yet 1",))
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
        v = until(lambda: g.entered and g.inbox(), "loaded")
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
        check(v[1] == 1 and v[2] == 1 and v[4 + 3] == 60 and v[4 + 1] == 1 and v[11] == 0, "language and settings reach the module: %s" % (v,))
        v = until(lambda: g.inbox() and g.inbox()[14] == 41 and g.inbox(), "sensors")
        check(v[15] == 62 and v[17] == 2230, "sensor values")
        settings = list(v[4:14])

        g.say(1, 1, v[3], settings)
        s = until(lambda: session()["state"] == "ready" and session(), "ready")
        check(s["width"] == 3840 and s["height"] == 2160, "resolution shown")

        post({"title": "PPSA01234", "settings": {"position": "top"}})
        v2 = until(lambda: g.inbox() and g.inbox()[3] == v[3] + 1 and g.inbox(), "web change arrives")
        check(v2[4 + 2] == 0 and v2[4 + 3] == 60, "position changed, the rest kept")
        settings = list(v2[4:14])
        settings[4] = 130
        g.say(2, 1, v2[3] + 1, settings)
        until(lambda: get()["games"]["PPSA01234"].get("settings", {}).get("size") == 130, "menu change shows in the web interface")
        with open(os.path.join(data, "ingame.json")) as f:
            check(json.load(f)["games"]["PPSA01234"]["settings"]["size"] == 130, "menu change is saved")
        check(get()["defaults"]["size"] == 100, "the defaults stay")

        check(v[20:26] == tuple(ADDRESS[n] for n in FG_CALLS) and v[50] == 0, "frame generation functions: %s" % (v[20:26],))
        packs = os.path.join(data, "lossless")
        os.makedirs(packs)
        for name, body in (("3840x2160-4.ngp", synthetic(3840, 2160)), ("1920x1080-4.ngp", synthetic(1920, 1080)), ("3840x2160-3.1.ngp", b"NGP1 broken"),
                           ("../nope-4.ngp", b""), ("notes.txt", b"x")):
            if "/" not in name:
                with open(os.path.join(packs, name), "wb") as f:
                    f.write(body)
        r = post({"title": "PPSA01234", "settings": {"fg": True, "fg_model": "4", "fg_target": "120"}})
        own = r["games"]["PPSA01234"]["settings"]
        check(own["fg"] is True and own["fg_model"] == "4" and own["fg_target"] == "120", "frame generation settings: %s" % own)
        v = until(lambda: g.inbox() and g.inbox()[11:14] == (1, 2, 3) and g.inbox()[28] and g.inbox(), "offers")
        check(sorted((v[26 + 4 * i], v[27 + 4 * i]) for i in range(6) if v[26 + 4 * i]) == [(1920, 1080), (3840, 2160)], "packs offered: %s" % (v[26:50],))
        room = os.path.getsize(g.mem)
        with open(g.mem, "ab") as f:
            f.write(b"\0" * 8192)
        settings = list(v[4:14])

        def ask(token, w, h):
            g.say(100 + token, 1, v[3], settings, width=w, height=h, fg=(1, 0, 1, 0, 60, 0, token, 60, 1), pack_at=room)
            return until(lambda: g.inbox() and g.inbox()[51] == token and g.inbox(), "pack answer")

        a = ask(1, 3840, 2160)
        check(a[52] == len(synthetic(3840, 2160)) and g.read(room, a[52]) == synthetic(3840, 2160), "the pack is in the module")
        check(ask(2, 2560, 1440)[52] == 0, "no pack for another size")
        g.say(200, 1, v[3], settings, fg=(3, 2, 1, 0, 60, 0, 2, 60, 0))
        s = until(lambda: (session().get("fg") or {}).get("why") and session(), "reason")
        check(s["fg"]["why"] == "ingame.fg_why_no_pack" and s["fg"]["model"] == "4" and s["state"] == "ready", "reason shown: %s" % s)
        g.say(201, 1, v[3], settings, fg=(2, 0, 2, 599, 60, 0, 2, 180, 0))
        s = until(lambda: (session().get("fg") or {}).get("state") == "on" and session(), "on")
        check(s["fg"] == {"state": "on", "model": "4", "fps": 60, "shown": 60, "hz": 60, "vrr": False, "mb": 180}, "running: %s" % s)

        moved = c.get("/api/changes?since=0")
        check("ingame" in moved["topics"], "ingame is a live topic")

        proc.terminate()
        proc.wait(timeout=20)
        proc, c = boot()
        until(lambda: (session() or {}).get("state") == "ready", "found again after a restart")
        check(g.slots() == [base + head[i] for i in (7, 8, 9, 10)], "not loaded twice")
        post({"title": "PPSA01234", "settings": None})
        v3 = until(lambda: g.inbox() and g.inbox()[4 + 4] == 100 and g.inbox(), "back to the defaults")
        check(v3[3] > v2[3] + 1 and "settings" not in get()["games"]["PPSA01234"], "newer revision: %s" % (v3,))
        post({"enabled": False})
        until(lambda: g.inbox() and g.inbox()[1] == 0, "switched off")
        post({"enabled": True})
        until(lambda: g.inbox() and g.inbox()[1] == 1, "switched on")
        g.note("halted 1")
        time.sleep(1)
        still = g.inbox()
        post({"title": "PPSA01234", "settings": {"size": 90}})
        time.sleep(2.5)
        check(g.inbox() == still, "a game that closes or sleeps is not written to")
        g.note()
        v3 = until(lambda: g.inbox() and g.inbox()[4 + 4] == 90 and g.inbox(), "the change arrives when the game goes on")
        g.say(3, 2, v3[3], list(v3[4:14]), why=2, fmt=0x8100070421000000)
        s = until(lambda: session()["state"] == "refused" and session(), "refused by the module")
        check(s["why"] == "ingame.why_format" and s["detail"] == "8100070421000000", "why: %s" % s)
        g.close()
        until(lambda: session() is None, "session ends")

        proc.terminate()
        proc.wait(timeout=20)
        proc, c = boot("60000")
        choice = lambda: get()["games"]["PPSA01234"]
        post({"title": "PPSA01234", "on": True, "settings": {"fg": True}})
        g = Game(root, 110, "PPSA01234")
        g.start()
        until(lambda: session() and session()["state"] == "waiting", "loaded with frame generation, not a picture yet")
        g.close()
        until(lambda: choice().get("closed") == "fg", "an early end is remembered")
        check(choice()["on"] and choice()["settings"]["fg"] is False, "only frame generation is switched off: %s" % choice())
        g = Game(root, 111, "PPSA01234")
        g.start()
        until(lambda: g.entered and g.inbox(), "loaded without it")
        until(lambda: session()["state"] == "waiting", "session")
        g.close()
        until(lambda: choice().get("closed") == "all", "a second early end")
        check(not choice()["on"], "the game is left alone")
        proc.terminate()
        proc.wait(timeout=20)
        proc, c = boot()
        check(choice()["closed"] == "all", "kept over a restart")
        post({"title": "PPSA01234", "on": True})
        check("closed" not in choice() and choice()["on"], "switching it on tries again")

        def said():
            with open(os.path.join(data, "ps5-tools.log")) as f:
                return f.read().count("closing fix for PPSA38500 does not fit this version")

        check(get()["close_fixes"] == ["PPSA38500"], "the web interface knows which game has a closing fix")
        r = post({"title": "PPSA38500", "on": True})
        check("close_fix" not in r["games"]["PPSA38500"], "the closing fix is on by default")
        for pid, on, count in ((112, True, 1), (113, False, 1), (114, True, 2)):
            r = post({"title": "PPSA38500", "close_fix": on})
            check(r["games"]["PPSA38500"].get("close_fix", True) is on and r["games"]["PPSA38500"]["on"], "closing fix %s: %s" % (on, r["games"]))
            if not on:
                proc.terminate()
                proc.wait(timeout=20)
                proc, c = boot()
                check(get()["games"]["PPSA38500"]["close_fix"] is False, "kept over a restart")
            g = Game(root, pid, "PPSA38500")
            code = g.read(CODE_AT, CODE_USED)
            g.start()
            until(lambda: g.entered and g.inbox() and g.inbox()[1] == 1, "loaded")
            time.sleep(0.5)
            check(said() == count and g.read(CODE_AT, CODE_USED) == code, "another version of the game is left as it is, tried %d times" % said())
            g.close()
            until(lambda: session() is None, "session ends")
    finally:
        proc.terminate()
        proc.wait(timeout=20)
        log.close()
    for name in ("stop", "space", "pass", "meet"):
        stage(binary, name, "test build, passed")
    for name in BINARY_STAGE:
        stage(binary, name, "")
    for version, blocked in (("13.60", False), ("14.00", True), ("14.10", True)):
        firmware(binary, version, blocked)
    print("e2e_ingame: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
