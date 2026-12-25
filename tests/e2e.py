#!/usr/bin/env python3
import hashlib
import io
import json
import os
import random
import re
import shutil
import struct
import socket
import socketserver
import stat
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

FOLDER = "application/vnd.google-apps.folder"


class Drive:
    def __init__(self):
        self.lock = threading.Lock()
        self.files = {}
        self.sessions = {}
        self.next = 1
        self.polls = 0
        self.access = set()
        self.revoked = []
        self.refresh_clients = []
        self.refresh_token = "rt-1"
        self.chunks = 0
        self.faults = []
        self.disabled = False
        self.quota = False
        self.probes = 0

    def new_id(self):
        self.next += 1
        return "f%d" % self.next


def elf_blob(version):
    return b"\x7fELF\x02\x01\x01" + b"\0" * 9 + ("ELF-" + version + "-").encode() * 4000


def zip_bytes(members, corrupt=None):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in members:
            z.writestr(name, data)
    raw = bytearray(buf.getvalue())
    if corrupt:
        with zipfile.ZipFile(io.BytesIO(bytes(raw))) as z:
            info = z.getinfo(corrupt)
        off = info.header_offset
        start = off + 30 + int.from_bytes(raw[off + 26:off + 28], "little") + int.from_bytes(raw[off + 28:off + 30], "little")
        mid = start + info.compress_size // 3
        for i in range(mid, mid + min(512, info.compress_size // 3)):
            raw[i] ^= 0x5A
    return bytes(raw)


class GitHub:
    def __init__(self):
        self.version = "v1.00"
        self.blobs = {}
        self.bad_digest = False
        self.html = False
        self.delay = 0
        self.extra = {}
        self.bodies = {}

    def blob(self, version=None):
        version = version or self.version
        data = b"<html><body>rate limited</body></html>" * 50 if self.html else elf_blob(version)
        self.blobs[version] = data
        return data


DRIVE = Drive()
GH = GitHub()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body=b"", ctype="application/json", headers=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def authed(self):
        auth = self.headers.get("Authorization", "")
        return auth.startswith("Bearer ") and auth[7:] in DRIVE.access

    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        raw = self.body()
        if u.path == "/device/code":
            f = urllib.parse.parse_qs(raw.decode())
            assert f["scope"] == ["https://www.googleapis.com/auth/drive.file"]
            return self.send(200, {"device_code": "dev-1", "user_code": "ABCD-EFGH",
                                   "verification_url": "https://www.google.com/device", "expires_in": 1800, "interval": 1})
        if u.path == "/token":
            f = urllib.parse.parse_qs(raw.decode())
            with DRIVE.lock:
                if f.get("grant_type") == ["urn:ietf:params:oauth:grant-type:device_code"]:
                    assert f["client_secret"] == ["test-secret"]
                    DRIVE.polls += 1
                    if DRIVE.polls < 2:
                        return self.send(428, {"error": "authorization_pending"})
                    tok = "at-%d" % DRIVE.polls
                    DRIVE.access.add(tok)
                    return self.send(200, {"access_token": tok, "expires_in": 3599, "refresh_token": DRIVE.refresh_token,
                                           "token_type": "Bearer"})
                if f.get("grant_type") == ["authorization_code"]:
                    if f.get("client_id") != ["web-id"] or f.get("client_secret") != ["web-secret"] or f.get("code") != ["4/good"]:
                        return self.send(400, {"error": "invalid_grant"})
                    tok = "at-web"
                    DRIVE.access.add(tok)
                    return self.send(200, {"access_token": tok, "expires_in": 3599, "refresh_token": "rt-web", "token_type": "Bearer"})
                if f.get("grant_type") == ["refresh_token"]:
                    DRIVE.refresh_clients.append(f.get("client_id", [""])[0])
                    if f.get("refresh_token") == ["rt-web"]:
                        tok = "at-wr%d" % time.time_ns()
                        DRIVE.access.add(tok)
                        return self.send(200, {"access_token": tok, "expires_in": 3599})
                    if f.get("refresh_token") != [DRIVE.refresh_token]:
                        return self.send(400, {"error": "invalid_grant"})
                    tok = "at-r%d" % time.time_ns()
                    DRIVE.access.add(tok)
                    return self.send(200, {"access_token": tok, "expires_in": 3599})
            return self.send(400, {"error": "unsupported_grant_type"})
        if u.path == "/revoke":
            DRIVE.revoked.append(urllib.parse.parse_qs(raw.decode())["token"][0])
            return self.send(200, {})
        if not self.authed():
            return self.send(401, {"error": {"code": 401}})
        if DRIVE.disabled:
            return self.send(403, {"error": {"code": 403, "message": "Google Drive API has not been used in project 1 before or it is disabled.",
                                             "status": "PERMISSION_DENIED", "details": [{"reason": "SERVICE_DISABLED"}]}})
        if u.path == "/drive/v3/files":
            meta = json.loads(raw)
            with DRIVE.lock:
                fid = DRIVE.new_id()
                DRIVE.files[fid] = {"id": fid, "name": meta["name"], "mimeType": meta.get("mimeType", ""),
                                    "parents": meta.get("parents", ["root"]), "data": b"", "createdTime": "2026-11-27T00:00:00Z"}
            return self.send(200, {"id": fid})
        if u.path == "/upload/drive/v3/files":
            meta = json.loads(raw)
            total = int(self.headers["X-Upload-Content-Length"])
            if DRIVE.quota:
                return self.send(403, {"error": {"code": 403, "message": "The user's Drive storage quota has been exceeded.",
                                                 "errors": [{"domain": "usageLimits", "reason": "storageQuotaExceeded"}]}})
            with DRIVE.lock:
                if any(p != "root" and p not in DRIVE.files for p in meta.get("parents", [])):
                    return self.send(404, {"error": {"code": 404, "message": "File not found"}})
                sid = DRIVE.new_id()
                DRIVE.sessions[sid] = {"meta": meta, "data": bytearray(), "total": total}
            host = self.headers["Host"]
            return self.send(200, b"", headers={"Location": "http://%s/upload/session/%s" % (host, sid)})
        return self.send(404, {})

    def do_PUT(self):
        u = urllib.parse.urlparse(self.path)
        raw = self.body()
        if not self.authed():
            return self.send(401, {})
        m = re.match(r"/upload/session/(\w+)", u.path)
        if not m:
            return self.send(404, {})
        with DRIVE.lock:
            s = DRIVE.sessions[m.group(1)]
            have = len(s["data"])
            probe = re.match(r"bytes \*/(\d+)", self.headers.get("Content-Range", ""))
            if probe and s["total"]:
                DRIVE.probes += 1
                assert not raw and have < s["total"]
                return self.send(308, b"", headers={"Range": "bytes=0-%d" % (have - 1)} if have else {})
            cr = re.match(r"bytes (\d+)-(\d+)/(\d+)", self.headers.get("Content-Range", ""))
            if s["total"]:
                assert cr and int(cr.group(1)) == have, self.headers.get("Content-Range")
            fault = DRIVE.faults.pop(0) if DRIVE.faults else None
            if fault == "stall":
                return self.send(308, b"", headers={"Range": "bytes=0-%d" % (have - 1)} if have else {})
            if fault == "lost":
                return self.send(503, {})
            s["data"] += raw
            DRIVE.chunks += 1
            if fault == "stored":
                return self.send(503, {})
            if len(s["data"]) < s["total"]:
                return self.send(308, b"", headers={"Range": "bytes=0-%d" % (len(s["data"]) - 1)})
            fid = DRIVE.new_id()
            DRIVE.files[fid] = {"id": fid, "name": s["meta"]["name"], "mimeType": "application/x-tar",
                                "parents": s["meta"]["parents"], "data": bytes(s["data"]),
                                "createdTime": "2026-11-27T00:00:%02dZ" % (DRIVE.next % 60)}
        return self.send(200, {"id": fid})

    def do_DELETE(self):
        if not self.authed():
            return self.send(401, {})
        fid = self.path.rsplit("/", 1)[1]
        with DRIVE.lock:
            DRIVE.files.pop(fid, None)
        return self.send(204, b"")

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        rm = re.match(r"/repos/test/([\w-]+)/releases", u.path)
        if rm and rm.group(1) in GH.extra:
            tag, name, data = GH.extra[rm.group(1)]
            key = "%s-%s" % (rm.group(1), tag)
            GH.blobs[key] = data
            host = self.headers["Host"]
            return self.send(200, {"tag_name": tag, "draft": False, "body": GH.bodies.get(rm.group(1), ""), "assets": [
                {"name": name, "browser_download_url": "http://%s/dl/%s" % (host, key), "size": len(data),
                 "digest": "sha256:" + hashlib.sha256(data).hexdigest()}]})
        if rm:
            if GH.delay:
                time.sleep(GH.delay)
            tag = u.path.split("/releases/tags/", 1)[1] if "/releases/tags/" in u.path else GH.version
            data = GH.blob(tag)
            digest = hashlib.sha256(data).hexdigest()
            if GH.bad_digest:
                digest = "0" * 64
            host = self.headers["Host"]
            return self.send(200, {"tag_name": tag, "draft": False, "assets": [
                {"name": "README.txt", "browser_download_url": "http://x/none", "size": 1},
                {"name": "kstuff.elf.sha256", "browser_download_url": "http://x/none", "size": 64},
                {"name": "SHA256SUMS", "browser_download_url": "http://x/none", "size": 80},
                {"name": "kstuff.elf", "browser_download_url": "http://%s/dl/%s" % (host, tag), "size": len(data),
                 "digest": "sha256:" + digest}]})
        if u.path.startswith("/dl/"):
            v = u.path[4:]
            return self.send(302, b"", headers={"Location": "/blob/" + v})
        if u.path.startswith("/blob/"):
            return self.send(200, GH.blobs[u.path[6:]], ctype="application/octet-stream")
        if not self.authed():
            return self.send(401, {})
        if u.path == "/drive/v3/files":
            query = q["q"][0]
            parent = re.search(r"'([^']+)' in parents", query).group(1)
            name = re.search(r"name='((?:[^'\\]|\\.)*)'", query)
            with DRIVE.lock:
                items = [f for f in DRIVE.files.values() if parent in f["parents"]]
                if name:
                    want = name.group(1).replace("\\'", "'").replace("\\\\", "\\")
                    items = [f for f in items if f["name"] == want and f["mimeType"] == FOLDER]
                items.sort(key=lambda f: f["name"], reverse=True)
                out = [{"id": f["id"], "name": f["name"], "mimeType": f["mimeType"], "size": str(len(f["data"])),
                        "createdTime": f["createdTime"]} for f in items]
            return self.send(200, {"files": out})
        m = re.match(r"/drive/v3/files/(\w+)$", u.path)
        if m and q.get("fields") == ["size"]:
            with DRIVE.lock:
                f = DRIVE.files.get(m.group(1))
            if f:
                return self.send(200, {"id": f["id"], "size": str(len(f["data"]))})
        if m and q.get("alt") == ["media"]:
            with DRIVE.lock:
                f = DRIVE.files.get(m.group(1))
            if not f:
                return self.send(404, {})
            return self.send(200, f["data"], ctype="application/octet-stream")
        return self.send(404, {})


class ElfSink(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self):
        self.received = []
        self.reject = False
        super().__init__(("127.0.0.1", 0), ElfHandler)


class ElfHandler(socketserver.BaseRequestHandler):
    def handle(self):
        chunks = []
        while True:
            b = self.request.recv(65536)
            if not b:
                break
            chunks.append(b)
        if chunks:
            self.server.received.append(b"".join(chunks))
            if self.server.reject:
                self.request.sendall(b"[elfldr.elf] Error reading ELF payload\n\r\0")


class Client:
    def __init__(self, port):
        self.base = "http://127.0.0.1:%d" % port

    def req(self, method, path, body=None, csrf=True):
        data = json.dumps(body).encode() if body is not None else None
        r = urllib.request.Request(self.base + path, data=data, method=method)
        if csrf:
            r.add_header("X-PS5T", "1")
        if data is not None:
            r.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(r, timeout=30) as resp:
                return resp.status, json.loads(resp.read() or b"null")
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read() or b"null")

    def get(self, path):
        return self.req("GET", path)[1]

    def post(self, path, body=None):
        return self.req("POST", path, body if body is not None else {})

    def job(self, path, body=None, timeout=60):
        code, r = self.post(path, body)
        assert code == 202, (path, code, r)
        end = time.time() + timeout
        while time.time() < end:
            j = self.get("/api/jobs?id=%d" % r["job"])
            if j and j["state"] in ("done", "failed", "cancelled"):
                return j
            time.sleep(0.2)
        raise AssertionError("job timeout " + path)

    def wait(self, jid, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            j = self.get("/api/jobs?id=%d" % jid)
            if j and j["state"] in ("done", "failed", "cancelled"):
                return j
            time.sleep(0.2)
        raise AssertionError("job timeout %d" % jid)

    def source(self, sid):
        return [x for x in self.get("/api/payloads")["sources"] if x["id"] == sid][0]


PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


class PldmgrState:
    def __init__(self):
        self.on = False
        self.files = {}
        self.config = {"AUTOLOAD_ENABLED": False, "AUTOLOAD_LIST": "local/x.elf"}
        self.unmarked = 0
        self.launched = []


PM = PldmgrState()


class PldmgrHandler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if not PM.on:
            return self.reply(404, b"", "text/plain")
        u = urllib.parse.urlparse(self.path)
        if u.path == "/api/v1/info":
            return self.reply(200, {"ok": True, "version": "0.6.5", "api": 1, "enabled": True})
        if u.path == "/list_payloads":
            return self.reply(200, {"items": [{"slot": "local/" + n, "kind": "local", "filename": n, "path": "/data/pldmgr/" + n}
                                              for n in PM.files]})
        if u.path == "/get_config":
            return self.reply(200, PM.config)
        return self.reply(404, b"", "text/plain")

    def do_POST(self):
        if not PM.on:
            return self.reply(404, b"", "text/plain")
        body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        if self.headers.get("X-PLDMGR-Request") != "1":
            PM.unmarked += 1
            return self.reply(403, b"", "text/plain")
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        if u.path == "/manage:upload" and q.get("mode") == ["replace"]:
            PM.files[q["filename"][0]] = body
            return self.reply(200, b"OK", "text/plain")
        if u.path == "/set_config":
            PM.config.update(json.loads(body))
            return self.reply(200, b"OK", "text/plain")
        if u.path.startswith("/loadpayload:"):
            PM.launched.append(urllib.parse.unquote(u.path[len("/loadpayload:"):]))
            return self.reply(200, b"OK", "text/plain")
        return self.reply(404, b"", "text/plain")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def sfo(entries):
    keys, vals, table = b"", b"", b""
    for k, v in entries:
        data = v.encode() + b"\0"
        table += struct.pack("<HHIII", len(keys), 0x0204, len(data), len(data), len(vals))
        keys += k.encode() + b"\0"
        vals += data
    keys += b"\0" * (-len(keys) % 4)
    ko = 20 + len(table)
    return b"\0PSF" + struct.pack("<IIII", 0x101, ko, ko + len(keys), len(entries)) + table + keys + vals


def shared_checks(c, root):
    appmeta = os.path.join(root, "system_data", "priv", "appmeta")
    os.makedirs(os.path.join(appmeta, "PPSA27500"))
    json.dump({"titleId": "PPSA27500", "savedata": {"titleIdForSharing": "PPSA00002"},
               "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": "Shared Save Game"}}},
              open(os.path.join(appmeta, "PPSA27500", "param.json"), "w"))
    open(os.path.join(appmeta, "PPSA27500", "icon0.png"), "wb").write(b"\x89PNG shared")
    os.makedirs(os.path.join(appmeta, "CUSA99999"))
    open(os.path.join(appmeta, "CUSA99999", "param.sfo"), "wb").write(sfo([("INSTALL_DIR_SAVEDATA", "CUSA00001"), ("TITLE", "Old PS4 Game")]))

    def titles():
        users = c.job("/api/saves/scan")["result"]["users"]
        return {t["title"]: t for u in users for t in u["titles"]}

    t = titles()
    check(t["PPSA00002"]["name"] == "Shared Save Game" and t["CUSA00001"]["name"] == "Old PS4 Game",
          "a save under a shared ID shows its game's name %s" % [t["PPSA00002"]["name"], t["CUSA00001"]["name"]])
    r = urllib.request.Request(c.base + "/api/icon?title=PPSA00002", headers={"X-PS5T": "1"})
    with urllib.request.urlopen(r, timeout=30) as resp:
        code, raw = resp.status, resp.read()
    check(code == 200 and raw == b"\x89PNG shared", "a save under a shared ID shows its game's icon (%s)" % code)
    user_meta = os.path.join(root, "user", "appmeta", "PPSA04444")
    os.makedirs(user_meta)
    open(os.path.join(user_meta, "icon0.png"), "wb").write(b"\x89PNG ps5 game")

    def icon(title):
        req = urllib.request.Request(c.base + "/api/icon?title=" + title, headers={"X-PS5T": "1"})
        try:
            with urllib.request.urlopen(req, timeout=30) as resp:
                return resp.status, resp.read()
        except urllib.error.HTTPError as e:
            return e.code, b""

    check(icon("PPSA04444") == (200, b"\x89PNG ps5 game"), "a PS5 game's art is found under /user/appmeta")
    os.unlink(os.path.join(user_meta, "icon0.png"))
    check(icon("PPSA04444") == (200, b"\x89PNG ps5 game"), "a game's art stays after the game is removed")
    check(icon("PPSA05555")[0] == 404, "a title with no art anywhere has no icon")
    named = [r["name"] for r in c.get("/api/cloud/recent?limit=40")["recent"] if r["title"] == "CUSA00001"]
    check(named and all(n == "Old PS4 Game" for n in named), "a backup saved under its ID shows the game's name %s" % named)
    check(icon("..%2Fconfig")[0] == 404, "icon names cannot leave the icon store")
    check(not t["PPSA00002"]["running"] and not t["CUSA00001"]["running"], "shared saves idle while their games are closed")
    sandbox = os.path.join(root, "mnt", "sandbox")
    os.makedirs(os.path.join(sandbox, "PPSA27500_000"))
    os.makedirs(os.path.join(sandbox, "CUSA99999_000"))
    t = titles()
    check(t["PPSA00002"]["running"] and t["CUSA00001"]["running"] and not t["PPSA01234"]["running"],
          "a running game marks the save it shares as in use")
    check(c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA00002"})["error"] == "error.title_running",
          "restore blocked while the game sharing the save runs")
    with open(os.path.join(root, "user", "home", "1eb71bbd", "savedata_prospero", "PPSA00002", "sdimg_A"), "ab") as f:
        f.write(b" in progress")
    j = c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA00002", "force": True})
    check(j["state"] == "done" and j["result"]["uploaded"] == [] and [x["title"] for x in j["result"]["skipped_running"]] == ["PPSA00002"],
          "a shared save being written by its game is not backed up mid-write %s" % j.get("result"))
    code, _ = c.post("/api/fs/delete", {"paths": [os.path.join("/user/home/1eb71bbd/savedata_prospero/PPSA00002/sdimg_A")]})
    check(code != 200, "file manager keeps hands off a save its game is using (%s)" % code)
    shutil.rmtree(os.path.join(sandbox, "PPSA27500_000"))
    shutil.rmtree(os.path.join(sandbox, "CUSA99999_000"))
    shutil.rmtree(os.path.join(appmeta, "PPSA27500"))
    shutil.rmtree(os.path.join(appmeta, "CUSA99999"))


