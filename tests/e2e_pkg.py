#!/usr/bin/env python3
import hashlib
import http.client
import json
import os
import random
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port
from pkg_relay import Sender

PASS = 0
MB = 1 << 20


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def sfo(values):
    keys, vals, rows = b"", b"", []
    for k, v in values.items():
        raw = v.encode() + b"\0"
        rows.append(struct.pack("<HHIII", len(keys), 0x0204, len(raw), len(raw), len(vals)))
        keys += k.encode() + b"\0"
        vals += raw
    keys += b"\0" * (-len(keys) % 4)
    start = 20 + 16 * len(rows)
    return b"\0PSF" + struct.pack("<IIII", 0x101, start, start + len(keys), len(rows)) + b"".join(rows) + keys + vals


def container(content_id, items, size):
    table = 0x2000
    at = table + 32 * len(items)
    rows, body = b"", b""
    for ident, data in items:
        rows += struct.pack(">IIIIIIQ", ident, 0, 0, 0, at + len(body), len(data), 0)
        body += data
    head = bytearray(table)
    head[0:4] = b"\x7fCNT"
    struct.pack_into(">I", head, 0x10, len(items))
    struct.pack_into(">I", head, 0x18, table)
    head[0x40:0x40 + 36] = content_id.encode()
    out = bytes(head) + rows + body
    return out + random.Random(7).randbytes(size - len(out))


