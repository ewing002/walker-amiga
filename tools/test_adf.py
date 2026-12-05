#!/usr/bin/env python3
"""Self-test of adf.py: packs a folder into OFS and FFS disk images (a minimal writer, files with extension
blocks and hash collisions included), reads them back and compares every byte.

    test_adf.py <folder with files>
"""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(__file__))
import adf

BS = adf.BLOCK


def checksum(b, idx):
    b = bytearray(b)
    struct.pack_into('>I', b, idx * 4, 0)
    s = sum(struct.unpack('>128I', bytes(b))) & 0xFFFFFFFF
    struct.pack_into('>I', b, idx * 4, (-s) & 0xFFFFFFFF)
    return bytes(b)


def hashname(n):
    h = len(n)
    for c in n.upper():
        h = (h * 13 + ord(c)) & 0x7FF
    return h % 72


def put_name(b, name):
    b[432] = len(name)
    b[433:433 + len(name)] = name.encode('latin-1')


def write_disk(files, ffs):
    """files: list of (name, bytes). Returns the image or None if they do not fit."""
    img = bytearray(adf.ADF_SIZE)
    free = [n for n in range(2, 1760) if n not in (880, 881)]
    img[0:4] = b'DOS' + bytes([1 if ffs else 0])
    root = bytearray(BS)
    struct.pack_into('>I', root, 0, adf.T_HEADER)
    struct.pack_into('>I', root, 12, 72)
    struct.pack_into('>i', root, 78 * 4, -1)
    struct.pack_into('>I', root, 79 * 4, 881)
    put_name(root, 'TEST')
    struct.pack_into('>i', root, 127 * 4, adf.ST_ROOT)
    table = [0] * 72
    for name, data in files:
        per = BS if ffs else BS - 24
        nd = max(1, -(-len(data) // per))
        need = nd + 1 + max(0, -(-nd // 72) - 1)
        if len(free) < need:
            return None
        hdr = free.pop(0)
        dblocks = [free.pop(0) for _ in range(nd)]
        exts = [free.pop(0) for _ in range(max(0, -(-nd // 72) - 1))]
        for i, db in enumerate(dblocks):
            chunk = data[i * per:(i + 1) * per]
            if ffs:
                img[db * BS:db * BS + len(chunk)] = chunk
            else:
                b = bytearray(BS)
                struct.pack_into('>5I', b, 0, adf.T_DATA, hdr, i + 1, len(chunk), dblocks[i + 1] if i + 1 < nd else 0)
                b[24:24 + len(chunk)] = chunk
                img[db * BS:(db + 1) * BS] = checksum(b, 5)
        groups = [dblocks[i:i + 72] for i in range(0, nd, 72)]
        chain = [hdr] + exts
        for gi, grp in enumerate(groups):
            b = bytearray(BS)
            own = chain[gi]
            struct.pack_into('>III', b, 0, adf.T_HEADER if gi == 0 else adf.T_LIST, own, len(grp))
            for i, db in enumerate(grp):
                struct.pack_into('>I', b, (77 - i) * 4, db)
            if gi == 0:
                struct.pack_into('>I', b, 16, dblocks[0])
                struct.pack_into('>I', b, 81 * 4, len(data))
                put_name(b, name)
                struct.pack_into('>I', b, 125 * 4, 880)
                hsh = hashname(name)
                struct.pack_into('>I', b, 124 * 4, table[hsh])     # chain: newest first
                table[hsh] = hdr
            else:
                struct.pack_into('>I', b, 125 * 4, hdr)
            struct.pack_into('>I', b, 126 * 4, chain[gi + 1] if gi + 1 < len(groups) else 0)
            struct.pack_into('>i', b, 127 * 4, adf.ST_FILE)
            img[own * BS:(own + 1) * BS] = checksum(b, 5)
    for i, v in enumerate(table):
        struct.pack_into('>I', root, (6 + i) * 4, v)
    img[880 * BS:881 * BS] = checksum(root, 5)
    return bytes(img)


def main():
    folder = sys.argv[1]
    files = []
    for n in sorted(os.listdir(folder)):
        p = os.path.join(folder, n)
        if os.path.isfile(p):
            files.append((n, open(p, 'rb').read()))
    files += [('Empty', b''), ('Exact512', bytes(range(256)) * 2), ('Big', os.urandom(72 * 512 * 3 + 77))]
    ok = True
    for ffs in (False, True):
        disks, cur = [], []
        for f in files:
            if write_disk(cur + [f], ffs) is None:
                disks.append(cur)
                cur = []
            cur.append(f)
        disks.append(cur)
        with tempfile.TemporaryDirectory() as t:
            paths = []
            for i, d in enumerate(disks):
                p = os.path.join(t, f'd{i}.adf')
                open(p, 'wb').write(write_disk(d, ffs))
                paths.append(p)
            out = os.path.join(t, 'out')
            adf.extract(out, paths, quiet=True)
            bad = [n for n, data in files if not os.path.exists(os.path.join(out, n)) or open(os.path.join(out, n), 'rb').read() != data]
            print(f'{"FFS" if ffs else "OFS"}: {len(disks)} disks, {len(files)} files, {"all identical" if not bad else "MISMATCH " + str(bad)}')
            ok = ok and not bad
    # error handling
    with tempfile.TemporaryDirectory() as t:
        p = os.path.join(t, 'x.adf')
        open(p, 'wb').write(bytes(adf.ADF_SIZE))
        try:
            adf.Adf(p)
            print('custom-format disk: NOT rejected'); ok = False
        except adf.AdfError as e:
            print('custom-format disk rejected:', e)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
