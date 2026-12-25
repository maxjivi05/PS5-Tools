#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "check_signin.py")
MARK = b"\x7fELF error.google_id_missing "
A = b"123456789012-abcdefghijklmnopqrstuvwxyz012345.apps.googleusercontent.com"
B = b"210987654321-zyxwvutsrqponmlkjihgfedcba543210.apps.googleusercontent.com"


def run(*args):
    return subprocess.run([sys.executable, TOOL, *args], capture_output=True, text=True).returncode


def main():
    cases = [("both", MARK + A + b"\0" + B, 0), ("one", MARK + A + b"\0" + A, 1), ("none", MARK, 1)]
    with tempfile.TemporaryDirectory() as d:
        for name, data, want in cases:
            elf, pack = os.path.join(d, name + ".elf"), os.path.join(d, name + ".zip")
            with open(elf, "wb") as fh:
                fh.write(data)
            with zipfile.ZipFile(pack, "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr("assets/ps5-tools.elf", data)
                z.writestr("assets/other.elf", b"\x7fELF")
            assert run(elf) == want, name
            assert run(pack) == want, name + " in a zip"
            assert run("--warn", elf) == 0, name + " as a warning"
        empty = os.path.join(d, "empty.zip")
        with zipfile.ZipFile(empty, "w") as z:
            z.writestr("readme.txt", "x")
        assert run(empty) == 1, "a package without PS5-Tools"
    print("signin_check_test: passed")


if __name__ == "__main__":
    main()
