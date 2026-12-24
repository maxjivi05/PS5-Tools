import getpass
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e2e
from e2e import Client, check, free_port, make_root

LOW = ""


def wait_port(port, timeout=20):
    import socket
    end = time.time() + timeout
    while time.time() < end:
        try:
            socket.create_connection(("127.0.0.1", port), 0.5).close()
            return True
        except OSError:
            time.sleep(0.2)
    return False


def start_samba(work, password):
    base = os.path.join(work, "samba")
    share = os.path.join(base, "share")
    for d in ("lock", "state", "cache", "private", "pid", "log", "share"):
        os.makedirs(os.path.join(base, d), exist_ok=True)
    port = free_port()
    user = getpass.getuser()
    conf = os.path.join(base, "smb.conf")
    with open(conf, "w") as f:
        f.write("\n".join([
            "[global]",
            "smb ports = %d" % port,
            "bind interfaces only = yes",
            "interfaces = 127.0.0.1",
            "lock directory = %s/lock" % base,
            "state directory = %s/state" % base,
            "cache directory = %s/cache" % base,
            "private dir = %s/private" % base,
            "pid directory = %s/pid" % base,
            "ncalrpc dir = %s/state/ncalrpc" % base,
            "log file = %s/log/smbd.log" % base,
            "log level = 2",
            "passdb backend = tdbsam:%s/private/passdb.tdb" % base,
            "server min protocol = SMB2_10",
            "load printers = no",
            "printing = bsd",
            "printcap name = /dev/null",
            "disable spoolss = yes",
            "map to guest = never",
            "server role = standalone server",
            "",
            "[saves]",
            "path = %s" % share,
            "read only = no",
            "",
        ]))
    pw = subprocess.run(["pdbedit", "-s", conf, "-a", "-u", user, "-t"], input=("%s\n%s\n" % (password, password)).encode(),
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    check(pw.returncode == 0, "samba user created: %s" % pw.stdout.decode(errors="replace"))
    log = open(os.path.join(base, "smbd.out"), "w")
    proc = subprocess.Popen(["smbd", "--foreground", "--no-process-group", "--debug-stdout", "-s", conf], stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                            start_new_session=True)
    out = os.path.join(base, "smbd.out")
    end = time.time() + 20
    while time.time() < end and "waiting for connections" not in open(out, errors="replace").read():
        time.sleep(0.2)
    if "waiting for connections" not in open(out, errors="replace").read():
        proc.terminate()
        log.close()
        raise AssertionError("smbd did not start: " + open(out, errors="replace").read()[-2000:])
    return proc, port, user, share


def start_nas(work, binary, user, password):
    root = os.path.join(work, "nas")
    sec = os.path.join(root, "data", "ps5-tools", "secure")
    os.makedirs(sec, mode=0o700)
    salt = os.urandom(16)
    h = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, 2000, 32)
    with open(os.path.join(sec, "auth.json"), "w") as f:
        json.dump({"user": user, "iterations": 2000, "salt": salt.hex(), "hash": h.hex()}, f)
    http, ftp, ssh = free_port(), free_port(), free_port()
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": http, "language": "en", "ftp_enabled": True, "ftp_port": ftp, "ssh_enabled": True, "ssh_port": ssh}, f)
    os.makedirs(os.path.join(root, "data", "homebrew", "PS5-Tools"))
    with open(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), "wb") as f:
        f.write(b"\x7fELF self")
    os.makedirs(os.path.join(root, "user", "home"))
    os.makedirs(os.path.join(root, "srv"))
    log = open(os.path.join(work, "nas.log"), "w")
    proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    check(wait_port(ftp) and wait_port(ssh), "NAS FTP and SFTP servers up")
    return proc, root, ftp, ssh


def find_tars(top):
    out = []
    for base, _, names in os.walk(top):
        out += [os.path.join(base, n) for n in names if n.endswith(".tar")]
    return sorted(out)


