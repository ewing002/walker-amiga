#!/usr/bin/env python3
"""
Locate a reference sprite (e.g. a frame cut from a known-good sprite sheet) in
the decompressed game data.

1) --mask : searches the exact 1-bit silhouette (alpha>0) of the reference cell
            as packed rows, for every row width rb (bytes) and every bit offset of
            the sprite inside the row. Prints (file, offset, rb, xoff).
2) --planes OFFSET RB XOFF : given a silhouette hit, searches every file for a
            block of the same geometry that is a SUBSET of the silhouette and is
            colour-consistent with the reference (every colour region of the
            reference is either fully set or fully clear) -> candidate bitplane.

Usage:
  python3 -I find_reference.py SHEET.png CELL_X CELL_Y CELL_W CELL_H --data DIR --mask
  python3 -I find_reference.py SHEET.png CELL_X CELL_Y CELL_W CELL_H --data DIR --planes-rb 8

Results from the Walker investigation (see HANDOFF.md section 8):
  mech  (64x64 cells):  silhouette only, nwalker.ppd 0x40C64.., rb=8
  craft (40x40 cells):  silhouette only, nwalker.ppd 0x48671.., rb=6
  no bitplanes found anywhere (all files, all 8 bit shifts, rb 8..10).
"""
import argparse, glob, os
import numpy as np
from PIL import Image


def cell(sheet, x, y, w, h):
    return np.array(Image.open(sheet).convert('RGBA'))[y:y + h, x:x + w]


def tight(alpha):
    ys, xs = np.where(alpha)
    return alpha[ys.min():ys.max() + 1, xs.min():xs.max() + 1], (int(xs.min()), int(ys.min()))


def pattern(m, rb, xoff):
    h, w = m.shape
    if xoff + w > rb * 8:
        return None
    rows = np.zeros((h, rb * 8), np.uint8)
    rows[:, xoff:xoff + w] = m
    return np.packbits(rows, axis=1).tobytes()


def search_mask(files, m, rbs=range(2, 13)):
    hits = []
    for rb in rbs:
        for xoff in range(0, rb * 8 - m.shape[1] + 1):
            pat = pattern(m, rb, xoff)
            if pat is None:
                continue
            for fn in files:
                d = open(fn, 'rb').read()
                i = d.find(pat)
                while i >= 0:
                    hits.append((os.path.basename(fn), i, rb, xoff))
                    i = d.find(pat, i + 1)
    return hits


def search_planes(files, rgba, rb, xoff):
    """Shift-invariant subset + colour-consistency search (all 8 bit shifts)."""
    alpha = rgba[..., 3] > 0
    h, w = alpha.shape
    if xoff + w > rb * 8:
        raise SystemExit('cell wider than rb*8-xoff')
    m = np.zeros((h, rb * 8), bool); m[:, xoff:xoff + w] = alpha
    col = np.zeros((h, rb * 8, 4), np.uint8); col[:, xoff:xoff + w] = rgba
    _, inv = np.unique(col.reshape(-1, 4), axis=0, return_inverse=True)
    inv = inv.reshape(h, rb * 8)
    regions = [inv == i for i in np.unique(inv[m])]
    mb = np.packbits(m.astype(np.uint8), axis=1).reshape(-1)
    notm = (~mb).astype(np.uint8); L = len(mb)
    hits = []
    for fn in files:
        bits = np.unpackbits(np.frombuffer(open(fn, 'rb').read(), np.uint8))
        for s in range(8):
            ds = np.packbits(bits[s:]); M = len(ds) - L
            if M <= 0:
                continue
            bad = np.zeros(M, np.int32)
            for i in range(L):
                if notm[i]:
                    bad += (ds[i:i + M] & notm[i]) != 0
            for o in np.flatnonzero(bad == 0):
                blk = np.unpackbits(ds[o:o + L].reshape(h, rb), axis=1).astype(bool)
                if not blk.any():
                    continue
                sig = []
                for reg in regions:
                    v = blk[reg]
                    if v.all(): sig.append(1)
                    elif not v.any(): sig.append(0)
                    else: break
                else:
                    hits.append((os.path.basename(fn), s, int(o), tuple(sig)))
    return hits


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('sheet'); ap.add_argument('x', type=int); ap.add_argument('y', type=int)
    ap.add_argument('w', type=int); ap.add_argument('h', type=int)
    ap.add_argument('--data', required=True, help='folder with decompressed *.bin')
    ap.add_argument('--mask', action='store_true')
    ap.add_argument('--planes-rb', type=int)
    a = ap.parse_args()
    files = sorted(glob.glob(os.path.join(a.data, '*.bin')))
    c = cell(a.sheet, a.x, a.y, a.w, a.h)
    t, off = tight(c[..., 3] > 0)
    print('tight silhouette', t.shape, 'at cell offset', off)
    if a.mask:
        for hit in search_mask(files, t):
            print('MASK', hit)
    if a.planes_rb:
        ys, xs = np.where(c[..., 3] > 0)
        crop = c[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
        for xoff in range(0, a.planes_rb * 8 - crop.shape[1] + 1):
            for hit in search_planes(files, crop, a.planes_rb, xoff):
                print('PLANE', xoff, hit)
