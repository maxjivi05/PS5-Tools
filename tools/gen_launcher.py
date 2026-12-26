#!/usr/bin/env python3
import glob
import hashlib
import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOADER = os.path.join(ROOT, "third_party", "ps5-webkit-remote-loader")
GALBERIK = os.path.join(ROOT, "third_party", "ps5-galberik", "document", "en", "ps5")
TLG = os.path.join(ROOT, "third_party", "tlg-jailbreak", "work", "TLG-Tile", "page", "app", "1.1.0", "m14")
ELNINO = os.path.join(ROOT, "third_party", "elnino")
CHAIN_LOADER = re.compile(
    r"\(function \(\) \{(\s*const script = document\.createElement\('script'\);\s*script\.src = 'src/main\.js)(?:\?v=' \+ Date\.now\(\))?'?;"
    r"(\s*script\.async = false;\s*document\.body\.appendChild\(script\);\s*)\}\)\(\);")
KRAKEN_PAGE = [
    (r"window\.AUTO_JAILBREAK = q\.get\('auto'\) === '1';", "window.AUTO_JAILBREAK = true;", 1),
    (r"window\.HEN_AUTO_LOAD = q\.get\('auto_hen'\) === '1' \|\| q\.get\('auto'\) === '1';", "window.HEN_AUTO_LOAD = false;", 1),
]
TLG_HEN = re.compile(r"(async function launchHen\(\) \{\n.*?TCP 9021 listener did not come up'\);\n).*?\n\}\n", re.S)
GALBERIK_FILES = (
    "src/main.js", "src/core.js", "src/userland.js", "src/firmware/impl.js",
    "src/firmware/offsets/14.00.js", "src/firmware/offsets/14.10.js",
    "src/firmware/calibration/14.00.js", "src/firmware/calibration/14.10.js",
    "src/webkit/arw.js", "src/native/arena.js", "src/native/boot.js", "src/native/call.js", "src/native/rop.js",
    "src/poc/payload.probe757.js", "src/poc/payload.probe1410.js", "src/poc/probe757_payload.elf",
)
GALBERIK_REWRITES = {
    "src/main.js": [
        (r"src\.includes\('\?'\) \? src : `\$\{src\}\?v=\$\{CACHE_TAG\}`", "src", 1),
        (r"\?v=\$\{CACHE_TAG\}`", "`", 1),
        (r"\?v=' \+ Date\.now\(\)\)", "')", 8),
        (r"\?v=\$\{Date\.now\(\)\}`\)", "`)", 2),
        (r"/hen/status\?t=' \+ Date\.now\(\)", "/hen/status'", 1),
        (r"/inkjet/status\?t=' \+ Date\.now\(\)", "/inkjet/status'", 2),
        (r"if \(inkjet\.running\) \{ resolve\(\); return; \}", "resolve(); return;", 1),
        (r"\n  inkjet\.stateTimer = setInterval\(inkjetRefreshState, 4000\);", "", 1),
    ],
    "src/native/boot.js": [(r"\?v=\$\{Date\.now\(\)\}_\$\{attempt\}`", "`", 1)],
    "src/webkit/arw.js": [
        (r"x < 0x1003000000\b", "x < 0x1008000000", 1),
        (r"> 0x1002000000\b", "> 0x1008000000", 7),
    ],
    "src/poc/payload.probe757.js": [(r"probe757_payload\.elf\?t=' \+ Date\.now\(\)", "probe757_payload.elf'", 1)],
    "src/poc/payload.probe1410.js": [(r"probe757_payload\.elf\?t=' \+ Date\.now\(\)", "probe757_payload.elf'", 1)],
}
ELNINO_FIRMWARES = ("14.20", "14.22", "14.23", "14.40", "14.42")
ELNINO_FILES = (
    "LICENSE", "styles.css", "elfldr.elf",
    "src/main.js", "src/core.js", "src/userland.js", "src/firmware/supported.js", "src/firmware/impl.js",
    "src/webkit/arw.js", "src/webkit/fontranges-entry.js",
    "src/native/arena.js", "src/native/boot.fast.js", "src/native/call.js", "src/native/rop.js",
) + tuple("src/firmware/%s/%s.js" % (kind, fw) for kind in ("offsets", "calibration") for fw in ELNINO_FIRMWARES)
ELNINO_MAIN = [
    (r"src\.includes\('\?'\) \? src : `\$\{src\}\?v=\$\{CACHE_TAG\}`", "src", 1),
    (r"const bootScript = /[^\n]*\n \? 'src/native/boot\.original\.js'\n : 'src/native/boot\.fast\.js';", "const bootScript = 'src/native/boot.fast.js';", 1),
    (r"(?s)\n  // Chain is done and elfldr is up on 127\.0\.0\.1:9021\..*?\n  \} catch \(e\) \{\n    logger\.error\(`pldmgr autoload: [^\n]*\n  \}\n", "\n", 1),
]
ELNINO_PAGE = [
    (r'\n *<meta http-equiv="Cache-Control"[^>]*>', "", 1),
    (r'\n *<img class="project-logo"[^>]*>', "", 1),
    (r'<main class="page">', '<main class="page" id="elnino">', 1),
    (r"(?s)\(function \(\) \{(?:(?!</script>).)*?const FALLBACK = (?:(?!</script>).)*?load\('src/main\.js', function \(\) \{\s*load\(FALLBACK\);\s*\}\);\s*\}\)\(\);",
     "(function () { const script = document.createElement('script'); script.src = 'src/main.js'; script.async = false; document.body.appendChild(script); })();", 1),
]
ELNINO_ELFLDR_SHA256 = "64f883bd4270f5d265df0761913db550dbe9e8910169e2e637033ed954bebea5"
ELFLDR_SHA256 = "66968bae6159d8fb06125fcd43fb99cf64d6bfdf730c70f37a6f5d056ff63458"
WOBKOT_FILES = ("LICENSE.txt", "src/misc.js", "src/userland.js", "src/kernel.js", "src/ps5/impl.js", "src/ps5/relapse.js")
RETIRED = ("firmware.js", "rop.js", "webkit.js", "socket_test.js", "lua-vm.js", "utils/mem.js", "utils/syscalls.js")
METHODS = [
    {"id": "relapse", "name": "Relapse", "min": 3.00, "max": 13.60, "payload": "payloads/relapse.js"},
    {"id": "galberik", "name": "Galberik", "min": 14.00, "max": 14.10, "experimental": True, "page": "m14/index.html"},
    {"id": "tlg", "name": "TLG", "min": 14.10, "max": 14.10, "experimental": True, "page": "tlg/index.html"},
    {"id": "elnino", "name": "ElNino", "min": 14.20, "max": 14.42, "experimental": True, "page": "elnino/index.html"},
]


