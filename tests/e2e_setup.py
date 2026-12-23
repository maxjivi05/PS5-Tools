#!/usr/bin/env python3
import hashlib
import http.client
import json
import os
import re
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import elf_blob, free_port, zip_bytes
from e2e_guard import Console, boot_items, read, write

PASS = 0
NEW_CONFIG = "[config]\nversion = 2\n\n[api]\nbind_address = 127.0.0.1\n"


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


class Repos(BaseHTTPRequestHandler):
    names = {"EchoStretch/kstuff-ng": "kstuff.elf", "EchoStretch/kstuff-lite": "kstuff.elf", "drakmor/ShadowMountPlus": "shadowmountplus.elf",
             "maxjivi05/kstuff-ng": "kstuff-14x.elf", "quer3q/kraken-mount": "kraken-mount.elf"}
    broken = set()
    asked = []
    zips = {}

    def log_message(self, *a):
        pass

    def reply(self, code, data, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        m = re.match(r"/repos/([\w-]+/[\w-]+)/releases", self.path)
        if m and m.group(1) in self.names:
            repo, data = m.group(1), elf_blob(m.group(1))
            Repos.asked.append(repo)
            if repo in Repos.zips:
                tag, zips = Repos.zips[repo]
                rel = {"tag_name": tag, "draft": False, "prerelease": True, "assets": [
                    {"name": "Release_%s_%d.zip" % (tag, i), "browser_download_url": "http://%s/zip/%s/%d" % (self.headers["Host"], repo, i),
                     "size": len(z), "digest": "sha256:" + hashlib.sha256(z).hexdigest()} for i, z in enumerate(zips)]}
                return self.reply(200, json.dumps([rel] if "?" in self.path else rel).encode(), "application/json")
            return self.reply(200, json.dumps({"tag_name": "v1", "draft": False, "assets": [
                {"name": "kstuff.elf", "browser_download_url": "http://%s/wrong" % self.headers["Host"], "size": 1}] * (repo == "maxjivi05/kstuff-ng") + [
                {"name": self.names[repo], "browser_download_url": "http://%s/dl/%s" % (self.headers["Host"], repo), "size": len(data),
                 "digest": "sha256:" + hashlib.sha256(data).hexdigest()}]}).encode(), "application/json")
        m = re.match(r"/zip/([\w-]+/[\w-]+)/(\d)$", self.path)
        if m:
            return self.reply(200, Repos.zips[m.group(1)][1][int(m.group(2))], "application/octet-stream")
        repo = self.path[4:]
        if self.path.startswith("/dl/") and repo in self.names and repo not in Repos.broken:
            return self.reply(200, elf_blob(repo), "application/octet-stream")
        return self.reply(500, b"broken", "text/plain")


class Mounter(BaseHTTPRequestHandler):
    seen = []

    def log_message(self, *a):
        pass

    def answer(self, body=b""):
        Mounter.seen.append((self.command, self.path, dict(self.headers), body))
        data = b"<html>mounts</html>" if self.path == "/" else b"x" * 200000 if self.path.startswith("/big") else b'{"ok":true}'
        self.send_response(404 if self.path == "/missing" else 200)
        self.send_header("Content-Type", "text/html" if self.path == "/" else "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Set-Cookie", "a=b")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.answer()

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("Content-Length") or 0)))


def serve(handler):
    s = ThreadingHTTPServer(("127.0.0.1", 0), handler)
    s.daemon_threads = True
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


API = serve(Repos)


def console(binary, fw):
    k = Console(binary, settle=2)
    k.env["PS5T_GITHUB_API"] = "http://127.0.0.1:%d" % API.server_address[1]
    k.env["PS5T_SMP_PROXY_PORT"] = str(free_port())
    if fw:
        write(k.path("firmware"), fw)
    k.lists("ps5-tools.elf\n", files={"ps5-tools.elf": elf_blob("self")})
    Repos.broken.clear()
    Repos.zips.clear()
    Repos.asked.clear()
    return k


def setup(k):
    return k.c.get("/api/setup")


def apply(k, goal, **kw):
    return k.c.job("/api/setup", dict({"goal": goal}, **kw))


