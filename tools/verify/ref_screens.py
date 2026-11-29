#!/usr/bin/env python3
"""Independent reference renderer for full-screen images (from the copper list in the file, as in the
HANDOFF extraction) and pixel comparison with a frame captured from the native build.

  ref_screens.py title  <frame.bmp>     WALKER title (logo.ppc, copper @0x1DAA, HAM6)
  ref_screens.py dma    <frame.bmp>     DMA Design (logo.ppc, copper @0x1CCA, HAM6)
  ref_screens.py psyg   <frame.bmp>     Psygnosis presents (logo.ppc, copper @0x1BB2, 5 planes)
"""
import sys, os, struct
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
import numpy as np
from PIL import Image
import copper

RAW = os.path.join(os.path.dirname(__file__), '..', '..', 'raw')
SCREENS = {'title': ('logo.ppc', 0x1DAA), 'dma': ('logo.ppc', 0x1CCA), 'psyg': ('logo.ppc', 0x1BB2)}
FB_X0, FB_Y0 = 0x71, 0x1A
BASE = 0x7000


def rgb(c):
    return (((c >> 8) & 15) * 17, ((c >> 4) & 15) * 17, (c & 15) * 17)


def render(name):
    fn, cop = SCREENS[name]
    d = open(os.path.join(RAW, fn + '.bin'), 'rb').read()
    p = copper.parse_copper(d, cop)
    w, h, n = p['width'], p['height'], p['nplanes']
    rowb = w // 8
    pal = [p['colors'].get(k, 0) for k in range(32)]
    planes = []
    for k in range(n):
        off = p['ptrs'][k] - BASE
        mod = p['mod2'] if k & 1 else p['mod1']
        rows = []
        for y in range(h):
            o = off + y * (rowb + (mod if mod < 0x8000 else mod - 0x10000))
            rows.append(np.unpackbits(np.frombuffer(d[o:o + rowb], dtype=np.uint8)))
        planes.append(np.array(rows))
    idx = np.zeros((h, w), dtype=np.int32)
    for k in range(n):
        idx |= planes[k].astype(np.int32) << k
    img = np.zeros((h, w, 3), dtype=np.uint8)
    if p['ham']:
        for y in range(h):
            c = pal[0]
            for x in range(w):
                v = idx[y, x]; ctl = v >> 4; v &= 15
                if ctl == 0: c = pal[v]
                elif ctl == 1: c = (c & 0xFF0) | v
                elif ctl == 2: c = (c & 0x0FF) | (v << 8)
                else: c = (c & 0xF0F) | (v << 4)
                img[y, x] = rgb(c)
    else:
        lut = np.array([rgb(c) for c in pal], dtype=np.uint8)
        img = lut[idx & 31]
    ds = p['regs'].get(0x8E, 0x2C81)
    return img, (ds & 0xFF) - FB_X0, (ds >> 8) - FB_Y0


def main():
    name, frame = sys.argv[1], sys.argv[2]
    ref, x0, y0 = render(name)
    h, w = ref.shape[:2]
    got = np.array(Image.open(frame).convert('RGB'))[y0:y0 + h, x0:x0 + w]
    diff = np.any(got != ref, axis=2)
    print(f'{name}: {w}x{h} at fb ({x0},{y0}); differing pixels: {int(diff.sum())} of {w * h}')
    Image.fromarray(ref).save(os.path.splitext(frame)[0] + f'_ref_{name}.png')
    if diff.any():
        ys, xs = np.nonzero(diff)
        print('   first differences:', list(zip(xs[:5].tolist(), ys[:5].tolist())))
    return 0 if not diff.any() else 1


if __name__ == '__main__':
    sys.exit(main())
