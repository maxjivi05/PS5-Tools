#!/usr/bin/env python3
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import gen_crt_kernel as gen

BASE = os.path.join(ROOT, "third_party", "ps5upload", "payload", "third_party", "sdk-crt", "kernel.c")
SDK = os.path.join(ROOT, "upstream", "ps5-payload-sdk", "crt", "kernel.c")
checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAIL %s" % what)


def groups(text):
    out, names = {}, []
    for line in gen.table(text, "table").splitlines():
        case = gen.CASE.match(line)
        if case:
            names.append(int(case[1], 16))
        elif "=" in line:
            for v in names:
                out.setdefault(v, []).append(re.sub(r"\s+", " ", line.strip()))
        elif line.strip() == "break;":
            names = []
    return out


def refused(base, sdk):
    try:
        gen.merge(base, sdk)
    except SystemExit as e:
        return "gen_crt_kernel" in str(e)
    return False


def main():
    with open(BASE) as f, open(SDK) as g:
        base, sdk = f.read(), g.read()
    merged = gen.merge(base, sdk)
    before, after, official = groups(base), groups(merged), groups(sdk)
    for v in (0x14000000, 0x14100000, 0x14200000, 0x14220000, 0x14230000, 0x14400000, 0x14420000):
        check(v in after and len(after[v]) >= 6, "firmware 0x%08x can start" % v)
    check(after == official, "every address is the SDK's")
    for v, lines in before.items():
        check(after.get(v) == lines, "firmware 0x%08x keeps its addresses" % v)
    check(merged.replace(gen.table(merged, "merged"), "") == base.replace(gen.table(base, "base"), ""), "only the table changes")
    check("KERNEL_ADDRESS_DMAP_BASE = kernel_find_dmap_base();" in merged, "a missing optional address still does not stop the start")
    check(gen.merge(merged, sdk) == merged, "a second run changes nothing")
    check(refused(base, sdk.replace("  case 0x13200000:\n", "")), "a table that drops a firmware is refused")
    check(refused(base, sdk.replace("switch(kernel_get_fw_version()", "switch(other()")), "a missing table is refused")
    print("crt kernel test: %d checks passed" % checks)


main()