def checks(k):
    return {x["what"]: x["state"] for x in setup(k)["checks"]}


def tree(k):
    out = {}
    for base in (k.path("data", "ps5_autoloader"), k.path("data", "shadowmount")):
        for d, _, names in os.walk(base):
            for n in names:
                p = os.path.join(d, n)
                out[p] = open(p, "rb").read()
    return out


def config_text(k):
    return read(k.path("data", "shadowmount", "config.ini"))


def firmware_bands(binary):
    for fw, want in (("4.03", ("kstuff", "trusted")), ("11.60", ("kstuff", "trusted")), ("12.00", ("kstuff-ng", "unproven")),
                     ("13.20", ("kstuff-ng", "unproven")), ("13.60", ("kstuff-ng", "unproven")), ("14.10", ("kstuff-ng-notf", "test")),
                     ("11.90", None), ("15.00", None), ("", None), ("junk", None)):
        k = console(binary, fw)
        k.start()
        s = setup(k)
        got = s["kstuff"] and (s["kstuff"]["id"], s["kstuff"]["trust"])
        check(got == want, "firmware %r picks %s, got %s" % (fw, want, got))
        check(s["goal"] == "" and s["checks"] == [] and s["chosen"] is False, "nothing is judged before a choice %s" % s)
        if want is None:
            j = apply(k, "apps", kstuff=True, boot_kstuff=True, confirm=True)
            check(j["state"] == "done" and k.list() == "ps5-tools.elf\n" and Repos.asked == [], "nothing installed without a recommendation %s" % j)
            check(checks(k) == {"kstuff": "unknown"}, "and that is what is shown %s" % checks(k))
        k.close()


def choices(binary):
    k = console(binary, "9.00")
    k.start()
    check(k.c.post("/api/setup", {"goal": "nope"})[0] == 400, "unknown choice refused")
    j = apply(k, "none", kstuff=True, smp=True, boot_kstuff=True, boot_smp=True, bind=True)
    s = setup(k)
    check(j["state"] == "done" and s["goal"] == "none" and s["chosen"] and s["checks"] == [], "just PS5-Tools installs nothing %s" % j)
    check(k.list() == "ps5-tools.elf\n" and Repos.asked == [] and not os.path.exists(k.path("data", "shadowmount")), "and touches nothing")

    j = apply(k, "apps", kstuff=True, smp=True, boot_kstuff=True)
    check(j["error"] == "error.kernel_unproven" and Repos.asked == [] and setup(k)["goal"] == "none", "an unproven kstuff on the list asks before anything happens %s" % j)
    j = apply(k, "apps", kstuff=True, smp=True, boot_kstuff=True, confirm=True)
    s = setup(k)
    check(j["state"] == "done" and k.list() == "kstuff.elf\n!3000\nps5-tools.elf\n", "kstuff goes first on the list %s %r" % (j, k.list()))
    check(not s["smp"]["installed"] and s["kstuff"]["installed"] and s["kstuff"]["listed"], "apps need no ShadowMountPlus %s" % s)
    check(checks(k) == {"kstuff": "not_loaded"}, "installed but not loaded")
    before = tree(k)
    j = apply(k, "apps", kstuff=True, boot_kstuff=True)
    check(j["state"] == "done" and tree(k) == before, "doing it again changes nothing %s" % j)
    k.load("kstuff")
    check(checks(k) == {"kstuff": "ok"}, "ready once loaded")
    k.settle()
    check(setup(k)["kstuff"]["proven"] is True, "and known to be good once it stayed up")

    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=True, boot_smp=True, bind=True)
    check(j["state"] == "done" and k.list() == "shadowmountplus.elf\n!3000\nkstuff.elf\n!3000\nps5-tools.elf\n", "ShadowMountPlus waits ahead of kstuff %s %r" % (j, k.list()))
    check(boot_items(k.c)[0] == ("shadowmountplus", 3000), "saved list in the same order %s" % boot_items(k.c))
    check(config_text(k) == NEW_CONFIG, "new install limited to this console")
    s = setup(k)
    check(s["smp"]["local"] and not s["smp"]["can_bind"] and s["smp"]["proxy"] == int(k.env["PS5T_SMP_PROXY_PORT"]), "page offered through PS5-Tools %s" % s["smp"])
    check(checks(k) == {"kstuff": "ok", "smp": "not_loaded", "smp_password": "warn"}, "what is missing is shown %s" % checks(k))
    write(k.path("proc.list"), "500 shadowmountplus.elf\n")
    check(checks(k) == {"kstuff": "ok", "smp": "ok", "smp_password": "warn"}, "ready, with a word about the missing password")
    before = tree(k)
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=True, boot_smp=True, bind=True)
    check(j["state"] == "done" and tree(k) == before, "the same choice again changes nothing %s" % j)
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=False, boot_smp=True)
    check(j["state"] == "done" and "kstuff" not in k.list() and "shadowmountplus.elf" in k.list(), "kstuff can leave the list %r" % k.list())
    k.close()


