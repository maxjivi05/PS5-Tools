#!/usr/bin/env python3
import ctypes
import faulthandler
import glob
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
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION = open(os.path.join(ROOT, "VERSION")).read().strip()
TITLE = "PS5-Tools Remote"
RULE = "PS5-Tools-Disc"
MAC = "02-00-00-00-00-10"
BLUES = ((0x1A, 0x9F, 0xFF), (0x00, 0x62, 0xC4))
STUB = """
import json, os, subprocess, sys
here = os.path.dirname(os.path.abspath(__file__))
rule = subprocess.run(["netsh", "advfirewall", "firewall", "show", "rule", "name=PS5-Tools disc drive fix"]).returncode == 0
json.dump({"args": sys.argv[1:], "rule": rule}, open(os.path.join(here, "seen.json"), "w"))
print("[1] ASLR bypass \\u2014 \\u2550")
print("RELAPSE: DONE")
"""


CONSOLE_LL = "fe80::10"
CLEAN = dict(os.environ, PATH=";".join(os.path.join(os.environ.get("SystemRoot", "C:\\Windows"), n) for n in ("System32", "", "System32\\Wbem", "System32\\WindowsPowerShell\\v1.0")))


def check(cond, message):
    if not cond:
        raise AssertionError(message)
    print("ok " + message, flush=True)


def shell(script, must=True):
    done = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", "$ErrorActionPreference='Stop'; " + script], capture_output=True, text=True, timeout=60)
    assert done.returncode == 0 or not must, done.stderr
    return done.stdout.strip()


def has_rule():
    return bool(shell("Get-NetFirewallRule -Name '%s' | Select-Object -ExpandProperty Name" % RULE, must=False))


def wait_for(test, seconds, message):
    until = time.time() + seconds
    while not test():
        assert time.time() < until, message
        time.sleep(0.5)


class Tools(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"app": "ps5-tools", "version": VERSION, "name": "Console", "http_port": 8090}).encode()
        self.send_response(200 if self.path == "/api/discover" else 404)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        return


def console(ip, got):
    voice = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    voice.bind((ip, 9302))

    def answer():
        while True:
            try:
                _, target = voice.recvfrom(2048)
                voice.sendto(b"HTTP/1.1 200 Ok\nhost-id:000000000000\nhost-type:PS5\nhost-name:Console\nsystem-version:13200006\n", target)
            except OSError:
                continue

    def loader():
        server = socket.create_server((ip, 9021))
        while True:
            link = server.accept()[0]
            link.settimeout(1)
            data = b""
            try:
                while chunk := link.recv(65536):
                    data += chunk
            except OSError:
                pass
            if data:
                got.append(data)
                link.sendall(b"DDD bypass active\n")
            link.close()

    threading.Thread(target=answer, daemon=True).start()
    threading.Thread(target=loader, daemon=True).start()
    threading.Thread(target=http.server.ThreadingHTTPServer((ip, 8090), Tools).serve_forever, daemon=True).start()


def advert(tool, iface):
    sys.path.insert(0, os.path.join(tool, "blu-point"))
    import poc

    poc.resolve_interface(iface)
    sock, scope = poc.create_socket()
    source = poc.get_interface_ipv6().split("%")[0]
    check(sock.getsockname()[1] == 547 and source.startswith("fe80"), "the DHCPv6 port opens on the link-local address")
    started = time.monotonic()
    poc.send_ra()
    print("the first router advert took %.2f s" % (time.monotonic() - started), flush=True)
    started = time.monotonic()
    for _ in range(5):
        assert poc.send_ra(), "the router advert was not sent"
    took = time.monotonic() - started
    check(took < 1, "five router adverts take %.2f s" % took)
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as other:
        other.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, scope)
        other.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_LOOP, 1)
        other.bind((source, 0, 0, scope))
        other.sendto(bytes([1, 1, 2, 3]), ("ff02::1:2", 547, 0, scope))
        kind, txid, _, came = poc.wait_msg(sock, [1], timeout=5)
    check((kind, txid) == (1, b"\x01\x02\x03") and poc._norm6(came) == poc._norm6(source), "a console's DHCPv6 request arrives")
    folder = tempfile.mkdtemp()
    trace, packets = os.path.join(folder, "net.etl"), os.path.join(folder, "net.pcapng")
    subprocess.run(["pktmon", "start", "--capture", "--pkt-size", "0", "--file-name", trace], check=True, timeout=60)
    try:
        for _ in range(3):
            assert poc.send_ra(), "the router advert was not sent"
            time.sleep(1)
    finally:
        subprocess.run(["pktmon", "stop"], check=True, timeout=60)
        sock.close()
    subprocess.run(["pktmon", "etl2pcap", trace, "--out", packets], check=True, timeout=60)
    data = open(packets, "rb").read()
    at = data.find(socket.inet_pton(socket.AF_INET6, source) + socket.inet_pton(socket.AF_INET6, "ff02::1"))
    check(at > 8, "the router advert leaves the computer")
    size, kind, hops = struct.unpack(">HBB", data[at - 4:at])
    sent = data[at + 32:at + 32 + size]
    check((kind, hops, sent[0]) == (58, 255, 134), "it is a router advert that consoles accept")
    plain = sent[:2] + bytes(2) + sent[4:]
    check(poc.icmp6_checksum(plain, source, "ff02::1") == sent, "the router advert has the right checksum")


