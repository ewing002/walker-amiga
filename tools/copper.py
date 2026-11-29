import struct
import numpy as np

def parse_copper(data, start, maxwords=4000):
    """Parse an Amiga copperlist starting at byte offset `start`.
    Returns dict with regs seen, palette, bitplane pointers, bplcon0 etc."""
    i = start
    regs = {}
    colors = {}
    bpl = {}
    n = 0
    while i + 4 <= len(data) and n < maxwords:
        w1, w2 = struct.unpack('>HH', data[i:i+4])
        if w1 == 0xFFFF and w2 == 0xFFFE:
            break
        if w1 & 1:      # WAIT / SKIP
            pass
        else:
            r = w1 & 0x1FE
            if 0x180 <= r <= 0x1BE:
                colors.setdefault((r - 0x180)//2, w2)
            elif 0xE0 <= r <= 0xF7:
                bpl.setdefault(r, w2)
            else:
                regs.setdefault(r, w2)
        i += 4
        n += 1
    ptrs = []
    for p in range(8):
        hi = bpl.get(0xE0 + p*4)
        lo = bpl.get(0xE2 + p*4)
        if hi is None or lo is None:
            break
        ptrs.append((hi << 16) | lo)
    bplcon0 = regs.get(0x100, 0)
    nplanes = (bplcon0 >> 12) & 7
    ham = bool(bplcon0 & 0x800)
    dblpf = bool(bplcon0 & 0x400)
    lace = bool(bplcon0 & 0x4)
    hires = bool(bplcon0 & 0x8000)
    diwstrt = regs.get(0x8E, 0x2C81)
    diwstop = regs.get(0x90, 0x2CC1)
    vstart = diwstrt >> 8
    vstop = (diwstop >> 8) | (0x100 if not (diwstop & 0x8000) else 0)
    height = max(0, vstop - vstart)
    ddfstrt = regs.get(0x92, 0x38)
    ddfstop = regs.get(0x94, 0xD0)
    width = ((ddfstop - ddfstrt)//8 + 1) * 16
    return dict(end=i+4, colors=colors, ptrs=ptrs, bplcon0=bplcon0, nplanes=nplanes,
                ham=ham, dblpf=dblpf, lace=lace, hires=hires, height=height,
                width=width, mod1=regs.get(0x108, 0), mod2=regs.get(0x10A, 0),
                regs=regs)

def find_copperlists(data):
    """Find plausible copperlists: look for the reg sequence 0x0100 followed later by 0x00E0."""
    out = []
    i = 0
    n = len(data) - 4
    while i < n:
        w1, w2 = struct.unpack('>HH', data[i:i+4])
        if w1 == 0x0100 and (w2 & 0xF000) in (0x1000, 0x2000, 0x3000, 0x4000, 0x5000,
                                              0x6000, 0x7000, 0x0000, 0x8000, 0x9000,
                                              0xA000, 0xB000, 0xC000):
            c = parse_copper(data, i)
            if c['nplanes'] >= 1 and len(c['ptrs']) >= c['nplanes'] and c['height'] > 32:
                out.append((i, c))
                i = c['end']
                continue
        i += 2
    return out