def not_proven(binary):
    k = console(binary, "13.20")
    k.start()
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=False, boot_smp=True, bind=True)
    s = setup(k)
    check(j["state"] == "done" and "shadowmountplus.elf" in k.list() and "kstuff" not in k.list(), "kstuff stays off the list %s %r" % (j, k.list()))
    check(s["kstuff"]["installed"] and not s["kstuff"]["listed"] and s["kstuff"]["trust"] == "unproven", "but is there to load by hand %s" % s["kstuff"])
    k.load("kstuff-ng")
    k.settle()
    check(setup(k)["kstuff"]["trust"] == "trusted", "a version that stayed up here is trusted here")
    k.close()

    k = console(binary, "13.20")
    k.start()
    j = apply(k, "games", kstuff=False, smp=False)
    check(j["state"] == "done" and Repos.asked == [] and k.list() == "ps5-tools.elf\n", "declined steps are skipped %s" % j)
    check(checks(k) == {"kstuff": "not_loaded" if setup(k)["kstuff"]["installed"] else "missing", "smp": "missing"}, "and shown as missing %s" % checks(k))
    j = apply(k, "games", kstuff=False, smp=True, boot_smp=False, bind=False)
    check(j["state"] == "done" and not os.path.exists(k.path("data", "shadowmount", "config.ini")) and k.list() == "ps5-tools.elf\n", "no autoload, no setting")
    check(checks(k)["smp_open"] == "warn", "the open page is shown as a risk")
    k.close()


def failures(binary):
    for repo in ("EchoStretch/kstuff-lite", "drakmor/ShadowMountPlus"):
        k = console(binary, "9.00")
        k.start()
        Repos.broken = {repo}
        before = tree(k)
        want = {"kstuff": True, "smp": True, "boot_kstuff": True, "boot_smp": True, "bind": True, "confirm": True}
        j = apply(k, "games", **want)
        check(j["state"] == "failed" and tree(k) == before and not setup(k)["chosen"], "a failed download of %s changes no list and no setting %s" % (repo, j))
        Repos.broken = set()
        j = apply(k, "games", **want)
        check(j["state"] == "done" and k.list().startswith("shadowmountplus.elf\n!3000\nkstuff.elf\n"), "trying again finishes it %s" % j)
        k.close()


