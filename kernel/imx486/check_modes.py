# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the literal Daisy register programs and their V4L2 timing metadata."""
import argparse
import hashlib
from pathlib import Path
import re
import struct

HERE = Path(__file__).resolve().parent
SOURCE = "daisy_imx486_capture.c"
LIBRARY_SHA = "1390a6996c34411c9cb3d44995f7829d0a394c21a4a1deee066090544969d15c"
# Offset in the stock file, row count, SHA-256 of ordered <HHI rows.
BLOCKS = {
    "initialization_0": (0x5E04, 59, "0497859a871b7089049bcb3418889595f3900d5e9dc024e7422315762f2b172b"),
    "initialization_1": (0x9E14, 1, "4adeb4453cb2e0d4f186667f3052bf6c34b102cf0fa25910f6964f4f8a55ab84"),
    "mode_12mp": (0x3DEE8, 54, "459fd6fc3011238b18c01bc23311020232ad4c3db7c0a090e60c08a4fed47f8e"),
    "mode_preview": (0x45F08, 54, "d28dd2075cfaa38322626b78f5c7ee28567a8c1f1f617b8e910358d18e2e4dd7"),
    "mode_60fps": (0x49F18, 54, "356e7256511add96ce9a46bd630634e85c6434b5cf0caba6ac39a8f17228d9b3"),
}
ARRAY = re.compile(r"cci_reg_sequence daisy_(\w+)\[\]\s*=\s*\{(.*?)\};", re.S)
ROW = re.compile(r"\{\s*CCI_REG8\((0x[0-9a-f]{4})\),\s*(0x[0-9a-f]{2})\s*\},")


def require(ok, label):
    if not ok:
        raise SystemExit("Check failed: " + label)


def read_programs(text, stock, baseline=False):
    programs = {}
    for name, body in ARRAY.findall(text):
        if baseline and name == "mode_2":
            name = "mode_preview"
        require(name in BLOCKS and name not in programs, name)
        offset, count, expected = BLOCKS[name]
        pairs = [(int(a, 16), int(v, 16)) for a, v in ROW.findall(body)]
        require(not ROW.sub("", body).strip() and len(pairs) == count, name + " rows")
        raw = b"".join(struct.pack("<HHI", addr, value, 0) for addr, value in pairs)
        require(hashlib.sha256(raw).hexdigest() == expected, name + " ordered writes")
        if stock is not None:
            require(stock[offset:offset + len(raw)] == raw, name + " stock bytes")
        programs[name] = dict(pairs)
    expected_names = {"initialization_0", "initialization_1", "mode_preview"} if baseline else set(BLOCKS)
    require(programs.keys() == expected_names, "program list")
    return programs


def check(source, baseline, stock=None):
    programs = read_programs(source, stock)
    read_programs(baseline, stock, baseline=True)
    compact = re.sub(r"\s+", "", source)
    links = (252000000, 498000000, 288000000)
    require("imx486_link_freqs[]={" + ",".join(map(str, links)) + "};" in compact, "link order")
    descriptors = []
    for idx, name in enumerate(("mode_preview", "mode_12mp", "mode_60fps")):
        regs = programs[name]

        def word(addr):
            return regs[addr] * 256 + regs[addr + 1]

        width, height = word(0x034C), word(0x034E)
        line, frame = word(0x0342), word(0x0340)
        vt, op = word(0x0306), word(0x030E)
        # These relationships are specific to the three pinned 24 MHz programs.
        rate = vt * 4000000
        require(op * 6000000 == links[idx] == word(0x0820) * 125000, name + " link")
        require(word(0x0202) == frame - 10 and word(0x0204) == 0, name + " defaults")
        args = [width, height, line, frame, rate, idx, vt, op, "daisy_" + name,
                "ARRAY_SIZE(daisy_" + name + ")"]
        descriptors.append("{" + ",".join(map(str, args)) + "},")
        print(f"{name}  {width}x{height}  {rate / (line * frame):.4f} fps nominal")
    require("modes[]={" + "".join(descriptors) + "};" in compact, "mode descriptors")
    print("Both drivers agree with the reference" + (" and the supplied file." if stock else "."))


def expand(path):
    def include(match):
        return (path.parent / "factory" / match[1]).read_text(encoding="ascii").rstrip()
    return re.sub(r'^#include "factory/(\w+\.inc)"$', include,
                  path.read_text(encoding="utf-8"), flags=re.M)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", type=Path, help="optional local factory library, read only")
    args = parser.parse_args()
    data = None
    if args.stock is not None:
        require(args.stock.is_file() and args.stock.stat().st_size == 580376, "factory file size")
        data = args.stock.read_bytes()
        require(hashlib.sha256(data).hexdigest() == LIBRARY_SHA, "factory file version")
    check(expand(HERE / SOURCE), expand(HERE / "baseline" / SOURCE), data)
