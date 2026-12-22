#!/usr/bin/env python3
import hashlib
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, elf_blob, free_port
from lossless_files import VK, VK3, VK4, dll, pack, vk

PASS = 0
FGNG_GAME = "PPSA38500"
PBZ_GAME = "PPSA34579"
OTHER_GAME = "PPSA01234"
FGNG = elf_blob("fgng")
FGNG_LSFG = elf_blob("fgng-lsfg4")
PBZ = elf_blob("pbz-fg")
RELEASES = {
    "Swordpdf/ps5-fgng": {
        "v1.0.0": [("fgng-lsfg4-kit-2.tar.xz", b"kit"), ("ps5-fg-ng-1.0.0-lsfg4.elf", FGNG_LSFG), ("ps5-fg-ng-1.0.0.elf", FGNG),
                   ("SHA256SUMS.txt", b"sums")],
        "v1.0.1": [("ps5-fg-ng-1.0.1-lsfg4.elf", FGNG_LSFG), ("ps5-fg-ng-1.0.1.elf", elf_blob("fgng-next"))],
        "v1.1.0": [("ps5-fg-ng-1.1.0-lsfg4.elf", FGNG_LSFG)],
    },
    "newHeath/pbz-fg": {
        "v0.4": [("pbz-fg-v0.4.elf", PBZ), ("ps5-fgng-v0.4-src.tar.gz", b"source"), ("SHA256SUMS-v0.4.txt", b"sums"),
                 ("V0.4-RELEASE-NOTES.md", b"notes")],
        "v0.3": [("pbz-fg.elf", elf_blob("pbz-old"))],
    },
}


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


