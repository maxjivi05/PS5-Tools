#!/usr/bin/env python3
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

sys.dont_write_bytecode = True
import fake_console

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "disc-fix")
HOST = "192.0.2.5"
PS5 = "192.0.2.10"
HOST_LL = "fe80::1"
CONSOLE_LL = "fe80::10"
MAC = "02:00:00:00:00:10"
KNOBS = {"accept_ra": "1", "autoconf": "1", "dad_transmits": "1", "accept_dad": "1", "disable_ipv6": "0"}
STUB = """
import json, os, subprocess, sys, time
here = os.path.dirname(os.path.abspath(__file__))
state = {k: open("/proc/sys/net/ipv6/conf/lan0/" + k).read().strip() for k in %r}
state["address"] = "fe80::1/64" in subprocess.run(["ip", "-6", "addr", "show", "dev", "lan0"], capture_output=True, text=True).stdout
json.dump({"args": sys.argv[1:], "state": state}, open(os.path.join(here, "seen.json"), "w"))
print("[1] ASLR bypass \\u2014 attempt 1/15")
print("Solicit from fe80::1")
mode = open(os.path.join(here, "mode")).read()
if mode == "hang":
    time.sleep(60)
if mode == "fail":
    sys.exit(1)
print("GOT-leak REQUEST")
print("RELAPSE: DONE")
""" % (list(KNOBS),)


def check(cond, msg):
    if not cond:
        raise AssertionError(msg)
    print("ok " + msg)


def isolate():
    if not os.environ.get("PS5T_ISOLATED"):
        command = ["unshare", "--net"]
        if os.geteuid() != 0:
            user = subprocess.run(command + ["--map-root-user", "true"], stderr=subprocess.DEVNULL).returncode == 0
            command = command + ["--map-root-user"] if user else ["sudo", "-n"] + command
        os.execvp(command[0], command + ["env", "PS5T_ISOLATED=1", sys.executable] + sys.argv)


def ip(*args):
    subprocess.run(["ip", *args], check=True)


def knobs():
    return {k: open("/proc/sys/net/ipv6/conf/lan0/" + k).read().strip() for k in KNOBS}


def has_address():
    return "fe80::1/64" in subprocess.run(["ip", "-6", "addr", "show", "dev", "lan0"], capture_output=True, text=True).stdout


