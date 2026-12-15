"""GF3258DN2 frame layout. Full 80x64, top to bottom. No template handling."""
import math
import struct
from itertools import accumulate

W, H = 80, 64
HEADER = struct.Struct('<IIIiQQIIII')
SAMPLES = struct.Struct('<5120H')


def raw_packet(packet, seq):
    if len(packet) != 10616:
        raise ValueError('packet')
    magic, version, number, status, _, _, _, chip, length, flags = HEADER.unpack_from(packet)
    # flags==3 requires both STOP and the device driver's full frame CRC check.
    if ((magic, version, number, status, chip >> 8, length, flags) !=
            (0x31464744, 1, seq, 0, 0x220f, 10564, 3) or packet[-4:] != bytes(4)):
        raise ValueError('invalid')
    return packet[HEADER.size:-4]


def decode(raw):
    if len(raw) != 10564:
        raise ValueError('length')
    out = [0] * (W * H)
    for x in range(W):
        pos = x
        for offset in range(x * 132, x * 132 + 96, 6):
            a, b, c, d, e, f = raw[offset:offset+6]
            out[pos] = b | ((a & 15) << 8)
            out[pos+W] = (a >> 4) | (d << 4)
            out[pos+2*W] = c | ((f & 15) << 8)
            out[pos+3*W] = (f >> 4) | (e << 4)
            pos += W * 4
    return out


MODES = ('standard','auto','shadow','soft','relief','fixed')
TONE = {
    'shadow': bytes(round(255*math.sqrt(i/255)) for i in range(256)),
    'soft': bytes(round(255*math.log1p(6*i/255)/math.log(7)) for i in range(256)),
}


def relief(values, span, gain):
    """Signed detail relative to a clipped 9×9 window, including all four edges."""
    stride = W+1
    table = [0]*stride
    for pos in range(0,len(values),W):
        prefix = accumulate(values[pos:pos+W], initial=0)
        table.extend(a+b for a,b in zip(prefix,table[-stride:]))
    result = bytearray(W*H)
    factor = (128 << 8)*gain//max(56,span//2)
    bounds = [(max(0,x-4),min(W,x+5)) for x in range(W)]
    for y in range(H):
        top, bottom = max(0,y-4), min(H,y+5)
        sums = [table[bottom*stride+x]-table[top*stride+x] for x in range(stride)]
        for x,(l,r) in enumerate(bounds):
            area = (bottom-top)*(r-l)
            avg = (sums[r]-sums[l]+area//2)//area
            i = y*W+x
            v = 128+(((values[i]-avg)*factor) >> 8)
            result[i] = 0 if v < 0 else 255 if v > 255 else v
    return bytes(result)


class Levels:
    """One frame, empty-sensor calibration and an optional smoothed view."""
    def reset(self):
        self.dark = None
        self.cur = None
        self.samples = []
        self.span = 0
        self.mean = 0
        self.average = None

    def __init__(self):
        self.reset()

    def feed(self, pixels):
        if self.dark is None:
            self.samples.append(pixels)
            if len(self.samples) < 4:
                return False
            # Ignore the first frame after opening. Median of the next three.
            self.dark = [a+b+c-min(a,b,c)-max(a,b,c)
                         for a,b,c in zip(*self.samples[1:])]
            self.samples.clear()
        self.cur = pixels
        if self.average is None:
            self.average = pixels
        else:
            self.average = [(a+b+1)//2 for a,b in zip(self.average,pixels)]
        return True

    def render(self, raw, gain, mode='standard', smooth=False):
        if self.cur is None:
            return None
        if mode not in MODES or gain not in (1,2,4):
            raise ValueError('settings')
        current = self.average if smooth else self.cur
        values = current if raw else [a-b for a,b in zip(self.dark, current)]
        # Keep the outer pixels visible. Exclude the border from auto levels only.
        centre = []
        for i in range(W, (H-1)*W, W):
            centre.extend(values[i+1:i+W-1])
        centre.sort()
        low, high = centre[96], centre[-97]
        self.span = high-low
        self.mean = round(sum(centre) / len(centre))
        if mode == 'relief':
            return relief(values, self.span, gain)
        if mode == 'fixed':
            if raw:
                return bytes(min(255, v*gain >> 4) for v in values)
            return bytes(max(0,min(255,128+(v*gain >> 1))) for v in values)
        if mode != 'standard':
            width = max(48, self.span)
            low = (low+high-width)//2
        elif raw:
            width = max(160, self.span)
            low = (low+high-width)//2
        else:
            low = min(-30, low)
            width = max(320, high-low)
        scale = (255 << 8) * gain // width
        linear = bytes(0 if v <= low else min(255, ((v-low)*scale) >> 8)
                       for v in values)
        return linear.translate(TONE[mode]) if mode in TONE else linear
