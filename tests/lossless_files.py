import struct

LSFG3 = [255, 256] + list(range(280, 303))
LSFG4 = range(401, 433)
SPIRV3 = range(304, 352)
VK3 = list(range(1, 99))
VK4 = list(range(101, 164))
VK = VK3 + VK4
SPIRV = struct.pack("<I", 0x07230203) + b"\x22" * 60
RVA = 0x1000
RAW = 0x200


def pack(size=4096, width=3840, height=2160):
    body = b"".join(struct.pack("<I", i * 2654435761 & 0xffffffff) for i in range((size - 96) // 4))
    head = struct.pack("<4sIIIII", b"NGP1", 96, 96 + len(body), 0, width, height).ljust(96, b"\0")
    total = 2166136261
    for b in head + body:
        total = (total ^ b) * 16777619 & 0xffffffff
    return head[:12] + struct.pack("<I", total) + head[16:] + body


def vk(ids=VK, product="Lossless Scaling", blob=SPIRV, named=SPIRV, **change):
    return dll(lsfg3=(), lsfg4=(), extra=ids, product=product, blob=blob, named=named, **change)


def dll(lsfg3=LSFG3, lsfg4=LSFG4, extra=(), version=(3, 3, 0, 0), product=None, pe32=False, blob=None, rva=RVA, raw=RAW, raw_size=None, count=None, spirv=(),
        loop=False, child=None, data_rva=None, data_size=None, named=None):
    blob = blob or b"DXBC" + b"\x11" * 60
    a, b, c, d = version or (0, 0, 0, 0)
    fixed = struct.pack("<HHH", 92, 52, 0) + "VS_VERSION_INFO\0".encode("utf-16-le") + b"\0\0" + struct.pack(
        "<IIII", 0xfeef04bd, 0x10000, a << 16 | b, c << 16 | d) + b"\0" * 36
    if product:
        name, text = "ProductName\0".encode("utf-16-le"), (product + "\0").encode("utf-16-le")
        fixed += struct.pack("<HHH", 6 + len(name) + 2 + len(text), len(text) // 2, 1) + name + b"\0\0" + text
    types = [(10, ([(None, named)] if named else []) + [(i, blob) for i in sorted([*lsfg3, *lsfg4, *extra])] + [(i, SPIRV) for i in spirv])] + ([(16, [(1, fixed)])] if version else [])
    leaves = [(t, i, x) for t, items in types for i, x in items]
    names_at = 16 + 8 * len(types)
    langs_at = names_at + sum(16 + 8 * len(items) for _, items in types)
    leaf_at = langs_at + 24 * len(leaves)
    data_at = leaf_at + 16 * len(leaves)
    name_at = data_at + sum(len(x) + 15 & ~15 for _, _, x in leaves)
    sub = 0x80000000

    def folder(entries, n=None):
        strings = sum(e[0] >= sub for e in entries)
        return struct.pack("<IIHHHH", 0, 0, 0, 0, strings, len(entries) - strings if n is None else n) + b"".join(struct.pack("<II", *e) for e in entries)

    top, names, at, k = [], b"", names_at, 0
    for t, items in types:
        top.append((t, sub | (0 if loop else at if child is None else child)))
        names += folder([(sub | name_at if i is None else i, sub | langs_at + 24 * (k + n)) for n, (i, _) in enumerate(items)], count)
        at += 16 + 8 * len(items)
        k += len(items)
    langs = b"".join(folder([(1033, leaf_at + 16 * n)]) for n in range(len(leaves)))
    table, data = b"", b""
    for _, _, x in leaves:
        table += struct.pack("<IIII", RVA + data_at + len(data) if data_rva is None else data_rva, len(x) if data_size is None else data_size, 0, 0)
        data += x.ljust(len(x) + 15 & ~15, b"\0")
    rsrc = folder(top) + names + langs + table + data + (b"\0" * 16 if named else b"")
    directories = struct.pack("<I", 16) + b"\0" * 16 + struct.pack("<II", rva, len(rsrc)) + b"\0" * 104
    optional = struct.pack("<H", 0x10b if pe32 else 0x20b).ljust(92 if pe32 else 108, b"\0") + directories
    head = b"MZ".ljust(0x3c, b"\0") + struct.pack("<I", 0x80)
    head = head.ljust(0x80, b"\0") + b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, len(optional), 0x2022) + optional
    head += b".rsrc\0\0\0" + struct.pack("<IIII", len(rsrc), RVA, len(rsrc) if raw_size is None else raw_size, raw) + b"\0" * 16
    assert len(head) <= RAW
    return head.ljust(RAW, b"\0") + rsrc