def main():
    isolate()
    ip("link", "set", "lo", "up")
    ip("link", "add", "lan0", "type", "dummy")
    ip("addr", "add", HOST + "/24", "dev", "lan0")
    ip("addr", "add", PS5 + "/32", "dev", "lo")
    ip("link", "set", "lan0", "up")
    ip("route", "add", "default", "via", "192.0.2.1", "dev", "lan0")
    for name, value in KNOBS.items():
        with open("/proc/sys/net/ipv6/conf/lan0/" + name, "w") as f:
            f.write(value)
    work = tempfile.mkdtemp(prefix="ps5t-disc-")
    tool = os.path.join(work, "disc-fix")
    shutil.copytree(TOOL, tool, ignore=shutil.ignore_patterns("__pycache__"))
    exploit = os.path.join(tool, "blu-point", "exploit.py")
    with open(exploit, "w") as f:
        f.write(STUB)
    script = os.path.join(tool, "fix-disc-drive.sh")
    got = []

    def loader():
        server = socket.create_server((PS5, 9021))
        while True:
            conn = server.accept()[0]
            data = b""
            conn.settimeout(1)
            try:
                while chunk := conn.recv(65536):
                    data += chunk
            except socket.timeout:
                pass
            if data:
                got.append(data)
                conn.sendall(b"DDD bypass active\n")
            conn.close()

    threading.Thread(target=loader, daemon=True).start()
    voice = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def discovery():
        voice.bind((PS5, 9302))
        while True:
            _, target = voice.recvfrom(2048)
            voice.sendto(b"HTTP/1.1 200 Ok\nhost-type:PS5\nsystem-version:09600004\n", target)

    def mode(name):
        with open(os.path.join(tool, "blu-point", "mode"), "w") as f:
            f.write(name)

    def run(*args):
        return subprocess.run([script, "--ps5-ip", PS5, *args], capture_output=True, text=True, timeout=60)

    try:
        info = json.loads(run("--netinfo", "--mac", MAC).stdout)
        check((info["iface"], info["host_ip"]) == ("lan0", HOST), "the network with the default route is used")
        check(info["recommended"] == {"ip": PS5, "subnet_mask": "255.255.255.0", "gateway": "192.0.2.1", "dns": "keep your current values"}, "recommended values")
        check(info["rights"] == "admin", "administrator rights are seen")
        check(info["ps5_ll"] == "fe80::ff:fe00:10", "link-local address from the MAC")
        info = json.loads(run("--netinfo").stdout)
        check((info["ps5_mac"], info["firmware"]) == ("", ""), "an unknown MAC and firmware are empty")
        threading.Thread(target=discovery, daemon=True).start()
        info = json.loads(run("--netinfo", "--mac", MAC).stdout)
        check(info["firmware"] == "9.60" and info["firmware"] in info["firmwares"], "the firmware is detected")

        mode("ok")
        done = run("--mac", MAC, "--no-prompt", "--firmware", "9.00")
        steps = [line.split()[1:] for line in done.stdout.splitlines() if line.startswith("@@PROGRESS")]
        check(done.returncode == 0, "the fix completes")
        check([s[0] for s in steps] == ["5", "10", "25", "45", "90", "95", "100"], "progress in order")
        check(got == [open(os.path.join(tool, "ps5-ddd-bypass", "ps5-ddd-bypass.elf"), "rb").read()], "the payload arrives once and whole")
        check("DDD bypass active" in done.stdout, "the loader's answer is shown")
        seen = json.load(open(os.path.join(tool, "blu-point", "seen.json")))
        check(seen["state"] == dict.fromkeys(KNOBS, "0") | {"address": True}, "IPv6 is ready while the exploit runs")
        pairs = dict(zip(seen["args"], seen["args"][1:]))
        check((pairs["--firmware"], pairs["--target-ip"], pairs["--ra-dest"], pairs["--ra-dest-mac"]) == ("9.00", PS5, info["ps5_ll"], MAC), "the exploit gets this console")
        check({"--skip-stage1-reply", "--fire-on-request"} <= set(seen["args"]), "the exploit runs in disc message mode")
        check(knobs() == KNOBS and not has_address(), "IPv6 settings are back after success")

        mode("fail")
        done = run("--mac", MAC, "--no-prompt")
        check(done.returncode == 1 and "discfix.progress.failed" in done.stdout and len(got) == 1, "a failed exploit sends nothing")
        check(knobs() == KNOBS and not has_address(), "IPv6 settings are back after a failure")

        mode("hang")
        alive = os.path.join(work, "alive")
        open(alive, "w").close()
        running = subprocess.Popen([script, "--ps5-ip", PS5, "--mac", MAC, "--no-prompt", "--while-exists", alive], stdout=subprocess.PIPE, text=True)
        while "stage1" not in running.stdout.readline():
            assert running.poll() is None, "the fix stopped early"
        os.unlink(alive)
        started = time.time()
        running.stdout.read()
        check(running.wait(10) == 130 and time.time() - started < 5, "removing the file stops the fix")
        check(knobs() == KNOBS and not has_address(), "IPv6 settings are back after stopping")

        for windows in ("True", "False"):
            code = "import sys, time; sys.path.insert(0, sys.argv[1]); import poc, socket; poc.IS_WINDOWS = %s; poc.send_ra = lambda: time.sleep(0.4); " % windows
            code += "s = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM); s.bind(('::1', 0)); print(poc.wait_msg(s, [1], timeout=1.2, ra_interval=0.9))"
            done = subprocess.run([sys.executable, "-B", "-c", code, os.path.join(TOOL, "blu-point")], capture_output=True, text=True, timeout=20)
            check(done.stdout.strip().endswith("(None, None, None, None)"), "a slow router advert ends in a timeout, not a crash (Windows %s) %s" % (windows, done.stderr[-200:]))

        ip("-6", "addr", "add", HOST_LL + "/64", "dev", "lan0", "scope", "link", "nodad")
        ip("-6", "addr", "add", CONSOLE_LL + "/64", "dev", "lan0", "scope", "link", "nodad")
        for firmware in ("11.60", "13.20"):
            passed, text = fake_console.rehearse(TOOL, sys.executable, firmware, "lan0", CONSOLE_LL, socket.if_nametoindex("lan0"))
            check(passed, "the repair runs up to the kernel stage on %s%s" % (firmware, "" if passed else ":\n" + text[-3000:]))

        check(run("--mac", MAC, "--firmware", "14.00").returncode == 1, "an unsupported firmware is refused")
        check(run("--mac", "x").returncode == 2 and run("--ps5-ip", "1.2.3").returncode == 2, "bad addresses are refused")
        check(not [d for d, _, _ in os.walk(tool) if d.endswith("__pycache__")], "no cache folders are left")
    finally:
        shutil.rmtree(work)
    print("e2e_discfix: passed")


if __name__ == "__main__":
    main()
