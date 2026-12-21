#!/usr/bin/env python3
import io
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.parse
import zipfile
from http.server import ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, Handler, DRIVE, GH, FOLDER, free_port, put_drive, elf_blob

PASS = 0


class SafetyHandler(Handler):
    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        m = re.match(r"/drive/v3/files/(\w+)$", u.path)
        if m and urllib.parse.parse_qs(u.query).get("fields") == ["size"]:
            with DRIVE.lock:
                f = DRIVE.files.get(m.group(1))
            if f and self.authed():
                return self.send(200, {"id": f["id"], "size": str(len(f["data"]))})
        return Handler.do_GET(self)


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def read(path):
    with open(path, "rb") as f:
        return f.read()


def save_tar(title, uid, members):
    buf = io.BytesIO()
    man = {"title": title, "files": len([m for m in members if m[1] is not None])}
    if uid:
        man["uid"] = uid
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        data = json.dumps(man).encode()
        ti = tarfile.TarInfo("ps5-tools-manifest.json")
        ti.size = len(data)
        tf.addfile(ti, io.BytesIO(data))
        for name, data, mode in members:
            ti = tarfile.TarInfo(name)
            ti.mode = mode
            if data is None:
                ti.type = tarfile.DIRTYPE
                tf.addfile(ti)
            else:
                ti.size = len(data)
                tf.addfile(ti, io.BytesIO(data))
    return buf.getvalue()


def psf(entries):
    keys = b""
    vals = b""
    table = b""
    for name, fmt, value, size in entries:
        table += struct.pack("<HHIII", len(keys), fmt, len(value), size, len(vals))
        keys += name.encode() + b"\0"
        vals += value + b"\0" * (size - len(value))
    while len(keys) % 4:
        keys += b"\0"
    ko = 20 + len(table)
    return b"\0PSF" + struct.pack("<IIII", 0x101, ko, ko + len(keys), len(entries)) + table + keys + vals


def save_sfo(user_id):
    params = bytes(range(4)) + struct.pack("<I", user_id) + bytes((i * 7) & 0xFF for i in range(1016))
    return psf([("ACCOUNT_ID", 0x0004, bytes.fromhex("efcdab8967452301"), 8), ("MAINTITLE", 0x0204, b"Test Save", 128),
                ("PARAMS", 0x0004, params, 1024), ("TITLE_ID", 0x0204, b"PPSA01234", 16)])


def params_user(data):
    _, ko, do, n = struct.unpack_from("<IIII", data, 4)
    for i in range(n):
        kr, _, used, _, dr = struct.unpack_from("<HHIII", data, 20 + i * 16)
        if data[ko + kr:data.index(b"\0", ko + kr)] == b"PARAMS":
            return struct.unpack_from("<I", data, do + dr + 4)[0], do + dr + 4
    return None, None


def leftovers(home):
    out = []
    for base in [home] + [os.path.join(home, r) for r in ("savedata_prospero", "savedata_prospero_meta", "savedata")]:
        if os.path.isdir(base):
            out += [os.path.join(base, n) for n in os.listdir(base) if n.startswith(".ps5t-")]
    return out


def make_root(root):
    home = os.path.join(root, "user", "home")
    u1 = os.path.join(home, "1eb71bbd")
    u2 = os.path.join(home, "20000001")
    for u, name in ((u1, "Max"), (u2, "Guest")):
        write(os.path.join(u, "username"), name.encode())
    write(os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0"), b"live-1234")
    sp = os.path.join(u1, "savedata_prospero")
    meta = os.path.join(u1, "savedata_prospero_meta")
    write(os.path.join(sp, ".ps5t-old-PPSA05678", "savedata_prospero", "PPSA05678", "sdimg_A"), b"original-A")
    write(os.path.join(meta, ".ps5t-old-PPSA05678", "savedata_prospero_meta", "user", "PPSA05678", "param.sfo"), b"orig-meta")
    write(os.path.join(meta, "user", "PPSA05678", "param.sfo"), b"new-meta")
    write(os.path.join(sp, ".ps5t-restore-PPSA05678", "savedata_prospero", "PPSA05678", "junk"), b"junk")
    write(os.path.join(sp, "PPSA05679", "sdimg_B"), b"new-B")
    write(os.path.join(sp, ".ps5t-old-PPSA05679", "savedata_prospero", "PPSA05679", "sdimg_B"), b"old-B")
    write(os.path.join(u1, ".ps5t-journal-PPSA05679"), b"commit")
    write(os.path.join(sp, ".ps5t-old-PPSA05680", "savedata_prospero", "PPSA05680", "sdimg_C"), b"original-C")
    os.makedirs(os.path.join(root, "mnt", "sandbox", "NPXS40000_000"))
    os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA05680_000"))
    os.makedirs(os.path.join(root, "user", "app", "PPSA01234"))
    write(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), b"\x7fELF self")
    os.makedirs(os.path.join(root, "data", "ps5_autoloader"))
    return u1


