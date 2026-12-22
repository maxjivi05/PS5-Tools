#!/usr/bin/env python3
import json
import os
import sys

from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.basePen import BasePen
from fontTools.ttLib import TTFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from gen_ingame_text import LANGS, texts

STRIP_CHARS = " %+-./0123456789:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz°–"
OUT = os.path.join(ROOT, "src", "ingame", "ig_font_data.h")


class Quads(BasePen):
    def __init__(self, glyphs, scale):
        super().__init__(glyphs)
        self.scale = scale
        self.out = []

    def at(self, p):
        return [round(p[0] * self.scale), round(p[1] * self.scale)]

    def _moveTo(self, p):
        self.out += [0] + self.at(p)

    def _lineTo(self, p):
        self.out += [1] + self.at(p)

    def _qCurveToOne(self, c, p):
        self.out += [2] + self.at(c) + self.at(p)

    def _curveToOne(self, a, b, c):
        raise ValueError("cubic curve left over")


def outline(font, ch):
    glyphs = font.getGlyphSet()
    name = font.getBestCmap().get(ord(ch))
    if name is None:
        return None
    scale = 1000.0 / font["head"].unitsPerEm
    quads = Quads(glyphs, scale)
    glyphs[name].draw(Cu2QuPen(quads, 1.0 / scale, reverse_direction=False))
    return round(font["hmtx"][name][0] * scale), quads.out


def table(name, rows):
    points, index = [], []
    for ch, (advance, data) in rows:
        index.append("{%d,%d,%d,%d}" % (ord(ch), advance, len(points), len(data)))
        points += data
    lines = ["static const ig_glyph ig_%s_glyphs[] = {" % name]
    for i in range(0, len(index), 6):
        lines.append("    " + ",".join(index[i:i + 6]) + ",")
    lines += ["};", "static const int16_t ig_%s_points[] = {" % name]
    for i in range(0, len(points), 24):
        lines.append("    " + ",".join(str(p) for p in points[i:i + 24]) + ",")
    lines.append("};")
    return lines


def main():
    if len(sys.argv) != 4:
        sys.stderr.write("usage: gen_ingame_font.py <mono-bold.ttf> <sans-bold.ttf> <cjk-bold.ttc>\n")
        return 2
    mono = TTFont(sys.argv[1])
    sans = TTFont(sys.argv[2])
    cjk = TTFont(sys.argv[3], fontNumber=0)
    menu = set(STRIP_CHARS)
    for lang in LANGS:
        for text in texts(lang):
            menu |= set(text)
    strip_rows, menu_rows, missing = [], [], []
    for ch in sorted(STRIP_CHARS):
        strip_rows.append((ch, outline(mono, ch)))
    for ch in sorted(menu):
        got = outline(sans, ch) or outline(cjk, ch)
        if got is None:
            missing.append(ch)
        else:
            menu_rows.append((ch, got))
    if missing:
        sys.stderr.write("no glyph for: %s\n" % json.dumps("".join(missing)))
        return 1
    lines = ["#ifndef PS5T_IG_FONT_DATA_H", "#define PS5T_IG_FONT_DATA_H", "", '#include "ig_draw.h"', ""]
    lines += table("mono", strip_rows) + [""] + table("sans", menu_rows) + ["", "#endif", ""]
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("%d strip glyphs, %d menu glyphs" % (len(strip_rows), len(menu_rows)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