def low_space(c, u1, stored, label):
    for tar in find_tars(stored):
        os.remove(tar)
    open(LOW, "w").close()
    j = c.job("/api/cloud/backup", {"force": True}, timeout=120)
    os.remove(LOW)
    tars = [t for t in find_tars(stored) if "PPSA01234" in t]
    check(j["state"] == "done" and len(tars) == 1, "%s a nearly full console still backs up %s" % (label, j))
    with tarfile.open(tars[0]) as tf:
        got = tf.extractfile("savedata_prospero/PPSA01234/sdimg_SAVE0").read()
    check(got == open(os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0"), "rb").read(), "%s save sent directly is complete" % label)


def run_cycle(c, root, u1, dest, stored, label):
    code, r = c.post("/api/backup/destinations", {"destinations": [dest]})
    check(code == 200, "%s destination saved %s" % (label, r))
    d = r["destinations"][0]
    j = c.job("/api/backup/destinations/test", {"id": d["id"], "type": d["type"], "host": d["host"], "port": d["port"],
                                                 "share": d["share"], "path": d["path"], "user": d["user"]})
    check(j["state"] == "done", "%s test connection uses the stored password %s" % (label, j))
    j = c.job("/api/cloud/backup", {"force": True}, timeout=120)
    check(j["state"] == "done" and len(j["result"]["uploaded"]) >= 2, "%s backup uploaded %s" % (label, j))
    tars = find_tars(stored)
    names = [os.path.relpath(t, stored) for t in tars]
    check(any(n.startswith(os.path.join("ps5 backups", "PS5 Saves", "Max", "PPSA01234") + os.sep) for n in names), "%s layout %s" % (label, names))
    big = [t for t in tars if "PPSA01234" in t][0]
    with tarfile.open(big) as tf:
        check("savedata_prospero/PPSA01234/sdimg_SAVE0" in tf.getnames(), "%s archive contents" % label)
    check(not [n for n in os.listdir(os.path.dirname(big)) if n.endswith(".part")], "%s no partial files left" % label)
    j = c.job("/api/cloud/backup", {}, timeout=60)
    check(j["state"] == "done" and j["result"]["uploaded"] == [] and j["result"]["unchanged"] >= 2, "%s unchanged saves skipped %s" % (label, j["result"]))
    users = {u["name"]: u for u in c.job("/api/saves/scan")["result"]["users"]}
    hexid = users["Max"]["id"]
    title = [t for t in users["Max"]["titles"] if t["title"] == "PPSA01234"][0]
    check(title["backed_up"] > 0 and not title["changed"], "%s save shows as backed up %s" % (label, title))
    lst = c.job("/api/cloud/list", {"user": hexid, "title": "PPSA01234", "dest": d["id"]})
    items = [i for i in lst["result"]["items"] if not i["folder"]]
    check(lst["state"] == "done" and lst["result"]["dest"] == d["id"] and len(items) == 1 and items[0]["size"] == os.path.getsize(big),
          "%s versions listed %s" % (label, lst))
    save = os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0")
    before = open(save, "rb").read()
    with open(save, "wb") as f:
        f.write(b"changed")
    j = c.job("/api/cloud/restore", {"user": hexid, "title": "PPSA01234", "file_id": items[0]["id"], "dest": d["id"]}, timeout=120)
    check(j["state"] == "done" and open(save, "rb").read() == before, "%s restore brings the save back %s" % (label, j))
    j = c.job("/api/cloud/delete", {"file_id": items[0]["id"], "dest": d["id"]})
    check(j["state"] == "done" and not os.path.exists(big), "%s version deleted" % label)
    big_save = os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0")
    later = time.time() + 120
    os.utime(big_save, (later, later))
    j = c.job("/api/cloud/backup", {}, timeout=60)
    check(j["state"] == "done" and j["result"]["uploaded"] == [], "%s a save whose files were only touched is not uploaded again %s" % (label, j["result"]))
    users = {u["name"]: u for u in c.job("/api/saves/scan")["result"]["users"]}
    title = [t for t in users["Max"]["titles"] if t["title"] == "PPSA01234"][0]
    check(not title["changed"], "%s a touched save still shows as backed up %s" % (label, title))
    data = bytearray(open(big_save, "rb").read())
    data[100] ^= 0xFF
    open(big_save, "wb").write(bytes(data))
    os.utime(big_save, (later + 60, later + 60))
    j = c.job("/api/cloud/backup", {}, timeout=120)
    check(j["state"] == "done" and [x["title"] for x in j["result"]["uploaded"]] == ["PPSA01234"],
          "%s a same-size change in contents is still uploaded %s" % (label, j["result"]))
    low_space(c, u1, stored, label)
    for tar in find_tars(stored):
        os.remove(tar)
    return d


def main():
    global LOW
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-dests-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    u1 = make_root(root)
    port = free_port()
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "keep_versions": 2, "language": "en"}, f)
    samba, sport, suser, share = start_samba(work, "smb-pass-1")
    shim = os.path.join(work, "busy_rename.so")
    subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", shim, os.path.join(os.path.dirname(os.path.abspath(__file__)), "busy_rename.c"), "-ldl"],
                   check=True)
    space = os.path.join(work, "low_space.so")
    subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", space, os.path.join(os.path.dirname(os.path.abspath(__file__)), "low_space.c"), "-ldl"],
                   check=True)
    LOW = os.path.join(work, "low")
    busy_log = os.path.join(work, "busy.log")
    env = dict(os.environ, PS5T_ROOT=root, LD_PRELOAD=shim + " " + space, LOW_SPACE_FLAG=LOW, BUSY_RENAME_SUFFIX="/savedata_prospero/PPSA01234",
               BUSY_RENAME_FAILS="3", BUSY_RENAME_LOG=busy_log)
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
        ds = c.get("/api/backup/destinations")["destinations"]
        check([(d["type"], d["enabled"]) for d in ds] == [("gdrive", False)], "a fresh install does not back up to Google Drive until signed in %s" % ds)
        smb = {"type": "smb", "name": "NAS", "host": "127.0.0.1", "port": sport, "share": "saves", "path": "ps5 backups",
               "user": suser, "password": "smb-pass-1"}
        j = c.job("/api/backup/destinations/test", dict(smb, password="wrong"))
        check(j["state"] == "failed" and j["error"] == "error.login_failed", "SMB wrong password %s" % j)
        j = c.job("/api/backup/destinations/test", dict(smb, share="nope"))
        check(j["state"] == "failed" and j["error"] == "error.share_not_found", "SMB unknown share %s" % j)
        j = c.job("/api/backup/destinations/test", dict(smb, port=free_port()))
        check(j["state"] == "failed" and j["error"] == "error.server_unreachable", "SMB server down %s" % j)
        run_cycle(c, root, u1, smb, share, "SMB")
        check(os.path.isfile(busy_log) and open(busy_log).read().count("busy") == 3,
              "the first restore met a busy save folder three times and still went through")
        for addr, user in (("\\\\127.0.0.1\\saves\\ps5 backups", "WORKGROUP\\" + suser), ("smb://127.0.0.1/saves/ps5 backups", suser)):
            code, r = c.post("/api/backup/destinations", {"destinations": [dict(smb, host=addr, share="", path="", user=user)]})
            d = r["destinations"][0] if code == 200 else {}
            check(code == 200 and d["host"] == "127.0.0.1" and d["share"] == "saves" and d["path"] == "ps5 backups" and d["user"] == suser,
                  "share address %r is split into server, share and folder %s" % (addr, r))
            check(user == suser or d["domain"] == "WORKGROUP", "DOMAIN\\user is split %s" % d)
            j = c.job("/api/backup/destinations/test", dict(smb, host=addr, share="", path="", user=user))
            check(j["state"] == "done", "test connection accepts %r %s" % (addr, j))
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "gdrive", "enabled": True}, dict(smb)]})
        check(code == 200 and [d["type"] for d in r["destinations"]] == ["gdrive", "smb"] and not r["destinations"][0]["linked"],
              "Google Drive left on without signing in, plus SMB %s" % r["destinations"])
        sid = r["destinations"][1]["id"]
        for tar in find_tars(share):
            os.remove(tar)
        j = c.job("/api/cloud/backup", {"force": True}, timeout=120)
        check(j["state"] == "done" and len(j["result"]["uploaded"]) >= 2 and j["result"]["failed"] == []
              and [d["id"] for d in j["result"]["destinations"]] == [sid], "an unused Google Drive does not fail SMB backups %s" % j)
        check(not [x for x in c.get("/api/cloud/recent?limit=20")["recent"] if x["error"] == "error.not_linked"], "no not-linked entries in recent")
        users = {u["name"]: u for u in c.job("/api/saves/scan")["result"]["users"]}
        title = [t for t in users["Max"]["titles"] if t["title"] == "PPSA01234"][0]
        check(title["backed_up"] > 0 and not title["changed"], "scan counts only the destinations in use %s" % title)
        lst = c.job("/api/cloud/list", {"user": users["Max"]["id"], "title": "PPSA01234"})
        check(lst["state"] == "done" and lst["result"]["dest"] == sid, "browsing backups picks SMB, not Google Drive %s" % lst)
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "gdrive", "enabled": True}, dict(smb, id=sid, enabled=False)]})
        j = c.job("/api/cloud/backup", {"force": True}, timeout=60)
        check(j["state"] == "failed" and j["error"] == "error.not_linked", "with only Google Drive left, not signed in is still reported %s" % j)
        usb ={"type": "usb", "name": "Stick", "path": "ps5 backups"}
        j = c.job("/api/backup/destinations/test", usb)
        check(j["state"] == "failed" and j["error"] == "error.usb_missing", "USB without a drive %s" % j)
        stick = os.path.join(root, "mnt", "usb1")
        os.makedirs(stick)
        j = c.job("/api/backup/destinations/test", usb)
        check(j["state"] == "done", "USB drive found %s" % j)
        check(os.path.isdir(os.path.join(stick, "ps5 backups")), "USB folder created on the drive")
        run_cycle(c, root, u1, usb, stick, "USB")
        code, r = c.post("/api/backup/destinations", {"destinations": [dict(usb, path="../escape")]})
        check(code == 400, "USB path cannot leave the drive %s" % code)
        nas, nroot, ftp_port, ssh_port = start_nas(work, binary, "nasuser", "nas-pass-7")
        try:
            stored = os.path.join(nroot, "srv")
            ftp = {"type": "ftp", "name": "NAS FTP", "host": "127.0.0.1", "port": ftp_port, "path": "/srv/ps5 backups",
                   "user": "nasuser", "password": "nas-pass-7"}
            j = c.job("/api/backup/destinations/test", dict(ftp, password="nope"))
            check(j["state"] == "failed" and j["error"] == "error.login_failed", "FTP wrong password %s" % j)
            run_cycle(c, root, u1, ftp, stored, "FTP")
            sftp = {"type": "sftp", "name": "NAS SFTP", "host": "127.0.0.1", "port": ssh_port, "path": "srv/ps5 backups",
                    "user": "nasuser", "password": "nas-pass-7"}
            j = c.job("/api/backup/destinations/test", dict(sftp, password="nope"))
            check(j["state"] == "failed" and j["error"] == "error.login_failed", "SFTP wrong password %s" % j)
            j = c.job("/api/backup/destinations/test", sftp)
            keys = [n for n in os.listdir(os.path.join(root, "data", "ps5-tools", "secure")) if n.startswith("sftphk_")]
            check(j["state"] == "done" and keys == [], "testing an unsaved SFTP server does not remember its key %s %s" % (j, keys))
            run_cycle(c, root, u1, sftp, stored, "SFTP")
            down = {"type": "smb", "name": "Offline NAS", "host": "127.0.0.1", "port": free_port(), "share": "x", "user": "a", "password": "b"}
            code, r = c.post("/api/backup/destinations", {"destinations": [down, dict(smb), dict(ftp)]})
            check(code == 200 and [d["type"] for d in r["destinations"]] == ["smb", "smb", "ftp"], "three destinations in order")
            for t in find_tars(stored) + find_tars(share):
                os.remove(t)
            j = c.job("/api/cloud/backup", {"force": True}, timeout=180)
            dres = {d["id"]: d["error"] for d in j["result"]["destinations"]}
            ids = [d["id"] for d in r["destinations"]]
            check(j["state"] == "failed" and j["error"] == "error.server_unreachable" and dres[ids[0]] == "error.server_unreachable"
                  and dres[ids[1]] == "" and dres[ids[2]] == "", "an offline destination does not stop the others %s" % j)
            check(len(find_tars(share)) >= 3 and len(find_tars(stored)) >= 3, "the working destinations got every save")
            recent = c.get("/api/cloud/recent?limit=20")["recent"]
            check(any(x["dest"] == "Offline NAS" and x["error"] == "error.server_unreachable" for x in recent) and
                  any(x["dest"] == "NAS FTP" and not x["error"] for x in recent), "recent shows each destination")
            code, r = c.post("/api/backup/destinations", {"destinations": [dict(r["destinations"][1]), dict(r["destinations"][2], enabled=False)]})
            j = c.job("/api/cloud/backup", {}, timeout=120)
            check(j["state"] == "done" and j["result"]["uploaded"] == [], "disabled destinations are skipped and the rest are current %s" % j["result"])
            time.sleep(1.2)
            with open(os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0"), "ab") as f:
                f.write(b"more progress")
            smb_before, ftp_before = len(find_tars(share)), len(find_tars(stored))
            j = c.job("/api/cloud/backup", {}, timeout=120)
            check(j["state"] == "done" and [x["title"] for x in j["result"]["uploaded"]] == ["PPSA01234"] and len(find_tars(share)) == smb_before + 1
                  and len(find_tars(stored)) == ftp_before, "a changed save goes only to enabled destinations %s" % j["result"])
            code, r = c.post("/api/backup/destinations", {"destinations": [dict(r["destinations"][0]), dict(r["destinations"][1], enabled=True)]})
            time.sleep(1.2)
            j = c.job("/api/cloud/backup", {}, timeout=120)
            check(j["state"] == "done" and [x["title"] for x in j["result"]["uploaded"]] == ["PPSA01234"] and len(find_tars(share)) == smb_before + 1
                  and len(find_tars(stored)) == ftp_before + 1, "a re-enabled destination catches up without new copies elsewhere %s" % j["result"])
        finally:
            nas.terminate()
            nas.wait(timeout=10)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        log.close()
        samba.terminate()
        samba.wait(timeout=10)
    check(proc.returncode == 0, "clean shutdown")
    shutil.rmtree(work)
    print("e2e dests: %d checks passed" % e2e.PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as ex:
        print("e2e dests FAILED: %s (after %d checks)" % (ex, e2e.PASS))
        sys.exit(1)
