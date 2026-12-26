#!/usr/bin/env python3
import http.server
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

HERE = "192.0.2.5"
PAIRED = "192.0.2.10"
RUNNING = "192.0.2.11"
LOADER = "192.0.2.12"
VERSION = open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "VERSION")).read().strip()
DESKTOP_CLASS = "dev-ps5tools-remote-desktop-MainKt"


def isolate():
    if os.environ.get("PS5T_ISOLATED"):
        return
    command = ["unshare", "--net"] + ([] if os.geteuid() == 0 else ["--map-root-user"])
    os.execvpe("unshare", command + [sys.executable] + sys.argv, dict(os.environ, PS5T_ISOLATED="1"))


def network():
    for args in (
        ["link", "set", "lo", "up"],
        ["link", "add", "lan0", "type", "dummy"],
        ["address", "add", HERE + "/24", "dev", "lan0"],
        ["address", "add", PAIRED + "/32", "dev", "lo"],
        ["address", "add", RUNNING + "/32", "dev", "lo"],
        ["address", "add", LOADER + "/32", "dev", "lo"],
        ["link", "set", "lan0", "up"],
        ["route", "add", "default", "via", "192.0.2.1", "dev", "lan0"],
        ["neigh", "replace", PAIRED, "lladdr", "02:00:00:00:00:10", "nud", "permanent", "dev", "lan0"],
        ["neigh", "replace", RUNNING, "lladdr", "02:00:00:00:00:11", "nud", "permanent", "dev", "lan0"],
    ):
        subprocess.run(["ip"] + args, check=True)


def discovery():
    listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("192.0.2.255", 9302))
    voices = {}
    for ip in (PAIRED, RUNNING, LOADER):
        voices[ip] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        voices[ip].bind((ip, 9302))

    def reply(ip, target):
        text = "HTTP/1.1 200 Ok\nhost-id:000000000000\nhost-type:PS5\nhost-name:Console %s\nsystem-version:13200006\n" % ip.rsplit(".", 1)[1]
        voices[ip].sendto(text.encode(), target)

    def broadcast():
        while True:
            _, target = listener.recvfrom(2048)
            for ip in voices:
                reply(ip, target)

    def direct(ip):
        while True:
            _, target = voices[ip].recvfrom(2048)
            reply(ip, target)

    threading.Thread(target=broadcast, daemon=True).start()
    for ip in voices:
        threading.Thread(target=direct, args=(ip,), daemon=True).start()


class Tools(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"app": "ps5-tools", "version": VERSION, "name": "Console 11", "http_port": 8090}).encode()
        self.send_response(200 if self.path == "/api/discover" else 404)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        return


def consoles():
    discovery()
    server = http.server.ThreadingHTTPServer((RUNNING, 8090), Tools)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    loader = socket.create_server((LOADER, 9021))

    def accept():
        while True:
            loader.accept()[0].close()

    threading.Thread(target=accept, daemon=True).start()


def read_screen(path):
    raw = open(path, "rb").read()
    head = struct.unpack(">25I", raw[:100])
    size, width, height, stride, colors = head[0], head[4], head[5], head[12], head[19]
    start = size + colors * 12
    rows = []
    for y in range(height):
        row = raw[start + y * stride:start + y * stride + width * 4]
        out = bytearray(width * 3)
        out[0::3], out[1::3], out[2::3] = row[2::4], row[1::4], row[0::4]
        rows.append(bytes(out))
    return width, height, rows


def write_png(path, width, height, rows):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    data = zlib.compress(b"".join(b"\0" + row for row in rows))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) + chunk(b"IDAT", data) + chunk(b"IEND", b""))


def blue(rows):
    return sum(1 for row in rows for i in range(0, len(row), 3) if row[i:i + 3] in (b"\x1a\x9f\xff", b"\x00\x62\xc4"))


def script(path, line):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write("#!/bin/sh\n" + line + "\n")
    os.chmod(path, 0o755)


def wait_for(check, seconds, message):
    until = time.time() + seconds
    while not check():
        assert time.time() < until, message
        time.sleep(0.2)


