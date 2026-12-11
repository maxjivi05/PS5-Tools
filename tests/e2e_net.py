#!/usr/bin/env python3
import hashlib
import io
import json
import os
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.parse

USER = "nettest"
PASSWORD = "net-pass-1234"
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


class Resp:
    def __init__(self, status, headers, body):
        self.status = status
        self.headers = headers
        self.body = body

    def json(self):
        try:
            return json.loads(self.body or b"null")
        except ValueError:
            return None


def raw(port, data, timeout=15):
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    try:
        s.sendall(data)
        chunks = []
        while True:
            b = s.recv(65536)
            if not b:
                break
            chunks.append(b)
    finally:
        s.close()
    blob = b"".join(chunks)
    head, _, body = blob.partition(b"\r\n\r\n")
    lines = head.decode("latin-1").split("\r\n")
    status = int(lines[0].split()[1]) if lines and lines[0].startswith("HTTP/") else 0
    headers = {}
    for l in lines[1:]:
        k, _, v = l.partition(":")
        headers[k.strip().lower()] = v.strip()
    return Resp(status, headers, body)


def request(port, method, path, body=None, headers=None, host=None, csrf=True, length=True):
    data = body if isinstance(body, (bytes, type(None))) else json.dumps(body).encode()
    h = ["%s %s HTTP/1.1" % (method, path), "Host: %s" % (host if host is not None else "127.0.0.1:%d" % port),
         "Connection: close"]
    if csrf:
        h.append("X-PS5T: 1")
    if data is not None and length:
        h.append("Content-Length: %d" % len(data))
    for k, v in (headers or {}).items():
        h.append("%s: %s" % (k, v))
    return raw(port, ("\r\n".join(h) + "\r\n\r\n").encode("latin-1") + (data or b""))


def job(port, path, body, timeout=60):
    r = request(port, "POST", path, body)
    if r.status != 202:
        return r.status, r.json()
    jid = r.json()["job"]
    end = time.time() + timeout
    while time.time() < end:
        j = request(port, "GET", "/api/jobs?id=%d" % jid).json()
        if j and j["state"] in ("done", "failed", "cancelled"):
            return 202, j
        time.sleep(0.1)
    raise AssertionError("job timeout " + path)


def q(v):
    return urllib.parse.quote(v, safe="")


def write_account(root):
    sec = os.path.join(root, "data", "ps5-tools", "secure")
    os.makedirs(sec, mode=0o700)
    salt = os.urandom(16)
    it = 60000
    h = hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), salt, it, 32)
    with open(os.path.join(sec, "auth.json"), "w") as f:
        json.dump({"user": USER, "iterations": it, "salt": salt.hex(), "hash": h.hex()}, f)
    return os.path.join(sec, "auth.json")


def host_tests(port):
    for host, want in (("127.0.0.1:%d" % port, 200), ("127.0.0.1", 200), ("[::1]:%d" % port, 200), ("localhost:80", 200),
                       ("ps5.local", 200), ("PS5.LOCAL:12800", 200), ("ps5", 200), ("evil.example.com", 403),
                       ("1.2.3.4.nip.io:%d" % port, 403), ("evil.example.com:%d" % port, 403), (".local", 403),
                       ("[::1", 403), ("127.0.0.1:99x", 403)):
        r = request(port, "GET", "/api/auth", host=host)
        check(r.status == want, "Host %r -> %d (got %d)" % (host, want, r.status))
    r = request(port, "GET", "/api/auth", host="evil.example.com")
    check(r.json() == {"ok": False, "error": "error.forbidden"}, "rebinding rejection carries an error key")
    r = request(port, "GET", "/", host="evil.example.com")
    check(r.status == 200 and b"PS5-Tools" in r.body, "static page still served for any Host")
    r = raw(port, b"GET /api/auth HTTP/1.0\r\n\r\n")
    check(r.status == 200, "request without Host still served")


