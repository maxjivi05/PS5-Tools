#!/usr/bin/env python3
import io
import os
import sys
import tokenize

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP_DIRS = {".git", "build", "dist", "node_modules", "third_party", "upstream", ".cxx", ".gradle", ".kotlin"}
VENDOR = {os.path.join("tools", "disc-fix", "blu-point"), os.path.join("tools", "disc-fix", "ps5-ddd-bypass")}
C_LIKE = (".c", ".h", ".js", ".css")
HASH_LIKE = (".yml", ".yaml", ".sh", ".mk")
HASH_NAMES = ("Makefile",)


def scan_c_like(text, css):
    i, n, line = 0, len(text), 1
    quote = None
    while i < n:
        ch = text[i]
        if ch == "\n":
            line += 1
        if quote:
            if ch == "\\":
                if i + 1 < n and text[i + 1] == "\n":
                    line += 1
                i += 2
                continue
            if ch == quote:
                quote = None
            i += 1
            continue
        if ch in ("'", '"', "`"):
            quote = ch
        elif ch == "/" and i + 1 < n and text[i + 1] == "*":
            return line
        elif not css and ch == "/" and i + 1 < n and text[i + 1] == "/":
            return line
        i += 1
    return 0


def scan_python(text):
    try:
        for tok in tokenize.generate_tokens(io.StringIO(text).readline):
            if tok.type == tokenize.COMMENT and not (tok.start[0] == 1 and tok.string.startswith("#!")):
                return tok.start[0]
    except tokenize.TokenError:
        return 0
    return 0


def scan_hash(text):
    for no, raw in enumerate(text.splitlines(), 1):
        s = raw.strip()
        if s.startswith("#") and not (no == 1 and s.startswith("#!")):
            return no
        if " #" in raw and not any(q in raw for q in ("'", '"', "${{")):
            return no
    return 0


def scan_html(text):
    idx = text.find("<!--")
    return text.count("\n", 0, idx) + 1 if idx >= 0 else 0


def main():
    problems = []
    for base, dirs, names in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS and os.path.relpath(os.path.join(base, d), ROOT) not in VENDOR]
        for name in names:
            path = os.path.join(base, name)
            rel = os.path.relpath(path, ROOT)
            if rel == "LICENSE":
                continue
            try:
                with open(path, encoding="utf-8") as fh:
                    text = fh.read()
            except (UnicodeDecodeError, OSError):
                continue
            line = 0
            if name.endswith(C_LIKE):
                line = scan_c_like(text, name.endswith(".css"))
            elif name.endswith(".py"):
                line = scan_python(text)
            elif name.endswith(HASH_LIKE) or name in HASH_NAMES:
                line = scan_hash(text)
            elif name.endswith((".html", ".svg", ".md", ".xml")):
                line = scan_html(text)
            if line:
                problems.append("%s:%d" % (rel, line))
    for p in problems:
        print("comment found: " + p)
    print("no-comments: %d problems" % len(problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
