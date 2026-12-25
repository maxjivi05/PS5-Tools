#!/usr/bin/env python3
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import ThreadingHTTPServer

from e2e import DRIVE, Client, Handler, check, free_port, make_root


class Server:
    def __init__(self, binary, root, port, mock, log, web=True):
        env = dict(os.environ, PS5T_ROOT=root, PS5T_GOOGLE_OAUTH=mock, PS5T_GOOGLE_API=mock, PS5T_GITHUB_API=mock,
                   PS5T_GOOGLE_WEB_ID="web-id" if web else "", PS5T_GOOGLE_WEB_SECRET="web-secret" if web else "",
                   PS5T_LAUNCHER_PORT=str(free_port()))
        self.start = os.path.getsize(log) if os.path.exists(log) else 0
        self.log = log
        with open(log, "a") as out:
            self.proc = subprocess.Popen([binary], env=env, stdout=out, stderr=subprocess.STDOUT)
        self.c = Client(port)
        for _ in range(100):
            try:
                self.c.get("/api/status")
                return
            except Exception:
                time.sleep(0.1)
        raise AssertionError("the server did not start")

    def cloud(self):
        return self.c.get("/api/cloud/status")

    def backup(self):
        return self.c.job("/api/cloud/backup", {"force": True}, timeout=60)

    def notes(self):
        with open(self.log, encoding="utf-8", errors="replace") as fh:
            fh.seek(self.start)
            return [line for line in fh if "notify: " in line]

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=20)


def edit(path, change):
    with open(path) as fh:
        data = json.load(fh)
    change(data)
    with open(path, "w") as fh:
        json.dump(data, fh)


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-health-", dir=os.path.abspath("build"))
    root, log = os.path.join(work, "root"), os.path.join(work, "server.log")
    make_root(root)
    http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=http.serve_forever, daemon=True).start()
    mock = "http://127.0.0.1:%d" % http.server_address[1]
    port = free_port()
    data = os.path.join(root, "data", "ps5-tools")
    token, failing = os.path.join(data, "secure", "gdrive.json"), os.path.join(data, "state", "backup-failing.json")
    os.makedirs(data)
    with open(os.path.join(data, "config.json"), "w") as fh:
        json.dump({"http_port": port, "language": "en", "gdrive_client_id": "", "gdrive_client_secret": ""}, fh)
    s = None
    try:
        s = Server(binary, root, port, mock, log)
        check(s.c.job("/api/cloud/link-code", {"code": "4/good"})["state"] == "done", "signed in from the phone")
        check(s.backup()["state"] == "done" and s.cloud()["failing_since"] == 0, "backup works")
        with open(token) as fh:
            kept = json.load(fh)
        check(kept["app_id"] == "web-id" and kept["app_secret"] == "web-secret", "the sign-in keeps the Google ID it belongs to")
        check("web-secret" not in json.dumps(s.c.get("/api/status")), "the kept secret is not exposed")
        s.stop()

        edit(token, lambda t: t.update(expires_at=0))
        DRIVE.refresh_clients = []
        s = Server(binary, root, port, mock, log, web=False)
        j = s.backup()
        check(j["state"] == "done" and DRIVE.refresh_clients == ["web-id"], "a build without the Google ID keeps backing up %s" % j)
        check(s.cloud()["configured"] and s.cloud()["linked"], "and still counts as signed in")
        s.stop()

        def old(t):
            t.update(expires_at=0)
            t.pop("app_id")
            t.pop("app_secret")

        edit(token, old)
        s = Server(binary, root, port, mock, log, web=False)
        j = s.backup()
        st = s.cloud()
        check(j["error"] == "error.google_id_missing" and st["failing_since"] > 0 and st["last_error"] == "error.google_id_missing",
              "an older sign-in without its ID fails with the reason %s" % j)
        check(any("Save backup failed: This version of PS5-Tools" in n for n in s.notes()), "the console says why %s" % s.notes())
        since = st["failing_since"]
        s.stop()

        s = Server(binary, root, port, mock, log)
        s.c.get("/api/cloud/recent")
        check(s.cloud()["failing_since"] == since and os.path.exists(failing), "the failure is remembered after a restart")
        check(s.backup()["state"] == "done", "the build with the ID backs up again")
        check(s.cloud()["failing_since"] == 0 and s.cloud()["last_error"] == "" and not os.path.exists(failing), "the failure is cleared")
        check(any("working again" in n for n in s.notes()), "the console says it works again %s" % s.notes())
        with open(token) as fh:
            check(json.load(fh)["app_id"] == "web-id", "an older sign-in gets its ID on the next refresh")

        os.makedirs(os.path.join(root, "mnt", "usb0"), exist_ok=True)
        code, _ = s.c.post("/api/backup/destinations", {"destinations": [{"type": "gdrive", "enabled": True},
                                                                       {"type": "usb", "name": "Stick", "path": "b", "enabled": True}]})
        check(code == 200, "a second destination next to Google Drive")
        s.stop()
        edit(token, lambda t: t.update(relink=True))
        s = Server(binary, root, port, mock, log)
        j = s.backup()
        check(j["error"] == "error.relink_required" and s.cloud()["failing_since"] > 0,
              "a lost Google sign-in is reported next to a working destination %s" % j)
    finally:
        if s and s.proc.poll() is None:
            s.stop()
        http.shutdown()
    shutil.rmtree(work)
    print("e2e_backup_health: passed")


if __name__ == "__main__":
    main()