def rehearsal(tool, python, iface):
    import fake_console

    shell("New-NetIPAddress -InterfaceAlias '%s' -IPAddress %s -PrefixLength 64 | Out-Null" % (iface, CONSOLE_LL))
    wait_for(lambda: "Preferred" in shell("(Get-NetIPAddress -IPAddress '%s*').AddressState" % CONSOLE_LL, must=False), 30, "the console's address is not ready")
    scope = int(shell("(Get-NetIPInterface -InterfaceAlias '%s' -AddressFamily IPv6).InterfaceIndex" % iface))
    for firmware in ("11.60", "13.20"):
        passed, text = fake_console.rehearse(tool, python, firmware, iface, CONSOLE_LL, scope)
        print(text, flush=True)
        check(passed, "the repair runs up to the kernel stage on " + firmware)


def main():
    faulthandler.dump_traceback_later(360, exit=True)
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    msi, shots = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    os.makedirs(shots, exist_ok=True)
    log = os.path.join(shots, "install.log")
    done = subprocess.run(["msiexec", "/i", msi, "/qn", "/norestart", "/l*v", log])
    check(done.returncode == 0, "the installer runs")
    app = os.path.join(os.environ["LOCALAPPDATA"], TITLE, TITLE + ".exe")
    check(os.path.isfile(app), "the app is installed for this user")
    menu = os.path.join(os.environ["APPDATA"], "Microsoft", "Windows", "Start Menu", "Programs")
    links = [name for _, _, names in os.walk(menu) for name in names]
    check(TITLE + ".lnk" in links, "the Start menu has the app")
    files = os.path.dirname(glob.glob(os.path.join(os.path.dirname(app), "**", "disc-fix"), recursive=True)[0])
    python = os.path.join(files, "python", "python.exe")

    iface, here = shell(
        "$r = Get-NetRoute -DestinationPrefix '0.0.0.0/0' -AddressFamily IPv4 | Sort-Object { $_.RouteMetric + $_.InterfaceMetric } | Select-Object -First 1;"
        "$r.InterfaceAlias; (Get-NetIPAddress -InterfaceIndex $r.InterfaceIndex -AddressFamily IPv4)[0].IPAddress"
    ).splitlines()
    ip = here.rsplit(".", 1)[0] + "." + str(251 if here.endswith(".250") else 250)
    shell("New-NetIPAddress -InterfaceAlias 'Loopback Pseudo-Interface 1' -IPAddress %s -PrefixLength 32 -SkipAsSource $true -PolicyStore ActiveStore | Out-Null" % ip)
    shell("New-NetNeighbor -InterfaceAlias '%s' -IPAddress %s -LinkLayerAddress %s -State Permanent -PolicyStore ActiveStore | Out-Null" % (iface, ip, MAC))
    print("console at %s, computer at %s on %s" % (ip, here, iface), flush=True)
    time.sleep(4)
    got = []
    console(ip, got)
    shell("New-NetFirewallRule -Name ps5t-test -DisplayName ps5t-test -Direction Inbound -Action Allow -LocalAddress %s | Out-Null" % ip)

    def run(*args):
        with tempfile.TemporaryFile("w+", errors="replace") as out:
            code = subprocess.run([app, *args], env=CLEAN, stdin=subprocess.DEVNULL, stdout=out, timeout=60).returncode
            out.seek(0)
            text = out.read()
        print("$ " + " ".join(args) + " -> %d\n%s" % (code, text), flush=True)
        return code, text

    check(run("--version") == (0, VERSION + "\n"), "--version")
    check("--jailbreak IP" in run("--help")[1], "--help")
    code, text = run("--scan")
    check(code == 0 and ip in text, "--scan finds the console")
    keys = os.path.join(tempfile.mkdtemp(), "keys.json")
    with open(keys, "w") as f:
        json.dump({"ok": True, "regist_key": "0" * 32, "rp_key": "1" * 32, "mac": ""}, f)
    check(run("--wake", ip, "--keys", keys)[0] == 0, "--wake uses the native library")
    check(run("--jailbreak", ip, "--keys", keys)[0] == 0, "--jailbreak sees PS5-Tools running")

    script = os.path.join(files, "disc-fix", "fix-disc-drive.py")
    info = json.loads(subprocess.run([python, "-B", script, "--netinfo", "--ps5-ip", ip], capture_output=True, text=True, timeout=60).stdout)
    check((info["iface"], info["firmware"], info["rights"]) == (iface, "13.20", "admin"), "the bundled Python reads the network and firmware")
    check(info["host_ip"] == here and info["gateway"] and info["subnet_mask"].startswith("255."), "recommended values")
    check(subprocess.run([python, "-X", "utf8", "-B", os.path.join(files, "disc-fix", "blu-point", "exploit.py"), "--help"], capture_output=True, timeout=60).returncode == 0, "the exploit starts with the bundled Python")

    work = tempfile.mkdtemp(prefix="ps5t disc ")
    tool = os.path.join(work, "disc-fix")
    shutil.copytree(os.path.join(files, "disc-fix"), tool)
    with open(os.path.join(tool, "blu-point", "exploit.py"), "w", encoding="utf-8") as f:
        f.write(STUB)
    output = os.path.join(work, "log")
    done = subprocess.run([python, "-B", os.path.join(tool, "fix-disc-drive.py"), "--ps5-ip", ip, "--mac", MAC, "--no-prompt", "--log", output], timeout=120)
    text = open(output, encoding="utf-8").read()
    check(done.returncode == 0 and "@@PROGRESS 100" in text, "the repair steps complete")
    check(got == [open(os.path.join(tool, "ps5-ddd-bypass", "ps5-ddd-bypass.elf"), "rb").read()], "the payload arrives once and whole")
    check(json.load(open(os.path.join(tool, "blu-point", "seen.json")))["rule"] and not has_rule(), "the firewall is open only during the repair")

    window(app, ip, shots)
    advert(os.path.join(files, "disc-fix"), iface)
    rehearsal(os.path.join(files, "disc-fix"), python, iface)
    print("e2e_windows_app: passed")