def header_tests(port):
    r = raw(port, b"GET /api/auth HTTP/1.1\r\nHost: 127.0.0.1\r\nX-A: a\x00b\r\n\r\n")
    check(r.status == 400, "NUL in headers rejected (%d)" % r.status)
    r = raw(port, b"GET /api/auth HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 1x\r\n\r\n")
    check(r.status == 400, "malformed Content-Length rejected (%d)" % r.status)
    t0 = time.time()
    s = socket.create_connection(("127.0.0.1", port), timeout=40)
    s.sendall(b"GET /api/auth HTTP/1.1\r\n")
    closed = False
    while time.time() - t0 < 35:
        try:
            s.sendall(b"X")
        except OSError:
            closed = True
            break
        s.settimeout(2)
        try:
            if s.recv(1) == b"":
                closed = True
                break
        except socket.timeout:
            pass
        except OSError:
            closed = True
            break
    s.close()
    el = time.time() - t0
    check(closed and 15 <= el <= 30, "slow header sender cut off at the deadline (%.1fs)" % el)


def login_tests(port, secure_file):
    t0 = time.time()
    r = request(port, "POST", "/api/auth/login", {"user": USER, "password": "x" * 200000})
    el = time.time() - t0
    check(r.status == 401 and el < 3, "huge password rejected quickly (%d, %.2fs)" % (r.status, el))
    r = request(port, "POST", "/api/auth/login", {"user": USER, "password": PASSWORD + "x" * 300})
    check(r.status == 401, "long password with right prefix rejected")
    r = request(port, "POST", "/api/auth/login", {"user": USER, "password": PASSWORD})
    check(r.status == 200, "right password accepted (%d)" % r.status)
    cookie = r.headers.get("set-cookie", "")
    tok = cookie.split(";")[0].split("=", 1)[1]
    check(len(tok) == 64, "session token issued")
    r = request(port, "GET", "/api/auth", headers={"Cookie": "ps5t_session=" + tok})
    check(r.json()["session"] is True, "session cookie accepted")
    r = request(port, "GET", "/api/auth", headers={"Cookie": "theme=dark; ps5t_session=" + tok})
    check(r.json()["session"] is True, "session cookie after another cookie accepted")
    r = request(port, "GET", "/api/auth", headers={"Cookie": "xps5t_session=" + tok})
    check(r.json()["session"] is False, "lookalike cookie name ignored")
    r = request(port, "GET", "/api/auth", headers={"Cookie": "ps5t_session=" + tok[:-1] + ("0" if tok[-1] != "0" else "1")})
    check(r.json()["session"] is False, "wrong token rejected")
    check(os.path.isfile(secure_file), "auth file intact")


def private_tests(port, root, secure_file):
    before = open(secure_file, "rb").read()
    attempts = [
        ("/api/fs/rename", {"from": "/data/ps5-tools", "to": "/data/pt2"}),
        ("/api/fs/rename", {"from": "/data/ps5-tools/secure", "to": "/data/s2"}),
        ("/api/fs/rename", {"from": "/data/hello.txt", "to": "/data/ps5-tools/secure/x"}),
        ("/api/fs/delete", {"paths": ["/data/ps5-tools"]}),
        ("/api/fs/delete", {"path": "/data"}),
        ("/api/fs/copy", {"paths": ["/data/ps5-tools"], "to": "/user"}),
        ("/api/fs/copy", {"path": "/data", "to": "/user"}),
        ("/api/fs/move", {"paths": ["/data/ps5-tools"], "to": "/user"}),
        ("/api/fs/compress", {"paths": ["/data/ps5-tools"], "to": "/user/leak.zip", "format": "zip"}),
        ("/api/fs/compress", {"paths": ["/data/hello.txt", "/data/ps5-tools"], "to": "/user/leak2.zip", "format": "zip"}),
    ]
    for path, body in attempts:
        r = request(port, "POST", path, body)
        check(r.status == 400, "private area refused: %s %s (%d)" % (path, body, r.status))
    check(not os.path.exists(os.path.join(root, "user", "leak.zip")), "no archive of the private area")
    check(not os.path.exists(os.path.join(root, "user", "ps5-tools")), "no copy of the private area")
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        for name, data in (("ps5-tools/secure/auth.json", b'{"user":"evil"}'), ("ps5-tools/note.txt", b"note"),
                           ("other/ok.txt", b"ok")):
            ti = tarfile.TarInfo(name)
            ti.size = len(data)
            t.addfile(ti, io.BytesIO(data))
    with open(os.path.join(root, "user", "evil.tar"), "wb") as f:
        f.write(buf.getvalue())
    code, j = job(port, "/api/fs/extract", {"path": "/user/evil.tar", "to": "/data"})
    check(code == 202 and j["state"] == "done", "extract into /data runs %r" % (j,))
    check(open(secure_file, "rb").read() == before, "extract never writes into the private area")
    check(open(os.path.join(root, "data", "other", "ok.txt"), "rb").read() == b"ok", "other entries extracted")
    check(open(os.path.join(root, "data", "ps5-tools", "note.txt"), "rb").read() == b"note", "entries beside it extracted")
    r = request(port, "POST", "/api/fs/extract", {"path": "/user/evil.tar", "to": "/data/ps5-tools/secure"})
    check(r.status == 400, "extract into the private dir refused")
    check(open(secure_file, "rb").read() == before, "auth file unchanged")


