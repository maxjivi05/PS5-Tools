#!/usr/bin/env python3
import argparse
import ctypes
import ipaddress
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
EXPLOIT = os.path.join(HERE, "blu-point", "exploit.py")
BYPASS = os.path.join(HERE, "ps5-ddd-bypass", "ps5-ddd-bypass.elf")
LOADER_PORT = 9021
DISCOVERY_PORT = 9302
HOST_LL = "fe80::1"
FIRMWARES = (
    "7.00 7.01 7.20 7.40 7.60 7.61 8.00 8.20 8.40 8.60 9.00 9.20 9.40 9.60 10.00 10.01 10.20 10.40 10.60 "
    "11.00 11.20 11.40 11.60 12.00 12.02 12.20 12.40 12.60 12.70 13.00 13.20 13.60"
).split()
STAGES = (
    ("Solicit from", 25, "stage1"),
    ("GOT-leak REQUEST", 45, "leak"),
    ("GOT LEAK", 45, "leak"),
    ("ROP overwrite", 60, "rop"),
    ("KASLR", 70, "kaslr"),
    ("Privilege escalation complete", 85, "kernel"),
    ("RELAPSE: DONE", 90, "jailbroken"),
)
SETUP = """
One-time PS5 setup, with a controller at the console:
  Settings > Network > Settings > Set Up Internet Connection > your network >
  Advanced Settings:
    IP Address Settings : Manual
    IP Address          : a fixed address on your LAN (use it as --ps5-ip)
    Subnet Mask         : your LAN mask (e.g. 255.255.255.0)
    Default Gateway     : your router (e.g. 192.168.1.1)
    DNS                 : leave as you have them
    MTU                 : Automatic     Proxy : Do Not Use
  The connection test may report the internet as failed; that is fine. The
  manual IP is still saved, and the exploit needs it.
"""


class Failed(Exception):
    pass


class Cancelled(Exception):
    pass


