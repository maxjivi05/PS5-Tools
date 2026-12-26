#!/usr/bin/env python3
import json
import os
import re
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port

PASS = 0
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION = open(os.path.join(ROOT, "VERSION")).read().strip()


def check(cond, msg):
    global PASS
    if not cond:
        print("FAIL: " + msg)
        sys.exit(1)
    PASS += 1


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


class Loader(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, http):
        self.http = http
        self.gets = []
        self.raw = []
        super().__init__(("127.0.0.1", 0), LoaderHandler)


class LoaderHandler(socketserver.BaseRequestHandler):
    def handle(self):
        first = self.request.recv(65536)
        if first.startswith(b"GET "):
            path = first.split(b" ", 2)[1].decode()
            if self.server.http:
                self.server.gets.append(path)
                self.request.sendall(b"HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n")
                return
        chunks = [first]
        while True:
            b = self.request.recv(65536)
            if not b:
                break
            chunks.append(b)
        data = b"".join(chunks)
        if data and not data.startswith(b"GET "):
            self.server.raw.append(data)


def run(binary, root, loader, args):
    port, lport = free_port(), free_port()
    cfgdir = os.path.join(root, "data", "ps5-tools")
    os.makedirs(cfgdir, exist_ok=True)
    with open(os.path.join(cfgdir, "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "elfldr_port": loader.server_address[1]}, f)
    env = dict(os.environ, PS5T_ROOT=root, PS5T_LAUNCHER_PORT=str(lport))
    log = open(os.path.join(root, "server.log"), "w")
    proc = subprocess.Popen([binary] + args, env=env, stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    for _ in range(100):
        try:
            c.get("/api/status")
            break
        except Exception:
            time.sleep(0.1)
    return proc, c, lport


def finished(c, timeout=20):
    end = time.time() + timeout
    while time.time() < end:
        jobs = [j for j in c.get("/api/jobs") if j["type"] == "payloads.boot_autoload"]
        if jobs and jobs[0]["state"] in ("done", "failed"):
            return c.get("/api/jobs?id=%d" % jobs[0]["id"])
        time.sleep(0.2)
    return None


def make_root(base):
    root = os.path.join(base, "root")
    self_elf = b"\x7fELF ps5-tools self"
    write(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), self_elf)
    al = os.path.join(root, "data", "ps5_autoloader")
    write(os.path.join(al, "onionhen.elf"), b"\x7fELF onion")
    write(os.path.join(al, "ps5-tools.elf"), b"\x7fELF named self")
    write(os.path.join(al, "copy of self.elf"), self_elf)
    write(os.path.join(al, "kstuff.elf"), b"\x7fELF kstuff")
    write(os.path.join(root, "data", "extra", "abs.elf"), b"\x7fELF abs")
    write(os.path.join(al, "autoload.txt"), (
        "# my list\n"
        "\n"
        "onionhen.elf   # HEN first\r\n"
        "!50\n"
        "missing.elf\n"
        "ps5-tools.elf\n"
        "copy of self.elf\n"
        "@sync\n"
        "kstuff.elf\n"
        "/data/extra/abs.elf\n").encode())
    return root, al


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-launcher-", dir=os.path.abspath("build"))

    root, al = make_root(os.path.join(work, "a"))
    loader = Loader(True)
    threading.Thread(target=loader.serve_forever, daemon=True).start()
    proc, c, lport = run(binary, root, loader, ["--autoload"])
    try:
        j = finished(c)
        check(j and j["state"] == "done", "boot autoload job finished %s" % j)
        r = j["result"]
        check(r["launched"] == 3 and r["skipped"] == 2 and r["missing"] == 1, "boot autoload counts %s" % r)
        check(r["list"] == "/data/ps5_autoloader/autoload.txt", "boot autoload list path %s" % r)
        want = [os.path.join(al, "onionhen.elf"), os.path.join(al, "kstuff.elf"), os.path.join(root, "data", "extra", "abs.elf")]
        got = [urllib.request.unquote(g.split("?", 1)[0]) for g in loader.gets]
        check(got == want, "loader started files by path in list order %s" % got)
        check(all(g.endswith("?pipe=0") for g in loader.gets), "loader output not piped %s" % loader.gets)
        check(loader.raw == [], "no raw sends when the loader speaks HTTP")
        reopen = os.path.join(root, "browser.reopen")
        for _ in range(50):
            if os.path.isfile(reopen):
                break
            time.sleep(0.1)
        check(os.path.isfile(reopen) and open(reopen).read() == c.base + "/",
              "a start after a jailbreak reopens the browser on PS5-Tools")
        rec = json.load(open(os.path.join(root, "data", "ps5-tools", "kernel-loads.json")))
        check(rec["sent"] == ["kstuff"], "kernel load recorded %s" % rec)

        lurl = "http://127.0.0.1:%d" % lport
        index = urllib.request.urlopen(lurl + "/").read().decode()
        check('manifest="/cache.appcache"' in index, "launcher page carries the manifest")
        man = urllib.request.urlopen(lurl + "/cache.appcache")
        check(man.headers["Content-Type"].startswith("text/cache-manifest"), "manifest mime %s" % man.headers["Content-Type"])
        lines = man.read().decode().splitlines()
        cache = lines[lines.index("CACHE:") + 1:lines.index("NETWORK:")]
        check(lines[0] == "CACHE MANIFEST" and lines[-1] == "*", "manifest header and open network %s" % lines[:2])
        check(cache[-1] == "/app/%s/__complete__" % VERSION, "completion marker cached last")
        for need in ("/app/index.html", "/app/menu.js", "/app/net.js", "/app/i18n.js", "/app/icon.svg",
                     "/app/%s/jailbreak.html" % VERSION, "/app/%s/payloads/launch.js" % VERSION,
                     "/app/%s/payloads/relapse.js" % VERSION, "/app/%s/vendor/wobkot/src/userland.js" % VERSION):
            check(need in cache, "manifest lists %s" % need)
        for path in cache:
            with urllib.request.urlopen(lurl + urllib.request.quote(path)) as r:
                check(r.status == 200 and len(r.read()) == int(r.headers["Content-Length"]), "cached file served %s" % path)
        for page in ("/app/menu.js", "/app/save.js"):
            src = urllib.request.urlopen(lurl + page).read().decode()
            for target in re.findall(r'L\.base \+ "([^"]*)"', src):
                check("?" not in target, "%s navigates offline without a query string %s" % (page, target))
                check("/app/%s/%s" % (VERSION, target.split("#")[0]) in cache, "%s target is cached %s" % (page, target))
        def manifest_for(ua):
            req = urllib.request.Request(lurl + "/cache.appcache", headers={"User-Agent": ua})
            got = urllib.request.urlopen(req).read().decode().splitlines()
            return got, [x for x in got if "/offsets/" in x]
        offs = [x for x in cache if "/offsets/" in x]
        check(len(offs) > 10, "plain manifest keeps every firmware %d" % len(offs))
        for ua, fw in (("Mozilla/5.0 (PlayStation; PlayStation 5/13.00) AppleWebKit/605.1.15", "13.00"),
                       ("Mozilla/5.0 (PlayStation; PlayStation 5/9.05) AppleWebKit/605.1.15", "9.05")):
            got, o = manifest_for(ua)
            check(o == ["/app/%s/offsets/%s.js" % (VERSION, fw)], "firmware %s caches only its offsets %s" % (fw, o))
            check(got[1].endswith(" fw " + fw) and got[1].startswith(lines[1]), "firmware %s gets its own manifest version" % fw)
            check([x for x in got if "/offsets/" not in x and not x.startswith("#")] == [x for x in lines if "/offsets/" not in x and "/m14/" not in x and "/tlg/" not in x and "/elnino/" not in x and not x.startswith("#")],
                  "firmware %s keeps every other entry" % fw)
        got, o = manifest_for("Mozilla/5.0 (PlayStation; PlayStation 5/5.50)")
        check(got == lines, "firmware without offsets gets the full manifest")
        check(all("?" not in x for x in cache), "no cached entry has a query string")
        conf = json.loads(re.search(r"var C = (\{.*?\});\n", urllib.request.urlopen(lurl + "/app/i18n.js").read().decode()).group(1))
        meth = {m["id"]: m for m in conf["methods"]}
        check(meth["relapse"]["max"] == 13.60 and not meth["relapse"].get("experimental"), "Relapse stays the jailbreak up to 13.60 %s" % meth["relapse"])
        g = meth["galberik"]
        check(g["min"] == 14.00 and g["max"] == 14.10 and g["experimental"] is True, "14.x method is experimental and 14.00-14.10 only %s" % g)
        for fw in (3.00, 9.05, 13.00, 13.60, 14.00, 14.10, 14.20, 14.22, 14.23, 14.40, 14.42):
            fits = sorted(m["id"] for m in conf["methods"] if m["min"] <= fw <= m["max"])
            want = ["relapse"] if fw <= 13.60 else (["galberik"] if fw < 14.10 else (["galberik", "tlg"] if fw == 14.10 else (["elnino"] if fw <= 14.42 else [])))
            check(fits == want, "firmware %.2f is offered %s" % (fw, fits))
        m14 = "/app/%s/m14/" % VERSION
        t = meth["tlg"]
        check(t["min"] == 14.10 and t["max"] == 14.10 and t["experimental"] is True, "TLG method is experimental and 14.10 only %s" % t)
        tlg = "/app/%s/tlg/" % VERSION
        for rel in ("index.html", "chain.js", "LICENSE", "src/main.js", "src/poc/offline.js", "src/poc/payload.js", "src/poc/probe757_payload.elf",
                    "src/firmware/offsets/14.10.js", "src/firmware/calibration/14.10.js"):
            check(tlg + rel in cache, "manifest lists %s" % (tlg + rel))
        offline = urllib.request.urlopen(lurl + tlg + "src/poc/offline.js").read().decode()
        check("[OK] ELF loader is up" in offline and "bootstrapper.elf?pipe=0" not in offline.split("async function launchHen")[1].split("\n}\n")[0],
              "TLG chain stops at the ELF loader instead of starting its own HEN")
        elnino = "/app/%s/elnino/" % VERSION
        for rel in (m14 + "index.html", tlg + "index.html", elnino + "index.html"):
            body = urllib.request.urlopen(lurl + rel).read().decode()
            check("window.PS5T_CHAIN = function ()" in body and body.count('<script src="./chain.js"></script>') == 1,
                  "%s waits for PS5-Tools to start its chain" % rel)
        kraken = urllib.request.urlopen(lurl + m14 + "index.html").read().decode()
        check("window.AUTO_JAILBREAK = true;" in kraken and "window.HEN_AUTO_LOAD = false;" in kraken, "Kraken page runs on its own and never loads its HEN")
        got1410, _ = manifest_for("Mozilla/5.0 (PlayStation; PlayStation 5/14.10) AppleWebKit/605.1.15")
        check(tlg + "src/poc/offline.js" in got1410 and m14 + "index.html" in got1410, "14.10 consoles cache both 14.x chains")
        for rel in ("index.html", "chain.js", "LICENSE", "src/main.js", "src/core.js", "src/webkit/arw.js", "src/native/boot.js",
                    "src/poc/payload.probe757.js", "src/poc/payload.probe1410.js", "src/poc/probe757_payload.elf",
                    "src/firmware/offsets/14.00.js", "src/firmware/calibration/14.10.js"):
            check(m14 + rel in cache, "manifest lists %s" % (m14 + rel))
        check(("/app/%s/%s" % (VERSION, g["page"])) in cache, "14.x page is cached")
        for rel in ("src/main.js", "src/native/boot.js", "src/poc/payload.probe757.js", "src/poc/payload.probe1410.js"):
            body = urllib.request.urlopen(lurl + m14 + rel).read().decode()
            check(not re.search(r"\?[vt]=['$`]", body), "%s loads files without cache-busting" % rel)
        arw = urllib.request.urlopen(lurl + m14 + "src/webkit/arw.js").read().decode()
        limits = re.findall(r"(?:>|x <) (0x100[1-9a-f][0-9a-f]{6})\b", arw)
        check(limits == ["0x1008000000"] * 8, "Kraken accepts heap addresses up to 128 MiB in every check %s" % limits)
        got13, _ = manifest_for("Mozilla/5.0 (PlayStation; PlayStation 5/13.00) AppleWebKit/605.1.15")
        check(not [x for x in got13 if "/m14/" in x], "13.x consoles do not cache the 14.x files")
        check("/app/%s/payloads/relapse.js" % VERSION in got13, "13.x consoles keep Relapse")
        got14, o14 = manifest_for("Mozilla/5.0 (PlayStation; PlayStation 5/14.00) AppleWebKit/605.1.15")
        check(m14 + "src/poc/payload.probe757.js" in got14 and m14 + "index.html" in got14, "14.00 consoles cache the 14.x files")
        check(not [x for x in got14 if "/tlg/" in x] and not [x for x in got13 if "/tlg/" in x], "only 14.10 consoles cache the TLG chain")
        check(o14 == [m14 + "src/firmware/offsets/14.00.js"], "14.00 caches only its offsets %s" % o14)
        check(meth["elnino"]["experimental"] is True, "ElNino is marked experimental")
        for fw in ("14.20", "14.22", "14.23", "14.40", "14.42"):
            got, o = manifest_for("Mozilla/5.0 (PlayStation; PlayStation 5/%s) AppleWebKit/605.1.15" % fw)
            check(o == [elnino + "src/firmware/offsets/%s.js" % fw], "%s caches only its offsets %s" % (fw, o))
            check(not [x for x in got if "/m14/" in x or "/tlg/" in x], "%s does not cache the older 14.x chains" % fw)
            for rel in ("index.html", "chain.js", "LICENSE", "styles.css", "elfldr.elf", "src/main.js", "src/native/boot.fast.js",
                        "src/webkit/fontranges-entry.js", "src/firmware/calibration/%s.js" % fw):
                check(elnino + rel in got, "%s caches %s" % (fw, rel))
        check(not [x for x in got13 + got14 + got1410 if "/elnino/" in x], "firmware below 14.20 does not cache ElNino")
        page = urllib.request.urlopen(lurl + elnino + "index.html").read().decode()
        script = urllib.request.urlopen(lurl + elnino + "src/main.js").read().decode()
        check("://" not in page and "http" not in script, "ElNino loads nothing from the internet")
        check("?v=" not in page + script, "ElNino loads files without cache-busting")
        check("9021" not in script and "pldmgr" not in script and "location" not in script, "ElNino leaves starting PS5-Tools to PS5-Tools")
        loads = re.findall(r"load_script\(['`]([^'`$]+)['`]\)", script) + re.findall(r"bootScript = '([^']+)'", script)
        check(len(loads) >= 10 and all(elnino + x in cache for x in loads), "every ElNino script is cached %s" % loads)
        menu = urllib.request.urlopen(lurl + "/app/menu.js").read().decode()
        check("chosen.page" in menu and "launcher.experimental" in menu, "menu opens a method's own page and marks experimental ones")
        check("main.click()" in menu and "moved" in menu, "X activates the marked button while the pointer rests")
        page = urllib.request.urlopen(lurl + "/probe/page?s=8").read().decode()
        check('manifest="/probe/manifest?s=8"' in page, "probe page carries its manifest")
        pm = urllib.request.urlopen(lurl + "/probe/manifest?s=8").read().decode().splitlines()
        check(pm[0] == "CACHE MANIFEST" and "/probe/blob?s=8" in pm and pm[-1] == "*", "probe manifest %s" % pm)
        check(len(urllib.request.urlopen(lurl + "/probe/blob?s=8").read()) == 8192, "probe blob has the asked size")
        urllib.request.urlopen(lurl + "/probe/drop?s=8")
        try:
            urllib.request.urlopen(lurl + "/probe/manifest?s=8")
            check(False, "dropped probe manifest is gone")
        except urllib.error.HTTPError as e:
            check(e.code == 404, "dropped probe manifest is gone")
        urllib.request.urlopen(lurl + "/probe/page?s=8")
        check(urllib.request.urlopen(lurl + "/probe/manifest?s=8").status == 200, "new probe run restores the manifest")
        for bad in ("0", "99999", "x"):
            try:
                urllib.request.urlopen(lurl + "/probe/blob?s=" + bad)
                check(False, "probe size %s refused" % bad)
            except urllib.error.HTTPError as e:
                check(e.code == 400, "probe size %s refused" % bad)
        marker = urllib.request.urlopen(lurl + "/app/%s/__complete__" % VERSION).read().decode()
        check(marker == VERSION, "marker holds the version")
        i18n = urllib.request.urlopen(lurl + "/app/i18n.js").read().decode()
        check('"/data/homebrew/PS5-Tools/eboot.elf"' in i18n and '"launcher.jailbreak"' in i18n and '"ja"' in i18n,
              "launcher strings and self path baked in")
        try:
            urllib.request.urlopen(lurl + "/api/status")
            check(False, "app API not on the launcher port")
        except urllib.error.HTTPError as e:
            check(e.code == 404, "app API not on the launcher port %s" % e.code)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        loader.shutdown()

    root, al = make_root(os.path.join(work, "b"))
    loader = Loader(False)
    threading.Thread(target=loader.serve_forever, daemon=True).start()
    proc, c, _ = run(binary, root, loader, ["--autoload"])
    try:
        j = finished(c, 40)
        check(j and j["state"] == "done" and j["result"]["launched"] == 3, "raw-only loader still autoloads %s" % j)
        check(sorted(loader.raw) == sorted([b"\x7fELF onion", b"\x7fELF kstuff", b"\x7fELF abs"]), "fell back to raw sends %s" % loader.raw)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        loader.shutdown()

    root, _ = make_root(os.path.join(work, "c"))
    loader = Loader(True)
    threading.Thread(target=loader.serve_forever, daemon=True).start()
    proc, c, _ = run(binary, root, loader, [])
    try:
        time.sleep(1.5)
        check(not [j for j in c.get("/api/jobs") if j["type"] == "payloads.boot_autoload"] and loader.gets == [],
              "no autoload without the flag")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        loader.shutdown()
    print("e2e launcher: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