def firmware_14(binary):
    k = console(binary, "14.10")
    k.start()
    s = setup(k)
    check(s["early"] is True and s["smp"]["id"] == "kraken-mount" and s["smp"]["label"] == "Kraken Mount", "Kraken Mount on 14.x %s" % s["smp"])
    check(s["smp"]["port"] == 8097 and s["smp"]["proxy"] == 0 and not s["smp"]["can_bind"] and not s["smp"]["new"], "its own page and no ShadowMountPlus settings %s" % s["smp"])
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=False, boot_smp=True, bind=True)
    check(j["state"] == "done" and k.list() == "ps5-tools.elf\n!30000\nkraken-mount.elf\n" and Repos.asked == ["quer3q/kraken-mount", "maxjivi05/kstuff-ng"], "both installed, kstuff loaded by hand %s %r %s" % (j, k.list(), Repos.asked))
    check(not os.path.exists(k.path("data", "shadowmount")), "ShadowMountPlus settings not created")
    check(checks(k) == {"kstuff": "not_loaded", "smp": "not_loaded", "smp_open": "warn"}, "what is missing is shown %s" % checks(k))
    write(k.path("data", "krakenmount", "config.toml"), 'web_ui = "loopback"\n')
    write(k.path("proc.list"), "500 kraken-mount.elf\n")
    check(checks(k) == {"kstuff": "not_loaded", "smp": "ok"} and setup(k)["smp"]["local"], "running and closed to the network %s" % checks(k))
    k.close()

    k = console(binary, "14.00")
    k.lists("shadowmountplus.elf\n!3000\nps5-tools.elf\n", files={"shadowmountplus.elf": elf_blob("smp")})
    write(k.path("proc.list"), "600 shadowmountplus.elf\n")
    k.start()
    check(setup(k)["mounter"] == "ShadowMountPlus", "the one that doesn't work here is found")
    j = apply(k, "games", kstuff=False, smp=True, boot_smp=True)
    check(j["state"] == "done" and checks(k)["mounter"] == "conflict" and "shadowmountplus.elf" in k.list(), "declining keeps it and shows it %s" % checks(k))
    j = apply(k, "games", kstuff=False, smp=True, boot_smp=True, fix_mounter=True)
    check(j["state"] == "done" and "shadowmountplus.elf" not in k.list() and "kraken-mount.elf" in k.list(), "replaced on the list %s %r" % (j, k.list()))
    check(read(k.path("proc.signals")) == "600 15\n" and os.path.isfile(k.path("data", "ps5_autoloader", "shadowmountplus.elf")), "stopped, file kept")
    write(k.path("proc.list"), "")
    check(setup(k)["mounter"] == "" and "mounter" not in checks(k), "nothing left to fix")
    k.close()

    k = console(binary, "13.60")
    k.start()
    s = setup(k)
    check(s["early"] is False and s["smp"]["id"] == "shadowmountplus" and s["mounter"] == "", "13.60 keeps ShadowMountPlus %s" % s)
    k.close()

    k = console(binary, "14.22")
    k.start()
    s = setup(k)
    check(s["early"] is True and s["kstuff"] is None and s["smp"]["id"] == "kraken-mount", "later firmware is warned about too %s" % s)
    k.close()


def smp_zip(tag, *names):
    return zip_bytes([("LICENSE", b"text"), ("tools/other.elf", elf_blob("other"))] + [(n, elf_blob(tag)) for n in names] + [("web/index.html", b"<html>")])


