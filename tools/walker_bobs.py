#!/usr/bin/env python3
"""
Walker (DMA Design, 1993, Amiga) BOB sprite extractor.

BOB storage format (reverse engineered from nwalker.ppp blit routines,
see HANDOFF.md section 6):

    [plane 0][plane 1] ... [plane n-1][MASK]

every block is S = width_words * 2 * height bytes, no header, frames of a bank
follow each other back to back. Mask is shared by all planes.

Detector: for every plane-size S (and plane count n) mark offsets where
(plane0 | plane1 | ... ) & ~mask == 0 and mask coverage is 30%..98.5%,
then keep runs of >= 3 consecutive frames (frame stride (n+1)*S).
Geometry (width x height, with 2*w*h == S) is chosen by maximising the
horizontal+vertical connectedness of the mask. Finally the bank start is
fine-tuned by +-rowbytes so the masks do not touch the box edges (fixes the
"sprite wraps around" artefact).

Usage:
    python3 -I walker_bobs.py <decompressed.bin> [more.bin ...] --out OUTDIR
Outputs per bank: indexed PNG per frame (index 0 transparent), a sheet PNG,
an animated GIF, and OUTDIR/_manifest.txt.
"""
import argparse, os, sys
import numpy as np
from PIL import Image


def amiga(v):
    return (((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17)

# Palettes read from the reference sprite sheets the user supplied (exact 12-bit
# Amiga values). Index ORDER inside each set is a best guess (ascending ramp).
PAL_GREY = [amiga(x) for x in (0x000, 0x222, 0x333, 0x444, 0x556, 0x777, 0x999, 0xFFF)]
PAL_BLUE = [amiga(x) for x in (0x000, 0x11B, 0x228, 0x456, 0x25E, 0x47F, 0xF00, 0xFF0)]
# 16-entry palette written into every PNG: 0..7 grey set, 8..14 blue set, 15 = black
PAL16 = PAL_GREY + PAL_BLUE[1:] + [amiga(0x000)]


# ---------------------------------------------------------------- detection
def audio_mask(d, thresh=0.75, W=512):
    """Walker samples are 8-bit PCM quantised to 4 bits (low nibble 0)."""
    n = len(d) // W
    a = d[:n * W].reshape(n, W)
    pcm = ((a & 0x0F) == 0).mean(axis=1) > thresh
    m = np.zeros(len(d), bool)
    for i, v in enumerate(pcm):
        if v:
            m[i * W:(i + 1) * W] = True
    return m


def find_candidates(d, n, Smin=16, Smax=1600, minframes=3):
    N = len(d)
    cands = []
    for S in range(Smin, Smax + 1, 2):
        tot = (n + 1) * S
        if N < tot + 2:
            break
        L = N - tot
        acc = d[0:L + S].copy()
        for p in range(1, n):
            acc |= d[p * S:p * S + L + S]
        m = d[n * S:n * S + L + S]
        bad = ((acc & ~m) != 0).astype(np.int32)
        c = np.concatenate([[0], np.cumsum(bad)])
        viol = c[S:L + S] - c[0:L]
        mm = (m > 0).astype(np.int32)
        cm = np.concatenate([[0], np.cumsum(mm)])
        cover = cm[S:L + S] - cm[0:L]
        ok = (viol == 0) & (cover > S * 0.30) & (cover < S * 0.985)
        idx = np.flatnonzero(ok)
        if len(idx) == 0:
            continue
        s = np.zeros(N, bool); s[idx] = True
        seen = np.zeros(N, bool)
        for o in idx:
            if seen[o]:
                continue
            r = 0; x = int(o)
            while x < N and s[x]:
                seen[x] = True; r += 1; x += tot
            if r >= minframes:
                cands.append((int(o), S, n, r))
    return cands


def select_banks(d, nlist=(2, 3, 4)):
    amask = audio_mask(d)
    cands = []
    for n in nlist:
        cands += find_candidates(d, n)
    scored = []
    for o, S, n, r in cands:
        span = r * (n + 1) * S
        if span < 600 or amask[o:o + span].mean() > 0.4:
            continue
        scored.append((span, r, o, S, n))
    scored.sort(reverse=True)
    used = np.zeros(len(d), bool)
    chosen = []
    for span, r, o, S, n in scored:
        if used[o:o + span].mean() > 0.15:
            continue
        used[o:o + span] = True
        chosen.append((o, S, n, r))
    return sorted(chosen)


def factor_wh(S):
    out = []
    if S % 2:
        return out
    half = S // 2
    for w in range(1, 13):
        if half % w == 0 and 4 <= half // w <= 200:
            out.append((w, half // w))
    return out


def geom_score(d, o, S, n, w, h, frames=6):
    tot = (n + 1) * S; rb = w * 2
    sc = 0.0; cnt = 0
    for f in range(frames):
        b = o + f * tot
        if b + tot > len(d):
            break
        bits = np.unpackbits(d[b + n * S:b + (n + 1) * S].reshape(h, rb), axis=1)
        if bits.sum() == 0:
            continue
        sc += (bits[:-1] & bits[1:]).sum() / bits.sum() + (bits[:, :-1] & bits[:, 1:]).sum() / bits.sum()
        cnt += 1
    return sc / max(1, cnt)


def best_alignment(d, o, S, n, w, h, r):
    rb = w * 2; tot = (n + 1) * S
    best = (1e9, 0)
    for delta in range(-rb, rb + 1):
        edge = px = 0
        for f in range(min(r, 8)):
            b = o + delta + f * tot + n * S
            if b < 0 or b + S > len(d):
                continue
            m = np.unpackbits(d[b:b + S].reshape(h, rb), axis=1)
            edge += int(m[:, 0].sum() + m[:, -1].sum() + m[0].sum() + m[-1].sum())
            px += int(m.sum())
        if px and edge / px < best[0]:
            best = (edge / px, delta)
    return o + best[1]


def decode_frames(d, o, S, n, w, h, count):
    tot = (n + 1) * S; rb = w * 2; W = rb * 8
    out = []
    for f in range(count):
        b = o + f * tot
        if b + tot > len(d):
            break
        idx = np.zeros((h, W), np.uint8)
        for p in range(n):
            idx |= (np.unpackbits(d[b + p * S:b + (p + 1) * S].reshape(h, rb), axis=1) << p).astype(np.uint8)
        m = np.unpackbits(d[b + n * S:b + (n + 1) * S].reshape(h, rb), axis=1)
        idx = np.where(m > 0, idx, 0).astype(np.uint8)
        idx[(m > 0) & (idx == 0)] = 15          # colour 0 inside the mask -> opaque black
        out.append(idx)
    return out


# ------------------------------------------------------------------- output
def _palette_bytes():
    flat = []
    for c in PAL16:
        flat += list(c)
    return flat + [0, 0, 0] * (256 - len(PAL16))


def save_indexed(arr, path):
    im = Image.fromarray(arr, 'P'); im.putpalette(_palette_bytes())
    im.save(path, transparency=0)


def export(path, outdir, min_geom=0.8):
    d = np.frombuffer(open(path, 'rb').read(), dtype=np.uint8)
    tag = os.path.basename(path).replace('.bin', '').replace('.', '_')
    fdir = os.path.join(outdir, tag); os.makedirs(fdir, exist_ok=True)
    rows = []
    for o, S, n, r in select_banks(d):
        best = max(((geom_score(d, o, S, n, w, h), w, h) for w, h in factor_wh(S)), default=None)
        if best is None or best[0] < min_geom or n > 4:
            continue
        sc, w, h = best
        o = best_alignment(d, o, S, n, w, h, r)
        fr = decode_frames(d, o, S, n, w, h, r)
        if not fr:
            continue
        name = f'{o:06x}_{w * 16}x{h}_{len(fr)}db'
        bdir = os.path.join(fdir, name); os.makedirs(bdir, exist_ok=True)
        for i, a in enumerate(fr):
            save_indexed(a, os.path.join(bdir, f'{i:02d}.png'))
        cols = min(8, len(fr)); nrow = (len(fr) + cols - 1) // cols
        sh = np.zeros((nrow * (h + 1), cols * (w * 16 + 1)), np.uint8)
        for i, a in enumerate(fr):
            sh[(i // cols) * (h + 1):(i // cols) * (h + 1) + h, (i % cols) * (w * 16 + 1):(i % cols) * (w * 16 + 1) + w * 16] = a
        save_indexed(sh, os.path.join(fdir, name + '_sheet.png'))
        if len(fr) > 1:
            g = [Image.fromarray(a, 'P') for a in fr]
            for x in g:
                x.putpalette(_palette_bytes())
            g[0].save(os.path.join(fdir, name + '.gif'), save_all=True, append_images=g[1:],
                      duration=120, loop=0, transparency=0, disposal=2)
        rows.append((tag, o, S, n, w * 16, h, len(fr), round(sc, 2)))
    return rows


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('files', nargs='+')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    allrows = []
    for f in a.files:
        rows = export(f, a.out)
        print(f'{f}: {len(rows)} bank, {sum(r[6] for r in rows)} frame', flush=True)
        allrows += rows
    with open(os.path.join(a.out, '_manifest.txt'), 'w') as fh:
        fh.write('source;offset_hex;plane_bytes;planes;width;height;frames;geom_score\n')
        for r in allrows:
            fh.write(f'{r[0]};0x{r[1]:06x};{r[2]};{r[3]};{r[4]};{r[5]};{r[6]};{r[7]}\n')
    print('TOTAL', len(allrows), 'banks', sum(r[6] for r in allrows), 'frames')
