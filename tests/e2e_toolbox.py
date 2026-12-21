#!/usr/bin/env python3
import ftplib
import hashlib
import io
import json
import os
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request

USER = "maxtest"
PASSWORD = "correct-horse-9"
PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def wait_port(port, timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1).close()
            return True
        except OSError:
            time.sleep(0.1)
    return False


def wait_closed(port, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1).close()
            time.sleep(0.1)
        except OSError:
            return True
    return False


def api(port, method, path, body=None):
    data = json.dumps(body).encode() if body is not None else None
    r = urllib.request.Request("http://127.0.0.1:%d%s" % (port, path), data=data, method=method)
    r.add_header("X-PS5T", "1")
    if data is not None:
        r.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(r, timeout=30) as resp:
            return resp.status, json.loads(resp.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"null")


def write_account(root):
    sec = os.path.join(root, "data", "ps5-tools", "secure")
    os.makedirs(sec, mode=0o700)
    salt = os.urandom(16)
    it = 2000
    h = hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), salt, it, 32)
    with open(os.path.join(sec, "auth.json"), "w") as f:
        json.dump({"user": USER, "iterations": it, "salt": salt.hex(), "hash": h.hex()}, f)


def make_root(root, http_port, ftp_port, ssh_port):
    write_account(root)
    for parts in (("ps5-tools", "lossless", "Lossless.dll"), ("ps5-fg-ng", "lsfg4.ngp")):
        os.makedirs(os.path.join(root, "data", *parts[:-1]))
        with open(os.path.join(root, "data", *parts), "wb") as f:
            f.write(b"PRIVATE-DATA")
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": http_port, "language": "en", "ftp_enabled": True, "ftp_port": ftp_port,
                   "ssh_enabled": True, "ssh_port": ssh_port}, f)
    os.makedirs(os.path.join(root, "data", "homebrew", "PS5-Tools"))
    with open(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), "wb") as f:
        f.write(b"\x7fELF self")
    os.makedirs(os.path.join(root, "user", "home"))
    with open(os.path.join(root, "data", "hello.txt"), "w") as f:
        f.write("hello from the ps5\n")


def ftp_login(port, user=USER, pw=PASSWORD):
    f = ftplib.FTP()
    f.connect("127.0.0.1", port, timeout=20)
    f.login(user, pw)
    return f


