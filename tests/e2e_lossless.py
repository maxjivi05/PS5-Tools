#!/usr/bin/env python3
import hashlib
import json
import os
import re
import socketserver
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import elf_blob
from e2e_framegen import FGNG_GAME, Console, upload, write
from e2e_ingame import Game, until
from lossless_files import SPIRV3, VK3, dll, pack, vk

PASS = 0
HELPER = elf_blob("lsfg-convert")
NAME = "lsfg-convert.elf"
CODES = {"3.1": 0, "3.1-fast": 1, "4": 2}
WORK_MS = 600


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Release(BaseHTTPRequestHandler):
    body = HELPER
    fetched = 0
    delay = 0

    def log_message(self, *a):
        pass

    def do_GET(self):
        Release.fetched += 1
        time.sleep(Release.delay)
        self.send_response(200 if self.body else 404)
        self.send_header("Content-Length", str(len(self.body)))
        self.end_headers()
        self.wfile.write(self.body)


class Loader(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, con):
        self.con = con
        self.mode = "ok"
        self.orders = []
        self.sent = []
        self.alive = 0
        self.most = 0
        self.pid = 5000
        self.lock = threading.Lock()
        super().__init__(("127.0.0.1", 0), LoaderHandler)

    def listed(self, pid):
        try:
            with open(self.con.path("proc.list")) as f:
                return any(line.split()[0] == str(pid) for line in f if line.strip())
        except FileNotFoundError:
            return False

    def spawn(self, box):
        with open(os.path.join(box, ".ps5t-convert.tmp")) as f:
            m = re.fullmatch(r"lsfg-convert 1\nid (\w+)\ndll (\S+)\nmodel (\d)\nflow (\d+)\nsize (\d+) (\d+)\nhalf 1\nlimit (\d+)\n", f.read())
        check(m, "the order is complete")
        order = {"id": m[1], "dll": m[2], "model": int(m[3]), "flow": int(m[4]), "size": (int(m[5]), int(m[6]))}
        with self.lock:
            self.pid += 1
            pid = self.pid
            self.orders.append(order)
            with open(self.con.path("proc.list"), "a") as f:
                f.write("%d %s\n" % (pid, NAME))
            self.alive += 1
            self.most = max(self.most, self.alive)
        try:
            self.work(box, order, pid, self.mode)
        except FileNotFoundError:
            pass
        with self.lock:
            self.alive -= 1
            self.leave(pid)

    def leave(self, pid):
        path = self.con.path("proc.list")
        with open(path) as f:
            keep = [line for line in f if line.split()[0] != str(pid)]
        with open(path + ".new", "w") as f:
            f.writelines(keep)
        os.rename(path + ".new", path)

    def work(self, box, order, pid, mode):
        def say(word, a=0, b=0):
            path = os.path.join(box, ".ps5t-%s-state.tmp" % order["id"])
            with open(path + ".new", "w") as f:
                f.write("%s %d %d %d\n" % (word, pid, a, b))
            os.rename(path + ".new", path)

        if mode == "silent":
            return
        say("run")
        if mode in ("space", "convert"):
            return say(mode)
        if mode == "crash":
            time.sleep(0.3)
            return
        if mode.startswith("asleep"):
            time.sleep(0.3)
            write(self.con.path("data", "clock-skew"), b"3600")
            self.mode = "ok"
            return
        end = time.time() + (60 if mode == "hang" else WORK_MS / 1000)
        while time.time() < end:
            if not self.listed(pid):
                return
            say("run", 1, 4)
            time.sleep(0.05)
        data = made(order["model"], order["flow"], *order["size"])
        data = {"damaged": data[:-1] + b"\x01", "small": pack(4096, 1920, 1080)}.get(mode, data)
        out = os.path.join(box, ".ps5t-%s-pack.tmp" % order["id"])
        with open(os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
            f.write(data)
        say("ok", len(data))


class LoaderHandler(socketserver.BaseRequestHandler):
    def handle(self):
        data = b""
        while True:
            part = self.request.recv(65536)
            if not part:
                break
            data += part
        self.request.close()
        if data.startswith(b"\x7fELF"):
            self.server.sent.append(data)
            self.server.spawn(self.server.con.path("data", "ps5-tools", "lossless"))


def made(code, flow, width=3840, height=2160):
    return pack(4096 + code * 400 + flow * 4, width, height)


def convert(con):
    return con.c.get("/api/lossless")["convert"]


def settled(con, timeout=40):
    end = time.time() + timeout
    while time.time() < end:
        r = con.c.get("/api/lossless")
        if r["convert"]["state"] != "converting":
            return r
        time.sleep(0.05)
    raise AssertionError("conversion did not end %s" % r)


def busy(con, orders):
    end = time.time() + 20
    while len(con.elf.orders) < orders and time.time() < end:
        time.sleep(0.02)
    check(len(con.elf.orders) >= orders and convert(con)["state"] == "converting", "converting is said while the helper works")


def clean(con, files):
    check(sorted(os.listdir(con.box)) == sorted(files), "no leftovers %s" % os.listdir(con.box))
    check(NAME not in open(con.path("proc.list")).read(), "the helper is gone")


def choose(con, model, flow):
    return con.c.job("/api/lossless/convert", {"model": model, "flow": flow})


def run(con):
    c, elf = con.c, con.elf
    helper = os.path.join(con.cfg, NAME)
    record = os.path.join(con.cfg, "lossless.json")
    r = c.get("/api/lossless")
    check(r["convert"] == {"state": "none", "error": "", "model": "3.1-fast", "flow": 50, "job": 0, "models": [], "flows": [25, 33, 50, 75, 100], "pack": None}, "nothing to convert %s" % r)
    check(c.post("/api/lossless/convert", {"model": "3.1", "flow": 50}) == (400, {"ok": False, "error": "error.bad_request"}), "no file, no conversion")
    check(not os.path.exists(helper) and not os.path.exists(record) and Release.fetched == 0, "nothing downloaded or written for people who do not use it")

    code, r = upload(con, dll())
    check(code == 200 and r["convert"]["models"] == [] and r["reason"] == "lossless.reason_convert" and Release.fetched == 0, "a file without usable shaders is not converted %s" % r)
    c.req("DELETE", "/api/lossless")

    main_dll = dll(spirv=SPIRV3)
    code, r = upload(con, main_dll)
    check(code == 200 and r["convert"]["state"] == "converting" and r["convert"]["models"] == ["3.1-fast", "3.1"] and r["reason"] == "lossless.reason_converting",
          "the import starts the default conversion %s" % r)
    check(c.get("/api/jobs?id=%d" % r["convert"]["job"])["type"] == "lossless.convert", "the import says which job converts")
    r = settled(con)
    check(r["console_ready"] and r["reason"] == "" and r["convert"]["state"] == "ready" and r["convert"]["pack"] == {"model": "3.1-fast", "flow": 50}, "ready with the default %s" % r)
    check(open(con.ngp, "rb").read() == made(1, 50) and os.stat(con.ngp).st_mode & 0o777 == 0o644, "the pack is where the game reads it")
    check(elf.orders[-1]["dll"] == "Lossless.dll" and elf.sent == [HELPER] and Release.fetched == 1, "the helper was fetched once and sent")
    clean(con, ["Lossless.dll"])
    check(c.post("/api/lossless/convert", {"model": "4", "flow": 50})[0] == 400 and c.post("/api/lossless/convert", {"model": "3.1", "flow": 60})[0] == 400
          and c.post("/api/lossless/convert", {"model": "x", "flow": 50})[0] == 400 and c.req("POST", "/api/lossless/convert", {"model": "3.1", "flow": 50}, csrf=False)[0] == 403,
          "only what the file holds can be chosen")

    full = vk()
    upload(con, full)
    r = settled(con)
    check(r["convert"]["models"] == ["3.1-fast", "3.1", "4"] and elf.orders[-1]["dll"] == "lsfg-vk.dll" and r["convert"]["state"] == "ready", "LSFG 4 offered with lsfg-vk.dll %s" % r)
    n = len(elf.orders)
    upload(con, full)
    check(settled(con)["convert"]["state"] == "ready" and len(elf.orders) == n, "the same file again needs no new pack")

    for model, flow in (("3.1", 25), ("4", 100), ("4", 33)):
        j = choose(con, model, flow)
        check(j["state"] == "done" and j["result"] == {"model": model, "flow": flow, "running": False}, "changed to %s %s %s" % (model, flow, j))
        r = c.get("/api/lossless")
        check(r["convert"]["pack"] == {"model": model, "flow": flow} and open(con.ngp, "rb").read() == made(CODES[model], flow), "the new pack is in place %s" % r)
    check(Release.fetched == 1, "the helper is kept")

    small, old = os.path.join(con.box, "1920x1080-3.1.ngp"), os.path.join(con.box, "2560x1440-9.ngp")
    write(small, b"old")
    write(old, b"old")
    choose(con, "4", 33)
    until_ok = time.time() + 10
    while open(small, "rb").read() != made(0, 33, 1920, 1080) and time.time() < until_ok:
        time.sleep(0.05)
    check(open(small, "rb").read() == made(0, 33, 1920, 1080) and elf.orders[-1]["size"] == (1920, 1080), "other picture sizes follow a new choice")
    check(not os.path.exists(old) and os.stat(small).st_mode & 0o777 == 0o600 and elf.most == 1, "a size nothing can make is dropped")
    os.unlink(small)
    settled(con)

    upload(con, dll(spirv=SPIRV3, version=(3, 3, 0, 1)))
    r = settled(con)
    check(r["convert"]["model"] == "4" and r["convert"]["pack"] == {"model": "4", "flow": 33}, "the choice stays when the other file changes")
    upload(con, vk(VK3))
    r = settled(con)
    check(r["convert"]["models"] == ["3.1-fast", "3.1"] and r["convert"]["pack"] == {"model": "3.1-fast", "flow": 33}, "a file without LSFG 4 falls back to what it holds %s" % r)
    upload(con, full)
    settled(con)

    n = len(elf.orders)
    first = c.post("/api/lossless/convert", {"model": "3.1", "flow": 75})
    busy(con, n + 1)
    second = c.post("/api/lossless/convert", {"model": "4", "flow": 75})
    check(first[0] == second[0] == 202 and first[1]["job"] == second[1]["job"], "a second request joins the first")
    r = settled(con)
    check(r["convert"]["pack"] == {"model": "4", "flow": 75} and open(con.ngp, "rb").read() == made(2, 75) and elf.most == 1, "the last request wins and only one helper runs")

    n = len(elf.orders)
    c.post("/api/lossless/convert", {"model": "3.1", "flow": 100})
    busy(con, n + 1)
    changed = vk(version=(3, 3, 0, 2))
    upload(con, changed)
    r = settled(con)
    check(len(elf.orders) == n + 2 and r["convert"]["state"] == "ready" and json.load(open(record))["made"]["from"] == sha(changed), "a changed DLL is converted again")

    good = open(con.ngp, "rb").read()
    for mode, key in (("crash", "lossless.convert_crashed"), ("convert", "lossless.convert_failed"), ("space", "lossless.no_space"), ("damaged", "lossless.convert_bad"),
                      ("small", "lossless.convert_bad"), ("hang", "lossless.convert_timeout"), ("silent", "lossless.convert_timeout")):
        elf.mode = mode
        j = choose(con, "3.1-fast", 25)
        r = c.get("/api/lossless")
        check(j["state"] == "failed" and j["error"] == key and r["convert"]["state"] == "failed" and r["convert"]["error"] == key, "%s is said %s %s" % (mode, j, r))
        check(r["console_ready"] and open(con.ngp, "rb").read() == good and r["convert"]["pack"] == {"model": "3.1", "flow": 100}, "%s leaves the old pack" % mode)
        clean(con, ["Lossless.dll", "lsfg-vk.dll"])
    n = len(elf.orders)
    elf.mode = "asleep"
    j = choose(con, "3.1-fast", 25)
    check(j["state"] == "done" and len(elf.orders) == n + 2, "sleep during a conversion starts it once more %s" % j)
    elf.mode = "ok"

    n = len(elf.orders)
    job = c.post("/api/lossless/convert", {"model": "4", "flow": 25})[1]["job"]
    busy(con, n + 1)
    c.post("/api/jobs/cancel", {"id": job})
    r = settled(con)
    check(r["convert"]["state"] == "failed" and r["convert"]["error"] == "error.cancelled" and r["convert"]["pack"] == {"model": "3.1-fast", "flow": 25}, "cancel is said %s" % r)
    clean(con, ["Lossless.dll", "lsfg-vk.dll"])

    n = len(elf.orders)
    c.post("/api/lossless/convert", {"model": "4", "flow": 25})
    busy(con, n + 1)
    con.stop()
    write(os.path.join(con.box, ".ps5t-0011223344556677-pack.tmp"), pack())
    con.start()
    r = settled(con)
    check(r["convert"]["pack"] == {"model": "4", "flow": 25} and len(elf.orders) == n + 2, "a restart in between picks the conversion up again %s" % r)
    clean(con, ["Lossless.dll", "lsfg-vk.dll"])
    con.stop()
    saved = json.load(open(record))
    write(record, json.dumps(dict(saved, pending=2)).encode())
    n = len(elf.orders)
    con.start()
    r = settled(con)
    check(r["convert"]["state"] == "failed" and r["convert"]["error"] == "lossless.convert_crashed" and len(elf.orders) == n, "no endless tries after power cuts %s" % r)
    con.stop()
    write(record, b'{"model":"../x","flow":7,"pending":-4,"error":"<b>","made":7}')
    con.start()
    r = settled(con)
    check(r["convert"]["state"] == "ready" and r["convert"]["model"] == "3.1-fast" and r["convert"]["pack"] is None, "a damaged record is ignored %s" % r)

    own = pack(8192)
    n = len(elf.orders)
    c.post("/api/lossless/convert", {"model": "3.1", "flow": 50})
    busy(con, n + 1)
    code, r = upload(con, own)
    check(code == 200 and r["convert"]["state"] == "ready" and r["convert"]["pack"] is None, "an own pack ends the conversion %s" % r)
    time.sleep(1.5)
    check(open(con.ngp, "rb").read() == own, "an own pack is not replaced by a late result")
    upload(con, changed)
    check(settled(con)["convert"]["pack"] is None and open(con.ngp, "rb").read() == own, "an import does not replace an own pack")

    elf.most = 0
    n = len(elf.orders)
    c.post("/api/lossless/convert", {"model": "3.1", "flow": 50})
    busy(con, n + 1)
    code, r = c.req("DELETE", "/api/lossless")
    check(code == 200 and r["convert"]["state"] == "none" and r["convert"]["models"] == [], "deleted during a conversion %s" % r)
    time.sleep(1.5)
    check(not os.path.exists(con.box) and not os.path.exists(con.ngp) and not os.path.exists(record) and not os.path.exists(helper), "nothing comes back after a delete")
    check(NAME not in open(con.path("proc.list")).read(), "the helper was stopped")

    Release.body = b""
    upload(con, full)
    r = settled(con)
    check(r["convert"]["state"] == "failed" and r["convert"]["error"] == "lossless.no_converter" and r["reason"] == "lossless.reason_none", "missing download is said %s" % r)
    Release.body = elf_blob("something else")
    j = choose(con, "3.1-fast", 50)
    check(j["state"] == "failed" and j["error"] == "error.checksum_mismatch" and not os.path.exists(helper), "another file is never run %s" % j)
    write(helper, elf_blob("copied by hand, wrong"))
    j = choose(con, "3.1-fast", 50)
    check(j["error"] == "error.checksum_mismatch", "a wrong local copy is not run %s" % j)
    fetched = Release.fetched
    write(helper, HELPER)
    j = choose(con, "3.1-fast", 50)
    check(j["state"] == "done" and Release.fetched == fetched, "a local copy with the right hash needs no download %s" % j)

    con.game(FGNG_GAME, "Grand Theft Auto VI", "01.002.001")
    os.makedirs(os.path.join(con.path("mnt", "sandbox", FGNG_GAME + "_000"), "app0"))
    j = choose(con, "3.1", 50)
    check(j["result"]["running"] is False, "a game without LSFG needs no word about a restart")
    con.stop()
    write(os.path.join(con.cfg, "framegen.json"), b'{"boot":1000,"mod":"fgng-lsfg"}')
    con.procs("ps5-fg-ng.elf")
    con.start()
    j = choose(con, "3.1", 33)
    check(j["result"]["running"] is True, "a running LSFG game keeps its pack until its next start")

    con.stop()
    os.unlink(con.path("proc.list"))
    con.start()
    c.post("/api/ingame", {"enabled": True, "title": "PPSA01234", "on": True, "settings": {"fg": True, "fg_model": "3.1"}})
    for pid, back in ((201, True), (202, False)):
        g = Game(con.root, pid, "PPSA01234")
        g.start()
        v = until(lambda: g.entered and g.inbox() and g.inbox()[1] == 1 and g.inbox(), "the module is in")
        fg = lambda: (c.get("/api/ingame").get("session") or {}).get("fg") or {}
        n = len(elf.orders)
        g.say(1, 1, v[3], list(v[4:14]), width=1920, height=1080, fg=(3, 2, 1, 0, 60, 0, 2, 60, 0))
        until(lambda: fg().get("why") == "ingame.fg_why_after_close", "the pack is said to be made after the game")
        if back:
            g.say(2, 1, v[3], list(v[4:14]), width=1920, height=1080, fg=(2, 0, 2, 599, 60, 0, 2, 180, 0))
            until(lambda: fg().get("state") == "on", "running again")
        g.close()
        until(lambda: "session" not in c.get("/api/ingame"), "the game is gone")
        if back:
            time.sleep(1.5)
            check(len(elf.orders) == n, "nothing is made for a game that found its pack")
        else:
            until(lambda: os.path.exists(small), "the pack for the game's own size")
            check(elf.orders[-1]["size"] == (1920, 1080) and len(elf.orders) == n + 1, "made once, after the game")
    text = open(os.path.join(con.cfg, "ps5-tools.log"), errors="replace").read()
    check(sha(full) not in text and "Lossless.dll" not in text and "lsfg-vk" not in text, "nothing about the files in the log")


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-lossless-", dir=os.path.abspath("build"))
    web = ThreadingHTTPServer(("127.0.0.1", 0), Release)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    con = Console(binary, work, "http://127.0.0.1:1")
    con.elf = Loader(con)
    threading.Thread(target=con.elf.serve_forever, daemon=True).start()
    con.box = con.path("data", "ps5-tools", "lossless")
    con.ngp = con.path("data", "ps5-fg-ng", "lsfg4.ngp")
    write(os.path.join(con.cfg, "config.json"), json.dumps({"http_port": con.port, "language": "en", "elfldr_port": con.elf.server_address[1]}).encode())
    con.env.update(PS5T_LSFG_URL="http://127.0.0.1:%d/lsfg-convert.elf" % web.server_address[1], PS5T_LSFG_SHA256=sha(HELPER), PS5T_LSFG_LIMIT="3")
    con.procs("SceShellUI")
    write(con.path("boot.time"), b"1000")
    con.start()
    try:
        run(con)
    finally:
        con.stop()
        con.log.close()
    print("e2e lossless: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
