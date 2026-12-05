#!/usr/bin/env python3
"""Reads Amiga disk images (.adf, 880 KB, OFS / FFS file system) and extracts their files.

    adf.py extract <out_dir> <disk.adf> [more.adf ...]     files of all disks go into one folder
    adf.py list <disk.adf> [more.adf ...]

Only standard AmigaDOS disks can be read. Disks with a custom track format (many games use one) have no
file system to read; the tool says so instead of producing garbage.
"""
import os
import struct
import sys

BLOCK = 512
ADF_SIZE = 901120                      # 80 cylinders x 2 heads x 11 sectors x 512 bytes
ROOT = 880
T_HEADER, T_DATA, T_LIST = 2, 8, 16
ST_ROOT, ST_DIR, ST_FILE = 1, 2, -3


class AdfError(Exception):
    pass


class Adf:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.img = f.read()
        self.path = path
        if len(self.img) != ADF_SIZE:
            raise AdfError(f'{path}: {len(self.img)} bytes, an ADF is {ADF_SIZE}')
        tag = self.img[:3]
        if tag != b'DOS':
            raise AdfError(f'{path}: boot block is not "DOS" (a custom-format disk, no file system to read)')
        flags = self.img[3]
        self.ffs = bool(flags & 1)
        if self.long(ROOT, 0) != T_HEADER or self.slong(ROOT, 127) != ST_ROOT:
            raise AdfError(f'{path}: no valid root block (not an OFS/FFS disk)')

    def blk(self, n):
        if not 0 <= n < ADF_SIZE // BLOCK:
            raise AdfError(f'{self.path}: block {n} out of range')
        return self.img[n * BLOCK:(n + 1) * BLOCK]

    def long(self, n, i):
        return struct.unpack_from('>I', self.img, n * BLOCK + i * 4)[0]

    def slong(self, n, i):
        return struct.unpack_from('>i', self.img, n * BLOCK + i * 4)[0]

    def name(self, n):
        b = self.blk(n)
        ln = min(b[432], 30)
        return b[433:433 + ln].decode('latin-1')

    def entries(self, dirblock, prefix=''):
        """yields (path, header block) of every file below a directory block"""
        seen = set()
        for slot in range(72):
            h = self.long(dirblock, 6 + slot)
            while h:
                if h in seen:
                    raise AdfError(f'{self.path}: loop in directory chain')
                seen.add(h)
                sec = self.slong(h, 127)
                nm = prefix + self.name(h)
                if sec == ST_FILE:
                    yield nm, h
                elif sec == ST_DIR:
                    yield from self.entries(h, nm + '/')
                h = self.long(h, 124)          # next entry with the same hash

    def read_file(self, h):
        size = self.long(h, 81)
        out = bytearray()
        hdr = h
        guard = 0
        while hdr and len(out) < size:
            guard += 1
            if guard > 100000:
                raise AdfError(f'{self.path}: file block list does not end')
            count = self.long(hdr, 2)           # data blocks listed in this header / extension block
            for i in range(count):
                db = self.long(hdr, 77 - i)
                if self.ffs:
                    out += self.blk(db)
                else:
                    b = self.blk(db)
                    n = struct.unpack_from('>I', b, 12)[0]
                    out += b[24:24 + n]
            hdr = self.long(hdr, 126)           # extension block, 0 at the end
        if len(out) < size:
            raise AdfError(f'{self.path}: file is shorter than its size entry')
        return bytes(out[:size])

    def files(self):
        for path, h in self.entries(ROOT):
            yield path, self.read_file(h)


def extract(out_dir, adfs, quiet=False):
    """Files of all disks into one folder (path separators kept as sub-folders). Returns {name: path}."""
    os.makedirs(out_dir, exist_ok=True)
    got = {}
    for p in adfs:
        disk = Adf(p)
        for path, data in disk.files():
            dst = os.path.join(out_dir, *path.split('/'))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, 'wb') as f:
                f.write(data)
            got[path] = p
            if not quiet:
                print(f'  {os.path.basename(p)}: {path} ({len(data)} bytes)')
    return got


def main(argv):
    if len(argv) >= 4 and argv[1] == 'extract':
        extract(argv[2], argv[3:])
        return 0
    if len(argv) >= 3 and argv[1] == 'list':
        for p in argv[2:]:
            for path, h in Adf(p).entries(ROOT):
                print(f'{os.path.basename(p)}: {path}')
        return 0
    print(__doc__)
    return 1


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv))
    except AdfError as e:
        print('error:', e, file=sys.stderr)
        sys.exit(2)