def ftp_tests(root, port, work):
    f = ftplib.FTP()
    f.connect("127.0.0.1", port, timeout=20)
    check(f.getwelcome().startswith("220"), "ftp greeting")
    try:
        f.sendcmd("PWD")
        check(False, "command before login refused")
    except ftplib.error_perm as e:
        check(str(e).startswith("530"), "pre-login 530")
    t0 = time.time()
    try:
        f.login(USER, "wrong-password")
        check(False, "bad ftp password rejected")
    except ftplib.error_perm as e:
        check(str(e).startswith("530"), "bad password 530")
    check(time.time() - t0 >= 0.8, "failed login delayed")
    f.close()

    f = ftp_login(port)
    check(f.pwd() == "/", "ftp starts at /")
    feat = f.sendcmd("FEAT")
    check("MLST" in feat and "REST STREAM" in feat, "feat lists MLST and REST")
    f.mkd("/ftptest")
    f.cwd("/ftptest")
    check(f.pwd() == "/ftptest", "cwd works")
    data = os.urandom(3 * 1024 * 1024 + 77)
    f.storbinary("STOR big.bin", io.BytesIO(data))
    check(open(os.path.join(root, "ftptest", "big.bin"), "rb").read() == data, "upload bytes on disk")
    check(f.size("big.bin") == len(data), "SIZE")
    check(len(f.sendcmd("MDTM big.bin").split()[1]) == 14, "MDTM")
    out = io.BytesIO()
    f.retrbinary("RETR big.bin", out.write)
    check(out.getvalue() == data, "download bytes")
    out = io.BytesIO()
    f.retrbinary("RETR big.bin", out.write, rest=1000000)
    check(out.getvalue() == data[1000000:], "REST resume download")
    f.storbinary("STOR part.bin", io.BytesIO(data[:500000]))
    f.storbinary("STOR part.bin", io.BytesIO(data[500000:]), rest=500000)
    check(open(os.path.join(root, "ftptest", "part.bin"), "rb").read() == data, "REST resume upload")
    f.storbinary("APPE part.bin", io.BytesIO(b"tail"))
    check(f.size("part.bin") == len(data) + 4, "APPE appends")
    f.storbinary("STOR shrink.bin", io.BytesIO(b"A" * 1000))
    f.storbinary("STOR shrink.bin", io.BytesIO(b"B" * 100), rest=200)
    check(open(os.path.join(root, "ftptest", "shrink.bin"), "rb").read() == b"A" * 200 + b"B" * 100,
          "a resumed upload ends where the new data ends")
    f.storbinary("APPE fresh.bin", io.BytesIO(b"new"))
    check(open(os.path.join(root, "ftptest", "fresh.bin"), "rb").read() == b"new", "APPE creates a missing file")
    names = f.nlst()
    check("big.bin" in names and "part.bin" in names, "NLST %r" % names)
    lines = []
    f.retrlines("LIST", lines.append)
    check(any(l.startswith("-rw") and l.endswith(" big.bin") for l in lines), "LIST long format %r" % lines)
    facts = dict(f.mlsd())
    check(facts["big.bin"]["type"] == "file" and int(facts["big.bin"]["size"]) == len(data), "MLSD facts")
    check("type=file" in f.sendcmd("MLST big.bin"), "MLST")
    f.rename("big.bin", "renamed.bin")
    check(os.path.exists(os.path.join(root, "ftptest", "renamed.bin")), "rename")
    f.delete("renamed.bin")
    check(not os.path.exists(os.path.join(root, "ftptest", "renamed.bin")), "delete")
    f.set_pasv(False)
    check("part.bin" in f.nlst(), "active mode PORT listing")
    f.set_pasv(True)
    check(f.sendcmd("EPSV").startswith("229"), "EPSV reply")
    f.abort()
    f.mkd("sub")
    try:
        f.delete("sub")
        check(False, "DELE on directory refused")
    except ftplib.error_perm:
        check(True, "DELE on directory refused")
    f.storbinary("STOR sub/x.txt", io.BytesIO(b"x"))
    try:
        f.rmd("sub")
        check(False, "RMD non-empty refused")
    except ftplib.error_perm:
        check(True, "RMD non-empty refused")
    f.delete("sub/x.txt")
    f.rmd("sub")
    check(not os.path.exists(os.path.join(root, "ftptest", "sub")), "RMD empty dir")
    f.sendcmd("SITE CHMOD 600 part.bin")
    check(stat.S_IMODE(os.stat(os.path.join(root, "ftptest", "part.bin")).st_mode) == 0o600, "SITE CHMOD")

    for cmd in ("CWD /data/ps5-tools/secure", "SIZE /data/ps5-tools/secure/auth.json",
                "DELE /data/ps5-tools/secure/auth.json", "RNFR /data", "RNFR /data/ps5-tools",
                "MKD /data/ps5-tools/secure/x", "CWD /data/ps5-tools/lossless", "SIZE /data/ps5-tools/lossless/Lossless.dll",
                "SIZE /data/ps5-fg-ng/lsfg4.ngp"):
        try:
            f.sendcmd(cmd)
            check(False, "private refused: " + cmd)
        except ftplib.error_perm as e:
            check(str(e).startswith("550"), "private refused: " + cmd)
    try:
        f.retrbinary("RETR /data/ps5-tools/secure/auth.json", lambda b: None)
        check(False, "private RETR refused")
    except ftplib.error_perm:
        check(True, "private RETR refused")
    for path in ("/data/ps5-tools/lossless/Lossless.dll", "/data/ps5-fg-ng/lsfg4.ngp"):
        try:
            f.retrbinary("RETR " + path, lambda b: None)
            check(False, "RETR refused: " + path)
        except ftplib.error_perm:
            check(True, "RETR refused: " + path)
    check("lossless" not in f.nlst("/data/ps5-tools") and "lsfg4.ngp" not in f.nlst("/data/ps5-fg-ng"), "Lossless Scaling files hidden in listing")
    check("secure" not in f.nlst("/data/ps5-tools"), "private dir hidden in listing")
    check(os.path.exists(os.path.join(root, "data", "ps5-tools", "secure", "auth.json")), "auth file intact")

    os.makedirs(os.path.join(root, "user", "home", "10000000"), exist_ok=True)
    os.makedirs(os.path.join(root, "user", "app", "PPSA01234"), exist_ok=True)
    for cmd in ("SITE CHMOD 0 /user/home/10000000", "SITE CHMOD 000 /", "SITE CHMOD 644 /data",
                "SITE CHMOD 0 /ftptest/sub-none", "RNFR /user/app/PPSA01234"):
        try:
            f.sendcmd(cmd)
            check(False, "refused: " + cmd)
        except ftplib.error_perm as e:
            check(str(e).startswith("550"), "refused: " + cmd)
    try:
        f.storbinary("STOR /user/app/PPSA01234/eboot.bin", io.BytesIO(b"x"))
        check(False, "upload into game folder refused")
    except ftplib.error_perm:
        check(not os.path.exists(os.path.join(root, "user", "app", "PPSA01234", "eboot.bin")), "upload into game folder refused")
    keep = os.path.join(root, "ftptest", "keep.bin")
    with open(keep, "wb") as kf:
        kf.write(b"original")
    f.storbinary("STOR /ftptest/keep.bin", io.BytesIO(b"replaced"))
    check(open(keep, "rb").read() == b"replaced", "STOR replaces through a staged file")
    check(not [n for n in os.listdir(os.path.join(root, "ftptest")) if n.startswith(".ps5t-")], "no staging files left")
    host, dport = ftplib.parse227(f.sendcmd("PASV"))
    ds = socket.create_connection((host, dport))
    f.sock.sendall(b"STOR /ftptest/keep.bin\r\n")
    f.getresp()
    ds.sendall(b"par")
    time.sleep(0.3)
    f.sock.sendall(b"ABOR\r\n")
    time.sleep(0.3)
    try:
        ds.sendall(b"tial")
    except OSError:
        pass
    ds.close()
    f.sock.settimeout(5)
    for _ in range(2):
        try:
            f.getresp()
        except ftplib.all_errors:
            pass
    time.sleep(0.3)
    check(open(keep, "rb").read() == b"replaced", "aborted STOR never touches the original")
    check(not [n for n in os.listdir(os.path.join(root, "ftptest")) if n.startswith(".ps5t-")], "aborted STOR leaves no staging file")

    f.cwd("../../../../..")
    check(f.pwd() == "/", "cwd traversal clamps to /")
    f.storbinary("STOR ../../../escape.txt", io.BytesIO(b"esc"))
    check(os.path.exists(os.path.join(root, "escape.txt")), "traversal upload stays in root")
    check(not os.path.exists(os.path.join(work, "escape.txt")), "nothing written outside root")
    try:
        f.size("../../../../etc/passwd")
        check(False, "host file not reachable")
    except ftplib.error_perm:
        check(True, "host file not reachable")
    out = io.BytesIO()
    f.retrbinary("RETR ../../data/hello.txt", out.write)
    check(out.getvalue() == b"hello from the ps5\n", "traversal path maps into root")
    f.quit()