def job_tests(port, root):
    for i in range(3):
        with open(os.path.join(root, "data", "dup%d.txt" % i), "w") as f:
            f.write("dup")
    ids = []
    for i in range(3):
        r = request(port, "POST", "/api/fs/delete", {"path": "/data/dup%d.txt" % i})
        check(r.status == 202, "delete accepted")
        ids.append(r.json()["job"])
    check(len(set(ids)) == 3, "separate file operations are not merged %r" % ids)
    end = time.time() + 20
    while time.time() < end and any(os.path.exists(os.path.join(root, "data", "dup%d.txt" % i)) for i in range(3)):
        time.sleep(0.1)
    check(not any(os.path.exists(os.path.join(root, "data", "dup%d.txt" % i)) for i in range(3)), "every delete ran")


def move_tests(port, root, work):
    ext = None
    root_dev = os.stat(root).st_dev
    for base in (tempfile.gettempdir(), "/dev/shm"):
        try:
            d = tempfile.mkdtemp(prefix="ps5t-net-ext-", dir=base)
        except OSError:
            continue
        if os.stat(d).st_dev != root_dev:
            ext = d
            break
        os.rmdir(d)
    if not ext:
        print("e2e_net: no second filesystem, cross-device move checks skipped")
        return None
    link = os.path.join(root, "mnt")
    os.makedirs(os.path.join(ext, "usb0"))
    os.symlink(ext, link)
    src = os.path.join(root, "data", "tree")
    os.makedirs(os.path.join(src, "sub"))
    with open(os.path.join(src, "sub", "a.txt"), "w") as f:
        f.write("a")
    os.symlink("sub/a.txt", os.path.join(src, "link"))
    code, j = job(port, "/api/fs/move", {"path": "/data/tree", "to": "/mnt/usb0"})
    check(code == 202 and j["state"] == "failed" and j["error"] == "error.move_skipped",
          "cross-device move with a symlink refused %r" % (j,))
    check(os.path.islink(os.path.join(src, "link")) and open(os.path.join(src, "sub", "a.txt")).read() == "a",
          "source left intact")
    check(not os.path.exists(os.path.join(ext, "usb0", "tree")), "partial copy removed")
    os.unlink(os.path.join(src, "link"))
    code, j = job(port, "/api/fs/move", {"path": "/data/tree", "to": "/mnt/usb0"})
    check(code == 202 and j["state"] == "done", "plain cross-device move works %r" % (j,))
    check(not os.path.exists(src) and open(os.path.join(ext, "usb0", "tree", "sub", "a.txt")).read() == "a",
          "moved across devices")
    os.unlink(link)
    return ext


def upload_tests(port, root):
    p = "/api/fs/upload?dir=%s&name=%s" % (q("/data"), "up.bin")
    r = raw(port, ("PUT %s HTTP/1.1\r\nHost: 127.0.0.1\r\nX-PS5T: 1\r\nTransfer-Encoding: chunked\r\n\r\n"
                   "5\r\nhello\r\n0\r\n\r\n" % p).encode())
    check(r.status == 411 and r.json()["error"] == "error.length_required", "chunked upload refused (%d)" % r.status)
    r = request(port, "PUT", p, b"", length=False)
    check(r.status == 411, "upload without length refused (%d)" % r.status)
    check(not os.path.exists(os.path.join(root, "data", "up.bin")), "no empty file created")
    r = request(port, "PUT", p, b"0123456789")
    check(r.status == 200 and open(os.path.join(root, "data", "up.bin"), "rb").read() == b"0123456789", "sized upload works")