def make_root(root):
    home = os.path.join(root, "user", "home")
    u1 = os.path.join(home, "1eb71bbd")
    u2 = os.path.join(home, "20000001")
    for u, name in ((u1, "Max"), (u2, "Guest's PS5")):
        os.makedirs(u)
        with open(os.path.join(u, "username"), "w") as f:
            f.write(name)
    p = os.path.join(u1, "savedata_prospero", "PPSA01234")
    os.makedirs(p)
    with open(os.path.join(p, "sdimg_SAVE0"), "wb") as f:
        f.write(os.urandom(9 * 1024 * 1024 + 123))
    m = os.path.join(u1, "savedata_prospero_meta", "user", "PPSA01234")
    os.makedirs(m)
    with open(os.path.join(m, "param.sfo"), "wb") as f:
        f.write(b"META")
    p2 = os.path.join(u1, "savedata_prospero", "PPSA00002")
    os.makedirs(p2)
    with open(os.path.join(p2, "sdimg_A"), "wb") as f:
        f.write(b"running game save")
    ps4 = os.path.join(u2, "savedata", "CUSA00001")
    os.makedirs(ps4)
    with open(os.path.join(ps4, "sdimg_ps4"), "wb") as f:
        f.write(b"ps4 save")
    meta = os.path.join(root, "system_data", "priv", "appmeta", "PPSA01234")
    os.makedirs(meta)
    with open(os.path.join(meta, "param.json"), "w") as f:
        json.dump({"localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": "Test Game"}}}, f)
    os.makedirs(os.path.join(root, "mnt", "sandbox", "NPXS40000_000"))
    onion = os.path.join(root, "data", "OnionHEN")
    os.makedirs(onion)
    with open(os.path.join(onion, "kstuff.elf"), "wb") as f:
        f.write(b"\x7fELF" + b"\0" * 64 + b"ps5-kstuff is already loaded\0Welcome To Kstuff Lite 1.15-dr-test3\0" + b"\0" * 64)
    with open(os.path.join(onion, "onionhen.elf"), "wb") as f:
        f.write(b"\x7fELF other")
    eboot = os.path.join(root, "data", "homebrew", "PS5-Tools")
    os.makedirs(eboot)
    with open(os.path.join(eboot, "eboot.elf"), "wb") as f:
        f.write(b"\x7fELF self")
    al = os.path.join(root, "data", "ps5_autoloader")
    os.makedirs(al)
    with open(os.path.join(al, "autoload.txt"), "w") as f:
        f.write("old.elf\n")
    pack = os.path.join(root, "user", "download", "PACK0001")
    os.makedirs(pack)
    with open(os.path.join(pack, "a.txt"), "w") as f:
        f.write("old")
    return u1


def put_drive(name, parent, data):
    with DRIVE.lock:
        fid = DRIVE.new_id()
        DRIVE.files[fid] = {"id": fid, "name": name, "mimeType": "application/x-tar", "parents": [parent], "data": data,
                            "createdTime": "2026-11-27T01:00:00Z"}
    return fid


def save_tar(title, members):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        for name, data in [("ps5-tools-manifest.json", json.dumps({"title": title, "files": len(members)}).encode())] + members:
            ti = tarfile.TarInfo(name)
            ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data))
    return buf.getvalue()


def write(path, text, mode="w"):
    with open(path, mode) as f:
        f.write(text)