def main():
    app = os.path.abspath(sys.argv[1])
    shot = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None
    isolate()
    network()
    consoles()
    home = tempfile.mkdtemp(prefix="ps5t-linux-")
    tools = os.path.join(home, "bin")
    opened = os.path.join(home, "opened")
    script(os.path.join(tools, "xdg-open"), 'echo "$1" >> ' + opened)
    env = {"HOME": home, "PATH": tools + ":" + os.environ["PATH"], "LANG": os.environ.get("APP_LANG", "C.UTF-8"), "APPIMAGE_EXTRACT_AND_RUN": "1", "TMPDIR": home}
    window = display = None

    def run(*args):
        done = subprocess.run([app, *args], env=env, capture_output=True, text=True, timeout=120)
        return done.returncode, done.stdout

    try:
        assert run("--version") == (0, VERSION + "\n"), run("--version")
        code, text = run("--help")
        assert code == 0 and "--jailbreak IP" in text, text
        code, text = run("--scan")
        assert code == 0 and [line.split()[0] for line in text.splitlines()] == [PAIRED, RUNNING, LOADER], text
        assert run("--jailbreak", RUNNING)[0] == 1
        keys = os.path.join(home, "keys.json")
        with open(keys, "w") as f:
            json.dump({"ok": True, "regist_key": "0" * 32, "rp_key": "1" * 32, "mac": ""}, f)
        code, text = run("--jailbreak", RUNNING, "--keys", keys)
        assert code == 0, text
        print("ok commands")

        settings = os.path.join(home, ".config", "ps5-tools-remote", "settings.json")
        os.makedirs(os.path.dirname(settings), 0o700)
        with open(settings, "w") as f:
            json.dump({"consoles": [{"id": "a", "name": "Console 10", "lanIp": PAIRED, "rp": {"regist_key": "0" * 32, "rp_key": "1" * 32}}]}, f)
        screen = os.path.join(home, "screen")
        os.mkdir(screen)
        display = subprocess.Popen(["Xvfb", ":97", "-screen", "0", "640x860x24", "-fbdir", screen, "-nolisten", "tcp"], stderr=subprocess.DEVNULL)
        pixels = os.path.join(screen, "Xvfb_screen0")
        wait_for(lambda: os.path.exists("/tmp/.X11-unix/X97") and os.path.exists(pixels) and os.path.getsize(pixels) > 640 * 860 * 4, 20, "no display")
        window = subprocess.Popen([app], env=dict(env, DISPLAY=":97"))
        until = time.time() + 60
        rows = []
        while time.time() < until:
            assert window.poll() is None, "the window closed"
            width, height, rows = read_screen(os.path.join(screen, "Xvfb_screen0"))
            if blue(rows) > 3000:
                break
            time.sleep(1)
        time.sleep(3)
        width, height, rows = read_screen(os.path.join(screen, "Xvfb_screen0"))
        if shot:
            write_png(shot, width, height, rows)
        assert blue(rows) > 3000, "no buttons in the window"
        print("ok window")

        def tool(*args):
            return subprocess.run(["xdotool", *args], env=dict(env, DISPLAY=":97"), check=True, capture_output=True, text=True).stdout.split()

        found = tool("search", "--onlyvisible", "--class", "^%s$" % DESKTOP_CLASS)[-1]
        tool("mousemove", "--window", found, "150", "182", "click", "1")
        wait_for(lambda: os.path.exists(opened), 15, "the browser did not open")
        assert open(opened).read() == "http://%s:8090\n" % RUNNING
        saved = json.load(open(settings))["consoles"]
        assert {c["lanIp"] for c in saved} == {PAIRED, RUNNING} and os.stat(settings).st_mode & 0o777 == 0o600, saved
        print("ok open")

        def press(x, y, wait):
            tool("mousemove", "--window", found, str(x), str(y), "click", "1")
            time.sleep(wait)
            width, height, rows = read_screen(os.path.join(screen, "Xvfb_screen0"))
            if shot:
                write_png("%s-%d-%d.png" % (os.path.splitext(shot)[0], x, y), width, height, rows)
            return rows

        home_blue = blue(rows)
        press(492, 32, 2)

        def add_folder(rows):
            return blue([row[72 * 3:202 * 3] for row in rows[210:250]])

        assert add_folder(press(460, 185, 2)) > 3000, "the game folders page did not open"
        assert add_folder(press(28, 32, 2)) == 0, "the console list did not come back"
        print("ok game folders page")
        press(492, 32, 2)
        checked = blue(press(460, 233, 5))
        assert 0 < checked < home_blue, "the disc drive page did not open"
        ready = blue(press(36, 504, 1))
        assert ready > checked + 1000, "the page did not find the console, or Continue stayed off"
        start = blue(press(78, 554, 1))
        assert 0 < start < ready, "the page with Start did not open"
        press(64, 200, 1)
        press(28, 32, 1)
        assert window.poll() is None, "the window closed"
        print("ok disc drive pages")
    finally:
        for process in (window, display):
            if process:
                process.terminate()
                process.wait(20)
        shutil.rmtree(home)


if __name__ == "__main__":
    main()
