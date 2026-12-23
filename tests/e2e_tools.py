#!/usr/bin/env python3
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.parse
import urllib.request
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, free_port

PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def zip_bytes(files):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    return b.getvalue()


class State:
    def __init__(self):
        self.run = 1001
        self.token = "gho_" + "a" * 36
        self.payload = b"\x7fELF\x02\x01\x01" + b"\0" * 9 + b"kstuff-ci-1001" * 500
        self.artifact = zip_bytes({"Payload/kstuff.elf": self.payload, "Payload/README.md": b"readme"})
        self.y2jb = zip_bytes({"y2jb/download0.dat": b"Y2JB-DATA-1", "y2jb/notes.txt": b"x"})
        self.device_polls = 0
        self.auth_seen = []
        self.revoked = False
        self.lasts = 0
        self.refresh = "ghr_" + "c" * 36
        self.renewals = 0
        self.renew_down = False


S = State()


ADD = {
    "add/tool": [("v2.0", False, ["notes.txt", "tool-v2.0.elf", "tool-v2.0.elf.sha256", "tool-src.zip"]), ("v1.0", False, ["tool-v1.0.elf"])],
    "add/beta": [("2.0b1", True, ["beta.elf"])],
    "add/many": [("v1", False, ["one.elf", "two.elf", "pack.zip"])],
    "add/empty": [("v1", False, ["app.apk"])],
    "add/none": [],
    "ps5-payload-dev/websrv": [("v0.34", False, ["websrv-ps5.elf", "websrv-ps4.elf"])],
    "other/websrv": [("v9", False, ["websrv.elf"])],
}


def link_checks(c):
    before = c.get("/api/payloads")["sources"]

    def add(link, **more):
        return c.job("/api/payloads/add", dict(link=link, **more))

    def src(i):
        return next((x for x in c.get("/api/payloads")["sources"] if x["id"] == i), None)

    j = add("https://github.com/add/tool")
    s = src("tool")
    check(j["state"] == "done" and j["result"] == {"id": "tool", "name": "tool"}, "a repository link adds a source %s" % j)
    check(s["repo"] == "add/tool" and s["asset"] == "tool-v*.elf" and s["latest"] == "v2.0" and s["role"] == "oneshot" and not s["prerelease"], "link filled in the source %s" % s)
    j = c.job("/api/payloads/update", {"id": "tool"})
    check(j["state"] == "done" and src("tool")["current"]["version"] == "v2.0", "source added by link downloads %s" % j.get("error"))
    for again in ("add/tool", "https://github.com/ADD/tool/releases/tag/v1.0"):
        check(add(again).get("error") == "error.already_listed", "same source is not added twice (%s)" % again)
    check(add("https://github.com/add/beta/releases")["state"] == "done" and src("beta")["prerelease"] and src("beta")["latest"] == "2.0b1", "only pre-releases: switched on")
    j = add("https://github.com/add/many")
    check(j["state"] == "done" and j["result"] == {"choose": ["one.elf", "two.elf"]} and not src("many"), "several files: asks which one %s" % j)
    j = add("https://github.com/add/many", file="two.elf")
    check(j["state"] == "done" and src("many")["asset"] == "two.elf", "chosen file is used %s" % j)
    j = add("https://github.com/add/many/releases/download/v1/one.elf")
    check(j["state"] == "done" and src(j["result"]["id"])["asset"] == "one.elf" and j["result"] == {"id": "one", "name": "one"}, "file link picks the file and its own name %s" % j)
    check(add("https://github.com/add/many", file="gone.elf").get("error") == "error.no_payload_file", "unknown file refused")
    for repo in ("empty", "none"):
        check(add("add/" + repo).get("error") == "error.no_payload_file", "no payload in %s" % repo)
    check(add("https://github.com/add/missing").get("error") in ("error.no_payload_file", "error.release_not_found"), "unknown repository")
    for bad in ("nonsense", "http://host.example/x.elf"):
        check(add(bad).get("error") == "error.invalid_source", "bad link refused: %s" % bad)
    check(c.post("/api/payloads/add", {"link": ""})[0] == 400, "empty link refused")
    j = add("https://host.example/files/direct.elf")
    check(j["state"] == "done" and src("direct")["type"] == "url" and src("direct")["url"] == "https://host.example/files/direct.elf", "direct link added %s" % j)
    keep = [x for x in c.get("/api/payloads")["sources"] if x["id"] != "websrv"]
    check(c.post("/api/payloads/sources", keep)[0] == 200, "built-in source removed")
    j = add("https://github.com/other/websrv")
    check(j["state"] == "done" and j["result"]["id"] == "websrv-2" and src("websrv-2")["role"] == "oneshot", "a fork does not take a built-in ID %s" % j)
    j = add("https://github.com/ps5-payload-dev/websrv")
    was = next(x for x in before if x["id"] == "websrv")
    now = src("websrv")
    check(j["state"] == "done" and now and all(now[k] == was[k] for k in ("role", "procs", "ports", "asset", "web_port")), "a built-in source comes back with its own settings %s" % j)
    room = c.get("/api/payloads")["sources"]
    fill = [dict(src("direct"), id="fill%d" % i, name="fill%d" % i, url="https://host.example/%d.elf" % i) for i in range(32 - len(room))]
    check(c.post("/api/payloads/sources", room + fill)[0] == 200, "list filled")
    check(add("https://host.example/last.elf").get("error") == "error.sources_full", "full list says so")
    check(c.post("/api/payloads/sources", before)[0] == 200, "sources restored")