def window(app, ip, shots):
    from PIL import ImageGrab

    user = ctypes.windll.user32
    user.SetProcessDPIAware()
    user.FindWindowW.restype = wintypes.HWND
    running = subprocess.Popen([app], env=CLEAN)
    try:
        wait_for(lambda: user.FindWindowW(None, TITLE), 60, "no window")
        handle = user.FindWindowW(None, TITLE)
        user.SetForegroundWindow(wintypes.HWND(handle))
        user.MoveWindow(wintypes.HWND(handle), 0, 0, 540, 740, True)
        time.sleep(15)
        corner = wintypes.POINT(0, 0)
        user.ClientToScreen(wintypes.HWND(handle), ctypes.byref(corner))

        def look(name):
            image = ImageGrab.grab((corner.x, corner.y, corner.x + 520, corner.y + 690)).convert("RGB")
            image.save(os.path.join(shots, name + ".png"))
            return sum(1 for pixel in image.getdata() if pixel in BLUES)

        def press(x, y, wait, name):
            user.SetCursorPos(corner.x + x, corner.y + y)
            time.sleep(0.2)
            user.mouse_event(2, 0, 0, 0, 0)
            user.mouse_event(4, 0, 0, 0, 0)
            time.sleep(wait)
            assert running.poll() is None, "the window closed"
            return look(name)

        look("1-home")
        press(492, 32, 2, "2-menu")
        network = press(460, 185, 12, "3-network")
        ticked = press(36, 504, 1, "4-ticked")
        check(ticked > network + 1000, "Fix Disc Drive finds the console: %d, then %d" % (network, ticked))
        press(78, 554, 1, "5-start")
        print("ok window", flush=True)
    finally:
        running.terminate()
        running.wait(20)


if __name__ == "__main__":
    main()
