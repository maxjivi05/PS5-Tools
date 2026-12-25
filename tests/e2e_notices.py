#!/usr/bin/env python3
import io
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import zipfile

from e2e import Client, check, free_port, make_root
from pc_sim import Pc

MB = 1 << 20
MAIL, TOKEN = "someone@example.com", "ya29a0AfH6SMBx1234567890abcdefghijkl"


class SlowPc(Pc):
    fail = False

    def store(self, task):
        for part in (10, 30, 30, 30):
            self.report(task, state="working", done=task["size"] * part // 100, rate=task["size"] // 50)
            time.sleep(1.5)
        if self.fail:
            self.report(task, state="failed", error="no_space")
            return
        super().store(task)


class Server:
    def __init__(self, binary, root, port, log):
        self.log = log
        self.start = os.path.getsize(log) if os.path.exists(log) else 0
        with open(log, "a") as out:
            self.proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root, PS5T_LAUNCHER_PORT=str(free_port())), stdout=out, stderr=subprocess.STDOUT)
        self.port = port
        self.c = Client(port)
        for _ in range(100):
            try:
                self.c.get("/api/status")
                return
            except Exception:
                time.sleep(0.1)
        raise AssertionError("the server did not start")

    def notes(self):
        with open(self.log, encoding="utf-8", errors="replace") as fh:
            fh.seek(self.start)
            text = fh.read()
        return [part.split("\n[ps5-tools]")[0].strip() for part in text.split("notify: ")[1:]]

    def notes_of(self, word):
        return [n for n in self.notes() if word in n]

    def wait_note(self, words, seconds=15):
        for _ in range(seconds * 10):
            for n in self.notes():
                if all(w in n for w in words):
                    return n
            time.sleep(0.1)
        raise AssertionError("no notification with %s in %s" % (words, self.notes()))

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=30)

    def export(self):
        with urllib.request.urlopen("http://127.0.0.1:%d/api/debug/export" % self.port, timeout=30) as r:
            name = r.headers["Content-Disposition"]
            return name, zipfile.ZipFile(io.BytesIO(r.read()))


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fh:
        fh.write(text)


def debug_files(logs):
    return sorted(os.listdir(logs)) if os.path.isdir(logs) else []


def transfers(s, root, games):
    folder = os.path.join(root, "data", "homebrew", "PPSA22222")
    put(os.path.join(folder, "sce_sys", "param.json"), json.dumps({"titleId": "PPSA22222", "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": "Folder Game"}}}))
    with open(os.path.join(folder, "eboot.bin"), "wb") as fh:
        fh.write(os.urandom(12 * MB))
    app = os.path.join(root, "user", "app", "PPSA22222")
    put(os.path.join(app, "mount.lnk"), "/data/homebrew/PPSA22222")
    s.c.job("/api/games/scan")
    pc = SlowPc("127.0.0.1", s.port, games)
    want = {"title": "PPSA22222", "folder": "Games", "remove": False}
    j = pc.job("/api/games/store", want)
    check(j["state"] == "done", "slow copy finished %s" % j)
    seen = s.wait_note(["%", "MB of 12.0 MB", "/s", "s left"])
    check(" · " in seen and "\n" in seen, "progress has every fact: %r" % seen)
    done = s.wait_note(["is copied and checked", "12.0 MB", "on average"])
    check("%" not in done, "the end has no percent: %r" % done)
    count = len(s.notes_of("Folder Game"))
    shutil.rmtree(os.path.join(games, os.listdir(games)[0]))
    code, conf = s.c.post("/api/config", {"notify": {"transfers": False}})
    check(code == 200 and conf["notify"] == {"transfers": False, "backups": True, "payloads": True, "remote_play": True, "system": True}, "one type off, the rest stays %s" % conf)
    j = pc.job("/api/games/store", want)
    time.sleep(1)
    check(j["state"] == "done" and len(s.notes_of("Folder Game")) == count, "a type that is off shows nothing")
    shutil.rmtree(os.path.join(games, os.listdir(games)[0]))
    s.c.post("/api/config", {"notify": {"transfers": True}})
    pc.fail = True
    j = pc.job("/api/games/store", want)
    check(j["state"] == "failed", "the computer failed %s" % j)
    s.wait_note(["failed: "])
    pc.stop = True