def copy_galberik(dst):
    if not os.path.isfile(os.path.join(GALBERIK, "src", "main.js")):
        raise SystemExit("gen_launcher: run git submodule update --init third_party/ps5-galberik")
    for rel in GALBERIK_FILES:
        out = os.path.join(dst, rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        rules = GALBERIK_REWRITES.get(rel)
        if not rules:
            shutil.copyfile(os.path.join(GALBERIK, rel), out)
            continue
        text = rewrite(read(os.path.join(GALBERIK, rel)), rules, rel)
        if re.search(r"\?[vt]=['$`]", text) or "CACHE_TAG}" in text:
            raise SystemExit("gen_launcher: %s still has a cache-busting query" % rel)
        with open(out, "w", encoding="utf-8") as fh:
            fh.write(text)
    copy(os.path.join(ROOT, "third_party", "ps5-galberik", "LICENSE"), os.path.join(dst, "LICENSE"))
    copy(os.path.join(GALBERIK, "assets", "kraken-banner.jpg"), os.path.join(dst, "assets", "kraken-banner.jpg"))
    page = rewrite(read(os.path.join(GALBERIK, "index.html")), KRAKEN_PAGE, "Kraken index.html")
    write(os.path.join(dst, "index.html"), chain_page(page, "Kraken index.html"))


def chain_page(page, what):
    page, n = CHAIN_LOADER.subn(lambda m: "window.PS5T_CHAIN = function () {" + m.group(1) + "';" + m.group(2) + "};", page)
    if n != 1:
        raise SystemExit("gen_launcher: %s: main.js loader not found" % what)
    hand_off = '<script src="/app/i18n.js"></script><script src="/app/net.js"></script><script src="./chain.js"></script>\n'
    if page.count("</body>") != 1:
        raise SystemExit("gen_launcher: %s: no single </body>" % what)
    return page.replace("</body>", hand_off + "</body>")


def copy_tlg(dst):
    if not os.path.isfile(os.path.join(TLG, "src", "poc", "offline.js")):
        raise SystemExit("gen_launcher: run git submodule update --init third_party/tlg-jailbreak")
    copy_tree(TLG, dst)
    offline = os.path.join(dst, "src", "poc", "offline.js")
    text, n = TLG_HEN.subn(lambda m: m.group(1) + "  tlgLog('[OK] ELF loader is up');\n}\n", read(offline))
    if n != 1:
        raise SystemExit("gen_launcher: offline.js: launchHen not found")
    write(offline, text)
    write(os.path.join(dst, "index.html"), chain_page(read(os.path.join(TLG, "index.html")), "TLG index.html"))


def rewrite(text, rules, what):
    for pattern, repl, want in rules:
        text, n = re.subn(pattern, lambda m: repl, text)
        if n != want:
            raise SystemExit("gen_launcher: %s: expected %d of %s, found %d" % (what, want, pattern, n))
    return text


def copy_elnino(dst):
    if not os.path.isfile(os.path.join(ELNINO, "src", "main.js")):
        raise SystemExit("gen_launcher: run git submodule update --init third_party/elnino")
    for rel in ELNINO_FILES:
        copy(os.path.join(ELNINO, rel), os.path.join(dst, rel))
    with open(os.path.join(dst, "elfldr.elf"), "rb") as fh:
        if hashlib.sha256(fh.read()).hexdigest() != ELNINO_ELFLDR_SHA256:
            raise SystemExit("gen_launcher: ElNino ships a different elfldr.elf now")
    script = rewrite(read(os.path.join(ELNINO, "src", "main.js")), ELNINO_MAIN, "ElNino main.js")
    page = chain_page(rewrite(read(os.path.join(ELNINO, "index.html")), ELNINO_PAGE, "ElNino index.html"), "ElNino index.html")
    for name, text in (("main.js", script), ("index.html", page)):
        if "://" in text.replace("indexOf('://')", "") or "?v=" in text:
            raise SystemExit("gen_launcher: ElNino %s still loads something from outside" % name)
    write(os.path.join(dst, "src", "main.js"), script)
    write(os.path.join(dst, "index.html"), page)


def read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text)


