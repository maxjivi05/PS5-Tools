#!/usr/bin/env python3
import http.client
import json
import os
import socketserver
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import elf_blob, make_root
from e2e_guard import Console, read, write

PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


class BusyLoader(socketserver.TCPServer):
    allow_reuse_address = True

    def __init__(self, delay):
        self.delay = delay
        self.starts = []
        super().__init__(("127.0.0.1", 0), BusyHandler)


class BusyHandler(socketserver.BaseRequestHandler):
    def handle(self):
        first = self.request.recv(65536)
        if not first:
            return
        time.sleep(self.server.delay)
        if first.startswith(b"GET "):
            self.server.starts.append("path")
            try:
                self.request.sendall(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n")
            except OSError:
                pass
            return
        while self.request.recv(65536):
            pass
        self.server.starts.append("raw")


def put(c, path, blob):
    con = http.client.HTTPConnection(c.base[7:], timeout=30)
    con.request("PUT", path, blob, {"X-PS5T": "1"})
    r = con.getresponse()
    body = json.loads(r.read() or b"null")
    con.close()
    return r.status, body


def discovered(c):
    return {x["id"]: x for x in c.get("/api/discover")["services"]}


def web_pages(binary):
    k = Console(binary).start()
    try:
        srcs = k.c.get("/api/payloads")["sources"]
        stripped = [{key: v for key, v in s.items() if key not in ("web_port", "web_path")} for s in srcs]
        check(k.c.post("/api/payloads/sources", stripped)[0] == 200, "payload list saved")
        ids = discovered(k.c)
        check(ids.get("websrv", {}).get("port") == 8080 and ids.get("pldmgr", {}).get("port") == 8084,
              "saving the payload list keeps the web pages %s" % sorted(ids))
        k.quit()
        saved = json.loads(read(k.data("payloads.json")))
        for s in saved:
            s["web_port"] = 0
        write(k.data("payloads.json"), json.dumps(saved))
        k.start()
        ids = discovered(k.c)
        check(ids.get("websrv", {}).get("port") == 8080 and ids.get("pldmgr", {}).get("port") == 8084,
              "web pages lost by an earlier version come back %s" % sorted(ids))
    finally:
        k.close()


def busy_loader(binary):
    k = Console(binary)
    loader = BusyLoader(3)
    threading.Thread(target=loader.serve_forever, daemon=True).start()
    try:
        k.config({"elfldr_port": loader.server_address[1]})
        k.payload("ftpsrv", "ftp")
        k.lists("ftpsrv.elf\n", files={"ftpsrv.elf": elf_blob("ftp")})
        k.start("--autoload")
        end = time.time() + 40
        while time.time() < end:
            jobs = [j for j in k.c.get("/api/jobs") if j["type"] == "payloads.boot_autoload"]
            if jobs and jobs[0]["state"] in ("done", "failed"):
                break
            time.sleep(0.2)
        time.sleep(4)
        check(loader.starts == ["path"], "a busy loader starts the payload once %s" % loader.starts)
    finally:
        k.close()
        loader.shutdown()


def self_rollback(binary):
    k = Console(binary)
    try:
        old, new = elf_blob("self-old"), elf_blob("self-new")
        k.payload("ps5-tools", "self-old", "v0.1")
        prev = json.loads(read(k.data("payloads", "ps5-tools", "meta.json")))["current"]
        k.payload("ps5-tools", "self-new", "v0.2")
        meta = json.loads(read(k.data("payloads", "ps5-tools", "meta.json")))
        meta["previous"] = prev
        write(k.data("payloads", "ps5-tools", "meta.json"), json.dumps(meta))
        os.utime(k.data("payloads", "ps5-tools", prev["file"]), (time.time() - 5000, time.time() - 5000))
        os.utime(k.data("payloads", "ps5-tools", meta["current"]["file"]), (time.time() - 60, time.time() - 60))
        write(k.path("data", "homebrew", "PS5-Tools", "eboot.elf"), new)
        os.utime(k.path("data", "homebrew", "PS5-Tools", "eboot.elf"), (time.time() - 50, time.time() - 50))
        k.start()
        j = k.c.job("/api/payloads/rollback", {"id": "ps5-tools"})
        check(j["state"] == "done", "PS5-Tools rolled back %s" % j)
        j = k.c.job("/api/autoload/toggle", {"id": "ps5-tools", "on": True})
        got = open(k.path("data", "ps5_autoloader", "ps5-tools.elf"), "rb").read()
        check(j["state"] == "done" and got == old, "the rolled back PS5-Tools is the one that starts next")
    finally:
        k.close()


def boot_wait(binary):
    k = Console(binary)
    try:
        k.lists("!600000\nftpsrv.elf\n")
        k.start("--autoload")
        jid = None
        for _ in range(100):
            jobs = [j for j in k.c.get("/api/jobs") if j["type"] == "payloads.boot_autoload" and j["state"] == "running"]
            if jobs:
                jid = jobs[0]["id"]
                break
            time.sleep(0.1)
        time.sleep(1)
        k.c.post("/api/jobs/cancel", {"id": jid})
        time.sleep(1.5)
        j = k.c.get("/api/jobs?id=%d" % jid)
        check(j["state"] == "cancelled", "a long autoload wait can be cancelled %s" % j)
    finally:
        k.close()


def autoload_lists(binary):
    k = Console(binary)
    try:
        k.payload("ftpsrv", "ftp")
        k.payload("websrv", "web")
        big = "# mine\n" + "#" * 70000 + "\n"
        k.lists(big)
        k.start()
        j = k.c.job("/api/autoload/toggle", {"id": "ftpsrv", "on": True})
        check(j["state"] == "failed" and k.list() == big, "a list that cannot be read is never replaced %s" % j["state"])
        os.remove(k.path("data", "ps5_autoloader", "autoload.txt"))
        k.c.post("/api/config", {"autoload": []})
        for on in (True, False):
            j = k.c.job("/api/autoload/toggle", {"id": "ftpsrv", "on": on})
            check(j["state"] == "done", "autoload switch %s" % j)
        check(k.list() == read(k.data("autoload-managed.txt")), "an emptied list still belongs to PS5-Tools")
        k.c.post("/api/config", {"autoload": [{"id": "klogsrv", "delay_ms": 0}]})
        j = k.c.job("/api/autoload/toggle", {"id": "websrv", "on": True})
        check(j["state"] == "done" and "websrv.elf" in k.list(), "an entry that is not installed does not block the others %s" % j)
        check([x["id"] for x in k.c.get("/api/config")["autoload"]] == ["websrv"], "the missing entry is dropped")
    finally:
        k.close()


def backups(binary):
    k = Console(binary)
    try:
        make_root(k.root)
        stick = k.path("mnt", "usb0")
        os.makedirs(stick)
        app = k.path("data", "homebrew", "Max's App")
        deep = os.path.join(app, *["d%d" % i for i in range(20)])
        write(os.path.join(app, "eboot.bin"), "app")
        write(os.path.join(deep, "deep.txt"), "deep")
        left = k.data("tmp", "1eb71bbd_PPSA01234_old.tar")
        write(left, "left over")
        k.config({"backup_homebrew": True})
        k.start()
        check(not os.path.exists(left), "a backup cut off by a crash is cleaned up at the next start")
        dest = {"type": "usb", "name": "Stick", "path": "one"}
        d = k.c.post("/api/backup/destinations", {"destinations": [dest]})[1]["destinations"][0]
        j = k.c.job("/api/cloud/backup", {})
        up = {x["title"] for x in j["result"]["uploaded"]}
        check(j["state"] == "done" and {"PPSA01234", "Max's App"} <= up, "every save and app is backed up %s" % j)
        j = k.c.job("/api/cloud/backup", {})
        check(j["result"]["uploaded"] == [], "unchanged saves are skipped")
        with open(os.path.join(deep, "deep.txt"), "w") as f:
            f.write("changed")
        j = k.c.job("/api/cloud/restore", {"user": "homebrew", "title": "Max's App", "dest": d["id"]})
        check(j["state"] == "done" and read(os.path.join(deep, "deep.txt")) == "deep", "a deep app folder is restored %s" % j)
        code, r = k.c.post("/api/backup/destinations", {"destinations": [dict(dest, id=d["id"], path="two")]})
        check(code == 200 and r["destinations"][0]["id"] == d["id"], "destination moved %s" % r)
        j = k.c.job("/api/cloud/backup", {})
        up = {x["title"] for x in j["result"]["uploaded"]}
        check({"PPSA01234", "Max's App"} <= up and os.path.isdir(os.path.join(stick, "two", "PS5 Saves", "Max", "PPSA01234")),
              "a moved destination gets every save again %s" % j["result"])
    finally:
        k.close()


def phone_sign_in(binary):
    k = Console(binary)
    try:
        make_root(k.root)
        for name in ("PS5T_GOOGLE_WEB_ID", "PS5T_GOOGLE_WEB_SECRET"):
            k.env.pop(name, None)
        k.env["PS5T_GOOGLE_OAUTH"] = k.env["PS5T_GOOGLE_API"] = "http://127.0.0.1:9"
        k.config({"gdrive_client_id": "own", "gdrive_client_secret": "own"})
        write(k.data("secure", "gdrive.json"), json.dumps({"refresh_token": "r", "access_token": "", "expires_at": 0, "relink": False, "client": "web"}))
        k.start()
        j = k.c.job("/api/cloud/backup", {})
        check(j["state"] == "failed" and j["error"] == "error.no_client_id", "a build without the phone sign-in client says so %s" % j)
        check(k.c.get("/api/cloud/status")["linked"], "the sign-in is kept for a build that can use it")
    finally:
        k.close()


def files(binary):
    k = Console(binary).start()
    try:
        os.makedirs(k.path("data", "up"))
        for name in ("Assassin's Creed.zip", "あ" * 80 + ".bin"):
            code, r = put(k.c, "/api/fs/upload?dir=/data/up&name=" + urllib.parse.quote(name), b"data")
            check(code == 200 and os.path.isfile(k.path("data", "up", name)), "upload %s %s" % (name, r))
        for name in ("..", "a/b", "a\\b", "a\nb", "x" * 256):
            check(put(k.c, "/api/fs/upload?dir=/data/up&name=" + urllib.parse.quote(name, safe=""), b"data")[0] == 400, "bad name refused %r" % name)
        folder = "/data/up/" + "/".join(["あ" * 40] * 4)
        os.makedirs(k.root + folder)
        code, r = k.c.req("GET", "/api/fs/list?path=" + urllib.parse.quote(folder))
        check(code == 200, "a long Japanese path opens %s" % r)
        blob = b"x" * (24 << 20)
        write(k.path("data", "up", "there.bin"), "old")
        code, r = put(k.c, "/api/fs/upload?dir=/data/up&name=there.bin", blob)
        check(code == 409 and r["error"] == "error.exists", "a large upload over a file asks first %s" % r)
        check(read(k.path("data", "up", "there.bin")) == "old", "the file is left alone")
        write(k.path("data", "src", "pack", "a.txt"), "a")
        write(k.path("data", "src", "pack", "z.txt"), "z")
        os.chmod(k.path("data", "src", "pack", "z.txt"), 0)
        if not os.access(k.path("data", "src", "pack", "z.txt"), os.R_OK):
            j = k.c.job("/api/fs/copy", {"paths": ["/data/src/pack"], "to": "/data/up"})
            check(j["state"] == "failed" and not os.path.exists(k.path("data", "up", "pack")), "a failed copy leaves nothing behind %s" % j)
        os.chmod(k.path("data", "src", "pack", "z.txt"), 0o644)
        sparse = k.path("data", "src", "hole.bin")
        with open(sparse, "wb") as f:
            f.write(b"start")
            f.truncate(4 << 20)
        made = subprocess.run(["tar", "--sparse", "-cf", k.path("data", "src", "hole.tar"), "-C", os.path.dirname(sparse), "hole.bin"])
        check(made.returncode == 0, "sparse archive made")
        j = k.c.job("/api/fs/extract", {"path": "/data/src/hole.tar", "to": "/data/up/hole"})
        check(j["state"] == "done" and os.path.getsize(k.path("data", "up", "hole", "hole.bin")) == 4 << 20, "a file ending in a hole keeps its size %s" % j)
    finally:
        k.close()


def main():
    binary = os.path.abspath(sys.argv[1])
    failed = 0
    for part in (web_pages, busy_loader, self_rollback, boot_wait, autoload_lists, backups, phone_sign_in, files):
        try:
            part(binary)
        except AssertionError as e:
            failed += 1
            print("FAIL: %s: %s" % (part.__name__, e))
    if failed:
        sys.exit(1)
    print("e2e_stability: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
