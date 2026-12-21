#!/usr/bin/env python3
import gzip
import json
import os
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e import Client, ElfSink, free_port

PASS = 0


def check(cond, msg):
    global PASS
    if not cond:
        raise AssertionError(msg)
    PASS += 1


def page(title):
    return ("<!doctype html><html><head><meta charset=utf-8>\n<title>\n  %s \n</title></head><body>ok</body></html>" % title).encode()


def serve(handler):
    srv = ThreadingHTTPServer(("127.0.0.1", 0), handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def html_server(title, gz=False, host_port_check=False):
    body = page(title)

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if host_port_check and not self.headers.get("Host", "").endswith(":%d" % self.server.server_address[1]):
                self.send_response(403)
                self.end_headers()
                return
            data = gzip.compress(body) if gz else body
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            if gz:
                self.send_header("Content-Encoding", "gzip")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    return serve(H)


def redirect_server(title):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            if self.path == "/":
                self.send_response(302)
                self.send_header("Location", "/ui/")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            data = page(title)
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    return serve(H)


def json_server():
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_GET(self):
            data = b'{"ok":true}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    return serve(H)


class Banner(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self):
        self.got = []
        self.connects = 0
        super().__init__(("127.0.0.1", 0), BannerHandler)


class BannerHandler(socketserver.BaseRequestHandler):
    def handle(self):
        self.server.connects += 1
        self.request.sendall(b"220 ready\r\n")
        self.request.settimeout(3)
        try:
            d = self.request.recv(1024)
            if d:
                self.server.got.append(d)
        except Exception:
            pass


def tunnel(port, target, csrf=True, request=None):
    s = socket.create_connection(("127.0.0.1", port), 5)
    s.sendall(("GET /api/tunnel?port=%d HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n%s\r\n" % (target, port, "X-PS5T: 1\r\n" if csrf else "")).encode())
    head = b""
    while b"\r\n\r\n" not in head:
        d = s.recv(4096)
        if not d:
            break
        head += d
    status = head.split(b"\r\n")[0].decode()
    body = b""
    if " 101 " in status and request:
        s.sendall(request)
        s.settimeout(5)
        try:
            while True:
                d = s.recv(65536)
                if not d:
                    break
                body += d
        except socket.timeout:
            pass
    s.close()
    return status, body


def services(c):
    return {x["port"]: x for x in c.get("/api/discover")["services"] if x["id"] != "orbit"}


def wait_for(c, cond, timeout=40):
    end = time.time() + timeout
    while time.time() < end:
        s = services(c)
        if cond(s):
            return s
        time.sleep(0.5)
    return services(c)


def main():
    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="ps5t-services-", dir=os.path.abspath("build"))
    root = os.path.join(work, "root")
    cfgdir = os.path.join(root, "data", "ps5-tools")
    os.makedirs(cfgdir)
    elf = ElfSink()
    threading.Thread(target=elf.serve_forever, daemon=True).start()
    alpha = html_server("Alpha Panel")
    beta = html_server("Beta &amp; Co", gz=True)
    gamma = redirect_server("Gamma UI")
    api = json_server()
    ftp = Banner()
    threading.Thread(target=ftp.serve_forever, daemon=True).start()
    closed = free_port()
    pa, pb, pc, pd, pe = (s.server_address[1] for s in (alpha, beta, gamma, api, ftp))
    lst = os.path.join(root, "listeners.list")

    def listen(ports):
        with open(lst, "w") as f:
            f.write("".join("%d\n" % p for p in ports))

    listen([pa, pb, pc, pd, pe, closed])
    port = free_port()
    with open(os.path.join(cfgdir, "config.json"), "w") as f:
        json.dump({"http_port": port, "language": "en", "elfldr_port": elf.server_address[1]}, f)
    log = open(os.path.join(work, "server.log"), "w")
    env = dict(os.environ, PS5T_ROOT=root)

    def start():
        p = subprocess.Popen([binary], env=env, stdout=log, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                c.get("/api/status")
                break
            except Exception:
                time.sleep(0.1)
        return p

    c = Client(port)
    proc = start()
    try:
        check(c.get("/api/discover")["tunnel"] is True, "discovery says the tunnel is available")
        wait_for(c, lambda s: pa in s and pb in s and pc in s and ftp.connects >= 1)
        time.sleep(1.5)
        s = services(c)
        check(s.get(pa, {}).get("name") == "Alpha Panel" and s[pa]["id"] == "port-%d" % pa and s[pa]["available"],
              "a web page nobody declared becomes a service named after its title %s" % s)
        check(s.get(pb, {}).get("name") == "Beta & Co", "a gzip page title is read and unescaped %s" % s.get(pb))
        check(s.get(pc, {}).get("name") == "Gamma UI" and s[pc]["path"] == "/ui/", "a redirect sets the page path %s" % s.get(pc))
        check(pd not in s, "a JSON API is not shown as a page")
        check(pe not in s and ftp.connects == 1 and not ftp.got, "a server that speaks first is left alone after one look %s %d" % (ftp.got, ftp.connects))
        check(closed not in s, "a bound port with nothing listening is not shown")
        check(port not in s, "PS5-Tools itself is not listed")

        status, body = tunnel(port, pa, request=b"GET / HTTP/1.0\r\nHost: x\r\n\r\n")
        check(status.startswith("HTTP/1.1 101") and b"<title>" in body, "the tunnel carries a page through the PS5-Tools port %s" % status)
        check(tunnel(port, pd)[0].startswith("HTTP/1.1 404"), "the tunnel refuses a port that is not a page")
        check(tunnel(port, pe)[0].startswith("HTTP/1.1 404") and not ftp.got, "the tunnel refuses a non-web service")
        check(tunnel(port, port)[0].startswith("HTTP/1.1 404"), "the tunnel refuses PS5-Tools itself")
        check(tunnel(port, pa, csrf=False)[0].startswith("HTTP/1.1 403"), "the tunnel needs the PS5-Tools header")
        many = [tunnel(port, pa, request=b"GET / HTTP/1.0\r\n\r\n")[0] for _ in range(20)]
        check(all(x.startswith("HTTP/1.1 101") for x in many) and c.get("/api/status")["ok"],
              "tunnels do not use up the web page connections")

        payload = os.path.join(root, "data", "gee-server.elf")
        with open(payload, "wb") as f:
            f.write(b"\x7fELF" + b"\0" * 60)
        j = c.job("/api/fs/sendelf", {"path": "/data/gee-server.elf"})
        check(j["state"] == "done" and elf.received and elf.received[-1].startswith(b"\x7fELF"), "a payload is started %s" % j)
        gee = html_server("Gee Server", host_port_check=True)
        pg = gee.server_address[1]
        listen([pa, pb, pc, pd, pe, closed, pg])
        s = wait_for(c, lambda s: pg in s, timeout=30)
        check(s.get(pg, {}).get("id") == "port-%d" % pg and s[pg]["name"] == "Gee Server",
              "a page that appears right after a payload starts is named after itself, not after that payload %s" % s.get(pg))

        listen([pb, pc, pd, pe, closed, pg])
        s = wait_for(c, lambda s: pa not in s, timeout=40)
        check(pa not in s and pg in s, "a page that goes away drops out of the list")

        proc.terminate()
        proc.wait(timeout=10)
        saved = json.load(open(os.path.join(cfgdir, "services.json")))
        check(any(x["port"] == pg and x["title"] == "Gee Server" for x in saved), "learned names are kept on disk")
        with open(os.path.join(cfgdir, "services.json"), "w") as f:
            json.dump([dict(x, owner="gee-server", owner_name="gee-server") for x in saved], f)
        proc = start()
        s = wait_for(c, lambda s: pg in s)
        check(s.get(pg, {}).get("name") == "Gee Server", "a payload name guessed by an earlier version is dropped %s" % s.get(pg))
        print("e2e services: %d checks passed" % PASS)
    except AssertionError as e:
        print("e2e services FAILED: %s (after %d checks)" % (e, PASS))
        log.flush()
        os.system("tail -30 %s" % os.path.join(work, "server.log"))
        sys.exit(1)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()


if __name__ == "__main__":
    main()
