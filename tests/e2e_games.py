#!/usr/bin/env python3
import json
import os
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port

PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def sfo(title):
    keys = b"TITLE\0TITLE_ID\0"
    keys += b"\0" * (-len(keys) % 4)
    val1 = title.encode() + b"\0"
    val1 += b"\0" * (-len(val1) % 4)
    val2 = b"CUSA00001\0\0\0"
    n = 2
    key_start = 20 + n * 16
    data_start = key_start + len(keys)
    entries = struct.pack("<HHIII", 0, 0x0204, len(title) + 1, len(val1), 0)
    entries += struct.pack("<HHIII", 6, 0x0204, 10, len(val2), len(val1))
    head = b"\0PSF" + struct.pack("<IIII", 0x101, key_start, data_start, n)
    return head + entries + keys + val1 + val2


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def make_game(root, base, tid, name=None, ps4=False, size=1000):
    write(os.path.join(root, base, tid, "app.pkg"), b"x" * size)
    meta = os.path.join(root, "system_data", "priv", "appmeta", tid)
    if ps4:
        write(os.path.join(meta, "param.sfo"), sfo(name))
    elif name:
        write(os.path.join(meta, "param.json"), json.dumps({"localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}}).encode())


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-games-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    os.makedirs(os.path.join(root, "mnt", "sandbox"))
    make_game(root, "user/app", "PPSA01234", "Zeta Quest", size=4096)
    write(os.path.join(root, "user", "patch", "PPSA01234", "patch.pkg"), b"p" * 100)
    make_game(root, "user/app", "CUSA00001", "Alpha Racer", ps4=True, size=2000)
    make_game(root, "user/app", "PPSA05555", "Running Game")
    make_game(root, "mnt/ext1/user/app", "PPSA07777", "Far Away", size=10)
    make_game(root, "user/app", "NPXS40000", "System")
    make_game(root, "user/app", "PPSA08888", "Mounted Game")
    write(os.path.join(root, "user", "app", "PPSA08888", ".mounted"), b"")
    os.makedirs(os.path.join(root, "user", "app", "notatitle"))
    os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA05555_000"))
    os.makedirs(os.path.join(root, "mnt", "ext0"))
    port = free_port()
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "elfldr_port": free_port()}, f)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    try:
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)

        j = c.job("/api/games/scan")
        check(j["state"] == "done", "scan %s" % j.get("error"))
        r = j["result"]
        ids = [g["title"] for g in r["games"]]
        check(ids == ["CUSA00001", "PPSA07777", "PPSA08888", "PPSA05555", "PPSA01234"], "sorted by name, system and junk skipped: %s" % ids)
        g = {x["title"]: x for x in r["games"]}
        check(g["CUSA00001"]["name"] == "Alpha Racer" and g["CUSA00001"]["ps4"], "PS4 name from param.sfo")
        check(g["PPSA01234"]["name"] == "Zeta Quest" and not g["PPSA01234"]["ps4"], "PS5 name from param.json")
        check(g["PPSA01234"]["size"] == 4196, "size includes patch: %s" % g["PPSA01234"]["size"])
        check(g["PPSA07777"]["place"] == "m2" and g["PPSA01234"]["place"] == "internal", "storage place")
        check(g["PPSA05555"]["running"] and not g["PPSA01234"]["running"], "running flag")
        check(g["PPSA08888"]["mounted"] and not g["PPSA01234"]["mounted"], "mounted flag")
        places = [s["id"] for s in r["storage"]]
        check(places == ["internal", "m2"], "only mounted storage listed: %s" % places)

        code, body = c.post("/api/games/uninstall", {"title": "NPXS40000"})
        check(code == 400, "system app refused")
        code, body = c.post("/api/games/uninstall", {"title": "../../data"})
        check(code == 400, "bad title refused")
        j = c.job("/api/games/uninstall", {"title": "PPSA09999"})
        check(j["state"] == "failed" and j["error"] == "error.not_found", "missing title")
        j = c.job("/api/games/uninstall", {"title": "PPSA05555"})
        check(j["state"] == "failed" and j["error"] == "error.title_running", "running title refused")
        check(os.path.isdir(os.path.join(root, "user", "app", "PPSA05555")), "running title kept")

        j = c.job("/api/games/uninstall", {"title": "PPSA08888"})
        check(j["state"] == "failed" and j["error"] == "error.game_mounted", "mounted game refused")
        check(os.path.isdir(os.path.join(root, "user", "app", "PPSA08888")), "mounted game kept")

        write(os.path.join(root, "appinst.fail"), b"1")
        j = c.job("/api/games/uninstall", {"title": "PPSA01234"})
        check(j["state"] == "failed" and j["error"] == "error.uninstall_failed", "console error reported")
        check(os.path.isdir(os.path.join(root, "user", "app", "PPSA01234")), "nothing removed on failure")
        os.remove(os.path.join(root, "appinst.fail"))

        code, a = c.post("/api/games/uninstall", {"title": "PPSA01234"})
        code2, b = c.post("/api/games/uninstall", {"title": "PPSA07777"})
        check(code == 202 and code2 == 202 and a["job"] != b["job"], "two uninstalls are separate jobs")
        for jid in (a["job"], b["job"]):
            end = time.time() + 30
            while time.time() < end:
                st = c.get("/api/jobs?id=%d" % jid)
                if st["state"] in ("done", "failed"):
                    break
                time.sleep(0.1)
            check(st["state"] == "done" and st["result"]["removed"], "uninstall job %d %s" % (jid, st.get("error")))
        check(not os.path.exists(os.path.join(root, "user", "app", "PPSA01234")), "app removed")
        check(not os.path.exists(os.path.join(root, "user", "patch", "PPSA01234")), "patch removed")
        check(not os.path.exists(os.path.join(root, "mnt", "ext1", "user", "app", "PPSA07777")), "M.2 app removed")
        j = c.job("/api/games/scan")
        check([x["title"] for x in j["result"]["games"]] == ["CUSA00001", "PPSA08888", "PPSA05555"], "rescan after uninstall")

        make_game(root, "mnt/ext1/user/app", "PPSA07777", "Far Away", size=10)
        write(os.path.join(root, "mnt", "ext1", ".unmounted"), b"")
        j = c.job("/api/games/scan")
        check([s["id"] for s in j["result"]["storage"]] == ["internal"], "unmounted drive hidden")
        check("PPSA07777" not in [x["title"] for x in j["result"]["games"]], "games on unmounted drive hidden")
        os.remove(os.path.join(root, "mnt", "ext1", ".unmounted"))
        code, b = c.post("/api/fs/delete", {"paths": ["/user/app/CUSA00001"]})
        check(code == 400, "files delete of game folder refused")
        check(os.path.isdir(os.path.join(root, "user", "app", "CUSA00001")), "game folder kept after files delete")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        log.close()
    print("e2e games: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