def strip(x):
    keys = ("id", "name", "type", "kind", "repo", "branch", "artifact", "asset", "member", "dest", "url", "prerelease",
            "auto_update")
    return {k: x[k] for k in keys if k in x}


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-safety-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    u1 = make_root(root)
    http = ThreadingHTTPServer(("127.0.0.1", 0), SafetyHandler)
    threading.Thread(target=http.serve_forever, daemon=True).start()
    elf = ElfSink()
    threading.Thread(target=elf.serve_forever, daemon=True).start()
    mock = "http://127.0.0.1:%d" % http.server_address[1]
    port = free_port()
    cfgdir = os.path.join(root, "data", "ps5-tools")
    os.makedirs(cfgdir)
    with open(os.path.join(cfgdir, "config.json"), "w") as f:
        json.dump({"http_port": port, "gdrive_client_id": "test-id", "gdrive_client_secret": "test-secret",
                   "elfldr_port": elf.server_address[1], "language": "en", "autoload_sync": True,
                   "autoload": [{"id": "kstuff", "delay_ms": 0}]}, f)
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr("evil.txt", b"evil")
    GH.extra["badfiles"] = ("b1", "pack.zip", buf.getvalue())
    with open(os.path.join(cfgdir, "payloads.json"), "w") as f:
        json.dump([{"id": "kstuff", "name": "kstuff", "type": "github", "repo": "test/kstuff", "asset": "kstuff*.elf"},
                   {"id": "badfiles", "name": "bad", "type": "github", "kind": "files", "repo": "test/badfiles",
                    "asset": "pack.zip", "member": "", "dest": "/user/app/PPSA01234"}], f)
    env = dict(os.environ, PS5T_ROOT=root, PS5T_GOOGLE_OAUTH=mock, PS5T_GOOGLE_API=mock, PS5T_GITHUB_API=mock)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    sp = os.path.join(u1, "savedata_prospero")
    try:
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)

        check(read(os.path.join(sp, "PPSA05678", "sdimg_A")) == b"original-A", "interrupted restore moved original back")
        check(read(os.path.join(u1, "savedata_prospero_meta", "user", "PPSA05678", "param.sfo")) == b"orig-meta",
              "partially placed folder rolled back to original")
        check(read(os.path.join(sp, "PPSA05679", "sdimg_B")) == b"new-B", "committed restore kept")
        left = leftovers(u1)
        check(left == [os.path.join(sp, ".ps5t-old-PPSA05680")], "work folders cleared except running title %s" % left)
        check(read(os.path.join(sp, ".ps5t-old-PPSA05680", "savedata_prospero", "PPSA05680", "sdimg_C")) == b"original-C",
              "running title recovery postponed")
        write(os.path.join(sp, ".ps5t-old-PPSA05681", "savedata_prospero", "PPSA05681", "sdimg_D"), b"original-D")
        write(os.path.join(sp, "PPSA05681", "sdimg_D"), b"half-restored-D")
        second = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        second.wait(timeout=60)
        check(second.returncode != 0 and read(os.path.join(sp, "PPSA05681", "sdimg_D")) == b"half-restored-D"
              and os.path.isdir(os.path.join(sp, ".ps5t-old-PPSA05681")), "a second copy leaves the running copy's restore alone")
        shutil.rmtree(os.path.join(sp, ".ps5t-old-PPSA05681"))
        shutil.rmtree(os.path.join(sp, "PPSA05681"))

        j = c.job("/api/payloads/update", {"id": "badfiles"})
        check(j["error"] == "error.dest_not_allowed", "install into app folder refused %s" % j)
        check(os.listdir(os.path.join(root, "user", "app", "PPSA01234")) == [], "app folder untouched")
        base = [strip(x) for x in c.get("/api/payloads")["sources"] if x["id"] == "kstuff"]
        for dest in ["/user/app/PPSA01234", "/system/etc", "/data/ps5-tools/secure", "/mnt/usb0/x",
                     "/user/home/../app/PPSA01234", "/user/patch/PPSA*", "/mnt/sandbox/x", "/"]:
            code, body = c.post("/api/payloads/sources", base + [{"id": "evil", "name": "e", "type": "github", "kind": "files",
                                                                 "repo": "test/pack", "asset": "pack.zip", "dest": dest}])
            check(code == 400 and body["error"] in ("error.dest_not_allowed", "error.invalid_source"),
                  "dest %s refused %s %s" % (dest, code, body))
        code, body = c.post("/api/payloads/sources", base + [{"id": "okpack", "name": "ok", "type": "github", "kind": "files",
                                                             "repo": "test/pack", "asset": "pack.zip",
                                                             "dest": "/user/download//OKAY0001/"}])
        ok = [x for x in body["sources"] if x["id"] == "okpack"] if code == 200 else []
        check(ok and ok[0]["dest"] == "/user/download/OKAY0001", "allowed dest saved normalised %s %s" % (code, body))
        check(c.source("kstuff")["kernel"], "kstuff marked as kernel payload")

        for _ in range(30):
            if c.get("/api/status")["elfldr"]:
                break
            time.sleep(0.5)
        GH.version = "v1.00"
        check(c.job("/api/payloads/update", {"id": "kstuff"})["state"] == "done", "kstuff downloaded")
        check(c.job("/api/autoload/setup", {"confirm": True})["state"] == "done", "autoload written")
        al = os.path.join(root, "data", "ps5_autoloader", "kstuff.elf")
        v1 = read(al)
        check(v1 == elf_blob("v1.00"), "autoload copy is v1.00")
        n = len(elf.received)
        j = c.job("/api/payloads/load", {"id": "kstuff"})
        time.sleep(0.3)
        check(j["state"] == "done" and len(elf.received) == n + 1, "first kernel load sent %s" % j)
        j = c.job("/api/payloads/load", {"id": "kstuff"})
        time.sleep(0.3)
        check(j["error"] == "error.already_loaded_this_boot" and len(elf.received) == n + 1, "second load refused %s" % j)
        rec = json.load(open(os.path.join(cfgdir, "kernel-loads.json")))
        check(rec["sent"] == ["kstuff"] and rec["boot"] > 0, "load recorded with boot time %s" % rec)
        GH.version = "v1.01"
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        check(j["state"] == "done" and j["result"]["autoload_held"] and not j["result"]["autoload_synced"] and not j["result"]["reboot"],
              "a kernel update that never ran here stays off the autoload list %s" % j)
        check(read(al) == v1 and c.get("/api/payloads")["autoload_held"] == ["kstuff"], "autoload keeps the previous version and says so")
        j = c.job("/api/payloads/rollback", {"id": "kstuff"})
        check(j["state"] == "done" and j["result"]["autoload_synced"] and j["result"]["reboot"] and not j["result"]["autoload_held"] and not j["result"]["reloaded"],
              "going back to the listed version asks for a console restart %s" % j)
        check(read(al) == v1 and c.get("/api/payloads")["autoload_held"] == [], "nothing held any more")
        check(c.get("/api/payloads")["restart"]["console"] is True, "console restart notice shown")
        check(json.load(open(os.path.join(cfgdir, "restart-pending.json")))["boot"] > 0, "console restart notice saved for this boot")

        code, r = c.post("/api/cloud/link")
        for _ in range(50):
            s = c.get("/api/cloud/status")
            if s["linked"]:
                break
            time.sleep(0.2)
        check(s["linked"], "drive linked")
        j = c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True})
        check(j["state"] == "done", "backup %s" % j)
        with DRIVE.lock:
            folder = [f for f in DRIVE.files.values() if f["name"] == "PPSA01234" and f["mimeType"] == FOLDER][0]["id"]
        save = os.path.join(sp, "PPSA01234", "sdimg_SAVE0")
        foreign = put_drive("PPSA01234_other.tar", folder, save_tar("PPSA01234", "20000001", [
            ("savedata_prospero/PPSA01234", None, 0o755), ("savedata_prospero/PPSA01234/sdimg_SAVE0", b"other", 0o644)]))
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": foreign})
        check(j["error"] == "error.save_other_user", "other user's backup refused %s" % j)
        check(read(save) == b"live-1234", "live save untouched by refused restore")
        kept_dir = os.path.join(cfgdir, "restore-backups")
        before = sorted(os.listdir(kept_dir)) if os.path.isdir(kept_dir) else []
        old_sfo, other_sfo = save_sfo(0x20000001), save_sfo(0x33333333)
        moved = put_drive("PPSA01234_reset.tar", folder, save_tar("PPSA01234", "20000001", [
            ("savedata_prospero/PPSA01234", None, 0o755), ("savedata_prospero/PPSA01234/sdimg_SAVE0", b"from-reset", 0o644),
            ("savedata_prospero_meta/user/PPSA01234", None, 0o755),
            ("savedata_prospero_meta/user/PPSA01234/sce_bu_SAVE0.sfo", old_sfo, 0o644),
            ("savedata_prospero_meta/user/PPSA01234/other.sfo", other_sfo, 0o644),
            ("savedata_prospero_meta/user/PPSA01234/note.bin", b"\x01\x00\x00\x20" * 8, 0o644)]))
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": moved})
        after = sorted(os.listdir(kept_dir)) if os.path.isdir(kept_dir) else []
        check(j["error"] == "error.save_other_user" and after == before and read(save) == b"live-1234",
              "a refused restore makes no safety copy %s %s" % (before, after))
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": moved, "other_user": True})
        meta_dir = os.path.join(u1, "savedata_prospero_meta", "user", "PPSA01234")
        got = read(os.path.join(meta_dir, "sce_bu_SAVE0.sfo"))
        uid_now, at = params_user(got)
        check(j["state"] == "done" and j["result"]["relinked"] == 1 and uid_now == 0x1EB71BBD,
              "a backup from before a reset is moved to this user's ID %s %s" % (j, uid_now and hex(uid_now)))
        check(got[:at] + got[at + 4:] == old_sfo[:at] + old_sfo[at + 4:], "only the user ID bytes of the .sfo change")
        check(read(os.path.join(meta_dir, "other.sfo")) == other_sfo, "an .sfo holding a different user ID is left alone")
        check(read(os.path.join(meta_dir, "note.bin")) == b"\x01\x00\x00\x20" * 8 and read(save) == b"from-reset",
              "game data and other files are restored unchanged")
        shutil.rmtree(meta_dir)
        own = put_drive("PPSA01234_own.tar", folder, save_tar("PPSA01234", "1EB71BBD", [
            ("savedata_prospero/PPSA01234", None, 0o750), ("savedata_prospero/PPSA01234/sdimg_SAVE0", b"restored", 0o600)]))
        os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA01234_000"))
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": own})
        check(j["error"] == "error.title_running", "running title refused %s" % j)
        os.rmdir(os.path.join(root, "mnt", "sandbox", "PPSA01234_000"))
        for i in range(6):
            if i:
                time.sleep(1.1)
            j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": own})
            check(j["state"] == "done", "own restore %d %s" % (i, j))
        check(read(save) == b"restored", "restored content")
        st = os.stat(save)
        check(stat.S_IMODE(st.st_mode) == 0o600 and st.st_uid == os.getuid(), "file mode and owner restored")
        check(stat.S_IMODE(os.stat(os.path.dirname(save)).st_mode) == 0o750, "folder mode restored")
        check(not leftovers(u1)[1:] and not os.path.exists(os.path.join(u1, ".ps5t-journal-PPSA01234")), "journal cleared")
        safety = [n for n in os.listdir(os.path.join(cfgdir, "restore-backups")) if n.startswith("1eb71bbd_PPSA01234_")]
        check(len(safety) == 5, "safety copies pruned to 5 %s" % safety)
        t0 = time.time()
        proc.terminate()
        proc.wait(timeout=25)
        check(time.time() - t0 < 25, "shutdown completes")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=10)
        log.close()
    print("e2e safety: %d checks passed" % PASS)


if __name__ == "__main__":
    main()