def smp_14(binary):
    smp, repo = "shadowmountplus", "drakmor/ShadowMountPlus"
    k = console(binary, "14.10")
    k.start()
    Repos.zips[repo] = ("1.7beta13", [smp_zip("beta13", "shadowmountplus.elf")] * 2)
    j = k.c.job("/api/payloads/update", {"id": smp, "version": "1.7beta13"})
    check(j["state"] == "failed" and j["error"] == "error.asset_not_found", "two zips are ambiguous %s" % j)
    Repos.zips[repo] = ("1.7beta13", [smp_zip("beta13")])
    j = k.c.job("/api/payloads/update", {"id": smp, "version": "1.7beta13"})
    check(j["state"] == "failed" and j["error"] == "error.member_not_found", "another program in the zip is not taken %s" % j)
    Repos.zips[repo] = ("1.7beta12", [smp_zip("beta12", "shadowmountplus.elf")])
    j = k.c.job("/api/payloads/update", {"id": smp, "version": "1.7beta12"})
    check(j["state"] == "done" and setup(k)["smp"]["id"] == "kraken-mount", "beta 12 doesn't know 14.x %s" % j)
    Repos.zips[repo] = ("1.7beta13", [smp_zip("beta13", "shadowmountplus.elf")])
    j = k.c.job("/api/payloads/versions", {"id": smp})
    check([v["version"] for v in j["result"]["versions"]] == ["1.7beta13"], "a release with only a zip is offered %s" % j)
    j = k.c.job("/api/payloads/update", {"id": smp, "version": "1.7beta13"})
    check(j["state"] == "done", "installed from the zip %s" % j)
    s = setup(k)
    check(s["early"] is True and s["smp"]["id"] == smp and s["smp"]["version"] == "1.7beta13" and s["smp"]["can_bind"] and s["mounter"] == "", "beta 13 is used on 14.x %s" % s)
    j = apply(k, "games", kstuff=False, smp=True, boot_smp=True, bind=True)
    check(j["state"] == "done" and smp in k.list() and "kraken" not in k.list() and config_text(k) == NEW_CONFIG, "set up like on older firmware %s %r" % (j, k.list()))
    check(open(k.path("data", "ps5_autoloader", "shadowmountplus.elf"), "rb").read() == elf_blob("beta13"), "the program from the zip is on the list")
    check(setup(k)["smp"]["version"] == "1.7beta13" and setup(k)["smp"]["listed"], "not moved back to the stable release %s" % setup(k)["smp"])
    write(k.path("data", "ps5_autoloader", "shadowmountplus.elf"), elf_blob("old").decode("latin-1"))
    s = setup(k)
    check(s["smp"]["id"] == "kraken-mount" and s["mounter"] == "ShadowMountPlus", "an unknown file on the list is not trusted %s" % s)
    write(k.path("data", "ps5_autoloader", "shadowmountplus.elf"), elf_blob("beta13").decode("latin-1"))
    k.c.job("/api/payloads/update", {"id": "kraken-mount"})
    check(setup(k)["smp"]["id"] == smp, "a downloaded Kraken Mount changes nothing")
    write(k.path("proc.list"), "700 kraken-mount.elf\n")
    s = setup(k)
    check(s["smp"]["id"] == "kraken-mount" and s["mounter"] == "ShadowMountPlus", "both in use is still a conflict %s" % s)
    k.close()


class Kraken(BaseHTTPRequestHandler):
    status, seen, on_quit = 200, [], None

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        Kraken.seen.append((self.path, body))
        if Kraken.status == 200:
            Kraken.on_quit()
        self.send_response(Kraken.status)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


def kraken_quits(binary):
    k = console(binary, "13.60")
    k.lists("kraken-mount.elf\nps5-tools.elf\n", files={"kraken-mount.elf": elf_blob("kraken")})
    write(k.path("proc.list"), "700 kraken-mount.elf\n")
    k.start()
    want = dict(kstuff=False, smp=True, boot_smp=True, fix_mounter=True)
    j = apply(k, "games", **want)
    check(j["state"] == "failed" and j["error"] == "error.stop_failed" and "kraken-mount.elf" in k.list(), "no answer: left alone %s" % j)
    srv = ThreadingHTTPServer(("127.0.0.1", 8097), Kraken)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    Kraken.on_quit = lambda: write(k.path("proc.list"), "")
    Kraken.status = 409
    j = apply(k, "games", **want)
    check(j["state"] == "failed" and j["error"] == "error.mounter_busy" and "kraken-mount.elf" in k.list(), "a game is running: left alone %s" % j)
    Kraken.status = 200
    j = apply(k, "games", **want)
    check(j["state"] == "done" and "kraken-mount.elf" not in k.list() and "shadowmountplus.elf" in k.list(), "replaced after it quit %s %r" % (j, k.list()))
    check(Kraken.seen == [("/api/quit", "shutdown")] * 2 and not os.path.exists(k.path("proc.signals")), "asked, never signalled %s" % Kraken.seen)
    srv.shutdown()
    srv.server_close()
    k.close()


