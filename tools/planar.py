import numpy as np
from PIL import Image

def render_planes(data, off, w_px, h, nplanes, planesize=None, interleaved=False, pal=None):
    rowbytes = w_px // 8
    if planesize is None:
        planesize = rowbytes * h
    idx = np.zeros((h, w_px), dtype=np.uint16)
    for p in range(nplanes):
        plane = np.zeros((h, rowbytes), dtype=np.uint8)
        for y in range(h):
            if interleaved:
                s = off + (y * nplanes + p) * rowbytes
            else:
                s = off + p * planesize + y * rowbytes
            chunk = data[s:s+rowbytes]
            if len(chunk) < rowbytes:
                chunk = np.pad(chunk, (0, rowbytes - len(chunk)))
            plane[y] = chunk
        bits = np.unpackbits(plane, axis=1)[:, :w_px]
        idx |= (bits.astype(np.uint16) << p)
    if pal is None:
        n = 1 << nplanes
        pal = [(i*255//(n-1),)*3 for i in range(n)]
    palarr = np.array(pal, dtype=np.uint8)
    if len(palarr) < (1 << nplanes):
        palarr = np.vstack([palarr, np.zeros(((1 << nplanes)-len(palarr), 3), np.uint8)])
    return Image.fromarray(palarr[idx])

def amiga_pal(words):
    out = []
    for w in words:
        r = (w >> 8) & 0xF; g = (w >> 4) & 0xF; b = w & 0xF
        out.append((r*17, g*17, b*17))
    return out

def read_pal(data, off, n):
    ws = np.frombuffer(data[off:off+n*2], dtype='>u2')
    return amiga_pal(ws.tolist())
