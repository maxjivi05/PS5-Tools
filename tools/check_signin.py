#!/usr/bin/env python3
import re
import sys
import zipfile

ID = re.compile(rb"[0-9]{6,}-[0-9a-z]{20,}\.apps\.googleusercontent\.com")
WANT = 2


def elves(path):
    if not zipfile.is_zipfile(path):
        with open(path, "rb") as fh:
            yield path, fh.read()
        return
    with zipfile.ZipFile(path) as z:
        for name in z.namelist():
            if name.endswith(".elf"):
                data = z.read(name)
                if b"error.google_id_missing" in data:
                    yield "%s: %s" % (path, name), data


def problems(paths):
    out = []
    for path in paths:
        found = list(elves(path))
        if not found:
            out.append("%s: no PS5-Tools inside" % path)
        for name, data in found:
            n = len(set(ID.findall(data)))
            if n < WANT:
                out.append("%s: has %d of %d Google sign-in IDs, Drive backups would fail" % (name, n, WANT))
    return out


def main():
    args = sys.argv[1:]
    warn = "--warn" in args
    paths = [a for a in args if a != "--warn"]
    if not paths:
        sys.stderr.write("usage: check_signin.py [--warn] <elf, zip or apk>...\n")
        return 2
    bad = problems(paths)
    for line in bad:
        print(("warning: " if warn else "error: ") + line)
    if not bad:
        print("sign-in: built in, %d files checked" % len(paths))
    return 0 if warn or not bad else 1


if __name__ == "__main__":
    sys.exit(main())