def package(path, title, name, size=9 * MB + 12345, category="gd", ps5=False):
    cid = "UP0000-%s_00-0000000000000001" % title
    icon = b"\x89PNG" + b"i" * 5000
    if ps5:
        meta = json.dumps({"contentVersion": "01.002.000", "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}}).encode()
        base = 3 * MB
        head = bytearray(random.Random(3).randbytes(base))
        head[0:8] = b"\x7fFIH\x00\x01\x03\x00"
        struct.pack_into("<Q", head, 0x58, base)
        data = bytes(head) + container(cid, [(0x2000, meta), (0x1200, icon)], size - base)
    else:
        data = container(cid, [(0x1000, sfo({"APP_VER": "01.04", "CATEGORY": category, "TITLE": name})), (0x1200, icon)], size)
    with open(path, "wb") as f:
        f.write(data)
    return hashlib.sha256(data).hexdigest()


def fetch(port, path):
    k = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
    k.request("GET", path)
    r = k.getresponse()
    return r.status, r.read()


def finish(s, job, seconds=30):
    end = time.time() + seconds
    while time.time() < end:
        j = s.job(job)
        if j["state"] in ("done", "failed", "cancelled"):
            return j
        time.sleep(0.2)
    raise AssertionError("install did not finish: %s" % j)


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-pkg-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    os.makedirs(os.path.join(root, "user", "app"))
    os.makedirs(os.path.join(root, "mnt", "sandbox"))
    port = free_port()
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "elfldr_port": free_port()}, f)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    installed = lambda t: os.path.join(root, "user", "app", t, "app.pkg")
    digest = lambda p: hashlib.sha256(open(p, "rb").read()).hexdigest()
    try:
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)

        one = os.path.join(work, "one.pkg")
        want = package(one, "CUSA11111", "First Game", size=70 * MB + 77)
        s = Sender("127.0.0.1", port, one)
        i = s.info()
        check(i["title"] == "CUSA11111" and i["name"] == "First Game" and i["ps4"] and i["kind"] == "game", "PS4 package read %s" % i)
        check(i["version"] == "01.04" and i["icon"] and not i["installed"] and i["size"] == s.size, "PS4 details %s" % i)
        code, icon = fetch(port, "/api/pkg/icon?id=%d" % s.id)
        check(code == 200 and icon[:4] == b"\x89PNG", "icon served")
        j = finish(s, s.install()["job"])
        check(j["state"] == "done" and j["result"]["title"] == "CUSA11111", "install finished %s" % j)
        check(digest(installed("CUSA11111")) == want, "installed package is identical")
        check(j["total"] == s.size and "rate" in j, "progress in bytes %s" % j)
        check(len(set(s.asked)) == len(s.asked), "no block was sent twice")

        native = os.path.join(work, "native.pkg")
        want = package(native, "PPSA22222", "Native Game", ps5=True)
        s = Sender("127.0.0.1", port, native)
        i = s.info()
        check(i["title"] == "PPSA22222" and i["name"] == "Native Game" and not i["ps4"] and i["version"] == "01.002.000", "PS5 package read %s" % i)
        lost = set()

        def drop_once(w):
            if w["off"] in lost or w["off"] == 0:
                return True
            lost.add(w["off"])
            return len(lost) > 1

        s.on_give = drop_once
        check(finish(s, s.install()["job"])["state"] == "done" and digest(installed("PPSA22222")) == want, "PS5 package installed")
        check(s.info()["http"] == 404, "a finished transfer is closed")

        console = os.path.join(root, "data", "local.pkg")
        want = package(console, "CUSA33333", "On The Console")
        code, r = c.post("/api/pkg/open", {"path": "/data/local.pkg"})
        i = c.get("/api/pkg/info?id=%d" % r["id"])
        check(i["name"] == "On The Console", "file on the console read %s" % i)
        code, r = c.post("/api/pkg/install?id=%d" % r["id"], {})
        check(finish(s, r["job"])["state"] == "done" and digest(installed("CUSA33333")) == want, "file on the console installed")

        update = os.path.join(work, "update.pkg")
        package(update, "CUSA44444", "Missing Game", category="gp")
        s = Sender("127.0.0.1", port, update)
        check(s.info()["kind"] == "update", "update recognised")
        j = finish(s, s.install()["job"])
        check(j["error"] == "error.pkg_needs_game", "update without its game refused %s" % j)

        os.makedirs(os.path.join(root, "mnt", "sandbox", "CUSA11111_000"))
        s = Sender("127.0.0.1", port, one)
        i = s.info()
        check(i["installed"] and i["running"], "installed and running reported %s" % i)
        j = finish(s, s.install()["job"])
        check(j["error"] == "error.title_running" and os.path.exists(installed("CUSA11111")), "running game left alone %s" % j)
        os.rmdir(os.path.join(root, "mnt", "sandbox", "CUSA11111_000"))

        junk = os.path.join(work, "junk.pkg")
        open(junk, "wb").write(b"not a package" * 5000)
        s = Sender("127.0.0.1", port, junk)
        check(s.info().get("error") == "error.pkg_invalid", "junk refused")
        check(s.install().get("error") == "error.pkg_invalid", "junk not installed")
        s.stop = True

        s = Sender("127.0.0.1", port, one)
        s.info()
        s.on_give = lambda w: len(s.asked) < 12
        job = s.install()["job"]
        time.sleep(2)
        check(s.job(job)["state"] == "running", "waiting for the rest")
        c.post("/api/jobs/cancel", {"id": job})
        j = finish(s, job)
        check(j["state"] == "cancelled" and not os.path.exists(installed("CUSA11111")), "cancel removes the half installed game %s" % j)

        open(os.path.join(root, "appinst.fail"), "w").close()
        s = Sender("127.0.0.1", port, one)
        s.info()
        check(finish(s, s.install()["job"])["error"] == "error.no_space", "installer refusal explained")
        os.unlink(os.path.join(root, "appinst.fail"))

        for path in ("/data/ps5-tools/secure/gdrive.json", "/data/none.pkg", "../etc/passwd"):
            check(c.post("/api/pkg/open", {"path": path})[0] == 400, "%s refused" % path)
        check(fetch(port, "/api/pkg/file/%s/package.pkg" % ("0" * 32))[0] == 404, "unknown link refused")
        check(fetch(port, "/api/pkg/file//package.pkg")[0] == 404, "empty link refused")
        ids = [c.post("/api/pkg/open", {"name": "x.pkg", "size": 5000})[1].get("id") for _ in range(9)]
        check(ids[-1] is None, "open transfers are limited %s" % ids)
        for n in ids[:-1]:
            if n:
                c.post("/api/pkg/close?id=%d" % n, {})
        check(c.post("/api/pkg/open", {"name": "x.pkg", "size": 5000})[1].get("ok"), "closing makes room")
        check(proc.poll() is None, "server alive")
    except AssertionError as e:
        print("e2e_pkg FAILED: %s (after %d checks)" % (e, PASS))
        return 1
    finally:
        proc.terminate()
        proc.wait(20)
    print("e2e_pkg: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
