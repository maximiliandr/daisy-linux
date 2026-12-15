# SPDX-License-Identifier: GPL-2.0-only
"""Generate the GF3258DN2 contact-detection header from a local stock segment."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import stat


SEGMENT_SIZE = 705676
SEGMENT_SHA256 = 'ec9eaca66d5c8a2bc75698e515859be318ba7655f3774b7e6289a84e7f8fc2c9'
OFFSET = 0xfbf78 - 0xc1000
PROFILE_SHA256 = 'eccd98de5ec93ff38db47ede1e87f879d9d377b428222358e705b36b7b50d073'


def header(segment):
    with os.fdopen(os.open(segment, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW), 'rb') as f:
        info = os.fstat(f.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size != SEGMENT_SIZE:
            raise ValueError('unexpected goodixfp.b03 input')
        data = f.read(SEGMENT_SIZE + 1)
    if sha256(data).hexdigest() != SEGMENT_SHA256:
        raise ValueError('unsupported goodixfp.b03 revision')
    profile = data[OFFSET:OFFSET + 268]
    if sha256(profile).hexdigest() != PROFILE_SHA256:
        raise ValueError('incorrect contact profile')
    lines = ['/* Public DN2 FDT-down record 2. VA 0xfbf78, data only. Local research. */',
             'static const u8 dn2_detect[]={']
    for i in range(0, len(profile), 16):
        lines.append('    ' + ','.join(f'0x{x:02x}' for x in profile[i:i + 16]) + ',')
    return '\n'.join([*lines, '};', ''])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('segment', type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    try:
        output = header(args.segment)
        with Path('dn2_detect.h').open('x', encoding='ascii', newline='\n') as f:
            f.write(output)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
