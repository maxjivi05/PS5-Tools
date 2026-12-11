import hashlib
import re
import sys

EXPECT = {
    "INIT_KEYS": "53b11608360076562655967ca89d6bd5e9b8c05220644075bb49876c95cd3965",
    "AERO_KEYS": "3299d292a30e9be23c16a79bdd1a7cf8862a973ead751fd20d6d7c48154edeb0",
    "AUTH_NONCE_KEYS": "1db53dc52e9259b87d3b4e6c93ed008eb3aeed3a05d8dbeb27ce12c92511beb9",
    "AUTH_SEED_KEYS": "22f6776ae81cc9bf2e562abee4618e3a32557875af5cd346145a5f2a5d81009b",
}
NAMES = {"INIT_KEYS": "rp_init_key", "AERO_KEYS": "rp_aero_key", "AUTH_NONCE_KEYS": "rp_nonce_key", "AUTH_SEED_KEYS": "rp_seed_key"}


def ps5_table(src, name):
    block = src[src.index("export const %s" % name):]
    block = block[block.index("[DeviceType.PS5]"):]
    body = block[block.index("[", 1) + 1:block.index("]", block.index("[", 1) + 1)]
    return bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", body))


def main(keys_ts, out_c):
    src = open(keys_ts, encoding="utf-8").read()
    lines = ['#include "rp_keys.h"', ""]
    for ts, c in NAMES.items():
        data = ps5_table(src, ts)
        digest = hashlib.sha256(data).hexdigest()
        if digest != EXPECT[ts]:
            sys.exit("%s digest %s does not match" % (ts, digest))
        lines.append("const unsigned char %s[%d] = {" % (c, len(data)))
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
        lines.append("};")
        lines.append("")
    open(out_c, "w", encoding="utf-8").write("\n".join(lines))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
