#!/usr/bin/env python3
import struct
import sys

MAGIC = 0x3147493554355350
PT_LOAD, SHT_RELA, SHT_REL, SHT_NOBITS, SHT_DYNSYM = 1, 4, 9, 8, 11
SHF_ALLOC = 2
STUB_MARK = 0x5a5a425453474900
STUB_VALUES = 14
STUB_MAX = 1024


def stub_ok(code):
    if not code or len(code) > STUB_MAX:
        sys.stderr.write("in-game stub: %d bytes, at most %d fit\n" % (len(code or b""), STUB_MAX))
        return False
    counts = [code.count(struct.pack("<Q", STUB_MARK + i)) for i in range(STUB_VALUES)]
    if 0 in counts or code.count(struct.pack("<Q", STUB_MARK)[1:]) != sum(counts):
        sys.stderr.write("in-game stub: placeholders %s\n" % counts)
        return False
    return True


def main():
    stub = len(sys.argv) == 4 and sys.argv[3] == "stub"
    if len(sys.argv) != 3 and not stub:
        sys.stderr.write("usage: gen_ingame_image.py <module.elf> <image.bin> [stub]\n")
        return 2
    with open(sys.argv[1], "rb") as f:
        elf = f.read()
    shoff = struct.unpack_from("<Q", elf, 40)[0]
    count, names = struct.unpack_from("<HH", elf, 60)
    sections = [struct.unpack_from("<IIQQQQIIQQ", elf, shoff + 64 * i) for i in range(count)]
    base = sections[names][4]
    code = None
    for s in sections:
        name = elf[base + s[0]:elf.index(b"\0", base + s[0])].decode()
        if s[1] in (SHT_RELA, SHT_REL) and s[5]:
            sys.stderr.write("in-game module: %s holds %d bytes of relocations\n" % (name, s[5]))
            return 1
        if name == ".code":
            code = elf[s[4]:s[4] + s[5]]
        elif stub and name == ".data" and s[5]:
            sys.stderr.write("in-game stub: it may not hold data\n")
            return 1
        elif name == ".data" and s[1] != SHT_NOBITS and any(elf[s[4]:s[4] + s[5]]):
            sys.stderr.write("in-game module: initialized data is not supported\n")
            return 1
        elif s[2] & SHF_ALLOC and s[5] and name not in (".code", ".data", ".dynsym", ".gnu.hash", ".hash", ".dynstr", ".dynamic"):
            sys.stderr.write("in-game module: unexpected section %s\n" % name)
            return 1
    head = struct.unpack_from("<QIIIIIIIIII", code, 0) if code and not stub else None
    if stub:
        if not stub_ok(code):
            return 1
    elif not head or head[0] != MAGIC or head[2] != len(code):
        sys.stderr.write("in-game module: bad image head\n")
        return 1
    with open(sys.argv[2], "wb") as f:
        f.write(code)
    if stub:
        print("in-game stub: %d bytes" % len(code))
        return 0
    print("in-game module: %d bytes of code, %d bytes of data" % (len(code), head[4] - head[3]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
