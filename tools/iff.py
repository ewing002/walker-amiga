"""Minimal IFF ILBM / ANIM (op5 vertical delta) decoder -> RGB frames."""
import struct

def chunks(d, off, end):
    while off + 8 <= end:
        cid = d[off:off+4]
        sz = struct.unpack('>I', d[off+4:off+8])[0]
        yield cid, off+8, sz
        off += 8 + sz + (sz & 1)

def unpack_byterun1(src, want):
    out = bytearray()
    i = 0
    n = len(src)
    while len(out) < want and i < n:
        b = src[i]; i += 1
        if b == 128:
            continue
        if b < 128:
            cnt = b + 1
            out += src[i:i+cnt]; i += cnt
        else:
            cnt = 257 - b
            if i >= n: break
            out += bytes([src[i]]) * cnt; i += 1
    return bytes(out)

class Anim:
    def __init__(self, data, start=0):
        d = data
        assert d[start:start+4] == b'FORM'
        total = struct.unpack('>I', d[start+4:start+8])[0]
        self.type = d[start+8:start+12]
        self.d = d
        self.body_end = start + 8 + total
        self.forms = []  # list of (off, size) of inner FORM ILBM
        if self.type == b'ANIM':
            for cid, o, sz in chunks(d, start+12, self.body_end):
                if cid == b'FORM':
                    self.forms.append((o-8, sz))
        elif self.type == b'ILBM':
            self.forms.append((start, total))
        self.bmhd = None
        self.cmap = None
        self.camg = 0

    def parse_form(self, off, size):
        d = self.d
        res = {}
        end = off + 8 + size
        for cid, o, sz in chunks(d, off+12, end):
            res[cid] = (o, sz)
        return res

    def frames(self):
        d = self.d
        planes = None   # list of two bitmaps for double buffering
        w = h = nplanes = 0
        cmap = None
        camg = 0
        masking = 0
        cur = 0
        out = []
        prev_bufs = []
        for idx, (foff, fsz) in enumerate(self.forms):
            c = self.parse_form(foff, fsz)
            if b'BMHD' in c:
                o, sz = c[b'BMHD']
                w, h, x, y, nplanes, masking, compression, pad, transp, xa, ya, pw, ph = \
                    struct.unpack('>HHhhBBBBHBBhh', d[o:o+20])
                self.bmhd = (w, h, nplanes, masking, compression)
            if b'CMAP' in c:
                o, sz = c[b'CMAP']
                cmap = [tuple(d[o+i:o+i+3]) for i in range(0, sz, 3)]
            if b'CAMG' in c:
                o, sz = c[b'CAMG']
                camg = struct.unpack('>I', d[o:o+4])[0]
            rowbytes = ((w + 15) // 16) * 2
            planesize = rowbytes * h
            if b'BODY' in c:
                o, sz = c[b'BODY']
                nsrc = nplanes + (1 if masking == 1 else 0)
                raw = d[o:o+sz]
                if compression == 1:
                    raw = unpack_byterun1(raw, planesize * nsrc)
                buf = bytearray(planesize * nplanes)
                # interleaved rows: for each row, for each plane
                pos = 0
                for row in range(h):
                    for p in range(nsrc):
                        seg = raw[pos:pos+rowbytes]; pos += rowbytes
                        if p < nplanes:
                            buf[p*planesize + row*rowbytes: p*planesize + row*rowbytes + rowbytes] = seg
                prev_bufs = [bytearray(buf), bytearray(buf)]
                cur = 0
                out.append((bytes(buf), w, h, nplanes, rowbytes, cmap, camg))
            elif b'DLTA' in c:
                o, sz = c[b'DLTA']
                anhd = c.get(b'ANHD')
                op = d[anhd[0]] if anhd else 5
                interleave = d[anhd[0]+6] if anhd else 0
                nbuf = 2 if interleave == 0 else interleave
                tgt = prev_bufs[cur % len(prev_bufs)]
                if op == 5:
                    apply_dlta5(tgt, d, o, sz, w, h, nplanes, rowbytes)
                elif op == 0:
                    pass
                out.append((bytes(tgt), w, h, nplanes, rowbytes, cmap, camg))
                cur += 1
        return out


def apply_dlta5(buf, d, o, sz, w, h, nplanes, rowbytes):
    planesize = rowbytes * h
    ptrs = struct.unpack('>16I', d[o:o+64])
    for p in range(nplanes):
        if ptrs[p] == 0:
            continue
        pos = o + ptrs[p]
        base = p * planesize
        for col in range(rowbytes):
            opcount = d[pos]; pos += 1
            row = 0
            for _ in range(opcount):
                op = d[pos]; pos += 1
                if op == 0:  # run
                    cnt = d[pos]; pos += 1
                    val = d[pos]; pos += 1
                    for _i in range(cnt):
                        buf[base + row*rowbytes + col] = val
                        row += 1
                elif op & 0x80:  # dump
                    cnt = op & 0x7f
                    for _i in range(cnt):
                        buf[base + row*rowbytes + col] = d[pos]; pos += 1
                        row += 1
                else:  # skip
                    row += op


def planar_to_rgb(buf, w, h, nplanes, rowbytes, cmap, camg=0):
    ham = bool(camg & 0x800)
    ehb = bool(camg & 0x80)
    planesize = rowbytes * h
    px = bytearray(w * h * 3)
    pal = list(cmap) if cmap else [(i*255//((1 << nplanes)-1),)*3 for i in range(1 << nplanes)]
    if len(pal) and max(max(c) for c in pal) < 16:
        pal = [(r*17, g*17, b*17) for r, g, b in pal]
    if ehb:
        pal = pal[:32] + [(r//2, g//2, b//2) for r, g, b in pal[:32]]
    while len(pal) < (1 << nplanes):
        pal.append((0, 0, 0))
    for y in range(h):
        ro = y * rowbytes
        # build index row
        idx = [0]*w
        for p in range(nplanes):
            po = p*planesize + ro
            bit = 1 << p
            for xb in range(rowbytes):
                byte = buf[po+xb]
                if not byte:
                    continue
                x0 = xb*8
                for k in range(8):
                    if byte & (0x80 >> k):
                        x = x0+k
                        if x < w:
                            idx[x] |= bit
        o = y*w*3
        if ham and nplanes in (6, 8):
            shift = 4 if nplanes == 6 else 2
            r = g = b = 0
            for x in range(w):
                v = idx[x]
                ctrl = v >> (nplanes-2)
                data = v & ((1 << (nplanes-2))-1)
                if ctrl == 0:
                    r, g, b = pal[data] if data < len(pal) else (0, 0, 0)
                elif ctrl == 1:
                    b = (data << shift) | (data >> (6-shift))
                elif ctrl == 2:
                    r = (data << shift) | (data >> (6-shift))
                else:
                    g = (data << shift) | (data >> (6-shift))
                px[o+x*3:o+x*3+3] = bytes((r, g, b))
        else:
            for x in range(w):
                c = pal[idx[x]] if idx[x] < len(pal) else (0, 0, 0)
                px[o+x*3:o+x*3+3] = bytes(c)
    return bytes(px)
