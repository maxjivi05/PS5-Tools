#!/usr/bin/env python3
import json
import os
import re
import sys

import gen_ingame_text

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREFIXES = ("hint", "guard", "setup", "games", "framegen", "remote", "restart", "accounts", "recent", "time", "files", "servers", "account", "github", "login", "places", "app", "nav", "home", "saves", "payloads", "autoload", "settings", "about", "common", "error",
            "job", "jobs", "jobtype", "notify", "provider", "status", "signin", "signout", "backup", "restore", "dests", "stage",
            "credit", "launcher", "lossless", "ingame", "discfix", "transfer", "moves", "debug")
KEY_RE = re.compile(r'"((?:%s)\.[a-z0-9_]+(?:\.[a-z0-9_]+)*)"' % "|".join(PREFIXES))
PLACEHOLDER_RE = re.compile(r"\{(\w+)\}")
NOT_KEYS = {"saves.scan", "games.scan", "games.install", "games.store", "games.fetch", "framegen.start", "payloads.auto", "payloads.boot_autoload", "payloads.guard", "payloads.refresh", "payloads.setup", "payloads.send", "github.link", "github.token", "discfix.run"}
FILE_SUFFIXES = (".h", ".c", ".js", ".json", ".html")


def used_keys():
    keys = {}
    for sub, exts in (("web", (".js", ".json", ".html")), ("src", (".c", ".h")), ("launcher", (".js", ".html"))):
        for base, _, names in os.walk(os.path.join(ROOT, sub)):
            if os.path.join("web", "i18n") in base:
                continue
            for name in names:
                if not name.endswith(exts):
                    continue
                path = os.path.join(base, name)
                with open(path, encoding="utf-8") as fh:
                    for m in KEY_RE.finditer(fh.read()):
                        key = m.group(1)
                        if key in NOT_KEYS or key.endswith(FILE_SUFFIXES):
                            continue
                        keys.setdefault(key, os.path.relpath(path, ROOT))
    for key in gen_ingame_text.KEYS:
        keys.setdefault(key, "tools/gen_ingame_text.py")
    return keys


def main():
    i18n_dir = os.path.join(ROOT, "web", "i18n")
    locales = {}
    for name in sorted(os.listdir(i18n_dir)):
        if name.endswith(".json"):
            with open(os.path.join(i18n_dir, name), encoding="utf-8") as fh:
                locales[name[:-5]] = json.load(fh)
    if "en" not in locales:
        print("missing en.json")
        return 1
    en = locales["en"]
    errors = []
    used = used_keys()
    if "--list" in sys.argv:
        for k in sorted(used):
            print(k)
        return 0
    for key, where in sorted(used.items()):
        if key not in en:
            errors.append("en: missing %s (used in %s)" % (key, where))
    for key in sorted(en):
        if key not in used:
            errors.append("en: unused %s" % key)
    for lang, table in locales.items():
        if lang == "en":
            continue
        for key in sorted(en):
            if key not in table:
                errors.append("%s: missing %s" % (lang, key))
            elif not isinstance(table[key], str) or not table[key].strip():
                errors.append("%s: empty %s" % (lang, key))
            elif set(PLACEHOLDER_RE.findall(table[key])) != set(PLACEHOLDER_RE.findall(en[key])):
                errors.append("%s: placeholder mismatch in %s" % (lang, key))
        for key in sorted(table):
            if key not in en:
                errors.append("%s: extra %s" % (lang, key))
    for e in errors:
        print(e)
    print("i18n: %d locales, %d keys, %d problems" % (len(locales), len(en), len(errors)))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
