#!/usr/bin/env python3
import re
import sys

TABLE = re.compile(r"  switch\(kernel_get_fw_version\(\) & 0xffff0000\) \{\n.*?\n  default:\n    return -ENOSYS;\n  \}\n", re.S)
CASE = re.compile(r"^  case (0x[0-9A-Fa-f]{8}):", re.M)


def table(text, name):
    found = TABLE.findall(text)
    if len(found) != 1:
        raise SystemExit("gen_crt_kernel: %s has %d firmware tables, expected 1" % (name, len(found)))
    return found[0]


def versions(text):
    return {int(v, 16) for v in CASE.findall(text)}


def merge(base, sdk, base_name="base", sdk_name="sdk"):
    old, new = table(base, base_name), table(sdk, sdk_name)
    lost = versions(old) - versions(new)
    if lost:
        raise SystemExit("gen_crt_kernel: %s lacks firmware %s" % (sdk_name, " ".join("0x%08x" % v for v in sorted(lost))))
    return base.replace(old, new)


def main():
    if len(sys.argv) != 4:
        sys.stderr.write("usage: gen_crt_kernel.py <ps5upload kernel.c> <sdk kernel.c> <out.c>\n")
        return 2
    base, sdk, out = sys.argv[1:]
    with open(base) as f, open(sdk) as g:
        text = merge(f.read(), g.read(), base, sdk)
    with open(out, "w") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