def moved_source(binary):
    old = "https://raw.githubusercontent.com/MotoSquid/PS5-Kraken-Jailbreak/112ec2ac54fcb3d123e4af055d00063022d996e4/artifacts/kstuff/kstuff-ng-14.10-notf-fpkgp2.elf"
    for url, moved in ((old, True), ("https://example.org/mine.elf", False)):
        k = console(binary, "14.00")
        write(k.path("data", "ps5-tools", "payloads.json"), json.dumps([{"id": "kstuff-ng-notf", "name": "x", "type": "url", "url": url, "kernel": True, "group": "kstuff", "role": "kernel"}]))
        k.start()
        s = [x for x in k.c.get("/api/payloads")["sources"] if x["id"] == "kstuff-ng-notf"][0]
        check((s["type"] == "github" and s["repo"] == "maxjivi05/kstuff-ng") is moved and (s["url"] == url) is not moved, "old 14.x download address %s" % s)
        k.close()

    for sha, updated in (("08a2591cfd2608186508646c9c4d0b3a38d36d8554cb71a3e0887d2cced42e04", True), ("11" * 32, False)):
        k = console(binary, "14.00")
        home = k.path("data", "ps5-tools", "payloads", "kstuff-ng-notf")
        write(os.path.join(home, "v-old.elf"), elf_blob("old"))
        write(os.path.join(home, "meta.json"), json.dumps({"current": {"version": "old", "sha256": sha, "file": "v-old.elf", "name": "old.elf", "size": 1, "installed": 1}, "previous": None, "pinned": False}))
        k.start()
        j = apply(k, "apps", kstuff=True)
        check(j["state"] == "done" and (Repos.asked == ["maxjivi05/kstuff-ng"]) is updated, "the replaced 14.x build is updated, others are kept %s %s" % (j, Repos.asked))
        k.close()


def copy_offer(binary):
    for fw, offered in (("13.20", ""), ("14.00", "/data/OnionHEN/kstuff.elf")):
        k = console(binary, fw)
        write(k.path("data", "OnionHEN", "kstuff.elf"), elf_blob("own"))
        k.start()
        j = k.c.job("/api/payloads/update", {"id": "kstuff-ng-notf"})
        check(j["state"] == "done" and j["result"]["console_pending"] == offered, "a kstuff for other firmware never replaces the console's own on %s %s" % (fw, j))
        k.close()


def conflicts(binary):
    k = console(binary, "13.20")
    lite, ng, port = elf_blob("lite"), k.payload("kstuff-ng", "ng1"), elf_blob("bp")
    k.lists("kstuff.elf\n!1000\nbackpork.elf\nkstuff-ng.elf\nps5-tools.elf\n", files={"kstuff.elf": lite, "kstuff-ng.elf": ng, "backpork.elf": port})
    write(k.path("proc.list"), "600 backpork.elf\n")
    k.start()
    s = setup(k)
    check(s["goal"] == "apps" and not s["chosen"], "an existing console is judged by what it has %s" % s["goal"])
    check(s["kstuff"]["id"] == "kstuff-ng" and s["kstuff"]["listed"], "the fitting one is kept %s" % s)
    check(len(s["others"]) == 1 and s["backpork"] is True, "conflicts found %s %s" % (s["others"], s["backpork"]))
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=True, boot_smp=True)
    check(j["state"] == "done", "declining the fixes still works %s" % j)
    st = checks(k)
    check(st["kstuff_other"] == "conflict" and st["backpork"] == "conflict" and "backpork.elf" in k.list(), "conflicts stay visible %s" % st)
    j = apply(k, "games", kstuff=True, smp=True, boot_kstuff=True, boot_smp=True, fix_kstuff=True, fix_backpork=True)
    names = [x for x in k.list().split("\n") if x and x[0] != "!"]
    check(j["state"] == "done" and sum(x.startswith("kstuff") for x in names) == 1 and "backpork.elf" not in names and "ps5-tools.elf" in names, "conflicts fixed %s %r" % (j, k.list()))
    check(names.index("shadowmountplus.elf") < [x.startswith("kstuff") for x in names].index(True), "order kept %s" % names)
    check(read(k.path("proc.signals")) == "600 15\n", "running BackPork stopped")
    check(os.path.isfile(k.path("data", "ps5_autoloader", "backpork.elf")), "files are kept")
    st = checks(k)
    check("kstuff_other" not in st and "backpork" not in st, "nothing left to fix %s" % st)
    k.close()

    k = console(binary, "9.00")
    k.lists("shadowmountplus.elf\nbackpork.elf\n", files={"backpork.elf": elf_blob("bp")})
    write(k.path("data", "shadowmount", "config.ini"), "[config]\nversion = 2\n[fakelib]\nenabled = off\n")
    k.start()
    check(setup(k)["backpork"] is False, "BackPork is fine while ShadowMountPlus leaves backports alone")
    k.close()


