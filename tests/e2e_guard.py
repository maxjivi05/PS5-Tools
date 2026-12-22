#!/usr/bin/env python3
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from http.server import ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, PM, PldmgrHandler, elf_blob, free_port

PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def read(path):
    with open(path, "rb") as f:
        return f.read().decode()


def stamp(t):
    return time.strftime("%a, %d %b %Y %H:%M:%S +0000", time.gmtime(t))


class Console:
    def __init__(self, binary, settle=3):
        self.binary = binary
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.port = free_port()
        self.elf = ElfSink()
        threading.Thread(target=self.elf.serve_forever, daemon=True).start()
        self.pm = ThreadingHTTPServer(("127.0.0.1", 0), PldmgrHandler)
        threading.Thread(target=self.pm.serve_forever, daemon=True).start()
        self.env = dict(os.environ, PS5T_ROOT=self.root, PS5T_LAUNCHER_PORT=str(free_port()), PS5T_GUARD_SETTLE=str(settle),
                        PS5T_PLDMGR="http://127.0.0.1:%d" % self.pm.server_address[1], PS5T_GITHUB_API="http://127.0.0.1:9")
        self.proc = None
        self.c = Client(self.port)
        self.log = open(os.path.join(self.root, "server.log"), "ab")
        self.config({})
        self.boot = int(time.time()) - 100
        self.count = 0
        self.events = ["%s Boot up (build#1, MAIN_SOC)" % stamp(self.boot)]
        write(self.path("boot.time"), str(self.boot))

    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def data(self, *parts):
        return self.path("data", "ps5-tools", *parts)

    def config(self, extra):
        base = {"http_port": self.port, "elfldr_host": "127.0.0.1", "elfldr_port": self.elf.server_address[1], "auto_update": False, "autoload": []}
        write(self.data("config.json"), json.dumps(dict(base, **extra)))

    def payload(self, sid, tag, version="v1"):
        blob = elf_blob(tag)
        sha = hashlib.sha256(blob).hexdigest()
        name = "v-%s.elf" % sha[:16]
        write(self.data("payloads", sid, name), blob)
        write(self.data("payloads", sid, "meta.json"), json.dumps(
            {"current": {"version": version, "sha256": sha, "file": name, "name": "kstuff.elf", "size": len(blob), "installed": 1}, "previous": None, "pinned": False}))
        return blob

    def lists(self, text, folder="ps5_autoloader", files=None):
        write(self.path("data", folder, "autoload.txt"), text)
        for name, blob in (files or {}).items():
            write(self.path("data", folder, name), blob)

    def list(self, folder="ps5_autoloader"):
        return read(self.path("data", folder, "autoload.txt"))

    def start(self, *args):
        self.proc = subprocess.Popen([self.binary, *args], env=self.env, stdout=self.log, stderr=subprocess.STDOUT)
        for _ in range(80):
            try:
                if self.c.get("/api/guard") is not None:
                    return self
            except Exception:
                time.sleep(0.1)
        raise AssertionError("server did not start: " + read(self.path("server.log")))

    def die(self):
        self.proc.kill()
        self.proc.wait()

    def quit(self):
        self.proc.terminate()
        self.proc.wait(timeout=20)

    def next_boot(self, *between, gap=None, vshlog=True):
        time.sleep(1.1)
        self.events += ["%s %s" % (stamp(time.time()), x) for x in between]
        time.sleep(1.1 if between else 0)
        self.boot = int(time.time()) if gap is None else self.boot + gap
        self.events.append("%s Boot up (build#1, MAIN_SOC)" % stamp(self.boot))
        self.count += 1
        write(self.path("boot.time"), str(self.boot + 20 * self.count))
        if vshlog:
            self.vshlog("\n".join(self.events) + "\n")

    def vshlog(self, text):
        write(self.path("system_data", "priv", "vshlog", "vshlog.0.txt"), text)

    def state(self):
        return json.loads(read(self.data("kernel-guard.json")))

    def notice(self):
        return self.c.get("/api/guard")["notice"]

    def load(self, sid="kstuff-ng", **kw):
        j = self.c.job("/api/payloads/load", dict({"id": sid}, **kw))
        assert j["state"] == "done", j
        return j

    def settle(self):
        end = time.time() + 20
        while self.c.get("/api/guard")["watching"]:
            assert time.time() < end, "load never settled"
            time.sleep(0.2)

    def close(self):
        if self.proc and self.proc.poll() is None:
            self.die()
        self.log.close()
        self.elf.shutdown()
        self.pm.shutdown()
        self.tmp.cleanup()