class Mock(BaseHTTPRequestHandler):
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

    def host(self):
        return "http://" + self.headers["Host"]

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        form = urllib.parse.parse_qs(self.rfile.read(n).decode())
        u = urllib.parse.urlparse(self.path).path
        if u == "/login/device/code":
            if form.get("client_id") != ["gh-client"]:
                return self.send(200, {"error": "incorrect_client_credentials"})
            return self.send(200, {"device_code": "dev-1", "user_code": "WDJB-MJHT", "verification_uri": "https://github.com/login/device",
                                   "expires_in": 900, "interval": 1})
        if u == "/login/oauth/access_token" and form.get("grant_type") == ["refresh_token"]:
            S.renewals += 1
            if S.renew_down:
                return self.send(503, {})
            if form.get("refresh_token") != [S.refresh] or form.get("client_id") != ["gh-client"] or "client_secret" in form:
                return self.send(200, {"error": "bad_refresh_token"})
            S.token, S.refresh = "gho_%020d" % S.renewals, "ghr_%030d" % S.renewals
            return self.send(200, {"access_token": S.token, "expires_in": S.lasts, "refresh_token": S.refresh, "refresh_token_expires_in": 15897600, "token_type": "bearer"})
        if u == "/login/oauth/access_token":
            S.device_polls += 1
            if S.device_polls < 2:
                return self.send(200, {"error": "authorization_pending"})
            return self.send(200, dict({"access_token": S.token, "token_type": "bearer", "scope": ""}, **({"expires_in": S.lasts, "refresh_token": S.refresh} if S.lasts else {})))
        return self.send(404, {})

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        auth = self.headers.get("Authorization", "")
        S.auth_seen.append((u.path, auth))
        if S.revoked and auth and "/releases" in u.path:
            return self.send(401, {"message": "Bad credentials"})
        if auth and auth != "Bearer " + S.token and u.path.startswith("/repos/"):
            return self.send(401, {"message": "Bad credentials"})
        if u.path == "/user":
            if auth != "Bearer " + S.token:
                return self.send(401, {"message": "Bad credentials"})
            return self.send(200, {"login": "tester"})
        if u.path == "/repos/test/kstuff-lite/actions/artifacts":
            arts = []
            for run, branch, expired in ((S.run, "main", False), (900, "main", False), (950, "dev", False), (800, "main", True)):
                arts.append({"id": run * 10, "name": "Payload", "expired": expired, "size_in_bytes": 0,
                             "created_at": "2026-11-2%dT10:00:00Z" % (run % 7), "archive_download_url": self.host() + "/art/%d" % run,
                             "workflow_run": {"id": run, "head_branch": branch, "head_sha": "abcdef1234567890"}})
            for a in arts:
                a["workflow_run"].update(repository_id=7, head_repository_id=7)
            arts.insert(0, dict(arts[0], id=20000, archive_download_url=self.host() + "/art/2000",
                                workflow_run={"id": 2000, "head_branch": "main", "head_sha": "f" * 16, "repository_id": 7, "head_repository_id": 8}))
            return self.send(200, {"total_count": len(arts), "artifacts": arts})
        if u.path == "/repos/test/kstuff-lite/actions/runs":
            return self.send(200, {"workflow_runs": [{"id": S.run, "display_title": "t", "head_commit": {"message": "Fix resume after rest mode"}},
                                                     {"id": 900, "display_title": "Older run title", "head_commit": {}}]})
        if u.path.startswith("/art/"):
            if auth != "Bearer " + S.token:
                return self.send(401, {"message": "Requires authentication"})
            return self.send(302, b"", headers={"Location": self.host() + "/blob" + u.path})
        if u.path.startswith("/blob/art/"):
            if auth:
                return self.send(400, {"message": "auth leaked to blob storage"})
            run = int(u.path.rsplit("/", 1)[1])
            if run == S.run:
                return self.send(200, S.artifact, ctype="application/zip")
            return self.send(200, zip_bytes({"Payload/kstuff.elf": b"\x7fELF\x02\x01\x01" + b"\0" * 9 + b"old run %d" % run}), ctype="application/zip")
        if u.path in ("/repos/test/kstuff-lite/releases/latest", "/repos/test/kstuff-lite/releases/tags/v1.11"):
            return self.send(200, {"tag_name": "v1.11", "draft": False, "published_at": "2026-09-20T10:00:00Z", "assets": [
                {"name": "kstuff.elf", "browser_download_url": self.host() + "/rel/kstuff.elf", "size": 20}]})
        if u.path == "/repos/test/kstuff-lite/releases":
            return self.send(200, [{"tag_name": "v1.11", "name": "kstuff-lite 1.11", "body": "- Faster patching\n- Fixes", "draft": False, "prerelease": False, "published_at": "2026-09-20T10:00:00Z",
                                    "assets": [{"name": "kstuff.elf", "browser_download_url": self.host() + "/rel/kstuff.elf"}]}])
        owners = {"/repos/own/kstuff-lite/releases/latest": "v1.11", "/repos/dr/kstuff-lite/releases/latest": "1.2-dr-test2",
                  "/repos/own/kstuff-ng/releases/latest": "v1.04"}
        if u.path in owners:
            return self.send(200, {"tag_name": owners[u.path], "published_at": "2026-12-01T10:00:00Z", "assets": [
                {"name": "kstuff.elf", "browser_download_url": self.host() + "/rel/kstuff.elf", "size": 20}]})
        if u.path == "/rel/kstuff.elf":
            return self.send(200, b"\x7fELF\x02\x01\x01" + b"\0" * 9 + b"release 1.11", ctype="application/octet-stream")
        if u.path in ("/repos/test/y2jb/releases/latest", "/repos/test/y2jb/releases/tags/v2"):
            tag = "v2" if u.path.endswith("v2") else "v3"
            return self.send(200, {"tag_name": tag, "draft": False, "assets": [
                {"name": "y2jb-autoloader.zip", "browser_download_url": self.host() + "/y2jb/" + tag, "size": len(S.y2jb)}]})
        if u.path == "/repos/test/y2jb/releases":
            return self.send(200, [{"tag_name": t, "draft": False, "prerelease": False, "published_at": "2026-11-01T00:00:00Z",
                                    "assets": [{"name": "y2jb-autoloader.zip", "browser_download_url": self.host() + "/y2jb/" + t}]}
                                   for t in ("v3", "v2")])
        m = re.match(r"/repos/(add/[\w-]+|[\w-]+/websrv)/releases(?:/latest|/tags/([^/]+))?$", u.path, re.I)
        if m:
            rels = ADD.get(m.group(1).lower(), [])
            full = [{"tag_name": tag, "draft": False, "prerelease": pre, "published_at": "2026-12-01T10:00:00Z",
                     "assets": [{"name": n, "browser_download_url": self.host() + "/rel/kstuff.elf", "size": 21} for n in names]}
                    for tag, pre, names in rels]
            if u.path.endswith("/releases"):
                return self.send(200, full)
            want = urllib.parse.unquote(m.group(2) or "")
            hit = [r for r in full if (r["tag_name"] == want if want else not r["prerelease"])]
            return self.send(200, hit[0]) if hit else self.send(404, {})
        if u.path.startswith("/y2jb/"):
            return self.send(200, S.y2jb, ctype="application/zip")
        return self.send(404, {})


