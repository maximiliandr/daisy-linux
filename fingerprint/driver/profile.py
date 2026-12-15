#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Generate the private build input for one verified GF3258DN2 IMAGE profile."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import stat


SEGMENT_SIZE = 705676
SEGMENT_SHA256 = 'ec9eaca66d5c8a2bc75698e515859be318ba7655f3774b7e6289a84e7f8fc2c9'
IMAGE_OFFSET = 0xfc398 - 0xc1000
IMAGE_SHA256 = 'ef21bf72c8a330e9898b8c3437d3ada72aea8ade3180f5b9bc849a7385c3969e'


def image(source):
    with os.fdopen(os.open(source, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW), 'rb') as f:
        info = os.fstat(f.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size != SEGMENT_SIZE:
            raise ValueError('expected the exact regular goodixfp.b03 segment')
        data = f.read(SEGMENT_SIZE + 1)
    if sha256(data).hexdigest() != SEGMENT_SHA256:
        raise ValueError('unsupported segment SHA-256')
    payload = data[IMAGE_OFFSET:IMAGE_OFFSET + 268]
    if sha256(payload).hexdigest() != IMAGE_SHA256:
        raise ValueError('IMAGE checksum mismatch')
    return payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('segment', type=Path, help='local, already extracted goodixfp.b03')
    args = parser.parse_args()
    os.umask(0o077)
    try:
        payload = image(args.segment)
        with Path('dn2_image_defaults.h').open('x', encoding='ascii', newline='\n') as out:
            out.write('/* Local firmware data. Exclude from source releases. */\n')
            out.write('static const u8 dn2_image_default[268] = {\n')
            for i in range(0, len(payload), 16):
                out.write('\t' + ', '.join(f'0x{x:02x}' for x in payload[i:i+16]) + ',\n')
            out.write('};\n')
    except ValueError as exc:
        parser.error(str(exc))
    except FileExistsError:
        parser.error('dn2_image_defaults.h already exists. Use a fresh build directory.')
    except OSError:
        parser.error('cannot read the local segment or create the build input')


if __name__ == '__main__':
    main()