def runtime_checks(c, root, proc, elf):
    srcs = c.get("/api/payloads")["sources"]
    extra = [{"id": "zhen", "name": "zhen", "type": "github", "repo": "test/zhen", "asset": "*.elf", "role": "kernel"},
             {"id": "dkstuff", "name": "dk", "type": "github", "repo": "test/dk", "asset": "*.elf", "role": "daemon", "procs": ["dk.elf"]},
             {"id": "ps5-tools", "name": "PS5-Tools", "type": "github", "repo": "maxjivi05/PS5-Tools", "asset": "ps5-tools.elf",
              "role": "daemon", "procs": ["ps5-tools.elf"]},
             {"id": "vip", "name": "VI-Patch", "type": "github", "repo": "test/vip", "asset": "*.elf", "role": "oneshot",
              "config": "/data/vipatch/config.txt"},
             {"id": "zsrv", "name": "zsrv", "type": "github", "repo": "test/zsrv", "asset": "*.elf", "role": "daemon", "procs": ["zsrv.elf"]}]
    keep = [x for x in srcs if x["id"] != "shadowmountplus"]
    for bad, why in (({"role": "weird"}, "unknown role"), ({"procs": ["a/b.elf"]}, "bad process name"), ({"ports": [70000]}, "bad port"),
                     ({"procs": ["a", "b", "c", "d", "e"]}, "too many procs"), ({"role": "files"}, "files role needs files kind")):
        item = dict(extra[0], id="bad", **bad)
        code, body = c.post("/api/payloads/sources", keep + [item])
        check(code == 400 and body["error"] == "error.invalid_source", "%s rejected %s" % (why, body))
    code, body = c.post("/api/payloads/sources", keep + [dict(extra[3], id="vip2", config="/system/common/x.txt")])
    check(code == 400 and body["error"] == "error.config_not_allowed", "settings file outside writable areas rejected %s" % body)
    code, body = c.post("/api/payloads/sources", keep + extra)
    check(code == 200, "runtime sources saved %s" % body)
    check(c.source("zhen")["kernel"] and c.source("zhen")["role"] == "kernel", "kernel role guards a neutral name")
    check(c.source("dkstuff")["kernel"] and c.source("dkstuff")["role"] == "daemon", "name heuristic still guards a non-kernel role")
    check(not c.source("vip")["kernel"] and c.source("vip")["role"] == "oneshot" and not c.source("websrv")["kernel"], "plain sources not guarded")

    GH.extra["zhen"] = ("z1", "zhen.elf", elf_blob("zhen"))
    GH.bodies["zhen"] = "a" * 3999 + "\u00e9" + "tail" * 300
    j = c.job("/api/payloads/update", {"id": "zhen"})
    z = c.source("zhen")
    check(j["state"] == "done" and z["notes"] == "a" * 3999, "release notes cut to 4000 bytes on a UTF-8 boundary (%d)" % len(z["notes"].encode()))
    check(z["running"] is None and z["loaded"] is False, "kernel source not loaded yet %s" % z["loaded"])
    n = len(elf.received)
    j = c.job("/api/payloads/load", {"id": "zhen"})
    check(j["state"] == "done" and len(elf.received) == n + 1, "role kernel payload sent once %s" % j)
    j = c.job("/api/payloads/load", {"id": "zhen"})
    check(j["error"] == "error.already_loaded_this_boot", "role kernel payload guarded on the second load %s" % j)
    check(c.source("zhen")["loaded"] is True, "kernel source reports loaded this boot")
    GH.bodies["zhen"] = "<b>new</b> & \"notes\""
    c.job("/api/payloads/check")
    check(c.source("zhen")["notes"] == "<b>new</b> & \"notes\"", "notes refreshed by a check and kept as plain text")

    plist = os.path.join(root, "proc.list")
    sigs = os.path.join(root, "proc.signals")
    write(plist, "4242 websrv.elf\n4343 ftpsrv.elf\n77 other.elf\n88 syscore\n1 shsrv.elf\n%d gdbsrv.elf\n" % proc.pid)
    pl = {x["id"]: x for x in c.get("/api/payloads")["sources"]}
    check(pl["websrv"]["running"] is True and pl["websrv"]["pids"] == [4242], "running daemon detected %s" % pl["websrv"])
    check(pl["klogsrv"]["running"] is False and pl["klogsrv"]["pids"] == [], "stopped daemon detected")
    check(pl["websrv"]["stoppable"] and not pl["elfldr"]["stoppable"] and not pl["pldmgr"]["stoppable"] and not pl["kstuff"]["stoppable"],
          "only plain services can be stopped")
    check(pl["kstuff"]["running"] is None and pl["pack"]["running"] is None and pl["kzip"]["running"] is None, "no state without process names")
    ps = c.get("/api/payloads/processes")["processes"]
    byname = {p["name"]: p for p in ps}
    check(byname["websrv.elf"]["source"] == "websrv" and byname["other.elf"]["source"] is None and "syscore" not in byname,
          "payload processes listed %s" % ps)
    check(byname["gdbsrv.elf"]["self"] and not byname["websrv.elf"]["self"], "own process flagged")

    for sid, err in (("zhen", "error.stop_not_daemon"), ("dkstuff", "error.stop_not_daemon"), ("pack", "error.stop_not_daemon"),
                     ("kzip", "error.stop_not_daemon"), ("vip", "error.stop_not_daemon"), ("ps5-tools", "error.stop_self"), ("klogsrv", "error.not_running"),
                     ("shsrv", "error.stop_refused"), ("gdbsrv", "error.stop_refused"), ("elfldr", "error.stop_refused"),
                     ("pldmgr", "error.stop_refused"), ("nope", "error.not_found")):
        j = c.job("/api/payloads/stop", {"id": sid})
        check(j["state"] == "failed" and j["error"] == err, "stop %s refused with %s: %s" % (sid, err, j))
    check(not os.path.exists(sigs), "refused stops sent no signal")
    check(c.post("/api/payloads/stop", {"id": "BAD ID"})[0] == 400, "stop id validated")
    j = c.job("/api/payloads/stop", {"id": "websrv"})
    check(j["state"] == "done" and j["result"]["killed"] == 0 and open(sigs).read() == "4242 15\n", "SIGTERM stops a daemon %s" % j)
    check(c.source("websrv")["running"] is False, "stopped daemon no longer running")
    write(os.path.join(root, "proc.stubborn"), "4343\n")
    j = c.job("/api/payloads/stop", {"id": "ftpsrv"})
    check(j["state"] == "done" and j["result"]["killed"] == 1 and open(sigs).read() == "4242 15\n4343 15\n4343 9\n",
          "SIGKILL after an ignored SIGTERM %s" % j)
    check("4343" not in open(plist).read() and "77 other.elf" in open(plist).read(), "only the target process removed")
    GH.extra["zsrv"] = ("z1", "zsrv.elf", elf_blob("zsrv1"))
    asked = c.get("/api/payloads")["restart"]["console"]
    j = c.job("/api/payloads/update", {"id": "zsrv"})
    check(j["state"] == "done" and not j["result"]["reloaded"] and not j["result"]["reboot"], "update of a stopped service needs no restart %s" % j)
    check(c.get("/api/payloads")["restart"]["console"] is asked, "no console restart asked for a stopped service")
    write(plist, open(plist).read() + "5151 zsrv.elf\n")
    n = len(elf.received)
    GH.extra["zsrv"] = ("z2", "zsrv.elf", elf_blob("zsrv2"))
    j = c.job("/api/payloads/update", {"id": "zsrv"})
    check(j["state"] == "done" and j["result"]["reloaded"] and not j["result"]["reboot"], "running service restarted on update %s" % j)
    check("5151 15" in open(sigs).read() and elf_blob("zsrv2") in elf.received[n:],
          "old service process stopped and the update started")
    check(c.get("/api/payloads")["restart"]["console"] is asked, "live restart needs no console restart")
    os.remove(plist)
    os.remove(sigs)

    vdir = os.path.join(root, "data", "vipatch")
    os.makedirs(vdir)
    cfg = os.path.join(vdir, "config.txt")
    original = "# VI-Patch Payload 1.3: 1 = on, 0 = off.\n60 FPS=1\n40 FPS=0\n1080p=0\nFirst person=0\n"
    write(cfg, original)
    os.chmod(cfg, 0o640)
    r = c.get("/api/payloads/config?id=vip")
    check(r["entries"] == [{"key": "60 FPS", "value": 1, "order": 0}, {"key": "40 FPS", "value": 0, "order": 1},
                           {"key": "1080p", "value": 0, "order": 2}, {"key": "First person", "value": 0, "order": 3}], "settings read %s" % r)
    j = c.job("/api/payloads/config", {"id": "vip", "values": {"40 FPS": 1, "60 FPS": 0}})
    want = "# VI-Patch Payload 1.3: 1 = on, 0 = off.\n60 FPS=0\n40 FPS=1\n1080p=0\nFirst person=0\n"
    check(j["state"] == "done" and open(cfg).read() == want, "settings written with comment and order kept %s" % j)
    check(stat.S_IMODE(os.stat(cfg).st_mode) == 0o640 and not [n for n in os.listdir(vdir) if n != "config.txt"], "mode kept, no temp files left")
    check([e["value"] for e in j["result"]["entries"]] == [0, 1, 0, 0], "write returns the new values")
    j = c.job("/api/payloads/config", {"id": "vip", "values": {"First person": 1, "Bloom": 1}})
    check(j["state"] == "failed" and j["error"] == "error.config_unknown_key" and open(cfg).read() == want, "unknown key rejected, file untouched %s" % j)
    for vals in ({"60 FPS": 2}, {"60 FPS": "1"}, {"60 FPS": True}, {}):
        code, body = c.post("/api/payloads/config", {"id": "vip", "values": vals})
        check(code == 400 and open(cfg).read() == want, "value %r rejected %s" % (vals, body))
    check(c.post("/api/payloads/config", {"id": "vip", "values": {"60 FPS": 7}})[1]["error"] == "error.config_bad_value", "bad value error key")
    code, body = c.req("GET", "/api/payloads/config?id=kzip")
    check(code == 400 and body["error"] == "error.no_config", "source without settings file %s" % body)
    real = os.path.join(vdir, "real.txt")
    write(real, "A=1\n")
    os.symlink("real.txt", os.path.join(vdir, "link.txt"))
    os.symlink("vipatch", os.path.join(root, "data", "viplink"))
    for path in ("/data/vipatch/link.txt", "/data/viplink/config.txt"):
        cur = c.get("/api/payloads")["sources"]
        cur = [dict(x, config=path) if x["id"] == "vip" else x for x in cur]
        check(c.post("/api/payloads/sources", cur)[0] == 200, "symlinked path can be saved as text")
        code, body = c.req("GET", "/api/payloads/config?id=vip")
        check(code == 400 and body["error"] == "error.config_not_allowed", "symlinked settings path refused on read %s" % path)
        j = c.job("/api/payloads/config", {"id": "vip", "values": {"A": 0}})
        check(j["state"] == "failed" and j["error"] == "error.config_not_allowed", "symlinked settings path refused on write %s" % j)
    check(open(real).read() == "A=1\n" and open(cfg).read() == want, "symlink targets untouched")