def raw(c, method, path, data=None, headers=None, cookie=None):
    r = urllib.request.Request(c.base + path, data=data, method=method)
    r.add_header("X-PS5T", "1")
    for k, v in (headers or {}).items():
        r.add_header(k, v)
    if cookie:
        r.add_header("Cookie", cookie)
    try:
        with urllib.request.urlopen(r, timeout=30) as resp:
            return resp.status, resp.read(), resp.headers
    except urllib.error.HTTPError as e:
        return e.code, e.read(), e.headers


def make_fixtures(root, scratch):
    data = os.path.join(root, "data")
    arc = os.path.join(data, "arc")
    os.makedirs(arc)
    src = os.path.join(scratch, "src")
    os.makedirs(os.path.join(src, "pkg", "sub"))
    with open(os.path.join(src, "pkg", "a.txt"), "w") as f:
        f.write("alpha")
    with open(os.path.join(src, "pkg", "sub", "b.bin"), "wb") as f:
        f.write(os.urandom(300000))
    subprocess.run(["7z", "a", "-bd", "-y", os.path.join(arc, "test.7z"), "pkg"], cwd=src, check=True, stdout=subprocess.DEVNULL)
    if shutil.which("rar"):
        subprocess.run(["rar", "a", "-idq", "-r", os.path.join(arc, "test.rar"), "pkg"], cwd=src, check=True, stdout=subprocess.DEVNULL)
    with zipfile.ZipFile(os.path.join(arc, "test.zip"), "w", zipfile.ZIP_DEFLATED) as z:
        z.write(os.path.join(src, "pkg", "a.txt"), "pkg/a.txt")
        z.write(os.path.join(src, "pkg", "sub", "b.bin"), "pkg/sub/b.bin")
    with tarfile.open(os.path.join(arc, "test.tar.xz"), "w:xz") as t:
        t.add(os.path.join(src, "pkg"), "pkg")
    with zipfile.ZipFile(os.path.join(arc, "evil.zip"), "w") as z:
        z.writestr("../../escape.txt", "bad")
        z.writestr("/abs.txt", "bad")
        z.writestr("ok.txt", "good")
    with tarfile.open(os.path.join(arc, "link.tar"), "w") as t:
        info = tarfile.TarInfo("lnk")
        info.type = tarfile.SYMTYPE
        info.linkname = "/etc"
        t.addfile(info)
        body = b"through"
        info = tarfile.TarInfo("lnk/passwd")
        info.size = len(body)
        t.addfile(info, io.BytesIO(body))
    with open(os.path.join(src, "pkg", "sub", "b.bin"), "rb") as f:
        return f.read()


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-tools-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    scratch = os.path.join(work, "scratch")
    os.makedirs(scratch)
    os.makedirs(os.path.join(root, "data", "ps5-tools"))
    os.makedirs(os.path.join(root, "user", "download", "PPSA01650"))
    os.makedirs(os.path.join(root, "user", "download", "PPSA01651"))
    bigbin = make_fixtures(root, scratch)
    http = ThreadingHTTPServer(("127.0.0.1", 0), Mock)
    threading.Thread(target=http.serve_forever, daemon=True).start()
    mock = "http://127.0.0.1:%d" % http.server_address[1]
    port = free_port()
    with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "github_client_id": "gh-client", "elfldr_port": free_port()}, f)
    with open(os.path.join(root, "data", "ps5-tools", "payloads.json"), "w") as f:
        json.dump([
            {"id": "kci", "name": "kstuff ci", "type": "actions", "repo": "test/kstuff-lite", "branch": "main", "artifact": "Payload", "member": "kstuff*.elf"},
            {"id": "kexp", "name": "kstuff", "type": "github", "repo": "test/kstuff-lite", "branch": "main", "artifact": "Payload", "asset": "kstuff*.elf",
             "member": "kstuff*.elf", "experimental": True},
            {"id": "y2jb", "name": "y2jb", "type": "github", "kind": "files", "repo": "test/y2jb", "asset": "*.zip", "member": "download0.dat",
             "dest": "/user/download/PPSA0165*", "auto_update": True}
        ], f)
    env = dict(os.environ, PS5T_ROOT=root, PS5T_GITHUB_API=mock, PS5T_GITHUB_OAUTH=mock + "/login")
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

        for name in [n for n in ("test.zip", "test.7z", "test.rar", "test.tar.xz") if os.path.exists(os.path.join(root, "data", "arc", n))]:
            st = c.get("/api/fs/stat?path=/data/arc/" + name)
            check(st.get("archive"), "detect %s -> %s" % (name, st.get("archive")))
            lst = c.get("/api/fs/archive?path=/data/arc/" + name)
            names = {e["name"].rstrip("/") for e in lst["entries"]}
            check("pkg/sub/b.bin" in names, "list %s" % name)
            dest = "/data/out/" + name.replace(".", "_")
            j = c.job("/api/fs/extract", {"path": "/data/arc/" + name, "to": dest})
            check(j["state"] == "done", "extract %s %s" % (name, j.get("error")))
            got = open(os.path.join(root, dest[1:], "pkg", "sub", "b.bin"), "rb").read()
            check(got == bigbin and open(os.path.join(root, dest[1:], "pkg", "a.txt")).read() == "alpha", "content %s" % name)

        j = c.job("/api/fs/extract", {"path": "/data/arc/evil.zip", "to": "/data/out/evil"})
        check(not os.path.exists(os.path.join(root, "escape.txt")) and not os.path.exists(os.path.join(root, "data", "escape.txt")),
              "zip traversal blocked")
        check(os.path.isfile(os.path.join(root, "data", "out", "evil", "ok.txt")), "safe member extracted")
        c.job("/api/fs/extract", {"path": "/data/arc/link.tar", "to": "/data/out/link"})
        check(not os.path.islink(os.path.join(root, "data", "out", "link", "lnk")), "symlink entries skipped")

        for fmt in ("zip", "7z", "tar.gz", "tar.xz"):
            to = "/data/out/packed." + fmt
            j = c.job("/api/fs/compress", {"paths": ["/data/out/test_zip/pkg"], "to": to, "format": fmt})
            check(j["state"] == "done", "compress %s %s" % (fmt, j.get("error")))
            j = c.job("/api/fs/extract", {"path": to, "to": "/data/out/re_" + fmt.replace(".", "_")})
            got = open(os.path.join(root, "data", "out", "re_" + fmt.replace(".", "_"), "pkg", "sub", "b.bin"), "rb").read()
            check(got == bigbin, "round trip %s" % fmt)

        lst = c.get("/api/fs/list?path=/data/out")
        check(lst["entries"][0]["dir"] and any(e["name"] == "packed.zip" for e in lst["entries"]), "list dir sorted")
        code, body = c.req("GET", "/api/fs/list?path=/data/ps5-tools/secure")
        check(code == 400, "private dir hidden")
        lst = c.get("/api/fs/list?path=/data/ps5-tools")
        check(all(e["name"] != "secure" for e in lst["entries"]), "private dir not listed")
        lst = c.get("/api/fs/list?path=/../../..")
        check(lst["path"] == "/", "traversal clamps to root")
        places = c.get("/api/fs/places")
        check(any(p["path"] == "/data" for p in places["places"]), "places")

        blob = os.urandom(3 * 1024 * 1024 + 17)
        code, body, _ = raw(c, "PUT", "/api/fs/upload?dir=/data&name=up.bin", blob)
        check(code == 200 and open(os.path.join(root, "data", "up.bin"), "rb").read() == blob, "streamed upload")
        code, body, _ = raw(c, "PUT", "/api/fs/upload?dir=/data&name=up.bin", b"x")
        check(code == 409, "upload refuses overwrite")
        code, body, _ = raw(c, "PUT", "/api/fs/upload?dir=/data&name=up.bin&overwrite=1", b"x")
        check(code == 200 and os.path.getsize(os.path.join(root, "data", "up.bin")) == 1, "upload overwrite")
        code, body, _ = raw(c, "PUT", "/api/fs/upload?dir=/data&name=..%2Fx", b"x")
        check(code == 400, "upload name checked")
        code, body, _ = raw(c, "PUT", "/api/fs/upload?dir=/data/ps5-tools/secure&name=a", b"x")
        check(code == 400, "upload to private refused")
        code, body, hdr = raw(c, "GET", "/api/fs/download?path=/data/out/test_zip/pkg/sub/b.bin")
        check(code == 200 and body == bigbin and "b.bin" in hdr.get("Content-Disposition", ""), "download")
        code, body, hdr = raw(c, "GET", "/api/fs/download?path=/data/out/test_zip/pkg/sub/b.bin", headers={"Range": "bytes=100-199"})
        check(code == 206 and body == bigbin[100:200] and hdr["Content-Range"].startswith("bytes 100-199/"), "range download")
        code, body, hdr = raw(c, "GET", "/api/fs/download?path=/data/out/test_zip/pkg/sub/b.bin", headers={"Range": "bytes=-10"})
        check(code == 206 and body == bigbin[-10:], "suffix range")

        check(c.post("/api/fs/mkdir", {"path": "/data/work"})[0] == 200, "mkdir")
        check(c.post("/api/fs/mkdir", {"path": "/data/work"})[0] == 409, "mkdir exists")
        check(c.post("/api/fs/write", {"path": "/data/work/note.txt", "text": "hello"})[0] == 200, "write text")
        check(c.get("/api/fs/read?path=/data/work/note.txt")["text"] == "hello", "read text")
        check(c.post("/api/fs/rename", {"from": "/data/work/note.txt", "to": "/data/work/n2.txt"})[0] == 200, "rename")
        check(c.job("/api/fs/copy", {"paths": ["/data/out/test_zip"], "to": "/data/work"})["state"] == "done", "copy tree")
        check(open(os.path.join(root, "data", "work", "test_zip", "pkg", "sub", "b.bin"), "rb").read() == bigbin, "copied content")
        j = c.job("/api/fs/copy", {"paths": ["/data/work"], "to": "/data/work/test_zip"})
        check(j["state"] == "failed" and j["error"] == "error.invalid_path", "copy into itself refused")
        os.symlink(os.path.join(root, "data", "work"), os.path.join(root, "data", "alias"))
        for kind in ("copy", "move"):
            j = c.job("/api/fs/" + kind, {"paths": ["/data/work"], "to": "/data/alias/test_zip"})
            check(j["state"] == "failed" and j["error"] == "error.invalid_path", kind + " into itself through an alias refused")
        check(os.path.isfile(os.path.join(root, "data", "work", "test_zip", "pkg", "sub", "b.bin")), "source kept after alias refusal")
        check(not os.path.exists(os.path.join(root, "data", "work", "test_zip", "work")), "nothing copied into itself")
        os.remove(os.path.join(root, "data", "alias"))
        check(c.job("/api/fs/move", {"paths": ["/data/work/n2.txt"], "to": "/data/out"})["state"] == "done", "move")
        check(os.path.isfile(os.path.join(root, "data", "out", "n2.txt")), "moved file")
        outside = os.path.join(work, "outside")
        os.makedirs(outside)
        open(os.path.join(outside, "keep.txt"), "w").write("keep")
        os.symlink(outside, os.path.join(root, "data", "work", "link"))
        check(c.job("/api/fs/delete", {"paths": ["/data/work"]})["state"] == "done", "delete tree")
        check(not os.path.exists(os.path.join(root, "data", "work")) and os.path.isfile(os.path.join(outside, "keep.txt")),
              "delete does not follow symlinks")
        code, r = c.post("/api/fs/delete", {"paths": ["/data"]})
        check(code == 400, "top-level delete refused")
        code, r = c.post("/api/fs/delete", {"paths": ["/"]})
        check(code == 400, "root delete refused")

        st = c.get("/api/status")
        check(not st["github"]["linked"] and st["github"]["client_id_set"], "github initial")
        pl = c.get("/api/payloads")
        kci = [s for s in pl["sources"] if s["id"] == "kci"][0]
        check(kci["needs_github"], "actions needs sign-in")
        j = c.job("/api/payloads/update", {"id": "kci"})
        check(j["state"] == "failed" and j["error"] == "error.github_signin_required", "actions download needs account")
        code, r = c.post("/api/github/link")
        for _ in range(100):
            g = c.get("/api/github")
            if g["linked"]:
                break
            time.sleep(0.2)
        check(g["linked"] and g["login"] == "tester", "github device flow")
        check(os.stat(os.path.join(root, "data", "ps5-tools", "secure", "github.json")).st_mode & 0o077 == 0, "github token private")
        j = c.job("/api/payloads/update", {"id": "kci"})
        check(j["state"] == "done" and j["result"]["changed"], "actions artifact installed %s" % j.get("error"))
        pl = c.get("/api/payloads")
        kci = [s for s in pl["sources"] if s["id"] == "kci"][0]
        check(kci["current"]["version"].startswith("1001-abcdef1") and kci["current"]["name"] == "kstuff.elf", "newest main run picked")
        cur = os.path.join(root, "data", "ps5-tools", "payloads", "kci", kci["current"]["file"])
        check(open(cur, "rb").read() == S.payload, "elf unpacked from artifact zip")
        check(not any(p.startswith("/blob") and a for p, a in S.auth_seen), "token not sent to blob storage")
        v = c.job("/api/payloads/versions", {"id": "kci"})
        refs = [x["ref"] for x in v["result"]["versions"]]
        check(refs == ["1001", "900"], "versions filtered by branch and expiry %s" % refs)
        j = c.job("/api/payloads/update", {"id": "kci", "version": "900"})
        check(j["state"] == "done", "install older run")
        pl = c.get("/api/payloads")
        kci = [s for s in pl["sources"] if s["id"] == "kci"][0]
        check(kci["current"]["version"].startswith("900") and kci["previous"]["version"].startswith("1001"), "pinned version and previous")

        j = c.job("/api/payloads/update", {"id": "kexp"})
        kexp = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "kexp"][0]
        check(j["state"] == "done" and kexp["experimental"] and kexp["latest_experimental"] and kexp["current"]["version"].startswith("1001-"),
              "experimental release source takes a newer Actions build %s" % j.get("error"))
        v = c.job("/api/payloads/versions", {"id": "kexp"})["result"]["versions"]
        check([x["ref"] for x in v] == ["v1.11", "run:1001", "run:900"] and v[1]["experimental"] and v[1]["current"],
              "experimental versions list releases and Actions builds %s" % [x["ref"] for x in v])
        check(v[0]["notes"] == "- Faster patching\n- Fixes" and v[0]["title"] == "kstuff-lite 1.11" and v[1]["notes"] == "Fix resume after rest mode"
              and v[2]["notes"] == "Older run title", "each version carries its notes %s" % [x.get("notes") for x in v])
        j = c.job("/api/payloads/update", {"id": "kexp", "version": "v1.11"})
        kexp = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "kexp"][0]
        check(j["state"] == "done" and kexp["current"]["version"] == "v1.11", "release still installable with experimental on")
        j = c.job("/api/payloads/update", {"id": "kexp", "version": "run:900"})
        kexp = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "kexp"][0]
        check(j["state"] == "done" and kexp["current"]["version"].startswith("900-"), "Actions build picked from the list")
        check(not any("/art/2000" in p for p, a in S.auth_seen), "a build from a fork is never offered or fetched")

        mine = {"id": "ps5-tools", "name": "PS5-Tools", "type": "github", "repo": "test/kstuff-lite", "branch": "main", "artifact": "Payload",
                "asset": "kstuff*.elf", "member": "kstuff*.elf", "experimental": True, "auto_update": True}
        srcs = c.get("/api/payloads")["sources"]
        check(c.post("/api/payloads/sources", [x for x in srcs if x["id"] != "ps5-tools"] + [mine])[0] == 200, "PS5-Tools set to test builds")
        j = c.job("/api/payloads/update", {"id": "ps5-tools"})
        me = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "ps5-tools"][0]
        check(j["state"] == "done" and me["current"]["version"].startswith("1001-") and me["latest_experimental"], "PS5-Tools takes a test build %s" % me["current"])
        fetched = len([p for p, a in S.auth_seen if p == "/art/1001"])
        j = c.job("/api/payloads/auto")
        check(j["state"] == "done" and len([p for p, a in S.auth_seen if p == "/art/1001"]) == fetched, "the same test build is not fetched again %s" % j)
        check(c.post("/api/payloads/sources", [x for x in c.get("/api/payloads")["sources"] if x["id"] != "ps5-tools"])[0] == 200, "test source removed")

        srcs = c.get("/api/payloads")["sources"]
        body = [dict(x, experimental=(x["experimental"] and x["id"] != "kexp")) for x in srcs]
        code, r = c.post("/api/payloads/sources", body)
        j = c.job("/api/payloads/check")
        kexp = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "kexp"][0]
        check(code == 200 and not kexp["experimental"] and kexp["latest"] == "v1.11" and not kexp["latest_experimental"],
              "turning experimental off goes back to releases %s" % kexp["latest"])
        S.revoked = True
        j = c.job("/api/payloads/check")
        kexp = [s for s in c.get("/api/payloads")["sources"] if s["id"] == "kexp"][0]
        check(j["state"] == "done" and kexp["latest"] == "v1.11" and not kexp["check_error"], "revoked token: public releases still checked %s" % kexp["check_error"])
        check(any("github: token gho_ rejected: Bad credentials" in x for x in c.get("/api/log")), "revoked token reason logged")
        check(not any("gho_" + "a" in x for x in c.get("/api/log")), "token never logged")
        g = c.get("/api/github")
        check(g["linked"] and g["expired"], "a refused GitHub sign-in is shown as expired %s" % g)
        S.revoked = False

        onion = os.path.join(root, "data", "OnionHEN")
        os.makedirs(onion, exist_ok=True)
        kfile = os.path.join(onion, "kstuff.elf")
        open(kfile, "wb").write(b"\x7fELF" + b"\0" * 64 + b"ps5-kstuff is already loaded\0Welcome To Kstuff Lite 1.15-dr-test3\0")
        trio = [{"id": "own-lite", "name": "kstuff-lite (own)", "type": "github", "repo": "own/kstuff-lite", "asset": "kstuff*.elf", "member": "kstuff*.elf"},
                {"id": "dr-lite", "name": "kstuff-lite dr (dr)", "type": "github", "repo": "dr/kstuff-lite", "asset": "kstuff*.elf", "member": "kstuff*.elf"},
                {"id": "own-ng", "name": "Kstuff NG", "type": "github", "repo": "own/kstuff-ng", "asset": "kstuff.elf", "member": "kstuff*.elf"}]
        code, r = c.post("/api/payloads/sources", c.get("/api/payloads")["sources"] + trio)
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(oc["dr-lite"] and oc["own-lite"] is None and oc["own-ng"] is None, "naming match works before the first check %s" % oc)
        c.job("/api/payloads/check")
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(code == 200 and oc["dr-lite"] == {"path": "/data/OnionHEN/kstuff.elf", "version": "1.15-dr-test3"}
              and oc["own-lite"] is None and oc["own-ng"] is None, "console copy credited to the source with the same naming %s" % oc)
        open(kfile, "wb").write(b"\x7fELF" + b"\0" * 80 + b"Welcome To Kstuff NG 1.04\0")
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(oc["own-ng"] == {"path": "/data/OnionHEN/kstuff.elf", "version": "1.04"} and oc["own-lite"] is None and oc["dr-lite"] is None,
              "product name picks the matching repo %s" % oc)
        open(kfile, "wb").write(b"\x7fELF" + b"\0" * 96 + b"Welcome To Kstuff Lite 1.11\0")
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(oc["own-lite"] and oc["own-lite"]["version"] == "1.11" and oc["dr-lite"] is None and oc["own-ng"] is None,
              "plain release naming stays with the plain repo %s" % oc)
        open(kfile, "wb").write(b"\x7fELF" + b"\0" * 64 + b"Welcome To Kstuff Lite 1.15-dr-test3\0")
        grouped = [dict(x, group="kx") if x["id"] in ("own-lite", "dr-lite", "own-ng") else x for x in c.get("/api/payloads")["sources"]]
        code, r = c.post("/api/payloads/sources", grouped)
        act = {x["id"]: x["active"] for x in c.get("/api/payloads")["sources"] if x["group"] == "kx"}
        check(code == 200 and act == {"own-lite": False, "dr-lite": True, "own-ng": False}, "group shows the source that owns the console copy %s" % act)
        picked = [dict(x, picked=x["id"] == "own-ng") if x["group"] == "kx" else x for x in c.get("/api/payloads")["sources"]]
        code, r = c.post("/api/payloads/sources", picked)
        act = {x["id"]: x["active"] for x in c.get("/api/payloads")["sources"] if x["group"] == "kx"}
        saved = {x["id"]: x for x in json.load(open(os.path.join(root, "data", "ps5-tools", "payloads.json")))}
        check(act == {"own-lite": False, "dr-lite": False, "own-ng": True} and saved["own-ng"]["picked"] and not saved["dr-lite"]["picked"],
              "picked source wins and is saved %s" % act)
        old = open(kfile, "rb").read()
        c.post("/api/config", {"autoload_sync": False})
        j = c.job("/api/payloads/update", {"id": "own-lite"})
        check(j["state"] == "done" and j["result"]["console_copy"] == "" and open(kfile, "rb").read() == old,
              "loader copy left alone when reload-on-jailbreak is off %s" % j.get("result"))
        c.post("/api/config", {"autoload_sync": True})
        j = c.job("/api/payloads/update", {"id": "own-ng"})
        check(j["state"] == "done" and j["result"]["console_copy"] == "" and j["result"]["console_pending"] == "/data/OnionHEN/kstuff.elf"
              and open(kfile, "rb").read() == old, "kernel install never swaps the loader copy on its own %s" % j.get("result"))
        ng = [x for x in c.get("/api/payloads")["sources"] if x["id"] == "own-ng"][0]
        check(ng["loader"]["path"] == "/data/OnionHEN/kstuff.elf" and ng["loader"]["sha256"] != ng["current"]["sha256"],
              "card sees the loader copy differs %s" % ng["loader"])
        j = c.job("/api/payloads/apply", {"id": "own-ng"})
        check(j["error"] == "error.kernel_unproven" and open(kfile, "rb").read() == old, "the loader copy is not replaced without a confirmation %s" % j)
        j = c.job("/api/payloads/apply", {"id": "own-ng", "confirm": True})
        bak = kfile + ".1.15-dr-test3.bak"
        new = open(kfile, "rb").read()
        check(j["state"] == "done" and j["result"]["console_copy"] == "/data/OnionHEN/kstuff.elf" and new.endswith(b"release 1.11")
              and open(bak, "rb").read() == old, "apply replaces the copy the jailbreak loads and keeps a backup %s" % j.get("result"))
        ng = [x for x in c.get("/api/payloads")["sources"] if x["id"] == "own-ng"][0]
        check(ng["loader"]["sha256"] == ng["current"]["sha256"] and c.get("/api/payloads")["restart"]["console"],
              "loader copy matches after apply and a restart is suggested")
        j = c.job("/api/payloads/apply", {"id": "own-ng"})
        check(j["state"] == "done" and j["result"]["console_copy"] == "" and open(bak, "rb").read() == old, "apply again is a no-op")
        oc = {x["id"]: x["on_console"] for x in c.get("/api/payloads")["sources"]}
        check(oc["dr-lite"] is None, "replaced copy no longer credited to the old source %s" % oc)
        os.remove(bak)
        os.remove(kfile)
        code, r = c.post("/api/payloads/sources", [x for x in c.get("/api/payloads")["sources"] if x["id"] not in ("own-lite", "dr-lite", "own-ng")])

        j = c.job("/api/payloads/update", {"id": "y2jb", "version": "v2"})
        check(j["state"] == "done" and j["result"]["files"] == 2, "files source installed to all matches %s" % j)
        for d in ("PPSA01650", "PPSA01651"):
            p = os.path.join(root, "user", "download", d)
            check(open(os.path.join(p, "download0.dat"), "rb").read() == b"Y2JB-DATA-1" and not os.path.exists(os.path.join(p, "notes.txt")),
                  "member filter and flatten " + d)
        S.y2jb = zip_bytes({"y2jb/download0.dat": b"Y2JB-DATA-2"})
        j = c.job("/api/payloads/auto")
        check(j["state"] == "done" and j["result"]["updated"] == 0 and j["result"]["pinned"] == 1, "auto update skips picked version %s" % j.get("result"))
        j = c.job("/api/payloads/update", {"id": "y2jb"})
        check(j["state"] == "done" and not j["result"]["pinned"], "update to latest unpins %s" % j.get("result"))
        check(open(os.path.join(root, "user", "download", "PPSA01650", "download0.dat"), "rb").read() == b"Y2JB-DATA-2", "auto update placed file")
        j = c.job("/api/payloads/rollback", {"id": "y2jb"})
        check(j["state"] == "done", "files rollback")
        check(open(os.path.join(root, "user", "download", "PPSA01651", "download0.dat"), "rb").read() == b"Y2JB-DATA-1", "rollback reinstalled")
        code, r = c.post("/api/payloads/load", {"id": "y2jb"})
        j = c.get("/api/jobs?id=%d" % r["job"]) if code == 202 else None
        time.sleep(0.5)
        j = c.get("/api/jobs?id=%d" % r["job"])
        check(j["state"] == "failed", "files source not loadable")

        c.post("/api/github/unlink")
        check(not c.get("/api/github")["linked"], "github sign out")
        S.lasts = 28800
        c.post("/api/github/link")
        for _ in range(100):
            if c.get("/api/github")["linked"]:
                break
            time.sleep(0.2)
        saved = os.path.join(root, "data", "ps5-tools", "secure", "github.json")
        kept = json.load(open(saved))
        check(kept["refresh"] == S.refresh and abs(kept["until"] - time.time() - 28800) < 60, "the renewal key and end time are kept")
        j = c.job("/api/payloads/versions", {"id": "kci"})
        check(j["state"] == "done" and S.renewals == 0, "a fresh sign-in is not renewed")
        S.token = "gho_" + "d" * 36
        S.renew_down = True
        j = c.job("/api/payloads/versions", {"id": "kci"})
        check(S.renewals == 1 and json.load(open(saved))["refresh"] == S.refresh, "GitHub down: the renewal key is kept")
        j = c.job("/api/payloads/versions", {"id": "kci"})
        check(S.renewals == 1, "a failed renewal is not repeated at once")
        S.renew_down = False
        proc.terminate()
        proc.wait(10)
        proc = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except OSError:
                time.sleep(0.1)
        j = c.job("/api/payloads/versions", {"id": "kci"})
        kept = json.load(open(saved))
        check(j["state"] == "done" and S.renewals == 2 and kept["token"] == S.token and kept["refresh"] == S.refresh and kept["login"] == "tester", "an expired sign-in renews itself %s %s" % (j, S.renewals))
        check(not c.get("/api/github")["expired"], "a renewed sign-in is not shown as expired")
        S.lasts = 300
        S.token = "gho_" + "f" * 36
        c.job("/api/payloads/versions", {"id": "kci"})
        n = S.renewals
        S.auth_seen = []
        old = "Bearer " + S.token
        j = c.job("/api/payloads/versions", {"id": "kci"})
        check(j["state"] == "done" and S.renewals > n and not any(a == old for p, a in S.auth_seen), "a sign-in about to end is renewed before use")
        check(not any("ghr_0" in x or "ghr_c" in x for x in c.get("/api/log")), "renewal key never logged")
        S.refresh = "ghr_" + "e" * 36
        S.token = "gho_" + "e" * 36
        n = S.renewals
        c.job("/api/payloads/versions", {"id": "kci"})
        c.job("/api/payloads/versions", {"id": "kci"})
        check(S.renewals == n + 1 and "refresh" not in json.load(open(saved)) and c.get("/api/github")["expired"], "a refused renewal asks to sign in again")
        S.lasts = 0
        c.post("/api/github/unlink")
        code, r = c.post("/api/github/token", {"token": "bad token!"})
        check(code == 400, "token format checked")
        j = c.job("/api/github/token", {"token": "ghp_" + "b" * 36})
        check(j["state"] == "failed" and j["error"] == "error.invalid_token", "bad token rejected")
        j = c.job("/api/github/token", {"token": S.token})
        check(j["state"] == "done" and c.get("/api/github")["login"] == "tester", "token sign in")
        check(not c.get("/api/github")["expired"], "a new GitHub sign-in is not expired")

        code, r = c.post("/api/config", {"ftp_enabled": True})
        check(code == 400 and r["error"] == "error.account_required", "servers need account")
        code, r = c.post("/api/config", {"remote_enabled": True, "remote_control_url": "https://127.0.0.1:1"})
        check(code == 200 and r["remote_enabled"] is True, "remote access needs no account")
        code, r = c.post("/api/config", {"remote_enabled": False})
        check(code == 200 and r["remote_enabled"] is False, "remote access off again")
        d = c.get("/api/discover")
        ids = {x["id"]: x for x in d.get("services", [])}
        check({"orbit", "pldmgr", "websrv"} <= set(ids) and ids["pldmgr"]["port"] == 8084, "discovery lists payload web pages %s" % d)
        check(isinstance(ids["pldmgr"]["available"], bool), "Payload Manager availability is a flag")
        check(d["remote"]["remote_play"] is True, "discovery says Remote Play works over Tailscale %s" % d["remote"])
        check(ids["orbit"]["tailnet"] is True and all(isinstance(x["tailnet"], bool) for x in ids.values()), "Orbit Store is served over Tailscale")
        served = [x for x in ids.values() if x["tailnet"] and x["id"] != "orbit"]
        check(len(served) <= 2 and 8097 not in {x["port"] for x in served} and len({x["port"] for x in served}) == len(served), "web pages fill only the forwarding slots left %s" % served)
        check(ids["websrv"]["port"] == 8080 and ids["websrv"]["path"] == "/" and ids["websrv"]["name"], "web page entries carry name, port and path")
        check("ftpsrv" not in ids and "ps5-tools" not in ids, "payloads without a web page are not listed")
        srcs = c.get("/api/payloads")["sources"]
        mine = [x for x in srcs if x["id"] == "pldmgr"][0]
        check(mine["web_port"] == 8084 and mine["web_path"] == "/", "payload sources expose their web page")
        custom = dict(srcs[0])
        for bad in ({"web_port": 70000}, {"web_path": "no-slash"}, {"web_path": "/a b"}):
            code, r = c.post("/api/payloads/sources", srcs + [dict(custom, id="webtest", name="Web test", **bad)])
            check(code == 400, "bad web page rejected %s" % bad)
        code, r = c.post("/api/payloads/sources", srcs + [dict(custom, id="webtest", name="Web test", web_port=8099, web_path="/ui/")])
        check(code == 200, "custom web page saved %s" % r)
        ids = {x["id"]: x for x in c.get("/api/discover")["services"]}
        check(ids.get("webtest", {}).get("port") == 8099 and ids["webtest"]["path"] == "/ui/" and ids["webtest"]["available"] is False, "custom web page is discovered")
        check(c.post("/api/payloads/sources", srcs)[0] == 200, "custom web page removed")
        link_checks(c)
        code, r = c.post("/api/remoteplay/pin", {})
        check(code == 503 and r["error"] == "error.rp_no_account", "pairing needs a PSN account %s" % r)
        with open(os.path.join(root, "rp.account"), "w") as f:
            f.write("0102030405060708")
        code, r = c.post("/api/remoteplay/pin", {})
        check(code == 200 and r["pin"] == "01234567" and r["account"] == "AQIDBAUGBwg=" and r["expires_in"] == 300, "pairing PIN and account %s" % r)
        check(c.get("/api/remoteplay/confirm")["state"] == "waiting", "pairing waits for the device")
        open(os.path.join(root, "rp.paired"), "w").close()
        check(c.get("/api/remoteplay/confirm")["state"] == "paired", "pairing confirmed")
        open(os.path.join(root, "rp.unavailable"), "w").close()
        code, r = c.post("/api/remoteplay/pin", {})
        check(code == 503 and r["error"] == "error.rp_unavailable", "Remote Play unavailable is reported")
        for name in ("rp.account", "rp.paired", "rp.unavailable"):
            os.remove(os.path.join(root, name))
        check(c.get("/api/github")["client_id_set"], "custom GitHub client ID is used")
        check(c.post("/api/config", {"github_client_id": ""})[0] == 200, "clear GitHub client ID")
        cfg = c.get("/api/config")
        check(cfg["github_client_id"] == "" if not cfg["github_builtin"] else cfg["github_client_id"] != "", "cleared GitHub client ID falls back to the built-in one %s" % cfg)
        check(c.get("/api/github")["client_id_set"] == cfg["github_builtin"], "GitHub sign-in follows the built-in client ID")
        check(c.post("/api/config", {"github_client_id": "gh-client"})[0] == 200, "restore GitHub client ID")
        r = c.get("/api/remote")
        check("peers" not in r and r.get("enabled") is False, "no device list while remote access is off")
        code, r = c.post("/api/auth/account", {"user": "bad user", "password": "longenough"})
        check(code == 400 and r["error"] == "error.invalid_username", "username checked")
        code, r = c.post("/api/auth/account", {"user": "max", "password": "short"})
        check(code == 400 and r["error"] == "error.weak_password", "password length")
        code, r = c.post("/api/auth/account", {"user": "max", "password": "hunter2hunter2"})
        check(code == 200, "account created")
        auth = json.load(open(os.path.join(root, "data", "ps5-tools", "secure", "auth.json")))
        check("hunter2" not in json.dumps(auth) and len(auth["hash"]) == 64, "password stored hashed")
        code, r = c.post("/api/auth/account", {"user": "max", "password": "newpassword1", "current": "wrong"})
        check(code == 403, "change needs current password")
        code, body, hdr = raw(c, "POST", "/api/config", json.dumps({"web_auth": True}).encode(), {"Content-Type": "application/json"})
        check(code == 200 and "ps5t_session=" in hdr.get("Set-Cookie", ""), "web login on keeps the enabling browser signed in")
        code, r = c.req("GET", "/api/status")
        check(code == 401 and r["error"] == "error.login_required", "api locked")
        code, body, _ = raw(c, "GET", "/api/fs/download?path=/data/up.bin")
        check(code == 401, "stream routes locked")
        check(c.get("/api/auth")["required"], "auth status open")
        code, r = c.post("/api/auth/login", {"user": "max", "password": "nope"})
        check(code == 401, "bad login")
        code, body, hdr = raw(c, "POST", "/api/auth/login", json.dumps({"user": "max", "password": "hunter2hunter2"}).encode(),
                              {"Content-Type": "application/json"})
        cookie = hdr.get("Set-Cookie", "").split(";")[0]
        check(code == 200 and cookie.startswith("ps5t_session=") and "HttpOnly" in hdr.get("Set-Cookie", ""), "login cookie")
        code, body, _ = raw(c, "GET", "/api/status", cookie=cookie)
        st = json.loads(body)
        check(code == 200 and st["account"]["user"] == "max", "session works")
        code, body, _ = raw(c, "POST", "/api/auth/clear", json.dumps({"current": "hunter2hunter2"}).encode(),
                            {"Content-Type": "application/json"}, cookie=cookie)
        check(code == 200, "account removed")
        cfg = c.get("/api/config")
        check(not cfg["web_auth"] and not cfg["ftp_enabled"] and not cfg["ssh_enabled"], "servers off after removal")
    finally:
        proc.terminate()
        try:
            proc.wait(10)
        except subprocess.TimeoutExpired:
            proc.kill()
        http.shutdown()
    check(proc.returncode == 0, "clean shutdown rc=%s" % proc.returncode)
    shutil.rmtree(work)
    print("e2e tools: %d checks passed" % PASS)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as e:
        print("e2e tools FAILED: %s (after %d checks)" % (e, PASS))
        sys.exit(1)
