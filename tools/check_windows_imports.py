#!/usr/bin/env python3
import os
import re
import subprocess
import sys

SYSTEM = {
    "advapi32.dll", "bcrypt.dll", "crypt32.dll", "gdi32.dll", "iphlpapi.dll", "kernel32.dll", "msvcrt.dll",
    "ole32.dll", "oleaut32.dll", "psapi.dll", "rpcrt4.dll", "secur32.dll", "shell32.dll", "shlwapi.dll",
    "ucrtbase.dll", "user32.dll", "version.dll", "winmm.dll", "ws2_32.dll",
}


def main():
    objdump, folder = sys.argv[1:3]
    names = sorted(n for n in os.listdir(folder) if n.lower().endswith(".dll"))
    shipped = {n.lower() for n in names}
    problems = [] if names else ["no libraries in " + folder]
    for name in names:
        text = subprocess.run([objdump, "-p", os.path.join(folder, name)], check=True, capture_output=True, text=True).stdout
        needed = [n.lower() for n in re.findall(r"DLL Name: (\S+)", text)]
        if not needed:
            problems.append(name + ": no imports found")
        problems += ["%s needs %s" % (name, n) for n in needed if n not in SYSTEM | shipped and not n.startswith("api-ms-win-")]
    for line in problems:
        print(line)
    print("windows imports: %d libraries, %d problems" % (len(names), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
