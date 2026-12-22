#!/usr/bin/env python3
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WHITE_NITS = 203.0
LANGS = ("en", "de", "es", "fr", "ja")
KEYS = (
    "ingame.title", "ingame.fg", "ingame.fg_model", "ingame.fg_target", "ingame.hud", "ingame.readings", "ingame.position", "ingame.opacity", "ingame.size", "ingame.shortcut", "ingame.hold",
    "ingame.close", "ingame.top", "ingame.bottom", "ingame.help_move", "ingame.help_change", "ingame.help_select",
    "ingame.help_back", "ingame.r_fps", "ingame.r_graph", "ingame.r_low1", "ingame.r_cpu", "ingame.r_cpu_temp", "ingame.r_soc_temp",
    "ingame.r_gpu_clock", "ingame.r_power", "ingame.r_fan", "ingame.r_memory",
)


def table(lang):
    with open(os.path.join(ROOT, "web", "i18n", lang + ".json"), encoding="utf-8") as f:
        return json.load(f)


def texts(lang):
    words = table(lang)
    return [words[k] for k in KEYS]


def covered():
    with open(os.path.join(ROOT, "src", "ingame", "ig_font_data.h"), encoding="utf-8") as f:
        body = f.read()
    part = body[body.index("ig_sans_glyphs"):body.index("ig_sans_points")]
    return {chr(int(m)) for m in re.findall(r"\{(\d+),", part)}


def linear(code):
    v = code / 255.0
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def pq(light):
    y = (light * WHITE_NITS / 10000.0) ** 0.1593017578125
    return ((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y)) ** 78.84375


def color(path):
    lines = ["#ifndef PS5T_IG_COLOR_H", "#define PS5T_IG_COLOR_H", "", "#include <stdint.h>", "", "static const float ig_linear[256] = {"]
    values = ["%.8ff" % linear(i) for i in range(256)]
    for i in range(0, 256, 8):
        lines.append("    " + ",".join(values[i:i + 8]) + ",")
    lines += ["};", "", "static const uint8_t ig_pq[1024] = {"]
    values = [str(round(pq((i / 1023.0) ** 2) * 255)) for i in range(1024)]
    for i in range(0, 1024, 32):
        lines.append("    " + ",".join(values[i:i + 32]) + ",")
    lines += ["};", "", "#endif", ""]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: gen_ingame_text.py <folder>|--check\n")
        return 2
    if sys.argv[1] == "--check":
        have = covered()
        missing = sorted({ch for lang in LANGS for text in texts(lang) for ch in text} - have)
        if missing:
            print("in-game font: no glyph for %s, run tools/gen_ingame_font.py" % "".join(missing))
            return 1
        print("in-game font: %d glyphs cover %d languages" % (len(have), len(LANGS)))
        return 0
    blob = bytearray()
    rows = []
    for lang in LANGS:
        row = []
        for text in texts(lang):
            row.append(len(blob))
            blob += text.encode("utf-8") + b"\0"
        rows.append(row)
    lines = ["#ifndef PS5T_IG_TEXT_H", "#define PS5T_IG_TEXT_H", "", "#include <stdint.h>", "", "enum {"]
    for key in KEYS:
        lines.append("    IG_T_%s," % key.split(".", 1)[1].upper())
    lines += ["    IG_T_COUNT", "};", "", "static const uint16_t ig_text_at[%d][IG_T_COUNT] = {" % len(LANGS)]
    for row in rows:
        lines.append("    {" + ",".join(str(v) for v in row) + "},")
    lines += ["};", "", "static const char ig_text_bytes[] = {"]
    for i in range(0, len(blob), 24):
        lines.append("    " + ",".join(str(b - 256 if b > 127 else b) for b in blob[i:i + 24]) + ",")
    lines += ["};", "", "#endif", ""]
    os.makedirs(sys.argv[1], exist_ok=True)
    color(os.path.join(sys.argv[1], "ig_color.h"))
    with open(os.path.join(sys.argv[1], "ig_text.h"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