def copy_tree(src, dst):
    for base, dirs, names in os.walk(src):
        dirs.sort()
        for name in sorted(names):
            if name.startswith("."):
                continue
            full = os.path.join(base, name)
            out = os.path.join(dst, os.path.relpath(full, src))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.copyfile(full, out)


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def self_path():
    with open(os.path.join(ROOT, "src", "platform", "platform_ps5.c"), encoding="utf-8") as fh:
        m = re.search(r'plat_self_elf\(void\)\s*\{\s*return\s*"([^"]+)"', fh.read())
    if not m:
        raise SystemExit("gen_launcher: plat_self_elf path not found")
    return m.group(1)


def strings():
    out = {}
    for path in sorted(glob.glob(os.path.join(ROOT, "web", "i18n", "*.json"))):
        lang = os.path.splitext(os.path.basename(path))[0]
        with open(path, encoding="utf-8") as fh:
            data = json.load(fh)
        out[lang] = {k: v for k, v in data.items() if k.startswith("launcher.")}
    return out


def i18n_js(version, base, elfldr):
    conf = {"version": version, "base": base, "self": self_path(), "elfldr": elfldr, "methods": METHODS}
    return (
        '"use strict";\n'
        "window.L = (function () {\n"
        "  var S = " + json.dumps(strings(), ensure_ascii=False, sort_keys=True) + ";\n"
        "  var C = " + json.dumps(conf, sort_keys=True) + ";\n"
        "  var lang = (navigator.language || \"en\").slice(0, 2).toLowerCase();\n"
        "  var d = S[lang] || S.en;\n"
        "  C.t = function (key, vars) {\n"
        "    var s = d[key] || S.en[key] || key;\n"
        "    return s.replace(/\\{(\\w+)\\}/g, function (m, n) { return vars && vars[n] != null ? String(vars[n]) : m; });\n"
        "  };\n"
        "  return C;\n"
        "})();\n"
    )


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: gen_launcher.py <out-dir>\n")
        return 2
    out = os.path.abspath(sys.argv[1])
    if not os.path.isfile(os.path.join(LOADER, "vendor", "wobkot", "src", "userland.js")):
        raise SystemExit("gen_launcher: run git submodule update --init --recursive third_party/ps5-webkit-remote-loader")
    with open(os.path.join(ROOT, "VERSION"), encoding="utf-8") as fh:
        version = fh.read().strip()
    base = "/app/%s/" % version
    ver_dir = os.path.join(out, "app", version)
    if os.path.isdir(out):
        shutil.rmtree(out)
    src = os.path.join(ROOT, "launcher")
    copy(os.path.join(src, "index.html"), os.path.join(out, "index.html"))
    copy_tree(os.path.join(src, "app"), os.path.join(out, "app"))
    copy(os.path.join(ROOT, "web", "img", "icon.svg"), os.path.join(out, "app", "icon.svg"))
    copy_tree(os.path.join(LOADER, "src"), os.path.join(ver_dir, "src"))
    for rel in RETIRED:
        p = os.path.join(ver_dir, "src", rel)
        if os.path.isfile(p):
            os.unlink(p)
    copy_tree(os.path.join(LOADER, "offsets"), os.path.join(ver_dir, "offsets"))
    shared = os.path.join(ver_dir, "shared")
    for name in sorted(os.listdir(os.path.join(LOADER, "shared"))):
        if name.endswith((".elf", ".bin")) and not name.startswith("elfldr"):
            copy(os.path.join(LOADER, "shared", name), os.path.join(shared, name))
    elfldr = "elfldr-ps5-v0.28.elf"
    source = os.path.join(GALBERIK, "src", "poc", "probe757_payload.elf")
    if not os.path.isfile(source):
        raise SystemExit("gen_launcher: run git submodule update --init third_party/ps5-galberik")
    with open(source, "rb") as fh:
        if hashlib.sha256(fh.read()).hexdigest() != ELFLDR_SHA256:
            raise SystemExit("gen_launcher: probe757_payload.elf is not elfldr v0.28 any more")
    copy(source, os.path.join(shared, elfldr))
    for rel in WOBKOT_FILES:
        copy(os.path.join(LOADER, "vendor", "wobkot", rel), os.path.join(ver_dir, "vendor", "wobkot", rel))
    for m in METHODS:
        if "payload" in m:
            copy(os.path.join(LOADER, m["payload"]), os.path.join(ver_dir, m["payload"]))
    copy_galberik(os.path.join(ver_dir, "m14"))
    copy(os.path.join(src, "chain.js"), os.path.join(ver_dir, "m14", "chain.js"))
    copy_tlg(os.path.join(ver_dir, "tlg"))
    copy(os.path.join(src, "chain.js"), os.path.join(ver_dir, "tlg", "chain.js"))
    copy_elnino(os.path.join(ver_dir, "elnino"))
    copy(os.path.join(src, "chain.js"), os.path.join(ver_dir, "elnino", "chain.js"))
    copy(os.path.join(src, "launch.js"), os.path.join(ver_dir, "payloads", "launch.js"))
    copy(os.path.join(src, "jailbreak.html"), os.path.join(ver_dir, "jailbreak.html"))
    copy(os.path.join(src, "jailbreak.js"), os.path.join(ver_dir, "jailbreak.js"))
    with open(os.path.join(out, "app", "i18n.js"), "w", encoding="utf-8") as fh:
        fh.write(i18n_js(version, base, elfldr))
    files = []
    digest = hashlib.sha256()
    for b, dirs, names in os.walk(out):
        dirs.sort()
        for name in sorted(names):
            full = os.path.join(b, name)
            rel = "/" + os.path.relpath(full, out).replace(os.sep, "/")
            if rel in ("/index.html", "/cache.appcache"):
                continue
            files.append(rel)
            with open(full, "rb") as fh:
                digest.update(rel.encode() + b"\0" + fh.read())
    with open(os.path.join(ver_dir, "__complete__"), "w", encoding="utf-8") as fh:
        fh.write(version)
    lines = ["CACHE MANIFEST", "# " + version + " " + digest.hexdigest()[:16], "CACHE:"]
    lines += sorted(files)
    lines += [base + "__complete__", "NETWORK:", "*", ""]
    with open(os.path.join(out, "cache.appcache"), "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