class LinuxNetwork:
    KNOBS = ("accept_ra", "autoconf", "dad_transmits", "accept_dad", "disable_ipv6")

    def __init__(self):
        self.saved = {}
        self.added = False

    def ip(self, *args):
        done = subprocess.run(["ip", "-j", *args], capture_output=True, text=True)
        try:
            return json.loads(done.stdout or "[]")
        except ValueError:
            return []

    def default_iface(self):
        return next((r["dev"] for r in self.ip("route", "show", "default") if r.get("dev")), "")

    def address(self, iface):
        for link in self.ip("-4", "addr", "show", "dev", iface):
            for info in link.get("addr_info", []):
                if info.get("local"):
                    return info["local"], info["prefixlen"]
        return "", None

    def gateway(self, iface):
        return next((r["gateway"] for r in self.ip("route", "show", "default", "dev", iface) if r.get("gateway")), "")

    def mac(self, ip):
        subprocess.run(["ping", "-c1", "-W1", ip], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return next((n["lladdr"] for n in self.ip("neigh", "show", ip) if n.get("lladdr")), "")

    def privileged(self):
        return os.geteuid() == 0

    def rights(self):
        if self.privileged():
            return "admin"
        return "ask" if shutil.which("pkexec") else "missing"

    def knob(self, iface, name):
        return "/proc/sys/net/ipv6/conf/%s/%s" % (iface, name)

    def write(self, iface, name, value):
        with open(self.knob(iface, name), "w") as f:
            f.write(value)

    def prepare(self, iface):
        for name in self.KNOBS:
            with open(self.knob(iface, name)) as f:
                self.saved[name] = f.read().strip()
        for name in self.KNOBS:
            self.write(iface, name, "0")
        subprocess.run(["ip", "-6", "addr", "del", HOST_LL + "/64", "dev", iface], stderr=subprocess.DEVNULL)
        done = subprocess.run(["ip", "-6", "addr", "add", HOST_LL + "/64", "dev", iface, "scope", "link", "nodad"])
        self.added = done.returncode == 0
        if not self.added:
            raise Failed("Could not add an IPv6 link-local address to %s." % iface)

    def restore(self, iface):
        if self.added:
            subprocess.run(["ip", "-6", "addr", "del", HOST_LL + "/64", "dev", iface], stderr=subprocess.DEVNULL)
        for name, value in self.saved.items():
            try:
                self.write(iface, name, value)
            except OSError:
                continue


class WindowsNetwork:
    RULE = "PS5-Tools-Disc"

    def __init__(self):
        self.ruled = False
        self.enabled = False

    def shell(self, script):
        head = "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; "
        return subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", head + script], capture_output=True, encoding="utf-8", errors="replace")

    def ask(self, script):
        return self.shell("try { %s } catch { }" % script).stdout.strip()

    def quoted(self, text):
        return "'%s'" % text.replace("'", "''")

    def default_iface(self):
        return self.ask(
            "Get-NetRoute -DestinationPrefix '0.0.0.0/0' -AddressFamily IPv4 | Sort-Object { $_.RouteMetric + $_.InterfaceMetric }"
            " | Select-Object -First 1 -ExpandProperty InterfaceAlias"
        )

    def address(self, iface):
        found = self.ask(
            "Get-NetIPAddress -InterfaceAlias %s -AddressFamily IPv4 | Select-Object -First 1 | ForEach-Object { $_.IPAddress + '/' + $_.PrefixLength }"
            % self.quoted(iface)
        )
        ip, _, prefix = found.partition("/")
        return (ip, int(prefix)) if prefix else ("", None)

    def gateway(self, iface):
        return self.ask(
            "Get-NetRoute -DestinationPrefix '0.0.0.0/0' -InterfaceAlias %s -AddressFamily IPv4 | Select-Object -First 1 -ExpandProperty NextHop"
            % self.quoted(iface)
        )

    def mac(self, ip):
        subprocess.run(["ping", "-n", "1", "-w", "1000", ip], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        found = self.ask("Get-NetNeighbor -IPAddress %s | Select-Object -First 1 -ExpandProperty LinkLayerAddress" % self.quoted(ip))
        mac = found.replace("-", ":").lower()
        return mac if re.fullmatch("[0-9a-f]{2}(:[0-9a-f]{2}){5}", mac) and mac != "00:00:00:00:00:00" else ""

    def privileged(self):
        return bool(ctypes.windll.shell32.IsUserAnAdmin())

    def rights(self):
        return "admin" if self.privileged() else "ask"

    def prepare(self, iface):
        name = self.quoted(iface)
        if self.ask("(Get-NetAdapterBinding -Name %s -ComponentID ms_tcpip6).Enabled" % name) == "False":
            if self.shell("Enable-NetAdapterBinding -Name %s -ComponentID ms_tcpip6" % name).returncode != 0:
                raise Failed("Could not turn on IPv6 for %s." % iface)
            self.enabled = True
            time.sleep(3)
        self.shell("Remove-NetFirewallRule -Name '%s'" % self.RULE)
        done = self.shell(
            "New-NetFirewallRule -Name '%s' -DisplayName 'PS5-Tools disc drive fix' -Direction Inbound -Protocol UDP -LocalPort 547"
            " -RemoteAddress fe80::/10 -Action Allow -Profile Any | Out-Null" % self.RULE
        )
        self.ruled = done.returncode == 0
        if not self.ruled:
            raise Failed("Could not let the PS5's requests through the Windows firewall.")

    def restore(self, iface):
        if self.ruled:
            self.shell("Remove-NetFirewallRule -Name '%s'" % self.RULE)
        if self.enabled:
            self.shell("Disable-NetAdapterBinding -Name %s -ComponentID ms_tcpip6" % self.quoted(iface))


def link_local(mac):
    raw = bytearray(int(part, 16) for part in re.split("[:-]", mac))
    raw[0] ^= 2
    return str(ipaddress.IPv6Address(b"\xfe\x80" + bytes(6) + bytes(raw[:3]) + b"\xff\xfe" + bytes(raw[3:])))


def ipv4(text):
    try:
        return str(ipaddress.IPv4Address(text))
    except ValueError:
        raise argparse.ArgumentTypeError("not an IPv4 address: %s" % text)


def mac_address(text):
    if not re.fullmatch(r"[0-9a-fA-F]{1,2}([:-][0-9a-fA-F]{1,2}){5}", text):
        raise argparse.ArgumentTypeError("not a MAC address: %s" % text)
    return text


def detect_firmware(ip):
    request = b"SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n"
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(1)
        for _ in range(2):
            try:
                s.sendto(request, (ip, DISCOVERY_PORT))
                found = re.search(rb"system-version:(\d{2})(\d{2})\d{4}", s.recv(2048))
            except OSError:
                continue
            return "%d.%s" % (int(found[1]), found[2].decode()) if found else ""
    return ""


def netinfo(net, iface, ps5_ip, mac):
    host_ip, prefix = net.address(iface) if iface else ("", None)
    mask = str(ipaddress.IPv4Network((0, prefix)).netmask) if prefix is not None else ""
    gateway = net.gateway(iface) if iface else ""
    return {
        "iface": iface,
        "host_ip": host_ip,
        "subnet_mask": mask,
        "gateway": gateway,
        "ps5_ip": ps5_ip,
        "ps5_mac": mac,
        "ps5_ll": link_local(mac) if mac else "",
        "firmware": detect_firmware(ps5_ip),
        "rights": net.rights(),
        "firmwares": FIRMWARES,
        "recommended": {"ip": ps5_ip, "subnet_mask": mask, "gateway": gateway, "dns": "keep your current values"},
    }


class Fix:
    def __init__(self, args, net):
        self.args = args
        self.net = net
        self.finished = threading.Event()
        self.cancelled = False
        self.exploit = None

    def progress(self, percent, key):
        if self.args.no_prompt:
            print("@@PROGRESS %d discfix.progress.%s" % (percent, key), flush=True)

    def wanted(self):
        return not self.args.while_exists or os.path.exists(self.args.while_exists)

    def check(self):
        if self.cancelled or not self.wanted():
            raise Cancelled()

    def watch(self):
        while not self.finished.wait(0.3):
            if not self.wanted():
                self.cancelled = True
                if self.exploit:
                    self.exploit.terminate()
                    return

    def jailbreak(self, iface, mac, ps5_ll):
        a = self.args
        command = [
            sys.executable, "-X", "utf8", "-B", "-u", EXPLOIT, "--iface", iface, "--target-ip", a.ps5_ip, "--firmware", a.firmware,
            "--payload", "relapse", "--s2-wait", str(a.s2_wait), "--skip-stage1-reply", "--fire-on-request",
            "--ra-dest", ps5_ll, "--ra-dest-mac", mac,
        ]
        env = dict(os.environ, BLUPOINT_S2LOG=os.devnull)
        self.check()
        self.exploit = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, encoding="utf-8", errors="replace")
        for line in self.exploit.stdout:
            print(line, end="", flush=True)
            for text, percent, key in STAGES:
                if text in line:
                    self.progress(percent, key)
                    break
        code = self.exploit.wait()
        self.check()
        if code != 0:
            raise Failed(
                "The exploit did not complete (exit %d). Nothing was changed on the console. Power it off and on and\n"
                "try again. Check that it uses a MANUAL IP and that the firmware matches." % code
            )

    def connect(self):
        for _ in range(20):
            self.check()
            try:
                return socket.create_connection((self.args.ps5_ip, LOADER_PORT), 1)
            except OSError:
                time.sleep(0.5)
        raise Failed("The ELF loader did not come up on port %d." % LOADER_PORT)

    def deliver(self):
        self.connect().close()
        with open(BYPASS, "rb") as f:
            payload = f.read()
        self.progress(95, "sending")
        print("Sending the disc-drive bypass payload...", flush=True)
        reply = b""
        try:
            with self.connect() as loader:
                loader.settimeout(8)
                loader.sendall(payload)
                try:
                    while chunk := loader.recv(4096):
                        reply += chunk
                except (socket.timeout, ConnectionResetError):
                    pass
        except OSError as error:
            raise Failed("Could not send the payload to port %d: %s" % (LOADER_PORT, error))
        print(reply.decode("utf-8", "replace"), flush=True)

    def run(self, iface, mac):
        ps5_ll = link_local(mac)
        print("Interface : %s\nPS5       : %s  (%s)\nPS5 IPv6  : %s\nFirmware  : %s\n" % (iface, self.args.ps5_ip, mac, ps5_ll, self.args.firmware), flush=True)
        threading.Thread(target=self.watch, daemon=True).start()
        try:
            self.net.prepare(iface)
            self.progress(5, "ready")
            if not self.args.no_prompt:
                print("Make sure the PS5 network is set to a MANUAL IP (see --help). This is required.\n")
                input("Power the PS5 OFF completely. When it is fully off, press Enter here. ")
                print("\n>>> POWER ON the PS5 now. <<<\n", flush=True)
            self.progress(10, "waiting_boot")
            self.jailbreak(iface, mac, ps5_ll)
            self.deliver()
        finally:
            self.finished.set()
            if self.exploit and self.exploit.poll() is None:
                self.exploit.kill()
                self.exploit.wait()
            self.net.restore(iface)
        self.progress(100, "done")
        print("Bypass sent. On the PS5, dismiss the disc message with the controller. The disc then mounts.")
        print("A full power-off clears the bypass; run this again when you need it.", flush=True)


def parser():
    p = argparse.ArgumentParser(
        prog="fix-disc-drive", description="Get a PS5 disc drive that lost its pairing working again, offline.", epilog=SETUP,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument("--ps5-ip", required=True, type=ipv4, help="the PS5's IPv4 address (the manual IP set below)")
    p.add_argument("--iface", default="", help="network interface on the PS5's network (default: the one with the default route)")
    p.add_argument("--mac", type=mac_address, help="the PS5's MAC address (default: detected while the PS5 is on)")
    p.add_argument("--firmware", default="13.20", help="PS5 firmware (default: 13.20). Supported: " + ", ".join(FIRMWARES))
    p.add_argument("--s2-wait", type=int, default=120, help="stage-2 listen window in seconds (default: 120)")
    p.add_argument("--netinfo", action="store_true", help="print the network values for the PS5 as JSON and exit")
    p.add_argument("--no-prompt", action="store_true", help="never ask, print progress lines for an app")
    p.add_argument("--log", default="", metavar="FILE", help="write the output to this file")
    p.add_argument("--while-exists", default="", metavar="FILE", help="stop when this file is removed")
    return p


def main():
    args = parser().parse_args()
    net = WindowsNetwork() if sys.platform == "win32" else LinuxNetwork()
    if args.log:
        sys.stdout = sys.stderr = open(args.log, "w", encoding="utf-8", buffering=1)
    iface = args.iface or net.default_iface()
    if args.netinfo:
        print(json.dumps(netinfo(net, iface, args.ps5_ip, args.mac or net.mac(args.ps5_ip)), separators=(",", ":")))
        return 0
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    fix = Fix(args, net)
    try:
        if args.firmware not in FIRMWARES:
            raise Failed("Firmware %s is not supported. Supported: %s" % (args.firmware, ", ".join(FIRMWARES)))
        if not net.privileged():
            raise Failed("Raw network access needs administrator rights. Run this as root or administrator.")
        if not iface:
            raise Failed("No network interface found; pass --iface.")
        mac = args.mac or net.mac(args.ps5_ip)
        if not mac:
            raise Failed("Could not detect the PS5's MAC address. Turn the PS5 on, or pass --mac.")
        fix.run(iface, mac)
    except Cancelled:
        print("Stopped.", flush=True)
        return 130
    except KeyboardInterrupt:
        return 130
    except Failed as error:
        fix.progress(0, "failed")
        print(error, file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