def download_tests(port, root):
    d = "/api/fs/download?path=" + q("/data/up.bin")
    r = request(port, "GET", d, headers={"Range": "bytes=2-4"})
    check(r.status == 206 and r.body == b"234", "valid range served (%d %r)" % (r.status, r.body))
    r = request(port, "GET", d, headers={"Range": "bytes=5-3"})
    check(r.status == 416 and r.headers.get("content-range") == "bytes */10", "reversed range refused (%d)" % r.status)
    r = request(port, "GET", d, headers={"Range": "bytes=7-"})
    check(r.status == 206 and r.body == b"789", "open-ended range served")
    r = request(port, "GET", d, headers={"Range": "bytes=-2"})
    check(r.status == 206 and r.body == b"89", "suffix range served")
    fifo = os.path.join(root, "data", "pipe")
    os.mkfifo(fifo)
    t0 = time.time()
    r = request(port, "GET", "/api/fs/download?path=" + q("/data/pipe"))
    check(r.status in (400, 404) and time.time() - t0 < 5, "FIFO download refused without blocking (%d)" % r.status)
    r = request(port, "GET", "/api/fs/read?path=" + q("/data/pipe"))
    check(r.status == 404, "FIFO read refused")
    os.mkdir(os.path.join(root, "data", "pipedir"))
    os.rename(fifo, os.path.join(root, "data", "pipedir", "p"))
    code, j = job(port, "/api/fs/copy", {"path": "/data/pipedir", "to": "/user"})
    check(code == 202 and j["state"] == "done" and j["result"]["skipped"] == 1, "copy skips a FIFO without blocking %r" % (j,))


