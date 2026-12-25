#!/usr/bin/env python3
import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port
from e2e_pkg import package
from pc_sim import MANIFEST, Pc

PASS = 0
MB = 1 << 20


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def tree(root):
    out = {}
    for base, _, names in os.walk(root):
        for n in names:
            p = os.path.join(base, n)
            if n != MANIFEST:
                out[os.path.relpath(p, root)] = hashlib.sha256(open(p, "rb").read()).hexdigest()
    return out


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-moves-", dir=os.path.abspath("build"))
    root, games = os.path.join(work, "root"), os.path.join(work, "Game Folder")
    at = lambda *p: os.path.join(root, *p)
    for d in ("data/ps5-tools", "mnt/sandbox", "user/app/CUSA11111", "user/patch/CUSA11111", "user/addcont/CUSA11111/EXTRA", "user/app/PPSA22222", "user/app/PPSA33333"):
        os.makedirs(at(*d.split("/")))
    whole = package(at("user", "app", "CUSA11111", "app.pkg"), "CUSA11111", "Package Game", size=20 * MB + 5)
    package(at("user", "patch", "CUSA11111", "patch.pkg"), "CUSA11111", "Package Game", size=5 * MB, category="gp")
    package(at("user", "addcont", "CUSA11111", "EXTRA", "ac.pkg"), "CUSA11111", "Package Extra", size=4 * MB, category="ac")
    write(at("user", "home", "1000abcd", "savedata", "CUSA11111", "save.bin"), b"my save")
    rnd = random.Random(5)
    folder = at("data", "homebrew", "Folder Game [PPSA22222]")
    write(os.path.join(folder, "eboot.bin"), rnd.randbytes(3 * MB + 1))
    write(os.path.join(folder, "empty.dat"), b"")
    for i in range(60):
        write(os.path.join(folder, "assets", "level %d" % (i % 7), "part%d.bin" % i), rnd.randbytes(rnd.randrange(1, 200000)))
    write(os.path.join(folder, "assets", "größe.txt"), b"utf-8")
    write(at("user", "app", "PPSA22222", "mount.lnk"), b"/data/homebrew/Folder Game [PPSA22222]")
    write(at("data", "homebrew", "image.exfat"), rnd.randbytes(7 * MB))
    write(at("user", "app", "PPSA33333", "mount_img.lnk"), b"/data/homebrew/image.exfat\n")
    port = free_port()
    with open(at("data", "ps5-tools", "config.json"), "w") as f:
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
        scan = {g["title"]: g for g in c.job("/api/games/scan")["result"]["games"]}
        check([scan[t]["move"] for t in ("CUSA11111", "PPSA22222", "PPSA33333")] == ["package", "folder", "image"], "kinds %s" % scan)
        check(scan["PPSA33333"]["size"] > 7 * MB, "size counts the image")
        check(c.get("/api/pc/list") == {"pcs": []}, "no computers yet")
        pc = Pc("127.0.0.1", port, games)
        seen = c.get("/api/pc/list")["pcs"]
        check(len(seen) == 1 and seen[0]["name"] == "Test PC" and seen[0]["folders"][0]["name"] == "Games", "computer listed %s" % seen)

        before = tree(folder)
        j = pc.job("/api/games/store", {"title": "PPSA22222", "folder": "Games", "remove": False})
        check(j["state"] == "done" and not j["result"]["removed"], "folder game copied %s" % j)
        stored = [g for g in pc.games() if g["title"] == "PPSA22222"][0]
        check(tree(os.path.join(games, stored["key"])) == before and os.path.isdir(folder), "copy is identical, console copy kept")
        shutil.rmtree(os.path.join(games, stored["key"]))

        pc.break_copy = True
        j = pc.job("/api/games/store", {"title": "PPSA22222", "folder": "Games", "remove": True})
        check(j["error"] == "error.move_mismatch" and tree(folder) == before, "damaged copy keeps the console copy %s" % j)
        time.sleep(1)
        check(os.listdir(games) == [], "damaged copy removed %s" % os.listdir(games))
        pc.break_copy = False

        j = pc.job("/api/games/store", {"title": "PPSA22222", "folder": "Games", "remove": True})
        check(j["state"] == "done" and j["result"]["removed"], "folder game moved %s" % j)
        check(not os.path.exists(folder) and not os.path.exists(at("user", "app", "PPSA22222")), "space freed on the console")
        pc.hello()
        j = pc.job("/api/games/fetch", {"key": stored["key"]})
        check(j["state"] == "done" and tree(folder) == before, "folder game returned %s" % j)
        check(j["result"]["tile"] is False, "a missing tile is reported %s" % j)
        shutil.rmtree(folder)
        pc.deaf = 2
        j = pc.job("/api/games/fetch", {"key": stored["key"]})
        check(j["state"] == "done" and tree(folder) == before, "a request lost on the way is repeated %s" % j)
        check(pc.job("/api/games/fetch", {"key": stored["key"]})["error"] == "error.exists", "existing game not overwritten")

        image = open(at("data", "homebrew", "image.exfat"), "rb").read()
        j = pc.job("/api/games/store", {"title": "PPSA33333", "folder": "Games", "remove": True})
        check(j["state"] == "done" and not os.path.exists(at("data", "homebrew", "image.exfat")), "image game moved %s" % j)
        pc.hello()
        key = [g["key"] for g in pc.games() if g["title"] == "PPSA33333"][0]
        damaged = os.path.join(games, key, "image.exfat")
        with open(damaged, "r+b") as f:
            f.seek(5 * MB)
            f.write(b"\0\0\0\0rotten")
        j = pc.job("/api/games/fetch", {"key": key})
        check(j["error"] == "error.move_mismatch" and not os.path.exists(at("data", "homebrew", "image.exfat")), "damaged return refused %s" % j)
        write(damaged, image)
        j = pc.job("/api/games/fetch", {"key": key})
        check(j["state"] == "done" and open(at("data", "homebrew", "image.exfat"), "rb").read() == image, "image game returned %s" % j)

        os.makedirs(at("mnt", "sandbox", "CUSA11111_000"))
        j = pc.job("/api/games/store", {"title": "CUSA11111", "folder": "Games", "remove": True})
        check(j["error"] == "error.title_running", "running game stays %s" % j)
        os.rmdir(at("mnt", "sandbox", "CUSA11111_000"))
        j = pc.job("/api/games/store", {"title": "CUSA11111", "folder": "Games", "remove": True})
        check(j["state"] == "done" and not os.path.exists(at("user", "app", "CUSA11111")), "package game moved %s" % j)
        check(open(at("user", "home", "1000abcd", "savedata", "CUSA11111", "save.bin"), "rb").read() == b"my save", "save kept")
        pc.hello()
        key = [g["key"] for g in pc.games() if g["title"] == "CUSA11111"][0]
        check(sorted(tree(os.path.join(games, key))) == ["addcont/EXTRA/ac.pkg", "app.pkg", "patch/patch.pkg"], "game, update and add-on stored")
        pc.log.clear()
        j = pc.job("/api/games/fetch", {"key": key})
        check(j["state"] == "done" and pc.log.count(("serve", "file")) == 3, "package game returned %s %s" % (j, pc.log))

        loose = os.path.join(games, "Loose.pkg")
        whole = package(loose, "CUSA44444", "Loose Game")
        pc.hello()
        j = pc.job("/api/games/fetch", {"key": "Loose.pkg"})
        check(j["state"] == "done" and hashlib.sha256(open(at("user", "app", "CUSA44444", "app.pkg"), "rb").read()).hexdigest() == whole, "loose package installed %s" % j)

        evil = os.path.join(games, "Evil [PPSA66666]")
        write(os.path.join(evil, "x"), b"x" * 10)
        for bad in ({"source": "../../user"}, {"source": "ok", "rel": "../../escape"}, {"source": "ok", "rel": "/data/escape"}, {"source": ".hidden"}):
            json.dump({"title": "PPSA66666", "name": "Evil", "version": "", "type": "folder", "ps4": False, "source": bad["source"],
                       "files": [{"rel": bad.get("rel", "x"), "size": 10, "sha256": hashlib.sha256(b"x" * 10).hexdigest()}]}, open(os.path.join(evil, MANIFEST), "w"))
            pc.hello()
            j = pc.job("/api/games/fetch", {"key": "Evil [PPSA66666]"})
            check(j["error"] == "error.move_manifest", "unsafe path refused %s %s" % (bad, j))
        check(not os.path.exists(at("data", "escape")) and not os.path.exists(at("escape")), "nothing written outside")

        check(pc.job("/api/games/store", {"title": "PSTL00001", "folder": "Games"})["error"] in ("error.move_unsupported", "error.not_found"), "own tile stays")
        check(c.post("/api/games/store", {"pc": "nobody-computer-0001", "title": "CUSA44444"})[0] == 202, "unknown computer accepted as a job")
        time.sleep(1)
        check(c.post("/api/games/store", {"pc": "../bad", "title": "CUSA44444"})[0] == 400, "bad computer id refused")
        pc.stop = True
        check(proc.poll() is None, "server alive")
    except AssertionError as e:
        print("e2e_moves FAILED: %s (after %d checks)" % (e, PASS))
        return 1
    finally:
        proc.terminate()
        proc.wait(20)
    print("e2e_moves: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