def sftp_pkt(t, payload=b""):
    body = bytes([t]) + payload
    return struct.pack(">I", len(body)) + body


def sftp_str(b):
    return struct.pack(">I", len(b)) + b


class RawSftp:
    def __init__(self, port):
        cmd = ssh_base(port) + ["ssh"] + ssh_opts(port, "-p") + ["-s", "%s@127.0.0.1" % USER, "sftp"]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def send(self, data):
        self.p.stdin.write(data)
        self.p.stdin.flush()

    def read_exact(self, n):
        out = b""
        while len(out) < n:
            b = self.p.stdout.read(n - len(out))
            if not b:
                return None
            out += b
        return out

    def recv(self):
        h = self.read_exact(4)
        if h is None:
            return None
        body = self.read_exact(struct.unpack(">I", h)[0])
        return body

    def init(self):
        self.send(sftp_pkt(1, struct.pack(">I", 3)))
        r = self.recv()
        return r is not None and r[0] == 2

    def close(self):
        try:
            self.p.stdin.close()
        except OSError:
            pass
        try:
            self.p.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()


def ftp_from(port, src, user=USER, pw=PASSWORD):
    f = ftplib.FTP(source_address=(src, 0))
    f.connect("127.0.0.1", port, timeout=20)
    try:
        f.login(user, pw)
        return f, None
    except ftplib.error_perm as e:
        f.close()
        return None, str(e)


def can_bind(addr):
    try:
        s = socket.socket()
        s.bind((addr, 0))
        s.close()
        return True
    except OSError:
        return False