def boot_items(c):
    return [(x["id"], x["delay_ms"]) for x in c.get("/api/config")["autoload"]]


def crash_and_put_back(binary):
    k = Console(binary, settle=60)
    blob = k.payload("kstuff-ng", "ng1")
    before = "a.elf\n!500\nkstuff-ng.elf\n!3000\nps5-tools.elf\n"
    k.lists(before, files={"kstuff-ng.elf": blob})
    k.lists("kstuff-ng.elf\n", folder="ps5_autoloader_webkit", files={"kstuff-ng.elf": blob})
    k.config({"autoload": [{"id": "kstuff-ng", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
    k.start()
    check(k.notice() is None and k.list() == before, "an existing boot list without any record is left alone")
    k.load()
    s = k.state()
    check(len(s["loads"]) == 1 and s["loads"][0]["id"] == "kstuff-ng" and s["loads"][0]["version"] == "v1"
          and s["loads"][0]["sha"] == hashlib.sha256(blob).hexdigest(), "marker on disk while the payload is new %s" % s)
    k.die()
    k.start()
    check(k.notice() is None and k.c.get("/api/guard")["watching"] == ["kstuff-ng"], "PS5-Tools restarting in the same boot is no crash")
    k.die()
    k.next_boot()
    k.start()
    n = k.notice()
    check(n["kind"] == "crash" and n["id"] == "kstuff-ng" and n["version"] == "v1" and n["removed"] is True, "crash noticed %s" % n)
    check(k.list() == "a.elf\n!500\nps5-tools.elf\n", "only the kernel payload left the boot list %r" % k.list())
    check(k.list("ps5_autoloader_webkit") == "", "launcher list cleaned too")
    check(boot_items(k.c) == [("ps5-tools", 0)], "saved list cleaned too %s" % boot_items(k.c))
    d = k.path("data", "ps5_autoloader")
    baks = [x for x in os.listdir(d) if x.startswith("autoload.txt.bak-")]
    check(len(baks) == 1 and read(os.path.join(d, baks[0])) == before and os.path.isfile(os.path.join(d, "kstuff-ng.elf")), "list backed up and file kept")
    k.die()
    k.start()
    check(k.notice() == n and k.list() == "a.elf\n!500\nps5-tools.elf\n" and len([x for x in os.listdir(d) if ".bak-" in x]) == 1,
          "a second start changes nothing")
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": True})
    check(j["error"] == "error.kernel_crashed" and "kstuff-ng" not in k.list(), "a version that crashed asks before it goes back %s" % j)
    check(k.c.post("/api/guard", {"action": "nope"})[0] == 400, "unknown action refused")
    j = k.c.job("/api/guard", {"action": "restore"})
    check(j["state"] == "done" and k.list() == before and k.list("ps5_autoloader_webkit") == "kstuff-ng.elf\n" and k.notice() is None, "put back restores the exact lists %s" % j)
    check(boot_items(k.c) == [("kstuff-ng", 3000), ("ps5-tools", 0)], "put back restores the saved list")
    j = k.c.job("/api/guard", {"action": "restore"})
    check(j["state"] == "done" and k.list() == before, "putting back twice changes nothing")
    k.die()
    k.next_boot()
    k.start()
    check(k.notice() is None and k.list() == before, "an accepted version is not reported again for the old crash")
    k.close()


def crash_then_edit(binary):
    k = Console(binary, settle=60)
    blob = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng.elf\n!3000\nx.elf\n", files={"kstuff-ng.elf": blob})
    k.start()
    k.load()
    k.die()
    k.next_boot(vshlog=False)
    k.start()
    check(k.notice()["removed"] and k.list() == "x.elf\n", "marker alone is enough when the console log is missing")
    k.lists("x.elf\ny.elf\n")
    j = k.c.job("/api/guard", {"action": "restore"})
    check(j["state"] == "done" and k.list() == "kstuff-ng.elf\n!3000\nx.elf\ny.elf\n", "put back keeps edits made since %r" % k.list())
    new = k.payload("kstuff-ng", "ng2", "v2")
    k.die()
    k.start()
    k.load(force=True)
    k.die()
    k.next_boot()
    k.start()
    n = k.notice()
    check(n["version"] == "v2" and n["removed"] is False and "kstuff-ng.elf" in k.list(), "a crash of a newer copy keeps the listed older one %s" % n)
    check(new != blob, "versions differ")
    j = k.c.job("/api/guard", {"action": "dismiss"})
    check(j["state"] == "done" and k.notice() is None, "notice dismissed")
    k.close()


def no_crash(binary):
    for name, events in (("shutdown", ["Shutdown"]), ("restart", ["Shutdown for reboot"]),
                         ("rest mode", ["Enter main-on-standby mode", "Suspend for EAP-standby mode"]),
                         ("rest mode, then a power cut", ["Enter main-on-standby mode"])):
        k = Console(binary, settle=60)
        blob = k.payload("kstuff-ng", "ng1")
        k.lists("kstuff-ng.elf\n", files={"kstuff-ng.elf": blob})
        k.start()
        k.load()
        k.die()
        k.next_boot(*events)
        k.start()
        check(k.notice() is None and k.list() == "kstuff-ng.elf\n" and k.state()["loads"] == [], "%s right after loading is no crash" % name)
        k.close()

    k = Console(binary, settle=2)
    blob = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng.elf\n", files={"kstuff-ng.elf": blob})
    k.start()
    k.load()
    k.settle()
    check(k.state()["good"] == [hashlib.sha256(blob).hexdigest()], "version recorded as good after staying up")
    k.die()
    k.next_boot()
    k.start()
    check(k.notice() is None and k.list() == "kstuff-ng.elf\n", "a power cut long after loading is no crash")
    k.die()
    k.next_boot()
    k.env["PS5T_GUARD_SETTLE"] = "60"
    k.start()
    k.load()
    k.quit()
    k.next_boot(vshlog=False)
    k.start()
    check(k.notice() is None and k.state()["loads"] == [], "an orderly stop of PS5-Tools clears the marker")
    k.load()
    code, _ = k.c.post("/api/system/reboot")
    k.proc.wait(timeout=20)
    check(code == 200 and os.path.isfile(k.path("reboot.marker")), "restart asked from PS5-Tools")
    k.next_boot(vshlog=False)
    k.start()
    check(k.notice() is None, "a restart from PS5-Tools is no crash")
    k.elf.reject = True
    j = k.c.job("/api/payloads/load", {"id": "kstuff-ng"})
    check(j["state"] == "failed" and k.state()["loads"] == [], "a refused load leaves no marker")
    k.elf.reject = False
    k.load()
    write(k.path("boot.time"), str(k.boot + 4000))
    time.sleep(2.5)
    k.die()
    k.start()
    check(k.notice() is None and k.c.get("/api/guard")["watching"] == ["kstuff-ng"], "a clock change is not a new boot")
    k.die()
    write(k.path("boot.time"), "0")
    k.start()
    check(k.notice() is None and k.list() == "kstuff-ng.elf\n", "an unknown boot time decides nothing")
    k.close()


def broken_records(binary):
    k = Console(binary, settle=60)
    blob = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng.elf\n", files={"kstuff-ng.elf": blob})
    for text in ("", "{", "[]", "{\"loads\":[{}],\"good\":[1,\"x\"],\"notice\":7}", "{\"loads\":\"x\",\"seen\":\"y\"}", "\0\0\0"):
        write(k.data("kernel-guard.json"), text)
        k.start()
        check(k.notice() is None and k.list() == "kstuff-ng.elf\n", "record %r tolerated" % text)
        k.die()
    k.start()
    k.load()
    k.die()
    k.next_boot(vshlog=False)
    k.vshlog(b"\0\0\0\xff\xfe not a log\nBoot up\n" + b"x" * 5000)
    k.start()
    check(k.notice()["removed"] is True, "an unreadable console log does not hide the marker")
    s = k.state()
    s["notice"]["done"] = False
    k.die()
    k.lists("kstuff-ng.elf\nz.elf\n")
    write(k.data("kernel-guard.json"), json.dumps(s))
    k.start()
    check(k.list() == "z.elf\n" and k.state()["notice"]["done"] is True, "an interrupted clean-up is finished on the next start")
    k.close()


def boot_list_gate(binary):
    k = Console(binary, settle=2)
    k.payload("kstuff-ng", "ng1")
    k.start()
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": True})
    check(j["error"] == "error.kernel_unproven" and boot_items(k.c) == [], "a version never loaded by hand asks first %s" % j)
    k.c.post("/api/config", {"autoload": [{"id": "kstuff-ng", "delay_ms": 0}]})
    j = k.c.job("/api/autoload/setup")
    check(j["error"] == "error.kernel_unproven" and not os.path.exists(k.path("data", "ps5_autoloader", "autoload.txt")), "writing the list asks too %s" % j)
    j = k.c.job("/api/autoload/setup", {"confirm": True})
    check(j["state"] == "done" and k.list() == "kstuff-ng.elf\n", "confirmed list written")
    j = k.c.job("/api/autoload/setup")
    check(j["state"] == "done", "the version already on the list is not questioned %s" % j)
    k.payload("kstuff-ng", "ng2", "v2")
    k.die()
    k.start()
    j = k.c.job("/api/autoload/setup")
    check(j["error"] == "error.kernel_unproven", "a new version is treated as new %s" % j)
    k.load()
    k.settle()
    j = k.c.job("/api/autoload/setup")
    check(j["state"] == "done", "after it stayed up it goes in without a question %s" % j)
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": False})
    check(j["state"] == "done" and "kstuff" not in k.list(), "taking it off never asks")
    k.payload("ftpsrv", "ftp")
    k.die()
    k.start()
    check(k.c.job("/api/autoload/toggle", {"id": "ftpsrv", "on": True})["state"] == "done", "other payloads are never questioned")
    k.close()


def held_update(binary):
    k = Console(binary, settle=3)
    old = k.payload("kstuff-ng", "ng1")
    k.payload("ftpsrv", "ftp")
    k.config({"autoload": [{"id": "kstuff-ng", "delay_ms": 0}]})
    k.start()
    check(k.c.job("/api/autoload/setup", {"confirm": True})["state"] == "done", "list written")
    k.die()
    new = k.payload("kstuff-ng", "ng2", "v2")
    copy = k.path("data", "ps5_autoloader", "kstuff-ng.elf")

    def listed():
        with open(copy, "rb") as f:
            return f.read()

    def held():
        return k.c.get("/api/payloads")["autoload_held"]

    k.start()
    check(held() == ["kstuff-ng"] and listed() == old, "the update is held back")
    j = k.c.job("/api/autoload/toggle", {"id": "ftpsrv", "on": True})
    check(j["state"] == "done" and "ftpsrv.elf" in k.list() and "kstuff-ng.elf" in k.list() and listed() == old, "adding another payload does not bring it in %s" % j)
    k.load()
    k.settle()
    end = time.time() + 20
    while listed() != new and time.time() < end:
        time.sleep(0.2)
    check(listed() == new and held() == [], "it takes over once it stayed up")
    k.die()
    newer = k.payload("kstuff-ng", "ng3", "v3")
    k.start()
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": True})
    check(j["error"] == "error.kernel_unproven" and listed() == new, "using it right away asks first %s" % j)
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": True, "confirm": True})
    check(j["state"] == "done" and listed() == newer and held() == [], "and works when confirmed %s" % j)
    k.die()
    k.payload("kstuff-ng", "ng4", "v4")
    os.remove(copy)
    k.start()
    j = k.c.job("/api/autoload/toggle", {"id": "ftpsrv", "on": False})
    check(j["state"] == "done" and not os.path.exists(copy) and "kstuff-ng" not in k.list(), "a missing copy is not replaced by an untested one %s %r" % (j, k.list()))
    k.close()


def outside_autoloader(binary):
    k = Console(binary, settle=60)
    blob = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng.elf\n!3000\nps5-tools.elf\n", files={"kstuff-ng.elf": blob})
    write(k.path("kstuff.loaded"), "1")
    k.start()
    s = k.state()
    check([x["via"] for x in s["loads"]] == ["autoloader"], "kstuff loaded by another autoloader is watched %s" % s["loads"])
    check(k.c.source("kstuff-ng")["loaded"] is True, "and shown as loaded")
    k.die()
    write(k.path("kstuff.loaded"), "0")
    k.next_boot()
    k.start()
    check(k.notice()["kind"] == "crash" and k.list() == "ps5-tools.elf\n", "a crash after PS5-Tools started is handled")
    k.c.job("/api/guard", {"action": "restore"})
    k.close()

    k = Console(binary, settle=60)
    k.boot = int(time.time()) - 3000
    k.events = ["%s Boot up (b)" % stamp(k.boot)]
    write(k.path("boot.time"), str(k.boot))
    k.lists("kstuff-ng.elf\n!3000\nps5-tools.elf\n", files={"kstuff-ng.elf": blob})
    k.next_boot(gap=400)
    k.start()
    check(k.notice() is None, "nothing is suspected without a record of earlier boots")
    k.die()
    k.next_boot("Shutdown", gap=1000)
    k.events.insert(-1, "%s Boot up (b)" % stamp(k.boot - 200))
    k.vshlog("\n".join(k.events) + "\n")
    k.start()
    n = k.notice()
    check(n["kind"] == "suspect" and n["id"] == "kstuff-ng" and n["removed"] is False, "a boot that died before PS5-Tools started is reported %s" % n)
    check("kstuff-ng.elf" in k.list(), "but nothing is removed on a guess")
    j = k.c.job("/api/guard", {"action": "remove"})
    check(j["state"] == "done" and k.list() == "ps5-tools.elf\n" and k.notice() is None, "the user can take it off %s" % j)
    k.close()

    k = Console(binary, settle=60)
    k.boot = int(time.time()) - 3000
    k.events = ["%s Boot up (b)" % stamp(k.boot)]
    write(k.path("boot.time"), str(k.boot))
    k.lists("kstuff-ng.elf\n", files={"kstuff-ng.elf": blob})
    k.start()
    k.die()
    for i in range(2):
        k.next_boot("Shutdown", gap=700)
        k.events.insert(-1, "%s Boot up (b)" % stamp(k.boot - 200))
        k.vshlog("\n".join(k.events) + "\n")
        k.start()
        check((k.notice() is not None) == (i == 0), "keeping a version stops the question for it (%d)" % i)
        if i == 0:
            check(k.c.job("/api/guard", {"action": "dismiss"})["state"] == "done" and k.list() == "kstuff-ng.elf\n", "kept")
        k.die()
    k.close()


def payload_manager(binary):
    k = Console(binary, settle=60)
    k.payload("kstuff-ng", "ng1")
    k.lists("pldmgr.elf\n")
    PM.on = True
    PM.config = {"AUTOLOAD_ENABLED": True, "AUTOLOAD_LIST": "local/x.elf"}
    k.start()
    j = k.c.job("/api/autoload/toggle", {"id": "kstuff-ng", "on": True, "confirm": True})
    check(j["state"] == "done" and PM.config["AUTOLOAD_LIST"] == "local/kstuff-ng.elf,local/x.elf", "Payload Manager list used %s" % PM.config)
    k.load()
    k.die()
    k.next_boot()
    k.start()
    end = time.time() + 20
    while "kstuff" in PM.config["AUTOLOAD_LIST"] and time.time() < end:
        time.sleep(0.2)
    check(PM.config["AUTOLOAD_LIST"] == "local/x.elf" and k.notice()["removed"] is True, "Payload Manager list cleaned after a crash %s" % PM.config)
    time.sleep(0.5)
    j = k.c.job("/api/guard", {"action": "restore"})
    check(j["state"] == "done" and PM.config["AUTOLOAD_LIST"].startswith("local/kstuff-ng.elf"), "and put back %s %s" % (j, PM.config))
    PM.on = False
    k.close()


def boot_autoload(binary):
    k = Console(binary, settle=60)
    blob = k.payload("kstuff-ng", "ng1")
    k.lists("kstuff-ng.elf\nother.elf\n", files={"kstuff-ng.elf": blob, "other.elf": elf_blob("other")})
    k.start("--autoload")
    end = time.time() + 20
    while len(k.elf.received) < 2 and time.time() < end:
        time.sleep(0.2)
    check([x["via"] for x in k.state()["loads"]] == ["autoload"], "a load from the boot list is watched")
    k.die()
    k.next_boot()
    k.elf.received.clear()
    k.start("--autoload")
    end = time.time() + 20
    while not [x for x in k.elf.received if x == elf_blob("other")] and time.time() < end:
        time.sleep(0.2)
    time.sleep(1)
    check(blob not in k.elf.received and elf_blob("other") in k.elf.received and k.list() == "other.elf\n",
          "the crashed payload is gone from the list before the list is loaded")
    k.close()


def main():
    binary = os.path.abspath(sys.argv[1])
    for part in (crash_and_put_back, crash_then_edit, no_crash, broken_records, boot_list_gate, held_update, outside_autoloader, payload_manager, boot_autoload):
        part(binary)
    print("guard tests: %d passed" % PASS)


if __name__ == "__main__":
    main()