def tile_checks(c, root, port, lport):
    app = os.path.join(root, "user", "app", "PSTL00001")
    param = os.path.join(app, "sce_sys", "param.json")
    calls = os.path.join(root, "tile.calls")
    icon = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "art", "icon0.png"), "rb").read()
    read_calls = lambda: open(calls).read().split("\n")[:-1] if os.path.exists(calls) else []
    st = c.get("/api/system/tile")
    check(st == {"supported": True, "installed": False, "current": False, "offline": False, "title_id": "PSTL00001"}, "tile absent at start %s" % st)
    check(c.req("POST", "/api/system/tile", {}, csrf=False)[0] == 403 and c.req("DELETE", "/api/system/tile", None, csrf=False)[0] == 403,
          "tile changes need the csrf header")
    check(c.req("PUT", "/api/system/tile", {})[0] == 404, "unknown tile method refused")
    shell = os.path.join(root, "user", "home", "1000abcd", "webkit", "shell")
    os.makedirs(os.path.join(shell, "local"), exist_ok=True)
    os.makedirs(os.path.join(shell, "appcache"), exist_ok=True)
    acdb = os.path.join(shell, "appcache", "ApplicationCache.db")
    open(acdb, "w").close()
    os.symlink(acdb, os.path.join(shell, "appcache", "ApplicationCache.db-wal"))
    other = []
    for g in os.getgroups():
        if g == os.getgid():
            continue
        try:
            os.chown(acdb, -1, g)
            other = [g]
            break
        except OSError:
            pass
    j = c.job("/api/system/tile")
    if other:
        check(os.stat(acdb).st_gid == os.stat(os.path.join(shell, "local")).st_gid, "browser storage handed back to the browser's owner")
        check(any("gave browser storage 1000abcd/ApplicationCache.db back" in x for x in c.get("/api/log")), "browser storage repair logged")
    check(os.path.islink(os.path.join(shell, "appcache", "ApplicationCache.db-wal")), "symlinks in browser storage left alone")
    shutil.rmtree(os.path.join(root, "user", "home", "1000abcd"))
    check(j["state"] == "done" and j["result"] == {"installed": True, "browser": True}, "tile install job %s" % j)
    version = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "VERSION")).read().strip()
    check(open(os.path.join(root, "browser.url")).read() == "http://127.0.0.1:%d/?v=%s" % (lport, version), "install opens the launcher in the browser")
    p = json.load(open(param))
    check(p["titleId"] == "PSTL00001" and p["applicationCategoryType"] == 65536 and p["deeplinkUri"] == "http://127.0.0.1:%d/app/index.html" % lport and
          p["localizedParameters"]["en-US"]["titleName"] == "PS5-Tools" and p["localizedParameters"]["defaultLanguage"] == "en-US", "param.json content %s" % p)
    check(open(os.path.join(app, "sce_sys", "icon0.png"), "rb").read() == icon, "icon bytes match art/icon0.png")
    check(stat.S_IMODE(os.stat(app).st_mode) == 0o755 and stat.S_IMODE(os.stat(os.path.dirname(param)).st_mode) == 0o755, "tile dirs 0755")
    check(sorted(os.listdir(os.path.dirname(param))) == ["icon0.png", "param.json"], "no temp files left in sce_sys")
    check(read_calls() == ["install PSTL00001"], "register called once %s" % read_calls())
    check(c.get("/api/system/tile") == {"supported": True, "installed": True, "current": False, "offline": False, "title_id": "PSTL00001"},
          "tile installed, launcher not saved yet")
    lurl = "http://127.0.0.1:%d" % lport
    try:
        urllib.request.urlopen(lurl + "/cached?v=0.0.0")
        check(False, "stale launcher version refused")
    except urllib.error.HTTPError as e:
        check(e.code == 409, "stale launcher version refused %s" % e.code)
    check(urllib.request.urlopen(lurl + "/failed?why=" + urllib.request.quote("error status=0 files=3\n\x01")).status == 200, "launcher failure reported")
    check(any("launcher save failed: error status=0 files=3??" in x for x in c.get("/api/log")), "launcher failure logged and sanitised")
    check(not c.get("/api/system/tile")["offline"], "failure report does not mark the launcher saved")
    try:
        urllib.request.urlopen(lurl + "/app/missing.js")
        check(False, "missing launcher file is 404")
    except urllib.error.HTTPError as e:
        check(e.code == 404, "missing launcher file is 404")
    misses = ["port %d GET /app/missing.js -> 404" % lport, "port %d GET /cached -> 409" % lport]
    logged = lambda: all(any(m in x for x in c.get("/api/log")) for m in misses)
    until = time.time() + 5
    while not logged() and time.time() < until:
        time.sleep(0.05)
    check(logged(), "launcher misses logged")
    check(not any(("port %d GET /cached -> 200" % lport) in x for x in c.get("/api/log")), "launcher successes not logged")
    check(urllib.request.urlopen(lurl + "/cached?v=" + version).status == 200, "launcher reports it is saved")
    check(c.get("/api/system/tile") == {"supported": True, "installed": True, "current": True, "offline": True, "title_id": "PSTL00001"},
          "tile installed and current")
    before = open(param, "rb").read()
    j = c.job("/api/system/tile")
    check(j["state"] == "done" and open(param, "rb").read() == before and read_calls() == ["install PSTL00001"] * 2, "second install idempotent")
    check(c.post("/api/config", {"http_port": port + 1})[0] == 200, "port changed")
    st = c.get("/api/system/tile")
    check(st["installed"] and st["current"], "app port change keeps the launcher tile current %s" % st)
    c.post("/api/config", {"http_port": port})
    with open(param, "a") as f:
        f.write(" ")
    st = c.get("/api/system/tile")
    check(st["installed"] and not st["current"], "edited param.json is stale %s" % st)
    with open(os.path.join(app, "sce_sys", "icon0.png"), "wb") as f:
        f.write(b"x")
    check(not c.get("/api/system/tile")["current"], "edited icon is stale")
    open(os.path.join(root, "tile.fail"), "w").close()
    j = c.job("/api/system/tile")
    check(j["state"] == "failed" and j["error"] == "error.tile_failed" and c.get("/api/system/tile")["installed"], "failed refresh keeps the tile %s" % j)
    code, r = c.req("DELETE", "/api/system/tile")
    j = c.wait(r["job"])
    check(code == 202 and j["state"] == "failed" and j["error"] == "error.tile_remove_failed" and os.path.exists(param), "failed remove keeps files %s" % j)
    os.remove(os.path.join(root, "tile.fail"))
    n = len(read_calls())
    code, r = c.req("DELETE", "/api/system/tile")
    j = c.wait(r["job"])
    check(j["state"] == "done" and j["result"] == {"installed": False} and not os.path.exists(app) and read_calls()[n:] == ["uninstall PSTL00001"],
          "tile removed %s" % j)
    check(c.get("/api/system/tile") == {"supported": True, "installed": False, "current": False, "offline": True, "title_id": "PSTL00001"}, "tile absent after remove")
    code, r = c.req("DELETE", "/api/system/tile")
    check(c.wait(r["job"])["state"] == "done" and len(read_calls()) == n + 1, "remove when absent is a no-op")
    open(os.path.join(root, "tile.fail"), "w").close()
    j = c.job("/api/system/tile")
    check(j["state"] == "failed" and j["error"] == "error.tile_failed" and not os.path.exists(app), "failed first install leaves nothing %s" % j)
    os.remove(os.path.join(root, "tile.fail"))
    os.makedirs(os.path.join(root, "user", "app"), exist_ok=True)
    elsewhere = os.path.join(root, "tile-elsewhere")
    os.makedirs(elsewhere)
    os.symlink(elsewhere, app)
    j = c.job("/api/system/tile")
    check(j["state"] == "failed" and j["error"] == "error.tile_write" and os.listdir(elsewhere) == [] and not c.get("/api/system/tile")["installed"],
          "symlinked title dir refused %s" % j)
    os.remove(app)
    os.rmdir(elsewhere)
    os.remove(calls)


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-e2e-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    u1 = make_root(root)
    http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=http.serve_forever, daemon=True).start()
    elf = ElfSink()
    threading.Thread(target=elf.serve_forever, daemon=True).start()
    mock = "http://127.0.0.1:%d" % http.server_address[1]
    port = free_port()
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "gdrive_client_id": "test-id", "gdrive_client_secret": "test-secret",
                   "elfldr_port": elf.server_address[1], "keep_versions": 2, "language": "en"}, f)
    os.makedirs(os.path.join(root, "data", "ps5-tools", "state"))
    with open(os.path.join(root, "data", "ps5-tools", "state", "recent.json"), "w") as f:
        json.dump([{"user_hex": "1eb71bbd", "user": "old", "title": "CUSA00001", "name": "CUSA00001", "file": "old.tar.gz",
                    "error": "", "dest": "", "size": 1, "live": False, "when": 1}], f)
    with open(os.path.join(root, "data", "ps5-tools", "payloads.json"), "w") as f:
        json.dump([{"id": "kstuff", "name": "kstuff", "type": "github", "repo": "test/kstuff", "asset": "kstuff*.elf"},
                   {"id": "kstuff-b", "name": "kstuff b", "type": "github", "repo": "test/kstuff-b", "asset": "kstuff*"},
                   {"id": "kzip", "name": "kzip", "type": "github", "repo": "test/kzip", "asset": "*.zip", "member": "kstuff*.elf"},
                   {"id": "pack", "name": "pack", "type": "github", "kind": "files", "repo": "test/pack", "asset": "pack.zip",
                    "member": "", "dest": "/user/download/PACK0001"},
                   {"id": "flat", "name": "flat", "type": "github", "kind": "files", "repo": "test/flat", "asset": "flat.zip",
                    "member": "*.txt", "dest": "/user/download/FLAT0001"},
                   {"id": "kstuff-ci", "name": "kstuff-lite test builds (EchoStretch)", "type": "actions", "repo": "EchoStretch/kstuff-lite",
                    "branch": "main"},
                   {"id": "kstuff-dr-ci", "name": "kstuff-lite dr test builds (drakmor)", "type": "actions", "repo": "drakmor/kstuff-lite"}], f)
    drci = os.path.join(root, "data", "ps5-tools", "payloads", "kstuff-dr-ci")
    os.makedirs(drci)
    open(os.path.join(drci, "v-1.elf"), "wb").write(b"\x7fELF")
    json.dump({"current": {"version": "35622590113-e3cca8d", "sha256": "0" * 64, "size": 4, "installed": 1, "file": "v-1.elf", "name": "kstuff.elf"},
               "previous": None}, open(os.path.join(drci, "meta.json"), "w"))
    wdir = os.path.join(root, "data", "ps5-tools", "payloads", "websrv")
    os.makedirs(wdir, exist_ok=True)
    open(os.path.join(wdir, "v-1.elf"), "wb").write(b"\x7fELF web")
    json.dump({"current": {"version": "v1", "sha256": "0" * 64, "size": 8, "installed": 1, "file": "v-1.elf", "name": "websrv.elf"},
               "previous": None}, open(os.path.join(wdir, "meta.json"), "w"))
    big = random.Random(1).randbytes(200000)
    GH.extra["kzip"] = ("k1", "kstuff-bundle.zip", zip_bytes([("bin/kstuff-debug.elf", elf_blob("dbg")), ("bin/kstuff.elf", elf_blob("rel")),
                                                             ("README.md", b"readme")]))
    GH.extra["pack"] = ("p1", "pack.zip", zip_bytes([("a.txt", b"new-a"), ("sub/b.bin", big)]))
    GH.extra["flat"] = ("f1", "flat.zip", zip_bytes([("x/a.txt", b"1"), ("y/a.txt", b"2")]))
    pm = ThreadingHTTPServer(("127.0.0.1", 0), PldmgrHandler)
    threading.Thread(target=pm.serve_forever, daemon=True).start()
    lport = free_port()
    env = dict(os.environ, PS5T_ROOT=root, PS5T_GOOGLE_OAUTH=mock, PS5T_GOOGLE_API=mock,
               PS5T_GOOGLE_WEB_ID="web-id", PS5T_GOOGLE_WEB_SECRET="web-secret", PS5T_GITHUB_API=mock,
               PS5T_PLDMGR="http://127.0.0.1:%d" % pm.server_address[1], PS5T_LAUNCHER_PORT=str(lport))
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
    c = Client(port)
    try:
        for _ in range(100):
            try:
                st = c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)
        check(st["platform"] == "host" and st["cloud"]["configured"] and not st["cloud"]["linked"], "initial status")
        check(st["discfix"] and c.get("/api/discfix")["available"], "disc drive fix found next to the program")
        with urllib.request.urlopen(c.base + "/", timeout=10) as r:
            page = r.read().decode()
        check('rel="apple-touch-icon" href="/img/icon-180.png"' in page and 'rel="manifest" href="/manifest.webmanifest"' in page
              and 'name="apple-mobile-web-app-capable" content="yes"' in page, "page can be added to an iPhone or Android home screen")
        with urllib.request.urlopen(c.base + "/manifest.webmanifest", timeout=10) as r:
            man = json.loads(r.read())
            check(r.headers["Content-Type"] == "application/manifest+json" and man["display"] == "standalone" and man["start_url"] == "/",
                  "web app manifest served %s" % man)
        for icon in ["/img/icon-180.png"] + [i["src"] for i in man["icons"]]:
            with urllib.request.urlopen(c.base + icon, timeout=10) as r:
                check(r.headers["Content-Type"] == "image/png" and r.read()[:8] == b"\x89PNG\r\n\x1a\n", "home screen icon served %s" % icon)
        check(c.get("/api/config")["auto_update"] is True, "automatic updates on by default")
        ids = [x["id"] for x in c.get("/api/payloads")["sources"]]
        check(ids == ["kstuff", "kstuff-b", "kzip", "pack", "flat", "kstuff-dr-ci", "kstuff-ng", "kstuff-ng-p2k", "kstuff-ng-notf", "elfldr", "websrv", "ftpsrv", "klogsrv", "shsrv",
                      "gdbsrv", "pldmgr", "shadowmountplus", "kraken-mount", "webkit-autoloader", "fgng-lsfg", "fgng", "pbz-fg"], "new catalog sources merged after the saved list %s" % ids)
        notf = [x for x in c.get("/api/payloads")["sources"] if x["id"] == "kstuff-ng-notf"][0]
        check(notf["type"] == "github" and notf["repo"] == "maxjivi05/kstuff-ng" and notf["asset"] == "kstuff-14x*.elf" and notf["prerelease"]
              and notf["kernel"] and notf["group"] == "kstuff" and not notf["picked"], "14.x no-TF kstuff offered as a kernel download, not picked %s" % notf)
        saved = json.load(open(os.path.join(root, "data", "ps5-tools", "payloads.json")))
        roles = {x["id"]: x for x in saved}
        check("kstuff-ci" not in roles and roles["kstuff-ng"]["group"] == "kstuff", "retired test-build source removed, group from catalog")
        check(roles["kstuff-dr-ci"]["group"] == "kstuff", "a retired source that holds a download is kept in the group")
        check(roles["kstuff"]["role"] == "kernel" and roles["kzip"]["role"] == "kernel" and roles["pack"]["role"] == "files" and
              roles["kstuff"]["repo"] == "test/kstuff" and roles["pack"]["dest"] == "/user/download/PACK0001", "old entries kept, roles derived")
        check(roles["websrv"]["role"] == "daemon" and roles["websrv"]["procs"] == ["websrv.elf"] and roles["websrv"]["ports"] == [8080],
              "catalog runtime data saved")
        check(json.load(open(os.path.join(root, "data", "ps5-tools", "payloads-catalog.json")))[-1] == "pbz-fg", "catalog record written")
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(oc["kstuff"] == {"path": "/data/OnionHEN/kstuff.elf", "version": "1.15-dr-test3"} and oc["kzip"]["version"] == "1.15-dr-test3"
              and oc["pack"] is None and oc["websrv"] is None, "payloads loaded by other tools are found with their version %s" % oc)
        check(c.source("elfldr")["current"] is None and not os.path.exists(os.path.join(root, "data", "ps5-tools", "payloads", "elfldr")),
              "catalog sources are listed, not downloaded")
        code, body = c.req("POST", "/api/cloud/backup", {}, csrf=False)
        check(code == 403, "csrf header required")
        cfg = c.get("/api/config")
        check("gdrive_client_secret" not in cfg and cfg["gdrive_client_secret_set"], "secret never returned")
        tile_checks(c, root, port, lport)
        check(c.job("/api/cloud/backup")["error"] == "error.no_destination", "nothing to back up to before signing in or adding a destination")
        gd = [d for d in c.get("/api/backup/destinations")["destinations"] if d["type"] == "gdrive"]
        check(len(gd) == 1 and not gd[0]["enabled"], "Google Drive is not switched on before signing in %s" % gd)
        check(c.get("/api/cloud/status")["phone_signin"] is True, "phone sign-in offered")
        check(c.post("/api/cloud/link-code", {"code": "bad code"})[0] == 400, "malformed phone code rejected")
        j = c.job("/api/cloud/link-code", {"code": "4/wrong"})
        check(j["state"] == "failed" and not c.get("/api/cloud/status")["linked"], "rejected phone code leaves it unlinked %s" % j)
        code, _ = c.post("/api/backup/destinations", {"destinations": [{"type": "gdrive", "enabled": False},
                                                                          {"type": "usb", "name": "Stick", "path": "b", "enabled": False}]})
        check(code == 200, "Google Drive switched off next to a USB destination")
        j = c.job("/api/cloud/link-code", {"code": "4/good"})
        check(j["state"] == "done" and c.get("/api/cloud/status")["linked"], "phone code links %s" % j)
        ds = c.get("/api/backup/destinations")["destinations"]
        check([(d["type"], d["enabled"]) for d in ds] == [("gdrive", True), ("usb", False)],
              "signing in switches Google Drive on and leaves the others alone %s" % ds)
        os.remove(os.path.join(root, "data", "ps5-tools", "backup_dests.json"))
        stored = json.load(open(os.path.join(root, "data", "ps5-tools", "secure", "gdrive.json")))
        check(stored["client"] == "web" and stored["refresh_token"] == "rt-web", "phone sign-in stored with its client")
        check(b"rt-web" not in json.dumps(c.get("/api/status")).encode(), "phone token not exposed")
        j = c.job("/api/cloud/unlink")
        check(j["state"] == "done" and DRIVE.revoked == ["rt-web"] and not c.get("/api/cloud/status")["linked"], "phone sign-in unlinked %s" % j)
        DRIVE.revoked = []

        code, r = c.post("/api/cloud/link")
        seen_code = False
        for _ in range(50):
            s = c.get("/api/cloud/status")
            if s["link"]:
                seen_code = s["link"]["user_code"] == "ABCD-EFGH"
            if s["linked"]:
                break
            time.sleep(0.2)
        check(seen_code and s["linked"], "device flow links")
        tok = os.path.join(root, "data", "ps5-tools", "secure", "gdrive.json")
        check(stat.S_IMODE(os.stat(tok).st_mode) == 0o600, "token file mode 0600")
        check(stat.S_IMODE(os.stat(os.path.dirname(tok)).st_mode) == 0o700, "token dir mode 0700")
        check(b"rt-1" not in json.dumps(c.get("/api/status")).encode(), "token not exposed")

        scan = c.job("/api/saves/scan")["result"]
        users = {u["name"]: u for u in scan["users"]}
        check(set(users) == {"Max", "Guest's PS5"}, "users listed")
        titles = {t["title"]: t for t in users["Max"]["titles"]}
        check(titles["PPSA01234"]["name"] == "Test Game" and titles["PPSA01234"]["changed"], "title name and state")
        check(users["Guest's PS5"]["titles"][0]["ps4"], "ps4 save found")

        DRIVE.disabled = True
        j = c.job("/api/cloud/backup", timeout=60)
        check(j["state"] == "failed" and j["error"] == "error.drive_api_disabled", "turned-off Drive API named %s" % j)
        DRIVE.disabled = False
        os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA00002_000"))
        DRIVE.faults = ["stored", "lost"]
        j = c.job("/api/cloud/backup", timeout=120)
        check(j["state"] == "done", "backup ok %s" % j)
        res = j["result"]
        check({x["title"] for x in res["uploaded"]} == {"PPSA01234", "CUSA00001"}, "uploaded set %s" % res)
        check(DRIVE.probes >= 2 and not DRIVE.faults, "upload resumed after server errors (%d probes)" % DRIVE.probes)
        check([x["title"] for x in res["skipped_running"]] == ["PPSA00002"], "running game skipped")
        check(DRIVE.chunks >= 2, "resumable upload used multiple chunks")
        by_name = {f["name"]: f for f in DRIVE.files.values()}
        check("PS5 Saves" in by_name and "Max" in by_name and "Guest's PS5" in by_name, "folder layout")
        tars = [f for f in DRIVE.files.values() if f["name"].startswith("PPSA01234_")]
        check(len(tars) == 1 and by_name["PPSA01234"]["id"] in tars[0]["parents"], "archive in title folder")
        with tarfile.open(fileobj=io.BytesIO(tars[0]["data"])) as tf:
            names = tf.getnames()
            man = json.load(tf.extractfile("ps5-tools-manifest.json"))
        check("savedata_prospero/PPSA01234/sdimg_SAVE0" in names and "savedata_prospero_meta/user/PPSA01234/param.sfo" in names, "archive contents")
        check(man["title"] == "PPSA01234" and man["user"] == "Max", "manifest")

        j = c.job("/api/cloud/backup")
        check(j["result"]["uploaded"] == [] and j["result"]["unchanged"] >= 2, "unchanged saves skipped")
        shutil.rmtree(os.path.join(root, "mnt", "sandbox", "PPSA00002_000"))
        j = c.job("/api/cloud/backup")
        check([x["title"] for x in j["result"]["uploaded"]] == ["PPSA00002"], "catch-up after game exit")

        sandbox = os.path.join(root, "mnt", "sandbox", "PPSA00002_000")
        game = os.path.join(u1, "savedata_prospero", "PPSA00002", "sdimg_A")
        os.makedirs(sandbox)
        with open(game, "wb") as f:
            f.write(b"played more")
        j = c.job("/api/cloud/backup")
        check(j["result"]["uploaded"] == [] and [x["title"] for x in j["result"]["skipped_running"]] == ["PPSA00002"],
              "fresh in-game write waits to settle %s" % j["result"])
        settled = time.time() - 600
        os.utime(game, (settled, settled))
        j = c.job("/api/cloud/backup")
        check([x["title"] for x in j["result"]["uploaded"]] == ["PPSA00002"], "settled in-game save backed up %s" % j["result"])
        last = c.get("/api/cloud/recent?limit=1")["recent"][0]
        check(last["title"] == "PPSA00002" and last["live"] and last["error"] == "", "history marks in-game backup %s" % last)
        check(c.post("/api/config", {"backup_while_playing": False})[0] == 200 and c.get("/api/config")["backup_while_playing"] is False,
              "while-playing setting saved")
        with open(game, "wb") as f:
            f.write(b"played even more")
        os.utime(game, (settled, settled))
        j = c.job("/api/cloud/backup")
        check(j["result"]["uploaded"] == [] and [x["title"] for x in j["result"]["skipped_running"]] == ["PPSA00002"],
              "while-playing off waits for exit")
        c.post("/api/config", {"backup_while_playing": True})
        shutil.rmtree(sandbox)
        j = c.job("/api/cloud/backup")
        check([x["title"] for x in j["result"]["uploaded"]] == ["PPSA00002"] and not c.get("/api/cloud/recent?limit=1")["recent"][0]["live"],
              "catch-up after exit is not marked in game")
        prev = c.get("/api/config")["backup_interval_min"]
        c.post("/api/config", {"backup_interval_min": 1})
        check(c.get("/api/config")["backup_interval_min"] == 5, "interval floor is 5 minutes")
        c.post("/api/config", {"backup_interval_min": 10})
        check(c.get("/api/config")["backup_interval_min"] == 10, "10 minute interval accepted")
        c.post("/api/config", {"backup_interval_min": prev})

        for _ in range(3):
            time.sleep(1.1)
            check(c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True})["state"] == "done", "forced")
        tars = sorted(f["name"] for f in DRIVE.files.values() if f["name"].startswith("PPSA01234_"))
        check(len(tars) == 2, "retention keeps 2, got %d" % len(tars))

        lst = c.job("/api/cloud/list", {"user": "1eb71bbd", "title": "PPSA01234"})["result"]["items"]
        check(len(lst) == 2 and lst[0]["name"] > lst[1]["name"], "list newest first")
        ja = c.post("/api/cloud/list", {"user": "1eb71bbd", "title": "PPSA01234"})[1]["job"]
        jb = c.post("/api/cloud/list", {"user": "20000001", "title": "CUSA00001"})[1]["job"]
        check(ja != jb, "list jobs for different titles are not merged")
        ra, rb = c.wait(ja)["result"]["items"], c.wait(jb)["result"]["items"]
        check(ra and rb and all(x["name"].startswith("PPSA01234_") for x in ra) and all(x["name"].startswith("CUSA00001_") for x in rb),
              "each list job returns its own title")

        save = os.path.join(u1, "savedata_prospero", "PPSA01234", "sdimg_SAVE0")
        original = open(save, "rb").read()
        with open(save, "wb") as f:
            f.write(b"corrupted")
        with open(os.path.join(u1, "savedata_prospero", "PPSA01234", "stray"), "wb") as f:
            f.write(b"x")
        os.makedirs(os.path.join(root, "mnt", "sandbox", "PPSA01234_000"))
        check(c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234"})["error"] == "error.title_running", "restore blocked while running")
        shutil.rmtree(os.path.join(root, "mnt", "sandbox", "PPSA01234_000"))
        shared_checks(c, root)
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": lst[1]["id"]})
        check(j["state"] == "done", "restore ok %s" % j)
        check(open(save, "rb").read() == original, "save content restored")
        check(not os.path.exists(os.path.join(u1, "savedata_prospero", "PPSA01234", "stray")), "stale files removed")
        check(os.path.isfile(j["result"]["safety_copy"]), "safety copy kept")
        check(c.post("/api/cloud/restore", {"user": "1eb71bbd", "title": "../etc"})[0] == 400, "title validated")
        stamp = os.stat(save).st_mtime_ns
        folder = [f for f in DRIVE.files.values() if f["name"] == "PPSA01234" and f["mimeType"] == FOLDER][0]["id"]
        wrong = put_drive("PPSA01234_wrong.tar", folder, save_tar("PPSA09999", [("savedata_prospero/PPSA01234/sdimg_SAVE0", b"evil")]))
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": wrong})
        check(j["error"] == "error.bad_archive", "wrong-title backup rejected %s" % j)
        check(open(save, "rb").read() == original and os.stat(save).st_mtime_ns == stamp, "live save untouched, no rollback")
        good = DRIVE.files[lst[1]["id"]]["data"]
        cut = put_drive("PPSA01234_cut.tar", folder, good[:len(good) // 2])
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": cut})
        check(j["state"] == "failed", "truncated backup fails %s" % j)
        check(open(save, "rb").read() == original and os.stat(save).st_mtime_ns == stamp, "live save untouched by a failed extract")
        leftovers = [n for r in ("savedata_prospero", "savedata_prospero_meta") for n in os.listdir(os.path.join(u1, r)) if n.startswith(".ps5t-")]
        check(not leftovers, "restore staging cleaned %s" % leftovers)
        with DRIVE.lock:
            DRIVE.files.pop(wrong)
            DRIVE.files.pop(cut)

        code, r = c.post("/api/cloud/delete", {"file_id": lst[0]["id"]})
        check(code == 202, "delete accepted")
        time.sleep(1)
        check(lst[0]["id"] not in DRIVE.files, "deleted")

        with DRIVE.lock:
            DRIVE.files.pop(folder)
        j = c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True})
        check(j["state"] == "done", "backup recovers from a deleted folder %s" % j)
        nf = [f for f in DRIVE.files.values() if f["name"] == "PPSA01234" and f["mimeType"] == FOLDER]
        check(len(nf) == 1 and nf[0]["id"] != folder and any(nf[0]["id"] in f["parents"] for f in DRIVE.files.values()),
              "folder recreated after cache drop")
        DRIVE.faults = ["stall"] * 8
        j = c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True}, timeout=120)
        left = len(DRIVE.faults)
        DRIVE.faults = []
        check(j["state"] == "done" and j["result"]["failed"] == [] and left < 8, "a stalled upload is retried once and goes through %s" % j)
        DRIVE.faults = ["stall"] * 40
        t0 = time.time()
        j = c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True}, timeout=180)
        DRIVE.faults = []
        check(j["state"] == "failed" and j["error"] == "error.cloud_api" and time.time() - t0 < 120,
              "stalled upload gives up %s" % j)
        last = c.get("/api/cloud/recent?limit=1")["recent"][0]
        check(last["title"] == "PPSA01234" and last["error"] == "error.cloud_api" and last["size"] == 0, "failure kept in history %s" % last)
        DRIVE.faults = ["stall"] * 40
        c.job("/api/cloud/backup", {"user": "1eb71bbd", "title": "PPSA01234", "force": True}, timeout=180)
        DRIVE.faults = []
        fails = [x for x in c.get("/api/cloud/recent?limit=40")["recent"] if x["error"] and x["title"] == "PPSA01234"]
        check(len(fails) == 1, "repeated failures of one save keep a single history entry (%d)" % len(fails))

        hb = os.path.join(root, "data", "homebrew")
        app = os.path.join(hb, "My App")
        os.makedirs(os.path.join(app, "sce_sys"))
        os.makedirs(os.path.join(app, "data"))
        json.dump({"localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": "Cool App"}}},
                  open(os.path.join(app, "sce_sys", "param.json"), "w"))
        write(os.path.join(app, "sce_sys", "icon0.png"), b"\x89PNG app icon", "wb")
        write(os.path.join(app, "eboot.bin"), b"v1", "wb")
        write(os.path.join(app, "data", "settings.ini"), "a=1")
        os.makedirs(os.path.join(hb, ".hidden"))
        write(os.path.join(hb, "loose.txt"), "x")
        dump = os.path.join(hb, "Some Game PPSA09806")
        os.makedirs(os.path.join(dump, "sce_sys"))
        json.dump({"titleId": "PPSA09806", "applicationDrmType": "standard"}, open(os.path.join(dump, "sce_sys", "param.json"), "w"))
        write(os.path.join(dump, "eboot.bin"), b"game", "wb")
        fpkg = os.path.join(hb, "PPSA99923")
        os.makedirs(os.path.join(fpkg, "sce_sys"))
        json.dump({"titleId": "PPSA99923", "applicationDrmType": "free"}, open(os.path.join(fpkg, "sce_sys", "param.json"), "w"))
        write(os.path.join(fpkg, "eboot.bin"), b"app", "wb")
        check(c.get("/api/config")["backup_homebrew"] is False, "homebrew backup is off by default")
        scan = c.job("/api/saves/scan")["result"]
        check(not any(u["homebrew"] for u in scan["users"]), "no homebrew card while off")
        j = c.job("/api/cloud/backup", timeout=60)
        check(j["state"] == "done" and not [x for x in j["result"]["uploaded"] if x["user"] == "homebrew"], "homebrew skipped while off %s" % j)
        check(not [f for f in DRIVE.files.values() if f["name"] == "Homebrew apps"], "no homebrew folder while off")
        marker = b"LOSSLESS-MARKER"
        for f in (("ps5-tools", "lossless", "Lossless.dll"), ("ps5-fg-ng", "lsfg4.ngp")):
            os.makedirs(os.path.join(root, "data", *f[:-1]), exist_ok=True)
            write(os.path.join(root, "data", *f), marker, "wb")
        check(c.post("/api/config", {"backup_homebrew": True})[0] == 200 and c.get("/api/config")["backup_homebrew"] is True, "homebrew toggle saved")
        scan = c.job("/api/saves/scan")["result"]
        hbu = [u for u in scan["users"] if u["homebrew"]]
        check(len(hbu) == 1 and hbu[0]["id"] == "homebrew" and len(scan["users"]) == 3, "homebrew card next to the users %s" % [u["id"] for u in scan["users"]])
        apps = {x["title"]: x for x in hbu[0]["titles"]}
        check(set(apps) == {"My App", "PS5-Tools", "PPSA99923"}, "only app folders listed, retail game dumps skipped %s" % sorted(apps))
        check(apps["My App"]["name"] == "Cool App" and apps["PS5-Tools"]["name"] == "PS5-Tools" and apps["My App"]["changed"] and not apps["My App"]["running"],
              "app names and state %s" % apps)
        with urllib.request.urlopen(c.base + "/api/icon?title=My%20App", timeout=10) as resp:
            check(resp.read() == b"\x89PNG app icon", "app icon served")
        j = c.job("/api/cloud/backup", timeout=60)
        hbup = sorted(x["title"] for x in j["result"]["uploaded"] if x["user"] == "homebrew")
        check(j["state"] == "done" and hbup == ["My App", "PPSA99923", "PS5-Tools"], "homebrew apps backed up %s" % j)
        check(not [f for f in DRIVE.files.values() if marker in (f.get("data") or b"")], "Lossless Scaling files are in no backup")
        check(not [f for f in DRIVE.files.values() if f["name"].startswith("Some Game")], "retail game dump not uploaded")
        hbf = [f for f in DRIVE.files.values() if f["name"] == "Homebrew apps" and f["mimeType"] == FOLDER]
        appf = [f for f in DRIVE.files.values() if f["name"] == "My App" and f["mimeType"] == FOLDER]
        check(len(hbf) == 1 and len(appf) == 1 and hbf[0]["id"] in appf[0]["parents"], "PS5 Saves/Homebrew apps/My App layout")
        tars = [f for f in DRIVE.files.values() if f["name"].startswith("My App_") and f["name"].endswith(".tar")]
        check(len(tars) == 1 and appf[0]["id"] in tars[0]["parents"], "app archive in its folder")
        with tarfile.open(fileobj=io.BytesIO(tars[0]["data"])) as tf:
            names = tf.getnames()
            man = json.load(tf.extractfile("ps5-tools-manifest.json"))
        check("My App/eboot.bin" in names and "My App/data/settings.ini" in names and "My App/sce_sys/param.json" in names, "app archive contents %s" % names)
        check(man["kind"] == "homebrew" and man["title"] == "My App" and man["user"] == "Homebrew apps" and man["files"] == 4, "app manifest %s" % man)
        j = c.job("/api/cloud/backup")
        check(not [x for x in j["result"]["uploaded"] if x["user"] == "homebrew"], "unchanged apps skipped %s" % j["result"])
        write(os.path.join(app, "eboot.bin"), b"v2-local", "wb")
        write(os.path.join(app, "stray.bin"), b"stray", "wb")
        scan = c.job("/api/saves/scan")["result"]
        check([x for x in scan["users"] if x["homebrew"]][0]["titles"][0]["changed"], "edited app shows as changed")
        j = c.job("/api/cloud/restore", {"user": "homebrew", "title": "My App", "file_id": tars[0]["id"]})
        check(j["state"] == "done", "app restore ok %s" % j)
        check(open(os.path.join(app, "eboot.bin"), "rb").read() == b"v1" and open(os.path.join(app, "data", "settings.ini")).read() == "a=1",
              "app files restored")
        check(not os.path.exists(os.path.join(app, "stray.bin")), "files added since the backup are gone")
        kept = j["result"]["safety_copy"]
        check(kept == os.path.join(hb, ".ps5t-safety", "My App") and open(os.path.join(kept, "eboot.bin"), "rb").read() == b"v2-local"
              and os.path.isfile(os.path.join(kept, "stray.bin")), "replaced version kept as a safety copy %s" % kept)
        check(not os.path.exists(os.path.join(hb, ".ps5t-restore")), "app restore staging cleaned")
        scan = c.job("/api/saves/scan")["result"]
        check(sorted(x["title"] for x in [u for u in scan["users"] if u["homebrew"]][0]["titles"]) == ["My App", "PPSA99923", "PS5-Tools"],
              "safety and staging folders are not listed as apps")
        stamp = os.stat(os.path.join(app, "eboot.bin")).st_mtime_ns
        plain = put_drive("My App_plain.tar", appf[0]["id"], save_tar("My App", [("My App/eboot.bin", b"evil")]))
        j = c.job("/api/cloud/restore", {"user": "homebrew", "title": "My App", "file_id": plain})
        check(j["error"] == "error.bad_archive", "save-style archive rejected for an app %s" % j)
        other = save_tar("x", [("Other/eboot.bin", b"evil")]).replace(b'{"title": "x", "files": 1}', b'{"kind":"homebrew","title":"My App","files":1}')
        wrong = put_drive("My App_other.tar", appf[0]["id"], other)
        j = c.job("/api/cloud/restore", {"user": "homebrew", "title": "My App", "file_id": wrong})
        check(j["error"] == "error.bad_archive", "archive of another folder rejected %s" % j)
        check(open(os.path.join(app, "eboot.bin"), "rb").read() == b"v1" and os.stat(os.path.join(app, "eboot.bin")).st_mtime_ns == stamp
              and not os.path.exists(os.path.join(hb, "Other")), "live app untouched by rejected archives")
        ptitle = [f for f in DRIVE.files.values() if f["name"] == "PPSA01234" and f["mimeType"] == FOLDER][0]["id"]
        hbsave = save_tar("x", [("savedata_prospero/PPSA01234/sdimg_SAVE0", b"evil")]).replace(
            b'{"title": "x", "files": 1}', b'{"kind":"homebrew","title":"PPSA01234","files":1}')
        cross = put_drive("PPSA01234_cross.tar", ptitle, hbsave)
        j = c.job("/api/cloud/restore", {"user": "1eb71bbd", "title": "PPSA01234", "file_id": cross})
        check(j["error"] == "error.bad_archive", "app archive rejected as a game save %s" % j)
        for bad in ["../etc", ".ps5t-safety", "a/b", "x" * 64, ""]:
            check(c.post("/api/cloud/restore", {"user": "homebrew", "title": bad})[0] == 400, "app name validated: %r" % bad[:12])
        check(c.post("/api/cloud/backup", {"user": "homebrew", "title": "x" * 70})[0] == 400, "over-long app name refused for backup")
        check(c.post("/api/cloud/list", {"user": "homebrew", "title": "../x"})[0] == 400, "app name validated for listing")
        lst = c.job("/api/cloud/list", {"user": "homebrew", "title": "My App"})["result"]["items"]
        check(sorted(x["name"] for x in lst if x["name"].startswith("My App_2")) == [tars[0]["name"]], "app versions listed %s" % [x["name"] for x in lst])
        with DRIVE.lock:
            for fid in (plain, wrong, cross):
                DRIVE.files.pop(fid)
        c.post("/api/config", {"backup_homebrew": False})
        j = c.job("/api/cloud/backup", {"user": "homebrew", "title": "My App", "force": True})
        check(j["state"] == "done" and [x["title"] for x in j["result"]["uploaded"]] == ["My App"], "app button backs up while the toggle is off %s" % j)
        scan = c.job("/api/saves/scan")["result"]
        check(not any(u["homebrew"] for u in scan["users"]), "homebrew card hidden again when off")
        shutil.rmtree(app)
        shutil.rmtree(dump)
        shutil.rmtree(fpkg)
        shutil.rmtree(os.path.join(hb, ".ps5t-safety"))
        shutil.rmtree(os.path.join(hb, ".hidden"))
        os.remove(os.path.join(hb, "loose.txt"))

        j = c.job("/api/payloads/check")
        p = c.get("/api/payloads")["sources"][0]
        check(p["latest"] == "v1.00" and p["current"] is None, "check finds release")
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        check(j["state"] == "done" and j["result"]["changed"], "download %s" % j)
        data1 = GH.blobs["v1.00"]
        check(j["result"]["sha256"] == hashlib.sha256(data1).hexdigest(), "sha256 reported")
        GH.delay = 1.0
        r1 = c.post("/api/payloads/update", {"id": "kstuff"})[1]["job"]
        r2 = c.post("/api/payloads/update", {"id": "kstuff-b"})[1]["job"]
        r3 = c.post("/api/payloads/update", {"id": "kstuff"})[1]["job"]
        check(r1 != r2 and r1 == r3, "update jobs dedup per source only (%s %s %s)" % (r1, r2, r3))
        jb = c.wait(r2)
        GH.delay = 0
        check(jb["state"] == "done" and c.source("kstuff-b")["current"]["version"] == "v1.00", "second source updated %s" % jb)
        check(c.source("kstuff-b")["current"]["name"] == "kstuff.elf", "a kstuff* pattern skips checksum files next to the payload %s" % c.source("kstuff-b")["current"])
        GH.version = "v1.11"
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        p = c.get("/api/payloads")["sources"][0]
        check(p["current"]["version"] == "v1.11" and p["previous"]["version"] == "v1.00", "previous kept")
        check(p["current"]["file"] != p["previous"]["file"] and not p["pinned"], "versions stored side by side")
        GH.html = True
        GH.version = "v1.50"
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        GH.html = False
        GH.version = "v1.11"
        p = c.get("/api/payloads")["sources"][0]
        check(j["error"] == "error.not_payload" and p["current"]["version"] == "v1.11", "non-ELF download rejected %s" % j)
        kdir = os.path.join(root, "data", "ps5-tools", "payloads", "kstuff")
        check(sorted(os.listdir(kdir)) == sorted(["meta.json", p["current"]["file"], p["previous"]["file"]]), "no stray files %s" % os.listdir(kdir))
        j = c.job("/api/payloads/update", {"id": "kzip"})
        check(j["state"] == "done" and j["result"]["sha256"] == hashlib.sha256(elf_blob("rel")).hexdigest(), "release member preferred over debug %s" % j)
        GH.extra["kzip"] = ("k2", "kstuff-bundle.zip", zip_bytes([("kstuff.elf", b"<html>not found</html>" * 10)]))
        j = c.job("/api/payloads/update", {"id": "kzip"})
        check(j["error"] == "error.not_payload" and c.source("kzip")["current"]["version"] == "k1", "non-ELF archive member rejected %s" % j)
        pack = os.path.join(root, "user", "download", "PACK0001")
        j = c.job("/api/payloads/update", {"id": "pack"})
        check(j["state"] == "done" and j["result"]["files"] == 2 and open(os.path.join(pack, "a.txt")).read() == "new-a", "files installed %s" % j)
        GH.extra["pack"] = ("p2", "pack.zip", zip_bytes([("a.txt", b"bad-a"), ("sub/b.bin", random.Random(2).randbytes(200000))], corrupt="sub/b.bin"))
        j = c.job("/api/payloads/update", {"id": "pack"})
        check(j["state"] == "failed" and open(os.path.join(pack, "a.txt")).read() == "new-a" and
              open(os.path.join(pack, "sub", "b.bin"), "rb").read() == random.Random(1).randbytes(200000), "corrupt archive leaves files %s" % j)
        check(not [n for n in os.listdir(pack) if n.startswith(".ps5t-")] and c.source("pack")["current"]["version"] == "p1", "staging cleaned")
        j = c.job("/api/payloads/update", {"id": "flat"})
        check(j["error"] == "error.exists" and not os.path.exists(os.path.join(root, "user", "download", "FLAT0001", "a.txt")),
              "flattened name collision rejected %s" % j)
        GH.delay = 2
        jid = c.post("/api/payloads/check")[1]["job"]
        time.sleep(0.3)
        c.post("/api/jobs/cancel", {"id": jid})
        j = c.wait(jid)
        GH.delay = 0
        check(j["state"] == "cancelled" and j["error"] == "error.cancelled", "cancelled check reported truthfully %s" % j)
        j = c.job("/api/payloads/rollback", {"id": "kstuff"})
        p = c.get("/api/payloads")["sources"][0]
        check(p["current"]["version"] == "v1.00" and p["previous"]["version"] == "v1.11", "rollback swaps")
        cur = os.path.join(root, "data", "ps5-tools", "payloads", "kstuff", p["current"]["file"])
        check(open(cur, "rb").read() == data1, "rolled back bytes")
        GH.version = "v2.00"
        GH.bad_digest = True
        check(c.job("/api/payloads/update", {"id": "kstuff"})["error"] == "error.checksum_mismatch", "digest verified")
        GH.bad_digest = False
        for _ in range(30):
            if c.get("/api/status")["elfldr"]:
                break
            time.sleep(0.5)
        check(c.get("/api/status")["elfldr"], "elfldr probe online")
        elf.reject = True
        j = c.job("/api/payloads/load", {"id": "kstuff"})
        check(j["state"] == "failed" and j["error"] == "error.elfldr_rejected", "elfldr rejection reported %s" % j)
        elf.reject = False
        j = c.job("/api/payloads/load", {"id": "kstuff"})
        time.sleep(0.5)
        check(j["state"] == "done" and elf.received and elf.received[-1] == data1, "payload sent to elfldr")
        j = c.job("/api/payloads/load", {"id": "kstuff"})
        check(j["error"] == "error.already_loaded_this_boot", "kernel payload not sent twice per boot %s" % j)
        runtime_checks(c, root, proc, elf)
        check(c.get("/api/autoload")["override"] == "", "no overriding autoloader by default")
        os.makedirs(os.path.join(root, "mnt", "usb0", "ps5_autoloader"))
        check(c.get("/api/autoload")["override"] == "", "usb folder without autoload.txt ignored")
        open(os.path.join(root, "mnt", "usb0", "ps5_autoloader", "autoload.txt"), "w").write("x.elf\n")
        check(c.get("/api/autoload")["override"] == "/mnt/usb0/ps5_autoloader/autoload.txt", "usb autoloader override detected")
        app_dir = os.path.join(root, "data", "ps5_autoloader_PPSA01650")
        os.makedirs(app_dir)
        open(os.path.join(app_dir, "autoload.txt"), "w").write("y.elf\n")
        st = c.get("/api/autoload")
        check(st["override"] == "/mnt/usb0/ps5_autoloader/autoload.txt", "launcher list does not replace the generic list")
        check(st["entries"] == [{"entry": "PPSA01650", "path": "/data/ps5_autoloader_PPSA01650/autoload.txt"}],
              "launcher list reported %s" % st["entries"])
        usb_app = os.path.join(root, "mnt", "usb0", "ps5_autoloader_bdjb")
        os.makedirs(usb_app)
        open(os.path.join(usb_app, "autoload.txt"), "w").write("z.elf\n")
        usb_same = os.path.join(root, "mnt", "usb1", "ps5_autoloader_PPSA01650")
        os.makedirs(usb_same)
        open(os.path.join(usb_same, "autoload.txt"), "w").write("w.elf\n")
        got = {e["entry"]: e["path"] for e in c.get("/api/autoload")["entries"]}
        check(got == {"bdjb": "/mnt/usb0/ps5_autoloader_bdjb/autoload.txt", "PPSA01650": "/mnt/usb1/ps5_autoloader_PPSA01650/autoload.txt"},
              "usb launcher list outranks the internal one %s" % got)
        shutil.rmtree(usb_app)
        shutil.rmtree(usb_same)
        shutil.rmtree(app_dir)
        os.remove(os.path.join(root, "mnt", "usb0", "ps5_autoloader", "autoload.txt"))
        check(c.post("/api/payloads/sources", [{"id": "BAD ID", "repo": "a/b"}])[0] == 400, "source id validated")
        check(c.post("/api/payloads/sources", [{"id": "x", "type": "url", "url": "http://insecure"}])[0] == 400, "https enforced")

        al = os.path.join(root, "data", "ps5_autoloader")
        cfg_list = lambda: [(x["id"], x["delay_ms"]) for x in c.get("/api/config")["autoload"]]
        c.post("/api/config", {"autoload": [{"id": "kstuff-ng", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(j["state"] == "done" and j["result"]["applied"] is True, "autoload switch applies to a list it did not write %s" % j)
        check(open(os.path.join(al, "autoload.txt")).read() == "kstuff-dr-ci.elf\n!3000\nold.elf\n",
              "switch puts a kernel payload first with a 3 second wait without touching other lines")
        check(os.path.isfile(os.path.join(al, "kstuff-dr-ci.elf")), "switched-on payload copied next to the list")
        check(cfg_list() == [("kstuff-dr-ci", 3000), ("ps5-tools", 0)], "switch takes the place of the other kstuff in the list %s" % cfg_list())
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(open(os.path.join(al, "autoload.txt")).read() == "kstuff-dr-ci.elf\n!3000\nold.elf\n", "switching on twice adds nothing")
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": False})
        check(j["state"] == "done" and open(os.path.join(al, "autoload.txt")).read() == "old.elf\n", "switching off removes only its lines")
        check(cfg_list() == [("ps5-tools", 0)], "switching off removes the whole kstuff group %s" % cfg_list())
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(cfg_list() == [("kstuff-dr-ci", 3000), ("ps5-tools", 0)], "switching kstuff back on puts it first again %s" % cfg_list())
        check(open(os.path.join(al, "autoload.txt")).read() == "kstuff-dr-ci.elf\n!3000\nold.elf\n", "kstuff back at the top of the list")
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": False})
        check(open(os.path.join(al, "autoload.txt")).read() == "old.elf\n", "switching off again leaves no stray wait")
        j = c.job("/api/autoload/toggle", {"id": "websrv", "on": True})
        check(j["state"] == "done" and open(os.path.join(al, "autoload.txt")).read() == "old.elf\n!30000\nwebsrv.elf\n",
              "an ordinary payload still loads 30 seconds after the rest %s" % j)
        check(cfg_list() == [("ps5-tools", 30000), ("websrv", 0)], "ordinary payload appended to the config list %s" % cfg_list())
        j = c.job("/api/autoload/toggle", {"id": "websrv", "on": False})
        check(open(os.path.join(al, "autoload.txt")).read() == "old.elf\n" and cfg_list() == [("ps5-tools", 0)],
              "switching the ordinary payload off restores both lists %s" % cfg_list())
        open(os.path.join(al, "autoload.txt"), "w").write("old.elf\nkstuff-ng.elf\n!3000\n")
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(open(os.path.join(al, "autoload.txt")).read() == "old.elf\nkstuff-dr-ci.elf\n!3000\n",
              "switching kstuff source swaps its line in someone else's list instead of adding a second kstuff")
        open(os.path.join(al, "autoload.txt"), "w").write("old.elf\n")
        c.post("/api/config", {"autoload": [{"id": "kstuff", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
        for n in os.listdir(al):
            if n.startswith("autoload.txt.bak-") or n == "kstuff-dr-ci.elf":
                os.remove(os.path.join(al, n))
        check(c.post("/api/autoload/toggle", {"id": "BAD ID", "on": True})[0] == 400, "autoload switch validates the id")
        check(c.post("/api/autoload/toggle", {"id": "nope", "on": True})[0] == 400, "autoload switch needs a known payload")
        prev = c.get("/api/autoload/preview")
        check(prev["ok"] and prev["text"] == "kstuff.elf\n!3000\nps5-tools.elf\n", "autoload preview %r" % prev)
        j = c.job("/api/autoload/setup", {"confirm": True})
        check(open(os.path.join(al, "autoload.txt")).read() == "kstuff.elf\n!3000\nps5-tools.elf\n", "autoload written")
        check(open(os.path.join(al, "kstuff.elf"), "rb").read() == data1, "kstuff copied")
        check(open(os.path.join(al, "ps5-tools.elf"), "rb").read() == b"\x7fELF self", "self copied")
        baks = [n for n in os.listdir(al) if n.startswith("autoload.txt.bak-")]
        check(len(baks) == 1 and open(os.path.join(al, baks[0])).read() == "old.elf\n", "old autoload backed up")
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(j["state"] == "done" and j["result"]["applied"] is True, "autoload switch updates the list it wrote %s" % j)
        check(open(os.path.join(al, "autoload.txt")).read() == "kstuff.elf\n!3000\nkstuff-dr-ci.elf\n!3000\nps5-tools.elf\n",
              "switched-on kernel payload joins the kernel payloads before the rest in PS5-Tools' own list")
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": False})
        check(j["state"] == "done" and open(os.path.join(al, "autoload.txt")).read() == "kstuff.elf\n!3000\nps5-tools.elf\n",
              "switching off restores PS5-Tools' own list")
        c.post("/api/config", {"autoload": [{"id": "kstuff-ng", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(cfg_list() == [("kstuff-dr-ci", 3000), ("ps5-tools", 0)], "switching kstuff source keeps its place and wait %s" % cfg_list())
        c.post("/api/config", {"autoload": [{"id": "kstuff", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
        for name in ("autoload.txt", os.path.join("..", "ps5-tools", "autoload-managed.txt")):
            open(os.path.join(al, name), "w").write("kstuff.elf\n!3000\nps5-tools.elf\n")
        check(len([n for n in os.listdir(al) if n.startswith("autoload.txt.bak-")]) == 1, "switch keeps the single backup")
        GH.version = "v3.00"
        new = elf_blob("v3.00")
        check(c.post("/api/config", {"autoload_sync": False})[1]["autoload_sync"] is False, "autoload sync can be turned off")
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        check(j["state"] == "done" and j["result"]["autoload_synced"] is False, "update without sync %s" % j)
        check(open(os.path.join(al, "kstuff.elf"), "rb").read() != new, "autoloader copy untouched when sync is off")
        c.post("/api/config", {"autoload_sync": True})
        check(c.get("/api/config")["keep_awake"] == 1, "keep awake defaults to during transfers")
        check(c.post("/api/config", {"keep_awake": 2})[1]["keep_awake"] == 2, "keep awake can be set to always")
        check(c.post("/api/config", {"keep_awake": 9})[1]["keep_awake"] == 2, "keep awake is clamped")
        c.post("/api/config", {"keep_awake": 1})
        GH.version = "v3.01"
        new = elf_blob("v3.01")
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        check(j["state"] == "done" and j["result"]["autoload_synced"] is False and j["result"]["autoload_held"], "kernel update held back %s" % j)
        check(open(os.path.join(al, "kstuff.elf"), "rb").read() == data1, "autoloader keeps the version that runs")
        check(len([n for n in os.listdir(al) if n.startswith("autoload.txt.bak-")]) == 1, "unchanged autoload.txt not rewritten")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["added"] is False, "self already listed %s" % j)
        check(len([n for n in os.listdir(al) if n.startswith("autoload.txt.bak-")]) == 1, "listed self leaves autoload.txt alone")
        kept = open(os.path.join(al, "autoload.txt")).read()
        open(os.path.join(al, "autoload.txt"), "w").write("a.elf\n!500\n ps5-tools.elf.old\r\nb.elf")
        os.remove(os.path.join(al, "ps5-tools.elf"))
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["added"] is True, "self appended %s" % j)
        check(open(os.path.join(al, "autoload.txt"), "rb").read() == b"a.elf\n!500\n ps5-tools.elf.old\r\nb.elf\nps5-tools.elf\n",
              "self appended after existing entries")
        check(open(os.path.join(al, "ps5-tools.elf"), "rb").read() == b"\x7fELF self", "self copied for autoloader")
        extra = sorted(n for n in os.listdir(al) if n.startswith("autoload.txt.bak-"))
        check(len(extra) == 2, "append keeps a backup")
        os.remove(os.path.join(al, "autoload.txt"))
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and open(os.path.join(al, "autoload.txt")).read() == "ps5-tools.elf\n", "self list created")
        ovr = os.path.join(root, "data", "ps5_autoloader_PPSA09999")
        os.makedirs(ovr)
        open(os.path.join(ovr, "autoload.txt"), "w").write("y.elf\n")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["entries"] == 1 and j["result"]["added"] is False, "self added to a launcher list %s" % j)
        check(open(os.path.join(ovr, "autoload.txt")).read() == "y.elf\nps5-tools.elf\n", "launcher list appended")
        check(open(os.path.join(ovr, "ps5-tools.elf"), "rb").read() == b"\x7fELF self", "self copied next to the launcher list")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["entries"] == 0, "launcher list not appended twice %s" % j)
        shutil.rmtree(ovr)
        usb_gen = os.path.join(root, "mnt", "usb0", "ps5_autoloader")
        open(os.path.join(usb_gen, "autoload.txt"), "w").write("u.elf\n")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["path"] == "/mnt/usb0/ps5_autoloader/autoload.txt" and j["result"]["added"] is True,
              "self added to the usb list that wins %s" % j)
        check(open(os.path.join(usb_gen, "autoload.txt")).read() == "u.elf\nps5-tools.elf\n", "usb list appended")
        shutil.rmtree(usb_gen)
        PM.on = True
        open(os.path.join(al, "autoload.txt"), "w").write("pldmgr.elf\n")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["via"] == "pldmgr" and j["result"]["added"] is True,
              "self added through Payload Manager %s" % j)
        check(PM.files.get("ps5-tools.elf") == b"\x7fELF self" and PM.unmarked == 0, "self stored in Payload Manager")
        check(PM.config["AUTOLOAD_LIST"] == "local/x.elf,local/ps5-tools.elf" and PM.config["AUTOLOAD_ENABLED"] is True,
              "Payload Manager autoload list extended and enabled %s" % PM.config)
        check(open(os.path.join(al, "autoload.txt")).read() == "pldmgr.elf\n", "autoloader list left to Payload Manager")
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["added"] is False and PM.config["AUTOLOAD_LIST"].count("ps5-tools") == 1,
              "Payload Manager entry not duplicated")
        j = c.job("/api/autoload/toggle", {"id": "websrv", "on": True})
        check(j["state"] == "done" and j["result"]["via"] == "pldmgr" and PM.config["AUTOLOAD_LIST"].endswith(",local/websrv.elf")
              and "websrv.elf" in PM.files and open(os.path.join(al, "autoload.txt")).read() == "pldmgr.elf\n",
              "the Autoload switch goes through Payload Manager when it runs autoload %s %s" % (j, PM.config))
        PM.files["kstuff-ng.elf"] = b"\x7fELF ng"
        PM.config["AUTOLOAD_LIST"] = "local/kstuff-ng.elf," + PM.config["AUTOLOAD_LIST"]
        j = c.job("/api/autoload/toggle", {"id": "kstuff-dr-ci", "on": True, "confirm": True})
        check(j["state"] == "done" and PM.config["AUTOLOAD_LIST"].startswith("local/kstuff-dr-ci.elf,")
              and "kstuff-ng" not in PM.config["AUTOLOAD_LIST"],
              "a kernel payload goes first in Payload Manager's list and replaces the other kstuff %s %s" % (j, PM.config))
        for pid in ("kstuff-dr-ci", "websrv"):
            j = c.job("/api/autoload/toggle", {"id": pid, "on": False})
        check(j["state"] == "done" and PM.config["AUTOLOAD_LIST"].split(",") == ["local/x.elf", "local/ps5-tools.elf"]
              and open(os.path.join(al, "autoload.txt")).read() == "pldmgr.elf\n",
              "switching off removes only that payload from Payload Manager's list %s" % PM.config)
        c.post("/api/config", {"autoload": [{"id": "kstuff", "delay_ms": 3000}, {"id": "ps5-tools", "delay_ms": 0}]})
        saved = open(os.path.join(al, "autoload.txt")).read()
        os.remove(os.path.join(al, "autoload.txt"))
        PM.config["AUTOLOAD_LIST"] = ""
        j = c.job("/api/autoload/self")
        check(j["state"] == "done" and j["result"]["via"] == "pldmgr" and PM.config["AUTOLOAD_LIST"] == "local/ps5-tools.elf"
              and not os.path.exists(os.path.join(al, "autoload.txt")), "running Payload Manager used when no list exists")
        PM.on = False
        open(os.path.join(al, "autoload.txt"), "w").write(saved)
        for n in os.listdir(al):
            if n.startswith("autoload.txt.bak-") and n not in extra[:1]:
                os.remove(os.path.join(al, n))
        open(os.path.join(al, "autoload.txt"), "w").write(kept)
        j = c.job("/api/payloads/rollback", {"id": "kstuff"})
        check(j["state"] == "done" and open(os.path.join(al, "kstuff.elf"), "rb").read() == data1 and j["result"]["autoload_held"],
              "rollback to a version that never ran here is held back too %s" % j)
        p = c.source("kstuff")
        check(p["pinned"] and p["current"]["version"] == "v3.00", "rollback pins the source")
        srcs = c.get("/api/payloads")["sources"]
        for x in srcs:
            x["auto_update"] = x["id"] == "kstuff"
        check(c.post("/api/payloads/sources", srcs)[0] == 200, "auto update enabled")
        j = c.job("/api/payloads/auto")
        check(j["state"] == "done" and j["result"]["updated"] == 0 and c.source("kstuff")["current"]["version"] == "v3.00",
              "auto update skips a pinned source %s" % j)
        j = c.job("/api/payloads/update", {"id": "kstuff", "version": "v0.90"})
        p = c.source("kstuff")
        check(j["state"] == "done" and p["current"]["version"] == "v0.90" and p["pinned"], "older pick pins %s" % j)
        GH.version = "v3.02"
        os.remove(os.path.join(kdir, p["current"]["file"]))
        j = c.job("/api/payloads/update", {"id": "kstuff"})
        p = c.source("kstuff")
        check(j["state"] == "done" and p["current"]["version"] == "v3.02" and not p["pinned"] and
              open(os.path.join(kdir, p["current"]["file"]), "rb").read() == elf_blob("v3.02"), "missing current file recovers, pin cleared %s" % j)
        code, cfgr = c.post("/api/config", {"autoload": [{"id": "etahen", "delay_ms": 0}]})
        check(not c.get("/api/autoload/preview")["ok"] and c.get("/api/autoload/preview")["missing"] == "etahen", "missing payload reported")

        with DRIVE.lock:
            DRIVE.access.clear()
            DRIVE.refresh_token = "rt-dead"
        j = c.job("/api/cloud/backup", {"force": True})
        s = c.get("/api/cloud/status")
        check(j["error"] == "error.relink_required" and not s["linked"] and s["relink"], "revoked sign-in needs relink %s %s" % (j, s))
        check(c.job("/api/cloud/backup")["error"] == "error.relink_required", "no backups while relink is pending")
        DRIVE.refresh_token = "rt-1"
        c.post("/api/cloud/link")
        for _ in range(50):
            s = c.get("/api/cloud/status")
            if s["linked"]:
                break
            time.sleep(0.2)
        check(s["linked"] and not s["relink"], "relink clears the flag")

        check(c.get("/api/status")["busy"] == 0, "no stuck jobs")
        j = c.job("/api/cloud/unlink")
        check(j["state"] == "done" and not os.path.exists(tok) and DRIVE.revoked == ["rt-1"], "unlink revokes and deletes token")
        kept = [n for n in os.listdir(os.path.join(root, "data", "ps5-tools", "state")) if "_" in n and "@" not in n]
        check(kept == [], "signing out forgets what was uploaded to that account %s" % kept)
        check(not c.get("/api/cloud/status")["linked"], "unlinked")

        ds = c.get("/api/backup/destinations")["destinations"]
        check([d["id"] for d in ds] == ["gdrive"], "Google Drive is the default destination %s" % ds)
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "ftp", "host": ""}]})
        check(code == 400 and r["error"] == "error.dest_host", "destination needs a host %s" % r)
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "smb", "host": "nas"}]})
        check(code == 400 and r["error"] == "error.dest_share", "SMB needs a share %s" % r)
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "sftp", "host": "nas", "path": "a/../b"}]})
        check(code == 400 and r["error"] == "error.dest_path", "folder cannot climb %s" % r)
        code, r = c.post("/api/backup/destinations", {"destinations": [{"type": "gdrive"}, {"type": "gdrive"}]})
        check(code == 400, "only one Google Drive destination")
        code, r = c.post("/api/backup/destinations", {"destinations": [
            {"type": "ftp", "name": "NAS", "host": "127.0.0.1", "port": 1, "path": "/backups//ps5/", "user": "me", "password": "pw-ftp-secret"},
            {"type": "gdrive", "enabled": False}]})
        ds = r["destinations"]
        check(code == 200 and [d["type"] for d in ds] == ["ftp", "gdrive"] and ds[0]["id"].startswith("d") and ds[0]["has_password"]
              and ds[0]["path"] == "backups/ps5" and not ds[1]["enabled"], "destinations saved in order %s" % ds)
        check("pw-ftp-secret" not in json.dumps(c.get("/api/backup/destinations")) and "pw-ftp-secret" not in json.dumps(c.get("/api/cloud/status")),
              "passwords never leave the console")
        fid = ds[0]["id"]
        pwfile = os.path.join(root, "data", "ps5-tools", "secure", "destpw_%s.json" % fid)
        check(os.path.isfile(pwfile) and stat.S_IMODE(os.stat(pwfile).st_mode) == 0o600, "password stored privately")
        code, r = c.post("/api/backup/destinations", {"destinations": [dict(ds[1], enabled=True), dict(ds[0], name="Attic")]})
        ds = r["destinations"]
        check(code == 200 and [d["type"] for d in ds] == ["gdrive", "ftp"] and ds[1]["id"] == fid and ds[1]["has_password"] and ds[1]["name"] == "Attic",
              "reorder keeps id and password %s" % ds)
        j = c.job("/api/backup/destinations/test", {"type": "ftp", "host": "127.0.0.1", "port": 1})
        check(j["state"] == "failed" and j["error"] == "error.server_unreachable", "test reports an unreachable server %s" % j)
        j = c.job("/api/cloud/backup", {"force": True})
        check(j["state"] == "failed" and j["error"] in ("error.not_linked", "error.server_unreachable"), "backup reports unusable destinations %s" % j)
        code, r = c.post("/api/backup/destinations", {"destinations": [dict(ds[0])]})
        check(code == 200 and len(r["destinations"]) == 1 and not os.path.exists(pwfile), "removed destination forgets its password")
        with urllib.request.urlopen(c.base + "/", timeout=5) as r:
            check(b"PS5-Tools" in r.read(), "index served")
        with urllib.request.urlopen(c.base + "/i18n/ja.json", timeout=5) as r:
            check("nav.home" in json.loads(r.read()), "locale served")
        check(c.get("/api/payloads")["restart"] == {"console": False, "self": False}, "no restart recommended for a kernel update that is held back")
        self_new = elf_blob("ps5-tools-9.9.9")
        GH.extra["ps5tools"] = ("v0.0.1", "ps5-tools.elf", elf_blob("ps5-tools-0.0.1"))
        srcs = json.load(open(os.path.join(root, "data", "ps5-tools", "payloads.json")))
        for s in srcs:
            if s["id"] == "ps5-tools":
                s["repo"] = "test/ps5tools"
        check(c.post("/api/payloads/sources", srcs)[0] == 200, "self source pointed at a test release")
        c.job("/api/payloads/update", {"id": "ps5-tools"})
        running = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "VERSION")).read().strip()
        check(c.source("ps5-tools")["current"]["version"] == "v" + running,
              "PS5-Tools shows the running version when it is newer than the recorded one %s" % c.source("ps5-tools")["current"])
        GH.extra["ps5tools"] = ("v9.9.9", "ps5-tools.elf", self_new)
        j = c.job("/api/payloads/update", {"id": "ps5-tools"})
        check(j["state"] == "done" and j["result"]["restart"] == "self", "self update asks for a restart %s" % j)
        app = os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf")
        check(open(app, "rb").read() == self_new, "self update replaces the home screen app's eboot.elf")
        check(open(os.path.join(root, "data", "ps5_autoloader", "ps5-tools.elf"), "rb").read() == self_new or
              not os.path.exists(os.path.join(root, "data", "ps5_autoloader", "ps5-tools.elf")), "self update refreshes the autoload copy")
        check(c.post("/api/system/reboot")[0] == 200, "console reboot accepted")
        check(c.post("/api/system/reboot")[0] == 409, "second power request refused while one is pending")
        proc.wait(timeout=20)
        check(proc.returncode == 0 and os.path.exists(os.path.join(root, "reboot.marker")),
              "services stopped cleanly before the console reboot was requested")
        proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(40):
            try:
                c.get("/api/auth")
                break
            except Exception:
                time.sleep(0.25)
        elf.reject = True
        code, body = c.post("/api/system/restart")
        check(code == 502 and c.get("/api/auth") is not None, "restart refused when no loader takes the ELF %s" % body)
        PM.on = True
        check(c.post("/api/system/restart")[0] == 200, "restart falls back to Payload Manager")
        proc.wait(timeout=10)
        check(proc.returncode == 0 and PM.launched == ["local/ps5-tools.elf"] and PM.unmarked == 0,
              "Payload Manager asked to start the stored copy %s" % PM.launched)
        PM.on = False
        elf.reject = False
        ran_file = os.path.join(root, "data", "ps5-tools", "state", "last-backup")
        check(int(open(ran_file).read()) > 1700000000, "last backup time is stored")
        ran = int(time.time())
        with open(ran_file, "w") as f:
            f.write("%d\n" % ran)
        proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(40):
            try:
                c.get("/api/auth")
                break
            except Exception:
                time.sleep(0.25)
        ids = [x["id"] for x in c.get("/api/payloads")["sources"]]
        check("shadowmountplus" not in ids and "etahen" not in ids and "elfldr" in ids, "removed catalog source stays removed after restart %s" % ids)
        seen = c.get("/api/cloud/status")["last_run"]
        check(seen >= ran, "last backup time is kept after a restart %d %d" % (seen, ran))
        sent = len(elf.received)
        check(c.post("/api/system/restart")[0] == 200, "self restart accepted")
        proc.wait(timeout=10)
        for stray in ("swap.tmp", "download.tmp", "v-deadbeefdeadbeef.elf"):
            with open(os.path.join(kdir, stray), "wb") as f:
                f.write(b"x")
        check(proc.returncode == 0 and len(elf.received) == sent + 1 and elf.received[-1].startswith(b"\x7fELF"),
              "self restart handed the ELF to the loader and exited")
        app = os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf")
        os.makedirs(os.path.dirname(app), exist_ok=True)
        had = open(app, "rb").read() if os.path.isfile(app) else None
        manual = elf_blob("ps5-tools-manual")
        with open(app, "wb") as f:
            f.write(manual)
        later = time.time() + 120
        os.utime(app, (later, later))
        proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(40):
            try:
                c.get("/api/auth")
                break
            except Exception:
                time.sleep(0.25)
        check(c.post("/api/system/restart")[0] == 200, "restart after a newer copy lands in the homebrew folder")
        proc.wait(timeout=10)
        check(proc.returncode == 0 and elf.received[-1] == manual,
              "restart runs the newer homebrew copy instead of the older stored update")
        if had is None:
            os.remove(app)
        else:
            with open(app, "wb") as f:
                f.write(had)
            os.utime(app, (0, 0))

        def relaunch():
            pr = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
            for _ in range(40):
                try:
                    c.get("/api/auth")
                    break
                except Exception:
                    time.sleep(0.25)
            return pr

        def self_auto(on):
            srcs = c.get("/api/payloads")["sources"]
            for x in srcs:
                if x["id"] == "ps5-tools":
                    x["auto_update"] = on
            check(c.post("/api/payloads/sources", srcs)[0] == 200, "self auto-update set to %s" % on)

        marker = os.path.join(root, "data", "ps5-tools", "auto-update-default")
        cfgp = os.path.join(root, "data", "ps5-tools", "config.json")
        srcp = os.path.join(root, "data", "ps5-tools", "payloads.json")
        check(os.path.isfile(marker), "automatic-update default recorded once")
        cfg = json.load(open(cfgp))
        cfg["auto_update"] = False
        json.dump(cfg, open(cfgp, "w"))
        srcs = json.load(open(srcp))
        for x in srcs:
            if x["id"] == "ps5-tools":
                x["auto_update"] = False
        json.dump(srcs, open(srcp, "w"))
        os.remove(marker)
        proc = relaunch()
        for _ in range(40):
            if c.get("/api/config")["auto_update"] is True:
                break
            time.sleep(0.25)
        check(c.get("/api/config")["auto_update"] is True and c.source("ps5-tools")["auto_update"] and os.path.isfile(marker),
              "existing install gets automatic updates switched on once")
        check(not c.source("elfldr")["auto_update"], "other sources keep their own auto-update choice")
        check(c.post("/api/config", {"auto_update": False})[0] == 200, "automatic updates switched off")
        self_auto(False)
        sent = len(elf.received)
        check(c.post("/api/system/restart")[0] == 200, "restart after switching off")
        proc.wait(timeout=10)
        os.remove(os.path.join(root, "data", "ps5-tools", "payloads", "ps5-tools", "meta.json"))
        proc = relaunch()
        check(not c.source("ps5-tools")["current"], "PS5-Tools installed without a recorded version")
        check(c.get("/api/config")["auto_update"] is False and not c.source("ps5-tools")["auto_update"],
              "switching automatic updates off is kept after a restart")
        rest_marker = os.path.join(root, "rest.marker")
        check(c.post("/api/system/rest")[0] == 200, "rest mode accepted")
        check(c.post("/api/system/rest")[0] == 409, "second rest request refused while one is pending")
        for _ in range(40):
            if os.path.exists(rest_marker):
                break
            time.sleep(0.1)
        check(os.path.exists(rest_marker) and proc.poll() is None and c.get("/api/status")["ok"],
              "rest mode is requested and PS5-Tools keeps running")
        os.remove(rest_marker)
        check(c.post("/api/system/rest")[0] == 200, "rest mode can be requested again after waking")
        for _ in range(40):
            if os.path.exists(rest_marker):
                break
            time.sleep(0.1)
        time.sleep(0.3)
        check(c.post("/api/system/restart")[0] == 200, "restart before the keep awake migration")
        proc.wait(timeout=10)
        cfg = json.load(open(cfgp))
        cfg["keep_awake"] = 2
        cfg.pop("keep_awake_chosen", None)
        json.dump(cfg, open(cfgp, "w"))
        proc = relaunch()
        check(c.get("/api/config")["keep_awake"] == 1, "always left over from the old default becomes during transfers")
        check(c.post("/api/config", {"keep_awake": 2})[0] == 200, "always chosen")
        check(json.load(open(cfgp)).get("keep_awake_chosen") is True, "a chosen keep awake setting is recorded")
        check(c.post("/api/system/restart")[0] == 200, "restart after choosing always")
        proc.wait(timeout=10)
        proc = relaunch()
        check(c.get("/api/config")["keep_awake"] == 2, "always chosen by the user is kept after a restart")
        c.post("/api/config", {"keep_awake": 1})
        c.post("/api/config", {"auto_update": True})
        self_auto(True)
        GH.extra["ps5tools"] = ("v0.0.1", "ps5-tools.elf", elf_blob("ps5-tools-0.0.1"))
        j = c.job("/api/payloads/auto")
        check(j["state"] == "done" and j["result"]["updated"] == 0 and not c.source("ps5-tools")["current"],
              "a release older than the running PS5-Tools is never installed %s" % j)
        newer = elf_blob("ps5-tools-9.9.10")
        GH.extra["ps5tools"] = ("v9.9.10", "ps5-tools.elf", newer)
        sent = len(elf.received)
        j = c.job("/api/payloads/auto")
        check(j["state"] == "done" and j["result"]["updated"] >= 1 and c.source("ps5-tools")["current"]["version"] == "v9.9.10",
              "automatic update installs the new PS5-Tools %s" % j)
        proc.wait(timeout=40)
        check(proc.returncode == 0 and len(elf.received) > sent and elf.received[-1] == newer,
              "PS5-Tools restarts itself into the automatic update")
        first = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(40):
            try:
                c.get("/api/auth")
                break
            except Exception:
                time.sleep(0.25)
        meta = json.load(open(os.path.join(kdir, "meta.json")))
        keep = ["meta.json"] + [meta[k]["file"] for k in ("current", "previous") if meta[k]]
        for _ in range(40):
            if sorted(os.listdir(kdir)) == sorted(keep):
                break
            time.sleep(0.25)
        check(sorted(os.listdir(kdir)) == sorted(keep) and meta["current"], "leftover payload files swept on start %s" % os.listdir(kdir))
        second = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        time.sleep(1.5)
        check(second.poll() is None, "new instance waits for the port")
        first.terminate()
        first.wait(timeout=10)
        up = False
        for _ in range(40):
            try:
                up = "required" in c.get("/api/auth")
                break
            except Exception:
                time.sleep(0.25)
        check(up and second.poll() is None, "new instance takes over the port")
        proc = second
        self_auto(False)
        autos = lambda: [x for x in c.get("/api/jobs") if x["type"] == "payloads.auto"]
        before = len(autos())
        skew = os.path.join(root, "data", "clock-skew")
        open(skew, "w").write(str(13 * 3600))
        woke = False
        for _ in range(60):
            if len(autos()) > before:
                woke = True
                break
            time.sleep(2)
        os.remove(skew)
        check(woke, "after rest mode longer than the update interval, the update check runs soon after waking")
        check(any("woke from rest mode" in l for l in c.get("/api/log")), "the jump in the wall clock is seen as a wake from rest mode")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        log.close()
    check(proc.returncode == 0, "clean shutdown rc=%s" % proc.returncode)
    shutil.rmtree(work)
    print("e2e: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as e:
        print("e2e FAILED: %s (after %d checks)" % (e, PASS))
        sys.exit(1)