def remote_play(s, root):
    state = os.path.join(root, "remoteplay.connected")
    put(state, "0")
    time.sleep(7)
    put(state, "1")
    time.sleep(7)
    check(s.notes_of("Remote Play") == [], "the console announces the start itself")
    put(state, "0")
    s.wait_note(["Remote Play ended"])
    s.c.post("/api/config", {"notify": {"remote_play": False}})
    count = len(s.notes_of("Remote Play"))
    put(state, "1")
    time.sleep(7)
    put(state, "0")
    time.sleep(7)
    check(len(s.notes_of("Remote Play")) == count, "Remote Play pop-ups can be turned off")


def rest_mode(s, root, klog, logs):
    path = os.path.join(logs, max(n for n in debug_files(logs) if n.startswith("debug-") and not n.endswith(".old.log")))

    def text():
        with open(path) as fh:
            return fh.read()

    kernel = os.open(klog, os.O_WRONLY)
    os.write(kernel, b"[SceSystemStateMgr] State Change: MAIN_ON_STANDBY\n")
    time.sleep(1)
    os.close(kernel)
    before = text()
    check(before.endswith("state rest mode: recording paused\n"), "recording pauses before rest mode %s" % before[-200:])
    held = [os.readlink("/proc/%d/fd/%s" % (s.proc.pid, n)) for n in os.listdir("/proc/%d/fd" % s.proc.pid) if os.path.lexists("/proc/%d/fd/%s" % (s.proc.pid, n))]
    check(path not in held, "the log is closed in rest mode %s" % held)
    kernel = os.open(klog, os.O_WRONLY)
    os.write(kernel, b"suspend rule violation\n[SceSystemStateMgr] State Change: SUSPEND_ON_GOING\n")
    time.sleep(1)
    os.close(kernel)
    s.c.post("/api/config", {"notify": {"payloads": False}})
    time.sleep(1)
    check(text() == before, "nothing is written in rest mode")
    s.proc.send_signal(signal.SIGSTOP)
    time.sleep(11)
    s.proc.send_signal(signal.SIGCONT)
    for _ in range(40):
        if "recording again" in text():
            break
        time.sleep(0.2)
    kernel = os.open(klog, os.O_WRONLY)
    os.write(kernel, b"after the wake\n")
    time.sleep(1)
    os.close(kernel)
    time.sleep(1)
    check(any("woke from rest mode" in l for l in s.c.get("/api/log")), "a short sleep counts as a wake too")
    check("recording again" in text() and "kernel after the wake" in text(), "recording goes on after rest mode %s" % text()[-300:])


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-notices-", dir=os.path.abspath("build"))
    root, log, games = (os.path.join(work, n) for n in ("root", "server.log", "games"))
    os.makedirs(games)
    make_root(root)
    port, data = free_port(), os.path.join(root, "data", "ps5-tools")
    logs = os.path.join(data, "logs")
    put(os.path.join(data, "config.json"), json.dumps({"http_port": port, "language": "en"}))
    put(os.path.join(root, "data", "ps5-tools-boot.log"), "1 pid=5 1.3.1 start /data/kstuff.elf\n")
    put(os.path.join(root, "system_data", "priv", "vshlog", "vshlog.0.txt"), "Thu, 10 Dec 2026 12:00:00 -0500 Boot up\0" + MAIL + "\0")
    klog = os.path.join(root, "dev", "klog")
    os.makedirs(os.path.dirname(klog), exist_ok=True)
    os.mkfifo(klog)
    s = None
    try:
        s = Server(binary, root, port, log)
        info = s.c.get("/api/debug")
        check(not info["enabled"] and not info["recording"] and info["count"] == 0 and info["keep"] == 5 and debug_files(logs) == [], "off until asked %s" % info)
        parts = [threading.Thread(target=transfers, args=(s, root, games)), threading.Thread(target=remote_play, args=(s, root))]
        errors = []
        threading.excepthook = lambda a: errors.append(a.exc_value)
        for p in parts:
            p.start()
        for p in parts:
            p.join()
        check(not errors, "threads: %s" % errors)

        code, _ = s.c.post("/api/config", {"debug_log": True})
        check(code == 200 and s.c.get("/api/debug")["recording"], "recording starts at once")
        kernel = os.open(klog, os.O_WRONLY)
        os.write(kernel, ("<118>[SceShellCore] game crashed for %s token=%s\n[ps5-tools] double\nlast words\n" % (MAIL, TOKEN)).encode())
        time.sleep(1)
        s.proc.kill()
        s.proc.wait()
        os.close(kernel)
        first = debug_files(logs)
        check(len(first) == 1, "one log %s" % first)
        with open(os.path.join(logs, first[0])) as fh:
            text = fh.read()
        check("kernel [SceShellCore] game crashed" in text and "kernel last words" in text, "the last lines survive a crash: %s" % text)
        check("double" not in text and "state firmware" in text and "state game=" in text and "state kernel log: device" in text, "own lines once, state recorded: %s" % text)

        for i in range(7):
            put(os.path.join(logs, "debug-2020010%d-000000.log" % (i + 1)), "old\n")
        put(os.path.join(logs, "debug-20200107-000000.old.log"), "older part\n")
        put(os.path.join(logs, "notes.txt"), "mine")
        s = Server(binary, root, port, log)
        info = s.c.get("/api/debug")
        names = debug_files(logs)
        check(info["recording"] and info["count"] == 5, "five kept %s" % info)
        check("debug-20200107-000000.old.log" in names and "debug-20200105-000000.log" in names and "debug-20200104-000000.log" not in names, "the oldest go first %s" % names)
        check("notes.txt" in names, "other files are left alone")

        put(os.path.join(root, "user", "home", "1000abcd", "username"), "VoyagerOne")
        kernel = os.open(klog, os.O_WRONLY)
        os.write(kernel, b"<6>hello VoyagerOne from 203.0.113.9\n")
        time.sleep(1)
        name, z = s.export()
        have = z.namelist()
        check("PS5-Tools-logs-" in name and name.endswith('.zip"') and z.testzip() is None, "zip name %s" % name)
        check({"info.txt", "ps5-tools.log", "starts.log", "console.log"} <= set(have) and sum(n.startswith("debug-") for n in have) == 6, "zip has every log %s" % have)
        everything = "\n".join(z.read(n).decode("utf-8", "replace") for n in have)
        check(MAIL not in everything and TOKEN not in everything and "VoyagerOne" not in everything and "203.0.113.9" not in everything, "private details removed")
        check("hello [user] from [ip]" in everything and "[email]" in everything and "start /data/kstuff.elf" in everything, "the rest stays")
        check(not os.path.exists(os.path.join(data, "logs-share")), "nothing left behind")
        os.close(kernel)
        time.sleep(1)

        kernel = os.open(klog, os.O_WRONLY)
        row = b"x" * 1000 + b"\n"
        end = time.time() + 20
        while time.time() < end and not any(n.endswith(".old.log") and "2020" not in n for n in debug_files(logs)):
            os.write(kernel, row * 60)
        os.close(kernel)
        big = [n for n in debug_files(logs) if "2020" not in n and n.endswith(".old.log")]
        check(len(big) == 1 and os.path.getsize(os.path.join(logs, big[0])) < 5 * MB, "a long log rolls over %s" % debug_files(logs))

        rest_mode(s, root, klog, logs)

        r = s.c.req("DELETE", "/api/debug")
        check(r[0] == 200 and s.c.get("/api/debug")["count"] == 1, "deleting starts a fresh log %s" % (r,))
        check([n for n in debug_files(logs) if not n.startswith("debug-")] == ["notes.txt"], "only logs are deleted")
        s.c.post("/api/config", {"debug_log": False})
        info = s.c.get("/api/debug")
        check(not info["recording"] and info["count"] == 1, "turning it off keeps the log %s" % info)

        check(s.c.post("/api/auth/account", {"user": "me", "password": "long enough 1"})[0] == 200, "account made")
        s.c.post("/api/config", {"web_auth": True})
        try:
            s.export()
            raise AssertionError("logs without signing in")
        except urllib.error.HTTPError as e:
            check(e.code == 401, "logs need the sign-in")
        s.stop()
        print("e2e_notices: ok")
    finally:
        if s and s.proc.poll() is None:
            s.proc.kill()
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
