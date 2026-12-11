#!/usr/bin/env python3
import sys


def main():
    if len(sys.argv) != 4:
        sys.stderr.write("usage: gen_blob.py <input> <symbol> <out.c>\n")
        return 2
    src, symbol, out = sys.argv[1:]
    with open(src, "rb") as f:
        data = f.read()
    lines = []
    for i in range(0, len(data), 20):
        lines.append("    " + ",".join(str(b) for b in data[i:i + 20]) + ",")
    with open(out, "w") as f:
        f.write("#include <stddef.h>\n\n")
        f.write("const unsigned char %s[] = {\n%s\n    0\n};\n" % (symbol, "\n".join(lines)))
        f.write("const size_t %s_len = %d;\n" % (symbol, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