def parser_tests(port, root):
    with open(os.path.join(root, "data", "up.bin.long"), "wb") as f:
        f.write(b"LONG")
    tail = "&path=" + q("/data/up.bin.long")
    pad = "pad=" + "x" * (1023 - len("pad=") - len("&path=" + q("/data/up.bin")))
    r = request(port, "GET", "/api/fs/download?" + pad + tail)
    check(r.status == 400 and b"0123" not in r.body, "overlong query rejected, not truncated to another file (%d)" % r.status)
    r = request(port, "GET", "/api/fs/download?path=" + q("/data/up.bin.long"))
    check(r.status == 200 and r.body == b"LONG", "normal query still served (%d)" % r.status)
    r = request(port, "GET", "/api/fs/download?path=%2Fdata%2Fup.bin.long%00x")
    check(r.status == 400, "NUL in query value rejected (%d)" % r.status)
    r = request(port, "GET", "/api%00/auth")
    check(r.status == 400, "NUL in path rejected (%d)" % r.status)
    r = raw(port, b"GETXXXXXXXX /api/auth HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    check(r.status == 400, "overlong method rejected (%d)" % r.status)
    r = raw(port, b"GET /" + b"a" * 1700 + b" HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
    check(r.status == 400, "overlong target rejected (%d)" % r.status)
    os.remove(os.path.join(root, "data", "up.bin.long"))


def policy_tests(port, root):
    os.makedirs(os.path.join(root, "system", "lib"))
    with open(os.path.join(root, "system", "lib", "a.txt"), "w") as f:
        f.write("sys")
    os.makedirs(os.path.join(root, "dev"))
    os.mkfifo(os.path.join(root, "dev", "fake"))
    os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA00001_000"))
    os.makedirs(os.path.join(root, "user", "home", "10000000"))
    with open(os.path.join(root, "user", "home", "10000000", "note.txt"), "w") as f:
        f.write("n")
    refused = [
        ("/api/fs/delete", {"path": "/system/lib"}),
        ("/api/fs/delete", {"paths": ["/mnt/sandbox/PPSA00001_000"]}),
        ("/api/fs/delete", {"path": "/user/home/10000000"}),
        ("/api/fs/delete", {"path": "/mnt/sandbox"}),
        ("/api/fs/rename", {"from": "/system/lib/a.txt", "to": "/system/lib/b.txt"}),
        ("/api/fs/rename", {"from": "/data/hello.txt", "to": "/system/hello.txt"}),
        ("/api/fs/rename", {"from": "/user/home/10000000", "to": "/user/home/x"}),
        ("/api/fs/write", {"path": "/system/lib/a.txt", "text": "x"}),
        ("/api/fs/write", {"path": "/dev/new", "text": "x"}),
        ("/api/fs/mkdir", {"path": "/system_ex/app"}),
        ("/api/fs/move", {"paths": ["/system/lib"], "to": "/data"}),
        ("/api/fs/copy", {"paths": ["/data/hello.txt"], "to": "/system/lib"}),
        ("/api/fs/compress", {"paths": ["/data/hello.txt"], "to": "/system/out.zip", "format": "zip"}),
        ("/api/fs/extract", {"path": "/dev/fake", "to": "/data"}),
    ]
    for path, body in refused:
        t0 = time.time()
        r = request(port, "POST", path, body)
        check(r.status == 400 and time.time() - t0 < 5, "system path refused: %s %r (%d)" % (path, body, r.status))
    r = request(port, "PUT", "/api/fs/upload?dir=%s&name=x.bin" % q("/system/lib"), b"123")
    check(r.status == 400 and not os.path.exists(os.path.join(root, "system", "lib", "x.bin")), "upload into /system refused")
    check(open(os.path.join(root, "system", "lib", "a.txt")).read() == "sys", "system file intact")
    check(os.path.isdir(os.path.join(root, "mnt", "sandbox", "PPSA00001_000")), "sandbox intact")
    r = request(port, "GET", "/api/fs/read?path=" + q("/system/lib/a.txt"))
    check(r.status == 200 and r.json()["text"] == "sys", "system files stay readable")
    t0 = time.time()
    r = request(port, "GET", "/api/fs/archive?path=" + q("/dev/fake"))
    check(r.status == 415 and time.time() - t0 < 5, "archive listing of a device node refused (%d)" % r.status)
    r = request(port, "GET", "/api/fs/download?path=" + q("/dev/fake"))
    check(r.status == 404, "device node download refused")
    r = request(port, "GET", "/api/fs/list?path=" + q("/dev"))
    check(r.status == 200 and [e["name"] for e in r.json()["entries"]] == ["fake"], "device directory still lists")
    os.makedirs(os.path.join(root, "data", "mix"))
    with open(os.path.join(root, "data", "mix", "f.txt"), "w") as f:
        f.write("f")
    os.mkfifo(os.path.join(root, "data", "mix", "p"))
    code, j = job(port, "/api/fs/compress", {"paths": ["/data/mix"], "to": "/data/mix.tar", "format": "tar"}, timeout=20)
    check(code == 202 and j["state"] == "done", "compress skips device nodes %r" % (j,))
    names = subprocess.run(["tar", "tf", os.path.join(root, "data", "mix.tar")], capture_output=True, text=True).stdout.split()
    check("mix/f.txt" in names and "mix/p" not in names, "archive holds only regular files %r" % names)
    code, j = job(port, "/api/fs/copy", {"paths": ["/system/lib"], "to": "/data"})
    check(code == 202 and j["state"] == "done" and open(os.path.join(root, "data", "lib", "a.txt")).read() == "sys",
          "system trees can be copied out %r" % (j,))
    code, j = job(port, "/api/fs/delete", {"path": "/user/home/10000000/note.txt"})
    check(code == 202 and j["state"] == "done", "user files stay deletable")
    code, j = job(port, "/api/fs/delete", {"path": "/data/mix"})
    check(code == 202 and j["state"] == "done" and not os.path.exists(os.path.join(root, "data", "mix")),
          "trees with device nodes delete")


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-net-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    secure_file = write_account(root)
    port = free_port()
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "web_auth": False}, f)
    os.makedirs(os.path.join(root, "user", "home"))
    os.makedirs(os.path.join(root, "data", "homebrew", "PS5-Tools"))
    with open(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), "wb") as f:
        f.write(b"\x7fELF self")
    with open(os.path.join(root, "data", "hello.txt"), "w") as f:
        f.write("hello\n")
    env = dict(os.environ, PS5T_ROOT=root)
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    ext = None
    try:
        up = False
        for _ in range(100):
            try:
                up = request(port, "GET", "/api/auth").status == 200
                break
            except OSError:
                time.sleep(0.1)
        check(up, "server up")
        host_tests(port)
        login_tests(port, secure_file)
        private_tests(port, root, secure_file)
        job_tests(port, root)
        ext = move_tests(port, root, work)
        upload_tests(port, root)
        download_tests(port, root)
        parser_tests(port, root)
        policy_tests(port, root)
        header_tests(port)
        check(request(port, "GET", "/api/auth").status == 200, "server still healthy")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        log.close()
        if ext:
            shutil.rmtree(ext)
    check(proc.returncode == 0, "clean shutdown rc=%s" % proc.returncode)
    shutil.rmtree(work)
    print("e2e_net: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as e:
        print("e2e_net FAILED: %s (after %d checks)" % (e, PASS))
        sys.exit(1)