def other_variant(binary):
    k = console(binary, "13.20")
    p2k = k.payload("kstuff-ng-p2k", "p2k1")
    k.lists("kstuff-ng-p2k.elf\nps5-tools.elf\n", files={"kstuff-ng-p2k.elf": p2k})
    k.start()
    s = setup(k)
    check(s["kstuff"]["id"] == "kstuff-ng-p2k" and s["kstuff"]["trust"] == "unproven" and s["others"] == [], "kstuff-ng-p2k is kept and marked as not proven %s" % s["kstuff"])
    j = apply(k, "apps", kstuff=True, boot_kstuff=True)
    check(j["state"] == "done" and Repos.asked == [] and k.list() == "kstuff-ng-p2k.elf\nps5-tools.elf\n", "no second kstuff is brought in %s" % j)
    k.die()
    ng = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng-p2k.elf\nkstuff-ng.elf\nps5-tools.elf\n", files={"kstuff-ng.elf": ng})
    k.start()
    check(len(setup(k)["others"]) == 1, "next to kstuff-ng it is a conflict")
    j = apply(k, "apps", kstuff=True, boot_kstuff=True, fix_kstuff=True)
    check(j["state"] == "done" and k.list().count("kstuff") == 1, "one of them is left %s %r" % (j, k.list()))
    k.close()


def settings_file(binary):
    mine = "; notes\r\n[config]\r\nversion = 2\r\n[scan]\r\npath = /mnt/usb0/games\r\n[api]\r\nport = 9191\r\n"
    k = console(binary, "9.00")
    ini = k.path("data", "shadowmount", "config.ini")
    write(ini, mine)
    k.start()
    s = setup(k)["smp"]
    check(s["can_bind"] and not s["new"] and s["port"] == 9191 and s["proxy"] == 0, "an existing file is an offer, not a default %s" % s)
    j = apply(k, "games", smp=True)
    check(j["state"] == "done" and read(ini) == mine, "never changed silently")
    j = apply(k, "games", smp=True, bind=True)
    check(j["state"] == "done" and read(ini) == mine.replace("[api]\r\n", "[api]\r\nbind_address = 127.0.0.1\r\n"), "only one line added %r" % read(ini))
    baks = [x for x in os.listdir(os.path.dirname(ini)) if ".bak-" in x]
    check(len(baks) == 1 and read(os.path.join(os.path.dirname(ini), baks[0])) == mine, "with a backup")
    k.close()
    for text, state in (("port = 1\n", "old"), ("[config]\nversion = 2\n[api]\nbind_address = nope\n", "broken")):
        k = console(binary, "9.00")
        ini = k.path("data", "shadowmount", "config.ini")
        write(ini, text)
        k.start()
        s = setup(k)["smp"]
        j = apply(k, "games", smp=True, boot_smp=True, bind=True)
        check(not s["can_bind"] and j["error"] == "error.smp_config" and read(ini) == text and k.list() == "ps5-tools.elf\n", "%s file refused and kept %s" % (state, j))
        check((checks(k).get("smp_config") == "broken") == (state == "broken"), "%s file shown" % state)
        k.close()


def raw(port, method, path, body=None, headers=None):
    h = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
    h.request(method, path, body=body, headers=headers or {})
    r = h.getresponse()
    data = r.read()
    h.close()
    return r.status, data, {k.lower(): v for k, v in r.getheaders()}