class Releases(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    fetched = []

    def log_message(self, *a):
        pass

    def send(self, code, data):
        self.send_response(code)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        base = "http://" + self.headers["Host"]
        p = self.path.split("/")
        if p[1] == "file":
            self.fetched.append(p[5])
            return self.send(200, dict(RELEASES[p[2] + "/" + p[3]][p[4]])[p[5]])
        tags = RELEASES.get("/".join(p[2:4]))
        tag = p[6] if len(p) > 6 else next(iter(tags or {}), "")
        if not tags or tag not in tags:
            return self.send(404, b"{}")
        rel = {"tag_name": tag, "assets": [
            {"name": n, "size": len(d), "digest": "sha256:" + hashlib.sha256(d).hexdigest(),
             "browser_download_url": "%s/file/%s/%s/%s" % (base, "/".join(p[2:4]), tag, n)} for n, d in tags[tag]]}
        return self.send(200, json.dumps(rel).encode())


def write(path, data=b""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


class Console:
    def __init__(self, binary, work, github):
        self.root = os.path.join(work, "root")
        self.cfg = os.path.join(self.root, "data", "ps5-tools")
        self.elf = ElfSink()
        threading.Thread(target=self.elf.serve_forever, daemon=True).start()
        os.makedirs(os.path.join(self.root, "mnt", "sandbox"))
        self.port = free_port()
        write(os.path.join(self.cfg, "config.json"),
              json.dumps({"http_port": self.port, "language": "en", "elfldr_port": self.elf.server_address[1]}).encode())
        self.log = open(os.path.join(work, "server.log"), "w")
        self.env = dict(os.environ, PS5T_ROOT=self.root, PS5T_GITHUB_API=github, PS5T_LSFG_URL="http://127.0.0.1:%d/helper" % free_port())
        self.binary = binary
        self.c = Client(self.port)

    def start(self, *args):
        self.proc = subprocess.Popen([self.binary, *args], env=self.env, stdout=self.log, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                self.c.get("/api/status")
                return
            except Exception:
                time.sleep(0.1)
        raise AssertionError("server did not start")

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=10)

    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def game(self, tid, name, version):
        write(self.path("user", "app", tid, "app.pkg"), b"x" * 5000)
        self.version(tid, name, version)

    def version(self, tid, name, version):
        meta = {"localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}}
        if version:
            meta["contentVersion"] = version
        write(self.path("system_data", "priv", "appmeta", tid, "param.json"), json.dumps(meta).encode())

    def model(self, name):
        if name:
            write(self.path("console.model"), name.encode())
        else:
            os.remove(self.path("console.model"))

    def procs(self, *names):
        write(self.path("proc.list"), "".join("%d %s\n" % (100 + i, n) for i, n in enumerate(names)).encode())

    def option(self, tid, sid=None):
        g = self.c.get("/api/framegen?title=" + tid)["games"][0]
        ids = [o["id"] for o in g["options"]]
        check(g["title"] == tid and ids == (["fgng-lsfg", "fgng"] if tid == FGNG_GAME else ["pbz-fg"]), "options for %s %s" % (tid, ids))
        o = g["options"][ids.index(sid or ids[-1])]
        o["states"] = {x["check"]: x["state"] for x in o["checks"]}
        o["reasons"] = {x["check"]: x["reason"] for x in o["checks"]}
        return o

    def begin(self, tid, sid):
        return self.c.job("/api/framegen/start", {"title": tid, "id": sid})


def refused(con, tid, sid, what, reason):
    sent = len(con.elf.received)
    fetched = len(Releases.fetched)
    o = con.option(tid, sid)
    check(not o["ready"] and o["states"][what] == "fail" and o["reasons"][what] == reason, "%s reported as %s %s" % (what, reason, o))
    check([x["check"] for x in o["checks"] if x["state"] == "fail"] == [what], "only %s fails %s" % (what, o))
    j = con.begin(tid, sid)
    check(j["state"] == "failed" and j["error"] == reason, "start refused with %s %s" % (reason, j))
    check(len(con.elf.received) == sent and len(Releases.fetched) == fetched, "nothing sent or downloaded when %s fails" % what)


def catalogue(con):
    src = {x["id"]: x for x in con.c.get("/api/payloads")["sources"]}
    for sid, repo in (("fgng-lsfg", "Swordpdf/ps5-fgng"), ("fgng", "Swordpdf/ps5-fgng"), ("pbz-fg", "newHeath/pbz-fg")):
        s = src[sid]
        check(s["type"] == "github" and s["repo"] == repo and s["role"] == "daemon" and s["procs"] == ["ps5-fg-ng.elf"], "catalogue entry %s" % s)
        check(not s["picked"] and not s["auto_update"] and not s["kernel"] and s["current"] is None and s["stoppable"],
              "%s is offered, not picked, not updated by itself" % sid)


def boot_result(c):
    for _ in range(150):
        jobs = [j for j in c.get("/api/jobs") if j["type"] == "payloads.boot_autoload"]
        if jobs and jobs[0]["state"] in ("done", "failed"):
            return c.get("/api/jobs?id=%d" % jobs[0]["id"])["result"]
        time.sleep(0.2)
    raise AssertionError("autoload did not finish")


def not_on_boot(con):
    cfg = con.c.get("/api/config")
    listed = json.dumps([cfg["autoload"], con.c.get("/api/autoload"), con.c.get("/api/autoload/preview")])
    check("fgng" not in listed and "pbz" not in listed and "ps5-fg-ng" not in listed, "no mod on the autoload list %s" % listed)
    for base, _, names in os.walk(con.root):
        check("autoload.txt" not in names, "no autoload list written in %s" % base)


def run(con):
    c = con.c
    catalogue(con)
    not_on_boot(con)

    r = c.get("/api/framegen")
    check([g["title"] for g in r["games"]] == [FGNG_GAME], "only supported installed games are listed %s" % r)
    check(r["console"] == "CFI-1216A", "console model shown")
    code, body = c.req("GET", "/api/framegen?title=" + OTHER_GAME)
    check(code == 404 and body["error"] == "error.framegen_unsupported", "unknown game has no option %s" % body)
    check(c.req("GET", "/api/framegen?title=../../data")[0] == 400, "bad title refused")
    for tid, sid in ((OTHER_GAME, "fgng"), (FGNG_GAME, "pbz-fg"), (FGNG_GAME, "nothing")):
        j = con.begin(tid, sid)
        check(j["state"] == "failed" and j["error"] == "error.framegen_unsupported", "%s with %s refused %s" % (tid, sid, j))
    check(c.post("/api/framegen/start", {"title": "x", "id": "fgng"})[0] == 400, "bad title not started")
    check(c.post("/api/framegen/stop", {"title": OTHER_GAME, "id": "fgng"})[0] == 400, "nothing to stop for an unknown game")
    check(c.req("POST", "/api/framegen/start", {"title": FGNG_GAME, "id": "fgng"}, csrf=False)[0] == 403, "csrf header required")

    o = con.option(FGNG_GAME)
    check(o["provider"] == "mods" and o["id"] == "fgng" and o["versions"] == ["01.002.001"] and o["base"] and o["pro"] and o["installed"] is None, "FGNG data %s" % o)
    check(o["ready"] and o["states"]["data"] == "unknown" and o["reasons"]["data"] == "error.framegen_data_unknown",
          "/data is reported as unknown while the game is closed %s" % o)
    check(all(s == "ok" for k, s in o["states"].items() if k != "data"), "everything else fits %s" % o)

    refused(con, PBZ_GAME, "pbz-fg", "installed", "error.framegen_not_installed")
    con.game(PBZ_GAME, "Phantom Blade Zero", "01.304.642")
    o = con.option(PBZ_GAME)
    check(o["ready"] and o["versions"] == ["01.304.642"] and o["base"] and not o["pro"], "PBZ-FG data %s" % o)
    check([g["title"] for g in c.get("/api/framegen")["games"]] in ([FGNG_GAME, PBZ_GAME], [PBZ_GAME, FGNG_GAME]), "both games listed")

    for v in ("01.002.002", "01.002.000", "01.002.0010", "1.002.001"):
        con.version(FGNG_GAME, "Game A", v)
        refused(con, FGNG_GAME, "fgng", "version", "error.framegen_version")
    con.version(FGNG_GAME, "Game A", None)
    refused(con, FGNG_GAME, "fgng", "version", "error.framegen_version_unknown")
    con.version(FGNG_GAME, "Game A", "01.002.001")
    write(con.path("system_ex", "app", FGNG_GAME, "sce_sys", "param.json"), b'{"contentVersion":"01.002.002"}')
    refused(con, FGNG_GAME, "fgng", "version", "error.framegen_version")
    shutil.rmtree(con.path("system_ex"))

    con.model("CFI-7019")
    refused(con, PBZ_GAME, "pbz-fg", "console", "error.framegen_console")
    check(con.option(FGNG_GAME)["ready"], "FGNG allowed on a PS5 Pro")
    con.model(None)
    o = con.option(PBZ_GAME)
    check(o["ready"] and o["states"]["console"] == "unknown" and o["reasons"]["console"] == "error.framegen_console_unknown", "unreadable model is said, not guessed")
    check(con.option(FGNG_GAME)["states"]["console"] == "ok", "model does not matter when both are supported")
    con.model("CFI-1216A")

    box = con.path("mnt", "sandbox", FGNG_GAME + "_000")
    os.makedirs(box)
    check(con.option(FGNG_GAME)["states"]["closed"] == "ok", "an empty leftover sandbox is not a running game")
    os.makedirs(os.path.join(con.path("mnt", "sandbox", FGNG_GAME + "_001"), "app0"))
    o = con.option(FGNG_GAME)
    check(o["states"]["data"] == "fail" and o["reasons"]["data"] == "error.framegen_data_hidden" and o["reasons"]["closed"] == "error.title_running",
          "a running game without /data is seen %s" % o)
    os.makedirs(os.path.join(con.path("mnt", "sandbox", FGNG_GAME + "_001"), "data"))
    refused(con, FGNG_GAME, "fgng", "closed", "error.title_running")
    shutil.rmtree(con.path("mnt", "sandbox", FGNG_GAME + "_001"))

    for name in ("ps5-mvfg.elf", "auto-ps5-mvfg.elf", "ViceTuner.elf", "FloridaPerf", "ps5-fg-ng.elf"):
        con.procs("SceShellUI", name)
        refused(con, FGNG_GAME, "fgng", "conflict", "error.framegen_active")
        check(not con.option(FGNG_GAME)["active"], "a mod PS5-Tools did not start is not claimed")
    con.procs("SceShellUI", "websrv.elf")

    con.elf.reject = True
    j = con.begin(PBZ_GAME, "pbz-fg")
    check(j["state"] == "failed" and j["error"] == "error.elfldr_rejected", "loader refusal reported %s" % j)
    con.elf.reject = False
    check(Releases.fetched == ["pbz-fg-v0.4.elf"] and c.source("pbz-fg")["current"]["sha256"] == hashlib.sha256(PBZ).hexdigest(), "PBZ-FG asset picked")

    j = con.begin(FGNG_GAME, "fgng")
    check(j["state"] == "done" and j["result"] == {"started": "fgng"}, "FGNG started %s" % j)
    check(Releases.fetched[-1] == "ps5-fg-ng-1.0.0.elf" and con.elf.received[-1] == FGNG, "the plain FGNG build is downloaded and sent, not the LSFG one")
    s = c.source("fgng")
    check(s["current"]["version"] == "v1.0.0" and s["current"]["sha256"] == hashlib.sha256(FGNG).hexdigest(), "checked release recorded %s" % s)
    not_on_boot(con)

    con.procs("ps5-fg-ng.elf")
    o = con.option(FGNG_GAME)
    check(o["active"] and not o["ready"] and o["reasons"]["conflict"] == "error.framegen_active", "FGNG shown as loaded %s" % o)
    check(not con.option(PBZ_GAME)["active"], "PBZ-FG shares the process name but is not shown as loaded")
    check(c.source("fgng")["running"] is True and c.source("pbz-fg")["running"] is False, "payload cards agree")
    refused(con, PBZ_GAME, "pbz-fg", "conflict", "error.framegen_active")
    con.stop()
    con.start()
    check(con.option(FGNG_GAME)["active"], "still known after PS5-Tools restarts in the same boot")
    j = c.job("/api/framegen/stop", {"title": FGNG_GAME, "id": "fgng"})
    check(j["state"] == "done" and not con.option(FGNG_GAME)["active"] and con.option(FGNG_GAME)["ready"], "stopped, can start again %s" % j)

    sent = len(con.elf.received)
    con.version(FGNG_GAME, "Game A", "01.002.002")
    for force in (False, True):
        j = c.job("/api/payloads/load", {"id": "fgng", "force": force})
        check(j["state"] == "failed" and j["error"] == "error.framegen_version" and len(con.elf.received) == sent, "Load on the payload card is refused too %s" % j)
    con.version(FGNG_GAME, "Game A", "01.002.001")
    j = c.job("/api/payloads/load", {"id": "fgng"})
    check(j["state"] == "done" and con.elf.received[-1] == FGNG, "Load works when the game fits %s" % j)

    j = c.job("/api/payloads/update", {"id": "fgng", "version": "v1.0.1"})
    check(j["state"] == "done" and Releases.fetched[-1] == "ps5-fg-ng-1.0.1.elf", "a later release still skips the LSFG build %s" % j)
    o = con.option(FGNG_GAME)
    check(o["ready"] and o["states"]["release"] == "unknown" and o["reasons"]["release"] == "error.framegen_release", "unchecked release is pointed out %s" % o)
    check(j["result"]["restart"] == "" and not c.get("/api/payloads")["restart"]["console"], "no console restart asked for a mod that isn't running %s" % j)
    copy = con.path("data", "payloads", "ps5-fg-ng-1.0.0.elf")
    write(copy, FGNG)
    for version, blob in (("v1.0.0", FGNG), ("v1.0.1", elf_blob("fgng-next"))):
        j = c.job("/api/payloads/update", {"id": "fgng", "version": version})
        check(j["state"] == "done" and open(copy, "rb").read() == blob, "the other loader's copy follows %s" % j)
        check(j["result"]["restart"] == "" and not c.get("/api/payloads")["restart"]["console"], "a replaced copy of a mod that isn't running needs no restart %s" % j)
    shutil.rmtree(con.path("data", "payloads"))
    j = c.job("/api/payloads/update", {"id": "fgng", "version": "v1.1.0"})
    check(j["state"] == "failed" and j["error"] == "error.asset_not_found", "a release with only the LSFG build is refused %s" % j)
    j = c.job("/api/payloads/update", {"id": "pbz-fg", "version": "v0.3"})
    check(j["state"] == "failed" and j["error"] == "error.asset_not_found", "the older PBZ-FG build is not matched %s" % j)
    not_on_boot(con)

    write(con.path("data", "ps5_autoloader", "autoload.txt"), b"fgng.elf\n")
    write(con.path("data", "ps5_autoloader", "fgng.elf"), FGNG)
    for version, launched in (("01.002.002", 0), ("01.002.001", 1)):
        con.version(FGNG_GAME, "Game A", version)
        con.stop()
        con.start("--autoload")
        res = boot_result(c)
        check(res["launched"] == launched and res["skipped"] == 1 - launched, "a mod the user put on autoload follows the same checks %s" % res)


def plain(answer):
    code, r = answer
    if code != 200:
        return answer
    r = {k: v for k, v in r.items() if k != "convert"}
    return code, dict(r, reason="lossless.reason_none") if r["reason"] == "lossless.reason_converting" else r


def state(con):
    while True:
        r = con.c.get("/api/lossless")
        if r["convert"]["state"] != "converting":
            return plain((200, r))[1]
        time.sleep(0.05)


def upload(con, data, length=None):
    with socket.create_connection(("127.0.0.1", con.port), timeout=20) as s:
        head = "PUT /api/lossless HTTP/1.1\r\nHost: 127.0.0.1\r\nX-PS5T: 1\r\nContent-Length: %d\r\n\r\n" % (len(data) if length is None else length)
        s.sendall(head.encode() + data)
        if length is not None and length > len(data):
            s.shutdown(socket.SHUT_WR)
        raw = b""
        while True:
            part = s.recv(65536)
            if not part:
                break
            raw += part
    if not raw:
        return 0, None
    top, body = raw.split(b"\r\n\r\n", 1)
    return int(top.split()[1]), json.loads(body)


def put(con, data, length=None):
    return plain(upload(con, data, length))


def lossless(con):
    c = con.c
    box = con.path("data", "ps5-tools", "lossless")
    stored = os.path.join(box, "Lossless.dll")
    ngp = con.path("data", "ps5-fg-ng", "lsfg4.ngp")
    none = {"imported": False, "size": 0, "version": "", "sha256": "", "lsfg3": False, "lsfg4": False, "console_ready": False,
            "reason": "lossless.reason_missing", "files": []}
    check(state(con) == none, "nothing imported at first")
    refused(con, FGNG_GAME, "fgng-lsfg", "lossless", "lossless.reason_no_pack")
    check(con.option(FGNG_GAME)["ready"] and con.option(FGNG_GAME, "fgng-lsfg")["preferred"] and not con.option(FGNG_GAME)["preferred"],
          "the standard build is still offered")
    check(not os.path.exists(box), "asking creates nothing")

    good = dll()
    digest = hashlib.sha256(good).hexdigest()
    code, r = put(con, good)
    want = {"imported": True, "size": len(good), "version": "3.3.0.0", "sha256": digest, "lsfg3": True, "lsfg4": True, "console_ready": False,
            "reason": "lossless.reason_convert", "files": [{"name": "Lossless.dll", "size": len(good), "version": "3.3.0.0", "sha256": digest}]}
    check(code == 200 and r == want and state(con) == want, "valid DLL imported, this version said not to convert %s" % r)
    check(open(stored, "rb").read() == good and os.stat(stored).st_mode & 0o777 == 0o600 and os.stat(box).st_mode & 0o777 == 0o700, "stored privately")
    refused(con, FGNG_GAME, "fgng-lsfg", "lossless", "lossless.reason_no_pack")

    bad = {
        "empty": (b"", "lossless.not_dll"),
        "text": (b"hello" * 1000, "lossless.not_dll"),
        "only MZ": (b"MZ", "lossless.not_dll"),
        "cut in the headers": (good[:0x100], "lossless.not_dll"),
        "cut in the resources": (good[:0x500], "lossless.not_dll"),
        "cut in the shaders": (good[:-1], "lossless.not_dll"),
        "another DLL": (dll(lsfg3=(), lsfg4=(), extra=(1, 2, 3)), "lossless.not_lossless"),
        "one shader short": (dll(lsfg3=[255, 256] + list(range(280, 302)), lsfg4=range(401, 432)), "lossless.not_lossless"),
        "LSFG 4 without shaders": (dll(lsfg3=(), blob=b"XXXX" + b"\0" * 60), "lossless.not_lossless"),
        "shaders in the wrong format": (dll(blob=vk()[-64:]), "lossless.not_lossless"),
        "lsfg-vk with one shader short in each": (vk([i for i in VK if i not in (98, 163)]), "lossless.not_lossless"),
        "lsfg-vk without its shaders": (vk((1, 2, 3)), "lossless.not_lossless"),
        "lsfg-vk by another maker": (vk(product="Something Else"), "lossless.not_lossless"),
        "lsfg-vk without a product name": (vk(product=None), "lossless.not_lossless"),
        "lsfg-vk with other shaders": (vk(blob=None), "lossless.not_lossless"),
        "cut lsfg-vk": (vk()[:-1], "lossless.not_dll"),
        "damaged pack": (pack()[:-1] + b"\x01", "lossless.bad_pack"),
        "short pack": (pack()[:-8], "lossless.bad_pack"),
        "pack header only": (b"NGP1", "lossless.bad_pack"),
        "pack too large": (pack(0xa0004), "lossless.bad_pack"),
    }
    for name, (at, value) in {
        "PE offset past the end": (0x3c, 0xfffffff0), "PE offset at the end": (0x3c, len(good) - 2), "section count": (0x86, 0xffffffff),
        "optional header size": (0x94, 0xffff),
    }.items():
        bad[name] = (good[:at] + struct.pack("<I", value) + good[at + 4:], "lossless.not_dll")
    for name, change in {
        "resource address": {"rva": 0xfffffff0}, "no resources": {"rva": 0}, "entry count": {"count": 0xffff}, "directory loop": {"loop": True},
        "directory offset": {"child": 0x7ffffff0}, "data address": {"data_rva": 0xffffff00}, "data size": {"data_size": 0xffffffff},
        "section too small": {"raw_size": 0x400}, "empty data": {"data_size": 0},
    }.items():
        bad[name] = (dll(**change), "lossless.not_lossless")
    for name, (data, key) in bad.items():
        code, r = put(con, data)
        check(code == 400 and r == {"ok": False, "error": key}, "%s refused %s %s" % (name, code, r))
        check(state(con) == want and os.listdir(box) == ["Lossless.dll"] and not os.path.exists(ngp), "%s leaves the import alone" % name)
    code, r = put(con, dll(raw_size=0xffffffff, raw=0xfffffff0))
    check(code == 400 and r["error"] == "lossless.not_dll", "section past the end refused %s" % r)
    code, r = put(con, b"MZ", 64 * 1024 * 1024 + 1)
    check(code == 413 and r == {"ok": False, "error": "lossless.too_large"}, "too large refused before it is read %s" % r)
    check(put(con, good[:3000], len(good)) == (0, None), "interrupted upload has no answer")
    check(state(con) == want and os.listdir(box) == ["Lossless.dll"], "interrupted upload leaves nothing behind")
    seed = 1
    for _ in range(300):
        seed = seed * 1103515245 + 12345 & 0x7fffffff
        at = seed % 0x1800
        seed = seed * 1103515245 + 12345 & 0x7fffffff
        code, r = put(con, good[:at] + struct.pack("<I", seed * 3 & 0xffffffff) + good[at + 4:])
        if code not in (200, 400):
            raise AssertionError("mutated DLL answered %s %s" % (code, r))
    check(con.proc.poll() is None, "300 mutated files handled")

    older = dll(lsfg4=(), version=(3, 1, 0, 2), pe32=True)
    code, r = put(con, older)
    check(code == 200 and r["version"] == "3.1.0.2" and r["lsfg3"] and not r["lsfg4"] and r["sha256"] == hashlib.sha256(older).hexdigest(), "replaced %s" % r)
    code, r = put(con, dll(version=None))
    check(code == 200 and r["version"] == "" and r["imported"], "missing version is left empty %s" % r)
    write(con.path("mnt", "usb0", "Lossless.dll"), good)
    check(plain(c.post("/api/lossless/import", {"path": "/mnt/usb0/Lossless.dll"})) == (200, want), "imported from a drive")
    for path in ("", "/mnt/usb0/none.dll", "/mnt/usb0", "/data/ps5-tools/secure/auth.json", "/data/ps5-tools/lossless/Lossless.dll"):
        check(c.post("/api/lossless/import", {"path": path}) == (400, {"ok": False, "error": "error.invalid_path"}), "import of %r refused" % path)
    write(con.path("mnt", "usb0", "other.dll"), b"nope")
    check(c.post("/api/lossless/import", {"path": "/mnt/usb0/other.dll"}) == (400, {"ok": False, "error": "lossless.not_dll"}), "wrong file on a drive refused")
    with open(con.path("mnt", "usb0", "big.dll"), "wb") as f:
        f.truncate(64 * 1024 * 1024 + 1)
    check(c.post("/api/lossless/import", {"path": "/mnt/usb0/big.dll"})[0] == 413, "too large file on a drive refused")

    other = vk()
    second = {"name": "lsfg-vk.dll", "size": len(other), "version": "3.3.0.0", "sha256": hashlib.sha256(other).hexdigest()}
    code, r = put(con, other)
    want = dict(want, files=want["files"] + [second], reason="lossless.reason_none")
    check(code == 200 and r == want and sorted(os.listdir(box)) == ["Lossless.dll", "lsfg-vk.dll"], "lsfg-vk.dll recognised and kept beside the first file %s" % r)
    check(os.stat(os.path.join(box, "lsfg-vk.dll")).st_mode & 0o777 == 0o600, "second file stored privately")
    os.remove(stored)
    alone = state(con)
    check(alone["imported"] and alone["lsfg3"] and alone["lsfg4"] and alone["reason"] == "lossless.reason_none" and alone["files"] == [second]
          and (alone["size"], alone["version"], alone["sha256"]) == (second["size"], second["version"], second["sha256"]), "lsfg-vk.dll alone %s" % alone)
    refused(con, FGNG_GAME, "fgng-lsfg", "lossless", "lossless.reason_no_pack")
    for name, data, holds in (("LSFG 3.1 only", vk(VK3), (True, False)), ("LSFG 4 only", vk(VK4, named=None), (False, True)),
                              ("no named mipmaps shader", vk(named=None), (False, True)), ("a named entry that is no shader", vk(named=b"XXXX" + b"\0" * 60), (False, True)),
                              ("one LSFG 3.1 shader short", vk(VK[1:]), (False, True)), ("one LSFG 4 shader short", vk(VK[:-1]), (True, False))):
        code, r = put(con, data)
        check(code == 200 and (r["lsfg3"], r["lsfg4"]) == holds, "lsfg-vk.dll with %s %s" % (name, r))
    check(put(con, other)[0] == 200, "full file back")
    write(stored, other)
    check(state(con) == alone, "a file under the wrong name is not used")
    write(con.path("mnt", "usb0", "renamed.bin"), good)
    check(plain(c.post("/api/lossless/import", {"path": "/mnt/usb0/renamed.bin"})) == (200, want) and open(stored, "rb").read() == good, "recognised by content, not by name")

    data = pack()
    code, r = put(con, data)
    check(code == 200 and r == dict(want, console_ready=True, reason=""), "pack imported %s" % r)
    check(open(ngp, "rb").read() == data and os.stat(os.path.dirname(ngp)).st_mode & 0o777 == 0o777 and os.stat(ngp).st_mode & 0o777 == 0o644,
          "pack is where the game reads it")
    hidden(con)

    write(ngp, data[:-1])
    check(state(con)["reason"] == "lossless.reason_pack", "damaged pack noticed")
    refused(con, FGNG_GAME, "fgng-lsfg", "lossless", "lossless.reason_pack")
    write(ngp, data)

    j = con.begin(FGNG_GAME, "fgng-lsfg")
    check(j["state"] == "done" and Releases.fetched[-1] == "ps5-fg-ng-1.0.0-lsfg4.elf" and con.elf.received[-1] == FGNG_LSFG, "LSFG build downloaded and sent %s" % j)
    con.procs("ps5-fg-ng.elf")
    check(con.option(FGNG_GAME, "fgng-lsfg")["active"] and not con.option(FGNG_GAME)["active"], "the LSFG build is the one shown as loaded")
    refused(con, FGNG_GAME, "fgng", "conflict", "error.framegen_active")
    check(c.job("/api/framegen/stop", {"title": FGNG_GAME, "id": "fgng-lsfg"})["state"] == "done", "LSFG build stopped")
    write(ngp, data[:-1])
    j = c.job("/api/payloads/load", {"id": "fgng-lsfg", "force": True})
    check(j["state"] == "failed" and j["error"] == "lossless.reason_pack", "Load on the payload card is refused too %s" % j)
    write(ngp, data)

    write(os.path.join(box, ".ps5t-0011223344556677.tmp"), good)
    con.stop()
    con.start()
    check(sorted(os.listdir(box)) == ["Lossless.dll", "lsfg-vk.dll"], "leftover of a power cut removed at start")
    check(state(con)["console_ready"], "kept over a restart")
    check(c.req("DELETE", "/api/lossless", csrf=False)[0] == 403 and c.req("PUT", "/api/lossless", {}, csrf=False)[0] == 403
          and c.req("POST", "/api/lossless/import", {"path": "/mnt/usb0/Lossless.dll"}, csrf=False)[0] == 403, "csrf header required")
    write(con.path("data", "ps5-fg-ng", "settings.txt"), b"a=1")
    check(plain(c.req("DELETE", "/api/lossless")) == (200, none) and not os.path.exists(box) and not os.path.exists(ngp), "all files removed")
    check(os.path.exists(con.path("data", "ps5-fg-ng", "settings.txt")), "FGNG's own files stay")
    check(plain(c.req("DELETE", "/api/lossless")) == (200, none), "removing twice is fine")
    code, r = put(con, data)
    check(code == 200 and not r["imported"] and r["console_ready"], "a pack alone is enough %s" % r)
    c.req("DELETE", "/api/lossless")

    check(c.post("/api/auth/account", {"user": "max", "password": "hunter2hunter2"})[0] == 200 and c.post("/api/config", {"web_auth": True})[0] == 200, "login on")
    denied = (401, {"ok": False, "error": "error.login_required"})
    check(c.req("GET", "/api/lossless") == denied and put(con, b"MZ") == denied and c.req("DELETE", "/api/lossless") == denied
          and c.post("/api/lossless/import", {"path": "/mnt/usb0/Lossless.dll"}) == denied and not os.path.exists(box), "login required for every route")
    text = open(os.path.join(con.cfg, "ps5-tools.log"), errors="replace").read()
    check(digest not in text and "Lossless.dll" not in text and "lsfg-vk" not in text, "nothing about the file in the log")


def hidden(con):
    c = con.c
    os.makedirs(con.path("data", "out"), exist_ok=True)
    files = ["/data/ps5-tools/lossless/Lossless.dll", "/data/ps5-tools/lossless/lsfg-vk.dll", "/data/ps5-fg-ng/lsfg4.ngp"]
    for f in files + ["/user" + x for x in files] + ["/data/x/../ps5-tools/lossless/Lossless.dll", "/data/PS5-Tools/Lossless/Lossless.dll"]:
        for route in ("download", "read", "archive"):
            check(c.req("GET", "/api/fs/%s?path=%s" % (route, f))[0] == 400, "%s refuses %s" % (route, f))
    for f in files + ["/data/ps5-tools/lossless", "/data/ps5-tools", "/data/ps5-fg-ng"]:
        for route, body in (("copy", {"paths": [f], "to": "/data/out"}), ("move", {"paths": [f], "to": "/data/out"}),
                            ("compress", {"paths": [f], "to": "/data/out/a.zip", "format": "zip"})):
            check(c.post("/api/fs/" + route, body)[0] == 400, "%s refuses %s" % (route, f))
    names = [e["name"] for d in ("/data/ps5-tools", "/data/ps5-fg-ng") for e in c.get("/api/fs/list?path=" + d)["entries"]]
    check("lossless" not in names and "lsfg4.ngp" not in names, "not listed %s" % names)
    check(c.req("GET", "/api/fs/list?path=/data/ps5-tools/lossless")[0] == 400, "folder not opened")
    check(os.listdir(con.path("data", "out")) == [], "nothing copied out")


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-framegen-", dir=os.path.abspath("build"))
    gh = ThreadingHTTPServer(("127.0.0.1", 0), Releases)
    threading.Thread(target=gh.serve_forever, daemon=True).start()
    con = Console(binary, work, "http://127.0.0.1:%d" % gh.server_address[1])
    con.game(FGNG_GAME, "Grand Theft Auto VI", "01.002.001")
    con.game(OTHER_GAME, "Zeta Quest", "01.000.000")
    con.model("CFI-1216A")
    con.start()
    try:
        run(con)
        lossless(con)
    finally:
        con.stop()
        con.log.close()
    print("e2e framegen: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
