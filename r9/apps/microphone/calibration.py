# SPDX-License-Identifier: GPL-2.0-only
"""Local extraction for one verified factory file. Never fetch firmware."""
import hashlib
import struct
from pathlib import Path

ORIGINAL = '52d4635f4e068b2e3d8c0c33a99ee4d106b4537d2541399d6087123ad5778518'
PROFILE = 'adf3f2fbd669b722f71a0d514c4fc3a7d170746d5335475d635eca416ce29ae9'


def extract(path):
    """MTP device 4, 48 kHz, app 0x11132. Offsets only valid for ORIGINAL."""
    p = Path(path)
    if p.stat().st_size != 345396:
        raise ValueError('Unexpected handset calibration length')
    data = p.read_bytes()
    if hashlib.sha256(data).hexdigest() != ORIGINAL:
        raise ValueError('Unknown factory calibration. Use the stock profile.')

    def record(module, param, offset, length=4):
        body = bytes(length) if offset is None else data[offset:offset + length]
        return struct.pack('<IIHH', module, param, length, 0) + body

    # Order and grouping match the listened-to mode 2. No compressor.
    packet = b''.join([
        record(0x10c35, 0x10c36, 264792),      # Q13 gain
        record(0x10c3d, 0x10c3f, 264800),      # HPF pre-gain
        record(0x10c3d, 0x10c40, 264808, 76),  # HPF coefficients
        record(0x10c3d, 0x10c3e, 262360),      # enable HPF
        record(0x10c06, 0x10c07, None),        # disable MBDRC
        record(0x10c4a, 0x10c4c, 264968, 76),  # EANS
        record(0x10c4a, 0x10c4b, 262360),      # enable EANS
    ])
    if len(packet) != 256 or hashlib.sha256(packet).hexdigest() != PROFILE:
        raise ValueError('Unexpected output profile')
    return packet
