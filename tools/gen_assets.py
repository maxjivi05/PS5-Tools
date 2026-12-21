#!/usr/bin/env python3
import os
import sys

MIME = {
    ".html": "text/html; charset=utf-8",
    ".css": "text/css; charset=utf-8",
    ".js": "application/javascript; charset=utf-8",
    ".json": "application/json; charset=utf-8",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".jpg": "image/jpeg",
    ".ico": "image/x-icon",
    ".txt": "text/plain; charset=utf-8",
    ".license": "text/plain; charset=utf-8",
    ".appcache": "text/cache-manifest",
    ".webmanifest": "application/manifest+json",
    ".bin": "application/octet-stream",
    ".elf": "application/octet-stream",
}


def main():
    if len(sys.argv) not in (3, 4):
        sys.stderr.write("usage: gen_assets.py <web-dir> <out.c> [symbol]\n")
        return 2
    root, out = sys.argv[1], sys.argv[2]
    sym = sys.argv[3] if len(sys.argv) == 4 else "g_assets"
    files = []
    for base, dirs, names in os.walk(root):
        dirs.sort()
        for name in sorted(names):
            full = os.path.join(base, name)
            rel = "/" + os.path.relpath(full, root).replace(os.sep, "/")
            ext = os.path.splitext(name)[1].lower()
            mime = MIME.get(ext, MIME[".txt"] if not ext else None)
            if not mime:
                continue
            with open(full, "rb") as fh:
                files.append((rel, mime, fh.read()))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    lines = ['#include "../../../src/net/httpd.h"', ""]
    for i, (_, _, data) in enumerate(files):
        lines.append("static const unsigned char a%d[] = {" % i)
        for off in range(0, len(data), 24):
            lines.append("    " + ",".join(str(b) for b in data[off:off + 24]) + ",")
        lines.append("    0};")
    lines.append("const http_asset %s[] = {" % sym)
    for i, (rel, mime, data) in enumerate(files):
        lines.append('    {"%s", "%s", a%d, %du},' % (rel, mime, i, len(data)))
    lines.append("};")
    lines.append("const int %s_count = %d;" % (sym, len(files)))
    tmp = out + ".tmp"
    with open(tmp, "w") as fh:
        fh.write("\n".join(lines) + "\n")
    os.replace(tmp, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
