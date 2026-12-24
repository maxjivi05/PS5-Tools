#!/usr/bin/env python3
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import e2e
from e2e import DRIVE, Client, check, free_port, make_root

SAVE = ("savedata_prospero", "PPSA01234", "sdimg_SAVE0")


def shim(work):
    out = os.path.join(work, "low_space.so")
    subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", out, os.path.join(HERE, "low_space.c"), "-ldl"], check=True)
    return out


def tars(top):
    return sorted(os.path.join(b, n) for b, _, names in os.walk(top) for n in names if n.endswith(".tar"))


def member(data, name):
    with tarfile.open(fileobj=io.BytesIO(data)) as tf:
        return tf.extractfile(name).read()


def uploaded(j):
    return {x["title"] for x in j["result"]["uploaded"]}


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-space-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    u1 = make_root(root)
    save = os.path.join(u1, *SAVE)
    low, full = os.path.join(work, "low"), os.path.join(work, "full")
    mock_srv = ThreadingHTTPServer(("127.0.0.1", 0), e2e.Handler)
    threading.Thread(target=mock_srv.serve_forever, daemon=True).start()
    mock = "http://127.0.0.1:%d" % mock_srv.server_address[1]
    port = free_port()
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "keep_versions": 5, "gdrive_client_id": "test-id", "gdrive_client_secret": "test-secret"}, f)
    env = dict(os.environ, PS5T_ROOT=root, PS5T_GOOGLE_OAUTH=mock, PS5T_GOOGLE_API=mock, PS5T_GOOGLE_WEB_ID="web-id",
               PS5T_GOOGLE_WEB_SECRET="web-secret", PS5T_GITHUB_API=mock, PS5T_LAUNCHER_PORT=str(free_port()),
               LD_PRELOAD=shim(work), LOW_SPACE_FLAG=low, FULL_DRIVE_FLAG=full)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    try:
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)
        c.post("/api/cloud/link")
        for _ in range(50):
            if c.get("/api/cloud/status")["linked"]:
                break
            time.sleep(0.2)

        open(low, "w").close()
        want = open(save, "rb").read()
        j = c.job("/api/cloud/backup", {}, timeout=60)
        check(j["state"] == "done" and "PPSA01234" in uploaded(j), "a nearly full console still backs up to Google Drive %s" % j)
        got = [f for f in DRIVE.files.values() if f["name"].startswith("PPSA01234_")]
        check(len(got) == 1 and member(got[0]["data"], "/".join(SAVE)) == want, "the save sent directly is complete")
        check(os.listdir(os.path.join(root, "data", "ps5-tools", "tmp")) == [], "no copy left on the console")
        users = {u["name"]: u for u in c.job("/api/saves/scan")["result"]["users"]}
        uid = users["Max"]["id"]
        j = c.job("/api/cloud/restore", {"user": uid, "title": "PPSA01234", "file_id": got[0]["id"]}, timeout=60)
        check(j["state"] == "failed" and j["error"] == "error.no_space_console", "a restore names the console as full %s" % j)

        real_id = DRIVE.new_id
        touched = []

        def touch_during_upload():
            if not touched:
                touched.append(1)
                later = time.time() + 500
                os.utime(save, (later, later))
            return real_id()
        DRIVE.new_id = touch_during_upload
        before = len(DRIVE.files)
        j = c.job("/api/cloud/backup", {"force": True, "user": uid, "title": "PPSA01234"}, timeout=60)
        DRIVE.new_id = real_id
        check(touched and j["state"] == "done" and uploaded(j) == set() and len(j["result"]["skipped_running"]) == 1 and len(DRIVE.files) == before,
              "a save that changes while it is sent is left for the next run %s" % j)
        os.remove(low)
        j = c.job("/api/cloud/restore", {"user": uid, "title": "PPSA01234", "file_id": got[0]["id"]}, timeout=60)
        check(j["state"] == "done" and open(save, "rb").read() == want, "a backup sent directly restores %s" % j)

        DRIVE.quota = True
        j = c.job("/api/cloud/backup", {"force": True}, timeout=60)
        check(j["state"] == "failed" and j["error"] == "error.dest_full", "a full Google Drive is named as the full one %s" % j)
        DRIVE.quota = False

        usb0, usb1 = (os.path.join(root, "mnt", "usb%d" % i) for i in (0, 1))
        os.makedirs(usb0)
        os.makedirs(usb1)
        dest = {"type": "usb", "name": "Stick", "path": "/mnt/usb1/"}
        j = c.job("/api/backup/destinations/test", dest)
        check(j["state"] == "done" and os.listdir(usb0) == [] and os.listdir(usb1) == [], "the path of a drive is the drive itself %s" % j)
        ds = c.get("/api/backup/destinations")["destinations"]
        code, r = c.post("/api/backup/destinations", {"destinations": ds + [dest]})
        check(code == 200 and [d["type"] for d in r["destinations"]] == ["gdrive", "usb"], "USB added next to Google Drive %s" % r)
        usb = r["destinations"][1]
        j = c.job("/api/cloud/backup", {}, timeout=60)
        home = os.path.join(usb1, "PS5 Saves", "Max", "PPSA01234")
        check(j["state"] == "done" and len(tars(home)) == 1 and os.listdir(usb0) == [] and os.listdir(usb1) == ["PS5 Saves"],
              "backups land in PS5 Saves on the chosen drive, next to Google Drive %s" % j)
        j = c.job("/api/cloud/backup", {}, timeout=60)
        check(uploaded(j) == set(), "saves already on the drive are skipped %s" % j)

        shutil.rmtree(os.path.join(usb1, "PS5 Saves"))
        users = {u["name"]: u for u in c.job("/api/saves/scan")["result"]["users"]}
        check([t for t in users["Max"]["titles"] if t["title"] == "PPSA01234"][0]["changed"], "a save missing from the drive shows as not backed up")
        j = c.job("/api/cloud/backup", {}, timeout=60)
        check(len(tars(home)) == 1 and "PPSA01234" in uploaded(j), "an empty or different drive is filled again %s" % j)

        nested = os.path.join(usb1, "mnt", "usb1")
        os.makedirs(nested)
        os.rename(os.path.join(usb1, "PS5 Saves"), os.path.join(nested, "PS5 Saves"))
        j = c.job("/api/cloud/list", {"user": uid, "title": "PPSA01234", "dest": usb["id"]})
        check(j["state"] == "done" and len(j["result"]["items"]) == 1 and os.listdir(usb1) == ["PS5 Saves"],
              "backups an older version put in mnt/usb1 are found and moved %s" % j)
        j = c.job("/api/cloud/backup", {}, timeout=60)
        check(uploaded(j) == set(), "moved backups are not sent again %s" % j)

        os.makedirs(os.path.join(nested, "PS5 Saves"))
        open(os.path.join(nested, "PS5 Saves", "mine.txt"), "w").close()
        c.job("/api/cloud/backup", {}, timeout=60)
        check(os.path.isfile(os.path.join(nested, "PS5 Saves", "mine.txt")) and len(tars(home)) == 1, "nothing is moved over existing backups")
        shutil.rmtree(os.path.join(usb1, "mnt"))

        shutil.rmtree(usb1)
        j = c.job("/api/cloud/backup", {"force": True}, timeout=60)
        check(j["state"] == "done" and len(tars(os.path.join(usb0, "PS5 Saves", "Max", "PPSA01234"))) == 1 and not os.path.exists(os.path.join(usb0, "mnt")),
              "a drive that got another number is still used %s" % j)
        code, r = c.post("/api/backup/destinations", {"destinations": [dict(usb, path="/mnt/usb0/my backups")]})
        open(low, "w").close()
        j = c.job("/api/cloud/backup", {}, timeout=60)
        got = tars(os.path.join(usb0, "my backups", "PS5 Saves", "Max", "PPSA01234"))
        check(j["state"] == "done" and len(got) == 1 and member(open(got[0], "rb").read(), "/".join(SAVE)) == want,
              "a folder on the drive works, also with a nearly full console %s" % j)
        os.remove(low)
        open(full, "w").close()
        j = c.job("/api/cloud/backup", {"force": True}, timeout=60)
        check(j["state"] == "failed" and j["error"] == "error.dest_full" and tars(usb0) and
              not [n for b, _, names in os.walk(usb0) for n in names if n.endswith(".part")], "a full USB drive is named as the full one %s" % j)
        os.remove(full)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        log.close()
        mock_srv.shutdown()
    check(proc.returncode == 0, "clean shutdown")
    shutil.rmtree(work)
    print("e2e space: %d checks passed" % e2e.PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as ex:
        print("e2e space FAILED: %s (after %d checks)" % (ex, e2e.PASS))
        sys.exit(1)
