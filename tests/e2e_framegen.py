#!/usr/bin/env python3
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, elf_blob, free_port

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
        self.env = dict(os.environ, PS5T_ROOT=self.root, PS5T_GITHUB_API=github)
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

    def option(self, tid):
        g = self.c.get("/api/framegen?title=" + tid)["games"][0]
        check(g["title"] == tid and len(g["options"]) == 1, "one option for %s" % tid)
        o = g["options"][0]
        o["states"] = {x["check"]: x["state"] for x in o["checks"]}
        o["reasons"] = {x["check"]: x["reason"] for x in o["checks"]}
        return o

    def begin(self, tid, sid):
        return self.c.job("/api/framegen/start", {"title": tid, "id": sid})


def refused(con, tid, sid, what, reason):
    sent = len(con.elf.received)
    fetched = len(Releases.fetched)
    o = con.option(tid)
    check(not o["ready"] and o["states"][what] == "fail" and o["reasons"][what] == reason, "%s reported as %s %s" % (what, reason, o))
    check([x["check"] for x in o["checks"] if x["state"] == "fail"] == [what], "only %s fails %s" % (what, o))
    j = con.begin(tid, sid)
    check(j["state"] == "failed" and j["error"] == reason, "start refused with %s %s" % (reason, j))
    check(len(con.elf.received) == sent and len(Releases.fetched) == fetched, "nothing sent or downloaded when %s fails" % what)


def catalogue(con):
    src = {x["id"]: x for x in con.c.get("/api/payloads")["sources"]}
    for sid, repo in (("fgng", "Swordpdf/ps5-fgng"), ("pbz-fg", "newHeath/pbz-fg")):
        s = src[sid]
        check(s["type"] == "github" and s["repo"] == repo and s["role"] == "daemon" and s["procs"] == ["ps5-fg-ng.elf"], "catalogue entry %s" % s)
        check(not s["picked"] and not s["auto_update"] and not s["kernel"] and s["current"] is None and s["stoppable"],
              "%s is offered, not picked, not updated by itself" % sid)
    check(not any("lsfg" in json.dumps(x).lower() for x in src.values()), "the build that needs Lossless Scaling files is not offered")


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
    finally:
        con.stop()
        con.log.close()
    print("e2e framegen: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