def page(binary):
    up = serve(Mounter)
    k = console(binary, "9.00")
    port = int(k.env["PS5T_SMP_PROXY_PORT"])
    write(k.path("data", "shadowmount", "config.ini"), "[config]\nversion = 2\n[api]\nbind_address = 127.0.0.1\nport = %d\n" % up.server_address[1])
    k.start()
    host = "127.0.0.1:%d" % port
    code, data, hdr = raw(port, "GET", "/")
    check(code == 200 and data == b"<html>mounts</html>", "page served %s" % code)
    check("access-control-allow-origin" not in hdr and "set-cookie" not in hdr and hdr["x-frame-options"] == "DENY", "headers cleaned %s" % hdr)
    code, data, _ = raw(port, "GET", "/api/v1/x%20y?a=1&b=%2F")
    check(code == 200 and Mounter.seen[-1][1] == "/api/v1/x%20y?a=1&b=%2F", "path and query kept %s" % Mounter.seen[-1][1])
    check(len(raw(port, "GET", "/big")[1]) == 200000 and raw(port, "GET", "/missing")[0] == 404, "long answers and errors passed on")
    n = len(Mounter.seen)
    for hdrs in ({}, {"Origin": "http://evil.example"}, {"Origin": "http://127.0.0.1:%d" % k.port}):
        check(raw(port, "POST", "/api/v1/delete", b"{}", hdrs)[0] == 403, "foreign write refused %s" % hdrs)
    for method in ("OPTIONS", "DELETE", "PUT"):
        code, _, hdr = raw(port, method, "/x", b"", {"Origin": "http://evil.example", "Content-Length": "0"})
        check(code >= 400 and "access-control-allow-origin" not in hdr, "%s refused with %d" % (method, code))
    check(raw(port, "GET", "/", headers={"Host": "evil.example"})[0] in (400, 403) and len(Mounter.seen) == n, "foreign host refused and nothing forwarded")
    body = b"z" * 100000
    code, _, _ = raw(port, "POST", "/api/v1/save", body, {"Origin": "http://" + host, "Content-Type": "application/json"})
    check(code == 200 and Mounter.seen[-1][3] == body and Mounter.seen[-1][2]["Content-Type"] == "application/json", "own write passed on")

    write(k.path("proc.list"), "500 shadowmountplus.elf\n")
    check(checks(k)["smp_password"] == "warn", "the missing password is pointed out")
    check(k.c.post("/api/auth/account", {"user": "max", "password": "hunter2hunter2"})[0] == 200, "password set")
    check(k.c.post("/api/config", {"web_auth": True})[0] == 200, "login required")
    n = len(Mounter.seen)
    code, _, hdr = raw(port, "GET", "/")
    check(code == 302 and hdr["location"] == "http://127.0.0.1:%d/" % k.port, "page asks to sign in %s" % hdr)
    check(raw(port, "GET", "/api/v1/x")[0] == 401 and raw(port, "POST", "/api/v1/x", b"{}", {"Origin": "http://" + host})[0] == 401 and len(Mounter.seen) == n, "nothing forwarded without a login")
    code, _, hdr = raw(k.port, "POST", "/api/auth/login", json.dumps({"user": "max", "password": "hunter2hunter2"}).encode(), {"X-PS5T": "1", "Content-Type": "application/json"})
    cookie = hdr["set-cookie"].split(";")[0]
    check(raw(port, "GET", "/", headers={"Cookie": cookie})[0] == 200 and "Cookie" not in Mounter.seen[-1][2], "the PS5-Tools login opens it and is not passed on")
    code, data, _ = raw(k.port, "GET", "/api/setup", headers={"Cookie": cookie})
    check(code == 200 and "smp_password" not in [x["what"] for x in json.loads(data)["checks"]], "and no longer once there is one")
    up.shutdown()
    up.server_close()
    check(raw(port, "GET", "/", headers={"Cookie": cookie})[0] == 502, "a stopped ShadowMountPlus gives an error")
    k.close()

    k = console(binary, "9.00")
    k.start()
    try:
        raw(int(k.env["PS5T_SMP_PROXY_PORT"]), "GET", "/")
        opened = True
    except OSError:
        opened = False
    check(not opened, "no page while ShadowMountPlus is open to the network anyway")
    k.close()


def main():
    binary = os.path.abspath(sys.argv[1])
    for part in (firmware_bands, choices, not_proven, failures, firmware_14, smp_14, kraken_quits, moved_source, copy_offer, conflicts, other_variant, settings_file, page):
        part(binary)
    print("setup tests: %d passed" % PASS)


if __name__ == "__main__":
    main()
