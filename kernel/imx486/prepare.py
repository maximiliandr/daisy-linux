"""Generate the private build inputs for both IMX486 drivers."""
import argparse
import hashlib
import struct
from pathlib import Path

from check_modes import BLOCKS, HERE, LIBRARY_SHA, SOURCE, check, expand


def prepare(library):
    if library.stat().st_size != 580376:
        raise ValueError("Expected the Daisy V11.0.21.0.QDLMIXM sensor library")
    data = library.read_bytes()
    if hashlib.sha256(data).hexdigest() != LIBRARY_SHA:
        raise ValueError("Factory library SHA-256 mismatch")
    for name, (offset, count, expected) in BLOCKS.items():
        block = data[offset:offset + count * 8]
        if hashlib.sha256(block).hexdigest() != expected:
            raise ValueError(f"Incorrect factory table {name}")
        lines = []
        for address, value, delay in struct.iter_unpack("<HHI", block):
            if value > 255 or delay:
                raise ValueError(f"Unexpected write in {name}")
            lines.append(f"\t{{ CCI_REG8(0x{address:04x}), 0x{value:02x} }},\n")
        targets = [HERE / "factory" / (name + ".inc")]
        if name in ("initialization_0", "initialization_1", "mode_preview"):
            baseline_name = "mode_2" if name == "mode_preview" else name
            targets.append(HERE / "baseline/factory" / (baseline_name + ".inc"))
        for path in targets:
            path.parent.mkdir(exist_ok=True)
            path.write_text("".join(lines), encoding="ascii")
    check(expand(HERE / SOURCE), expand(HERE / "baseline" / SOURCE), data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    prepare(parser.parse_args().library)
