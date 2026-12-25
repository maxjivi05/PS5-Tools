#!/usr/bin/env python3
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def render():
    with open(os.path.join(ROOT, "web", "credits.json"), encoding="utf-8") as fh:
        credits = json.load(fh)
    with open(os.path.join(ROOT, "web", "i18n", "en.json"), encoding="utf-8") as fh:
        en = json.load(fh)
    credits.sort(key=lambda c: c["name"].casefold())
    lines = [
        "# Credits",
        "",
        "PS5-Tools wouldn't exist without these projects and the people behind them. The same list is in the app under",
        "About.",
        "",
        "| Project | Author | Used for | License | Link |",
        "| --- | --- | --- | --- | --- |",
    ]
    for c in credits:
        lic = en.get(c["license"], c["license"])
        lines.append("| %s | %s | %s | %s | <%s> |" % (c["name"], c["author"], en[c["role"]], lic, c["url"]))
    lines += [
        "",
        "The home screen app bundles PS5 WebKit Remote Loader, Wobkot, Relapse, kexp and elfldr v0.28 so it can jailbreak",
        "without a network. On firmware 14.00 and 14.10 it uses the Kraken Jailbreak chain instead,",
        "and on 14.10 it also offers TLG's Jailbreak as a second chain. On 14.20, 14.22, 14.23, 14.40 and 14.42 it uses ElNino",
        "with ElNino's own build of elfldr.",
        "Every other payload is downloaded on the console from the sources you choose. See",
        "[docs/SOURCES.md](docs/SOURCES.md) for the reference copies kept in this repository.",
        "",
        "Licence texts for code adapted into PS5-Tools itself are in [LICENSES/](LICENSES): the playactor key tables (ISC),",
        "the QR Code generator routines (MIT) and the Noto lettering of the in-game menu (OFL). Libraries under `third_party/`",
        "keep their own licence files. DroidDeck is also the source of the frame generation code in `third_party/lsfg` and",
        "`third_party/dxbc`; no Lossless Scaling file is included.",
        "",
    ]
    return "\n".join(lines)


def main():
    out = os.path.join(ROOT, "CREDITS.md")
    text = render()
    if "--check" in sys.argv:
        with open(out, encoding="utf-8") as fh:
            if fh.read() != text:
                print("CREDITS.md is out of date, run tools/gen_credits.py")
                return 1
        print("credits: up to date")
        return 0
    with open(out, "w", encoding="utf-8") as fh:
        fh.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