def hardening_tests(root, ftp_port, ssh_port, work):
    idle = socket.create_connection(("127.0.0.1", ftp_port), timeout=60)
    idle_t0 = time.time()
    check(idle.recv(512).startswith(b"220"), "idle ftp greeting")

    src = "127.0.0.3" if can_bind("127.0.0.3") else "127.0.0.1"
    f = ftplib.FTP(source_address=(src, 0))
    f.connect("127.0.0.1", ftp_port, timeout=20)
    t0 = time.time()
    try:
        f.login(USER, PASSWORD + "x" * 3900)
        check(False, "very long ftp password rejected")
    except ftplib.error_perm as e:
        check(str(e).startswith("530") and time.time() - t0 < 3, "very long ftp password rejected quickly")
    f.close()

    f = ftp_login(ftp_port)
    keep = os.path.join(root, "data", "keep.txt")
    with open(keep, "wb") as fh:
        fh.write(b"precious contents")
    f.voidcmd("TYPE I")
    host, dport = ftplib.parse227(f.sendcmd("PASV"))
    f.putcmd("STOR /data/keep.txt")
    resp = f.getresp()
    check(resp.startswith("150"), "STOR waits for data %r" % resp)
    time.sleep(0.3)
    check(open(keep, "rb").read() == b"precious contents", "STOR does not truncate before data arrives")
    d = socket.create_connection((host, dport), timeout=20)
    d.sendall(b"new")
    d.close()
    check(f.voidresp().startswith("226"), "STOR completes")
    check(open(keep, "rb").read() == b"new", "STOR replaced the file")
    host, dport = ftplib.parse227(f.sendcmd("PASV"))
    f.putcmd("STOR /data/keep.txt")
    f.getresp()
    socket.create_connection((host, dport), timeout=20).close()
    f.voidresp()
    check(open(keep, "rb").read() == b"", "empty STOR truncates once connected")
    check(f.sendcmd("EPRT %1%127.0.0.1%40000%").startswith("200"), "EPRT with % delimiter")
    check(f.sendcmd("EPRT !1!127.0.0.1!40001!").startswith("200"), "EPRT with ! delimiter")
    for bad in ("EPRT 1|1|127.0.0.1|40000|", "EPRT |1|127.0.0.1|40000", "EPRT |1|127.0.0.1|40000|x",
                "EPRT |1|127.0.0.1|4x0|", "EPRT "):
        try:
            f.sendcmd(bad)
            check(False, "bad EPRT refused: " + bad)
        except ftplib.error_perm as e:
            check(str(e).startswith("501"), "bad EPRT refused: %s %s" % (bad, e))
    fifo = os.path.join(root, "data", "ftp.fifo")
    os.mkfifo(fifo)
    f.set_pasv(True)
    t0 = time.time()
    try:
        f.retrbinary("RETR /data/ftp.fifo", lambda b: None)
        check(False, "RETR of a FIFO refused")
    except ftplib.error_perm as e:
        check(str(e).startswith("550") and time.time() - t0 < 5, "RETR of a FIFO refused without blocking")
    try:
        f.storbinary("STOR /data/ftp.fifo", io.BytesIO(b"x"))
        check(False, "STOR onto a FIFO refused")
    except ftplib.error_perm as e:
        check(str(e).startswith("550"), "STOR onto a FIFO refused")
    f.quit()

    r = ssh_exec(ssh_port, "cat /data/ftp.fifo; echo done")
    check(b"not a regular file" in r.stderr + r.stdout and b"done" in r.stdout, "shell cat of a FIFO refused %r" % (r.stderr,))
    os.unlink(fifo)

    base = os.path.join(root, "data", "deep")
    depth = min(450, (1000 - len(base)) // 2)
    os.makedirs(os.path.join(base, *(["d"] * depth)))
    r = ssh_exec(ssh_port, "rm -r /data/deep")
    check(r.returncode == 0 and not os.path.exists(base), "rm -r of a %d-level tree %r" % (depth, r.stderr))
    os.makedirs(os.path.join(root, "data", "lnk", "inner"))
    outside = os.path.join(work, "outside")
    os.makedirs(outside)
    with open(os.path.join(outside, "keep"), "w") as fh:
        fh.write("k")
    os.symlink(outside, os.path.join(root, "data", "lnk", "inner", "out"))
    r = ssh_exec(ssh_port, "rm -r /data/lnk")
    check(r.returncode == 0 and not os.path.lexists(os.path.join(root, "data", "lnk")), "rm -r removes symlinks")
    check(os.path.isfile(os.path.join(outside, "keep")), "rm -r never follows symlinks")

    raw = RawSftp(ssh_port)
    check(raw.init(), "raw sftp version")
    raw.send(struct.pack(">I", 0) + sftp_pkt(1, struct.pack(">I", 3)))
    check(raw.recv() is None, "zero-length sftp packet closes the session")
    raw.close()
    raw = RawSftp(ssh_port)
    check(raw.init(), "raw sftp version again")
    raw.send(struct.pack(">I", 3) + b"\x03\x00\x00")
    check(raw.recv() is None, "short sftp packet closes the session")
    raw.close()
    check(ssh_exec(ssh_port, "pwd").returncode == 0, "ssh alive after malformed sftp packets")

    app = os.path.join(root, "data", "append.txt")
    with open(app, "wb") as fh:
        fh.write(b"start-")
    raw = RawSftp(ssh_port)
    check(raw.init(), "raw sftp for append")
    raw.send(sftp_pkt(3, struct.pack(">I", 1) + sftp_str(b"/data/append.txt") + struct.pack(">II", 0x02 | 0x04, 0)))
    r = raw.recv()
    check(r is not None and r[0] == 102, "append open handle")
    handle = r[9:9 + struct.unpack(">I", r[5:9])[0]]
    raw.send(sftp_pkt(6, struct.pack(">I", 2) + sftp_str(handle) + struct.pack(">Q", 0) + sftp_str(b"end")))
    r = raw.recv()
    check(r is not None and r[0] == 101 and struct.unpack(">I", r[5:9])[0] == 0, "append write ok")
    raw.send(sftp_pkt(4, struct.pack(">I", 3) + sftp_str(handle)))
    raw.recv()
    raw.close()
    check(open(app, "rb").read() == b"start-end", "SSH_FXF_APPEND appends %r" % open(app, "rb").read())

    if can_bind("127.0.0.2"):
        for _ in range(2):
            ff = ftplib.FTP(source_address=("127.0.0.2", 0))
            ff.connect("127.0.0.1", ftp_port, timeout=20)
            for _ in range(3):
                try:
                    ff.login(USER, "wrong-password")
                except (ftplib.error_perm, ftplib.error_temp, EOFError, OSError):
                    pass
            ff.close()
        ff, err = ftp_from(ftp_port, "127.0.0.2")
        check(ff is None and err.startswith("530"), "attacker address locked out %r" % err)
        ff, err = ftp_from(ftp_port, "127.0.0.1")
        check(ff is not None, "other addresses unaffected by the lockout %r" % err)
        ff.quit()
        check(ssh_exec(ssh_port, "pwd").returncode == 0, "ssh unaffected by another address's lockout")
    else:
        print("e2e_toolbox: 127.0.0.2 not bindable, per-address lockout check skipped")

    rest = 40 - (time.time() - idle_t0)
    idle.settimeout(max(rest, 1) + 5)
    got = b""
    try:
        while True:
            b = idle.recv(512)
            if not b:
                break
            got += b
    except socket.timeout:
        pass
    idle.close()
    el = time.time() - idle_t0
    check(got.startswith(b"421") and el >= 25, "pre-login idle ftp client dropped (%r after %.1fs)" % (got, el))


def ssh_base(port, pw=PASSWORD):
    return ["sshpass", "-p", pw]


def ssh_opts(port, flag):
    return [flag, str(port), "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
            "-o", "PubkeyAuthentication=no", "-o", "PreferredAuthentications=password",
            "-o", "NumberOfPasswordPrompts=1", "-o", "ConnectTimeout=10", "-o", "LogLevel=ERROR"]


def run(cmd, timeout=60, stdin=None):
    return subprocess.run(cmd, capture_output=True, timeout=timeout, input=stdin)


def sftp(port, batch, work, pw=PASSWORD):
    bf = os.path.join(work, "batch.txt")
    with open(bf, "w") as f:
        f.write(batch)
    return run(ssh_base(port, pw) + ["sftp"] + ssh_opts(port, "-P") + ["-o", "BatchMode=no", "-b", bf, "%s@127.0.0.1" % USER])


def ssh_exec(port, command, pw=PASSWORD):
    return run(ssh_base(port, pw) + ["ssh"] + ssh_opts(port, "-p") + ["%s@127.0.0.1" % USER, command])


def ssh_tests(root, port, work, http_port):
    local = os.path.join(work, "local.bin")
    data = os.urandom(2 * 1024 * 1024 + 333)
    with open(local, "wb") as f:
        f.write(data)
    down = os.path.join(work, "down.bin")
    r = sftp(port, "mkdir /sftptest\ncd /sftptest\nput %s up.bin\nget up.bin %s\nls -l\nrename up.bin moved.bin\n"
                   "ls\npwd\n" % (local, down), work)
    out = r.stdout.decode(errors="replace")
    check(r.returncode == 0, "sftp batch ok rc=%d %s %s" % (r.returncode, out, r.stderr))
    check(open(os.path.join(root, "sftptest", "moved.bin"), "rb").read() == data, "sftp put")
    check(open(down, "rb").read() == data, "sftp get")
    check("up.bin" in out and "moved.bin" in out, "sftp ls output")
    check("Remote working directory: /sftptest" in out, "sftp pwd is virtual")
    r = sftp(port, "cd /sftptest\nrm moved.bin\nmkdir inner\nrmdir inner\ncd /\nrmdir /sftptest\nls /data\n", work)
    out = r.stdout.decode(errors="replace")
    check(r.returncode == 0, "sftp rm/rmdir ok %s %s" % (out, r.stderr))
    check(not os.path.exists(os.path.join(root, "sftptest")), "sftp rmdir")
    check("hello.txt" in out, "sftp ls /data")
    r = sftp(port, "get /data/ps5-tools/secure/auth.json %s\n" % os.path.join(work, "stolen.json"), work)
    check(r.returncode != 0 and not os.path.exists(os.path.join(work, "stolen.json")), "sftp private get refused")
    r = sftp(port, "ls /data/ps5-tools\n", work)
    check(r.returncode == 0 and b"secure" not in r.stdout, "sftp private dir hidden")
    r = sftp(port, "rename /data /moved\n", work)
    check(r.returncode != 0 and os.path.isdir(os.path.join(root, "data")), "sftp rename of private parent refused")
    r = sftp(port, "cd ../../../..\npwd\nget ../../../../etc/hostname %s\n" % os.path.join(work, "h"), work)
    check(b"Remote working directory: /" in r.stdout and not os.path.exists(os.path.join(work, "h")),
          "sftp traversal clamps to root")

    r = ssh_exec(port, "ls /")
    out = r.stdout.decode(errors="replace")
    check(r.returncode == 0 and "data/" in out and "user/" in out, "ssh exec ls %r %r" % (out, r.stderr))
    r = ssh_exec(port, "pwd")
    check(r.returncode == 0 and r.stdout.decode().strip() == "/", "ssh exec pwd %d %r %r" % (r.returncode, r.stdout, r.stderr))
    r = ssh_exec(port, "cd /data; pwd; cat hello.txt; mkdir -p a/b; cp hello.txt a/b/c.txt; mv a/b/c.txt a/d.txt; ls a")
    out = r.stdout.decode()
    check(r.returncode == 0 and out.startswith("/data\nhello from the ps5\n") and "d.txt" in out, "ssh exec chain %r" % out)
    check(open(os.path.join(root, "data", "a", "d.txt")).read() == "hello from the ps5\n", "cp and mv")
    r = ssh_exec(port, "rm -r /data/a; ls /data")
    check(r.returncode == 0 and not os.path.exists(os.path.join(root, "data", "a")), "rm -r")
    r = ssh_exec(port, "rm -r /data")
    check(r.returncode == 1 and os.path.isdir(os.path.join(root, "data", "ps5-tools", "secure")), "rm -r over private refused")
    for path in ("/data/ps5-tools/lossless/Lossless.dll", "/data/ps5-fg-ng/lsfg4.ngp"):
        r = ssh_exec(port, "cat " + path)
        check(r.returncode == 1 and b"PRIVATE-DATA" not in r.stdout, "ssh cat refused: " + path)
        sftp(port, "get %s %s\n" % (path, os.path.join(work, "stolen.dll")), work)
        check(not os.path.exists(os.path.join(work, "stolen.dll")), "sftp get refused: " + path)
    r = ssh_exec(port, "cat /data/ps5-tools/secure/auth.json")
    check(r.returncode == 1 and b"hash" not in r.stdout, "ssh cat private refused")
    r = ssh_exec(port, "cd ../../..; pwd; df; uptime; uname -a; echo hi there")
    out = r.stdout.decode()
    check(r.returncode == 0 and out.startswith("/\n") and "Avail" in out and "up " in out and "PS5-Tools" in out
          and "hi there" in out, "ssh misc commands %r" % out)
    r = ssh_exec(port, "nosuchcmd")
    check(r.returncode == 127, "unknown command status %d" % r.returncode)
    r = run(ssh_base(port) + ["ssh"] + ssh_opts(port, "-p") + ["-tt", "%s@127.0.0.1" % USER],
            stdin=b"pwd\rcd /data\rls\rexit\r")
    out = r.stdout.decode(errors="replace")
    check("hello.txt" in out and "ps5:/data$" in out, "interactive shell %r" % out)

    r = ssh_exec(port, "ls", pw="bad-password")
    check(r.returncode != 0 and b"data" not in r.stdout, "ssh bad password rejected")

    keyfile = os.path.join(root, "data", "ps5-tools", "secure", "ssh_host_key")
    check(stat.S_IMODE(os.stat(keyfile).st_mode) == 0o600, "host key 0600")
    check(stat.S_IMODE(os.stat(os.path.dirname(keyfile)).st_mode) == 0o700, "secure dir 0700")
    code, st = api(http_port, "GET", "/api/toolbox")
    check(code == 200 and st["ssh"]["running"] and st["ftp"]["running"], "status running %r" % st)
    fp = st["ssh"]["fingerprint"]
    check(fp.startswith("SHA256:"), "fingerprint %r" % fp)
    ks = run(["ssh-keyscan", "-p", str(port), "-t", "ed25519", "127.0.0.1"], timeout=30)
    kg = run(["ssh-keygen", "-lf", "-"], stdin=ks.stdout, timeout=30)
    check(fp in kg.stdout.decode(), "fingerprint matches ssh-keygen %r %r" % (fp, kg.stdout))
    return fp


def parser_tests(root, ftp_port, ssh_port):
    victim = os.path.join(root, "data", "victim")
    os.makedirs(victim, exist_ok=True)
    f = ftp_login(ftp_port)
    try:
        f.sendcmd("RMD /data/victim" + "/." * 1100 + "/child")
        check(False, "overlong ftp path refused")
    except ftplib.error_perm as e:
        check(str(e).startswith("550"), "overlong ftp path 550 %s" % e)
    check(os.path.isdir(victim), "overlong ftp path not truncated onto its parent")
    f.quit()
    r = ssh_exec(ssh_port, "echo 'a;b' \"c;d\" e\\;f; echo next")
    check(r.returncode == 0 and r.stdout.decode() == "a;b c;d e;f\nnext\n", "quoted semicolons stay in one command %r" % r.stdout)
    r = ssh_exec(ssh_port, "rmdir /data/victim" + " " * 2100 + "/data/other")
    check(r.returncode == 2 and os.path.isdir(victim), "overlong exec command refused, not truncated %d %r" % (r.returncode, r.stdout))
    r = ssh_exec(ssh_port, "echo " + " ".join(str(i) for i in range(40)))
    check(r.returncode == 2 and b"too many arguments" in r.stdout, "too many arguments refused %r" % r.stdout)
    r = run(ssh_base(ssh_port) + ["ssh"] + ssh_opts(ssh_port, "-p") + ["-tt", "%s@127.0.0.1" % USER],
            stdin=b"rmdir /data/victim" + b" " * 2100 + b"x\rexit\r")
    check(b"command line too long" in r.stdout and os.path.isdir(victim), "overlong shell line refused %r" % r.stdout[-200:])
    os.rmdir(victim)


def system_tree(root):
    os.makedirs(os.path.join(root, "system", "lib"), exist_ok=True)
    with open(os.path.join(root, "system", "lib", "a.txt"), "w") as f:
        f.write("sys")
    os.makedirs(os.path.join(root, "dev"), exist_ok=True)
    fifo = os.path.join(root, "dev", "fake")
    if not os.path.exists(fifo):
        os.mkfifo(fifo)
    os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA00001_000"), exist_ok=True)
    os.makedirs(os.path.join(root, "user", "home", "10000000"), exist_ok=True)


def policy_tests(root, ftp_port, ssh_port):
    system_tree(root)
    f = ftp_login(ftp_port)
    for cmd in ("DELE /system/lib/a.txt", "MKD /system/x", "RMD /mnt/sandbox/PPSA00001_000", "RNFR /user/home/10000000",
                "RNFR /system/lib", "SITE CHMOD 600 /system/lib/a.txt", "RMD /mnt", "DELE /dev/fake"):
        try:
            f.sendcmd(cmd)
            check(False, "system path refused: " + cmd)
        except ftplib.error_perm as e:
            check(str(e).startswith("550"), "system path refused: " + cmd)
    try:
        f.storbinary("STOR /system/new.bin", io.BytesIO(b"x"))
        check(False, "STOR into /system refused")
    except ftplib.error_perm:
        check(not os.path.exists(os.path.join(root, "system", "new.bin")), "STOR into /system refused")
    t0 = time.time()
    try:
        f.retrbinary("RETR /dev/fake", lambda b: None)
        check(False, "RETR of a device node refused")
    except ftplib.error_perm:
        check(time.time() - t0 < 5, "RETR of a device node refused without blocking")
    got = []
    f.retrbinary("RETR /system/lib/a.txt", got.append)
    check(b"".join(got) == b"sys", "system files stay readable")
    f.quit()
    check(os.path.isfile(os.path.join(root, "system", "lib", "a.txt")), "system file intact after FTP")
    t0 = time.time()
    r = ssh_exec(ssh_port, "cat /dev/fake; rm /system/lib/a.txt; rm -r /mnt; rm -r /user/home; mkdir /system/x; "
                           "mv /system/lib /data/lib; cp /data/hello.txt /system/lib/b.txt; rmdir /mnt/sandbox/PPSA00001_000")
    err = (r.stdout + r.stderr).decode(errors="replace")
    check(time.time() - t0 < 20 and r.returncode != 0, "shell refuses system paths %r" % err)
    check("not a regular file" in err and err.count("permission denied") >= 6, "shell errors %r" % err)
    check(os.path.isfile(os.path.join(root, "system", "lib", "a.txt")) and os.path.isdir(os.path.join(root, "user", "home"))
          and os.path.isdir(os.path.join(root, "mnt", "sandbox", "PPSA00001_000"))
          and not os.path.exists(os.path.join(root, "system", "x"))
          and not os.path.exists(os.path.join(root, "system", "lib", "b.txt")), "system tree intact after shell")
    r = ssh_exec(ssh_port, "cat /system/lib/a.txt")
    out = r.stdout if isinstance(r.stdout, str) else r.stdout.decode()
    check(r.returncode == 0 and "sys" in out, "shell can still read system files")


def retry_tests(binary, work):
    root = os.path.join(work, "retry-root")
    http_port, ftp_port, ssh_port = free_port(), free_port(), free_port()
    make_root(root, http_port, ftp_port, ssh_port)
    hold = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    hold.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    hold.bind(("0.0.0.0", ftp_port))
    hold.listen(1)
    log = open(os.path.join(work, "retry.log"), "w")
    proc = subprocess.Popen([binary], env=dict(os.environ, PS5T_ROOT=root), stdout=log, stderr=subprocess.STDOUT)
    try:
        check(wait_port(http_port) and wait_port(ssh_port), "second instance up while FTP port is taken")
        code, st = api(http_port, "GET", "/api/toolbox")
        check(not st["ftp"]["running"] and st["ftp"]["error"] == "error.port_in_use", "FTP reports the busy port %r" % st)
        hold.close()
        ok = False
        end = time.time() + 20
        while time.time() < end and not ok:
            code, st = api(http_port, "GET", "/api/toolbox")
            ok = st["ftp"]["running"]
            time.sleep(0.5)
        check(ok, "FTP binds once the port is released")
        f = ftp_login(ftp_port)
        check(f.pwd() == "/", "FTP serves after the retry")
        f.quit()
        t0 = time.time()
        proc.terminate()
        proc.wait(timeout=20)
        check(proc.returncode == 0 and time.time() - t0 < 15, "orderly shutdown in %.1fs" % (time.time() - t0))
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        log.close()


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-tb-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    http_port, ftp_port, ssh_port = free_port(), free_port(), free_port()
    make_root(root, http_port, ftp_port, ssh_port)
    env = dict(os.environ, PS5T_ROOT=root)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    try:
        check(wait_port(ftp_port) and wait_port(ssh_port) and wait_port(http_port), "servers listening")
        ftp_tests(root, ftp_port, work)
        fp = ssh_tests(root, ssh_port, work, http_port)
        hardening_tests(root, ftp_port, ssh_port, work)
        policy_tests(root, ftp_port, ssh_port)
        parser_tests(root, ftp_port, ssh_port)

        new_ftp = free_port()
        code, _ = api(http_port, "POST", "/api/config", {"ftp_port": new_ftp, "ssh_enabled": False})
        check(code == 200, "config update %d" % code)
        check(wait_port(new_ftp) and wait_closed(ftp_port) and wait_closed(ssh_port), "reload rebinds and stops")
        code, st = api(http_port, "GET", "/api/toolbox")
        check(st["ftp"]["port"] == new_ftp and not st["ssh"]["running"], "status after reload %r" % st)
        f = ftp_login(new_ftp)
        check(f.pwd() == "/", "ftp on new port")
        f.quit()
        code, _ = api(http_port, "POST", "/api/config", {"ssh_enabled": True})
        check(code == 200 and wait_port(ssh_port), "ssh restarted")
        code, st = api(http_port, "GET", "/api/toolbox")
        check(st["ssh"]["fingerprint"] == fp, "host key reused")
        r = ssh_exec(ssh_port, "pwd")
        check(r.returncode == 0, "ssh after restart")
        conns = [ftp_login(new_ftp) for _ in range(2)]
        time.sleep(0.3)
        code, st = api(http_port, "GET", "/api/toolbox")
        check(st["ftp"]["clients"] == 2, "client count %r" % st)
        for c in conns:
            c.quit()
        fd_dir = "/proc/%d/fd" % proc.pid
        if os.path.isdir(fd_dir):
            time.sleep(0.5)
            before = len(os.listdir(fd_dir))
            for i in range(25):
                f = ftp_login(new_ftp)
                f.retrlines("LIST", lambda line: None)
                f.storbinary("STOR fdleak.bin", io.BytesIO(b"x" * 4096))
                f.retrbinary("RETR fdleak.bin", lambda b: None)
                f.delete("fdleak.bin")
                if i % 5 == 0:
                    f.close()
                else:
                    f.quit()
            for _ in range(5):
                ssh_exec(ssh_port, "pwd")
            time.sleep(1.5)
            after = len(os.listdir(fd_dir))
            check(after <= before + 1, "no descriptor leak across sessions (%d -> %d)" % (before, after))
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        log.close()
    check(proc.returncode == 0, "clean shutdown rc=%s" % proc.returncode)
    retry_tests(binary, work)
    shutil.rmtree(work)
    print("e2e_toolbox: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as e:
        print("e2e_toolbox FAILED: %s (after %d checks)" % (e, PASS))
        sys.exit(1)
