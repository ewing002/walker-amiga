#!/usr/bin/env python3
"""Linear 68000 disassembler (capstone).  dis68k.py <file> [start_hex] [end_hex] [--base HEX] [--skip HEX]
--skip: file offset where the code bytes begin (e.g. hunk header); --base: address of first code byte."""
import sys, argparse, capstone

ap = argparse.ArgumentParser()
ap.add_argument('file')
ap.add_argument('start', nargs='?', default='0')
ap.add_argument('end', nargs='?', default=None)
ap.add_argument('--base', default='0')
ap.add_argument('--skip', default='0')
a = ap.parse_args()
data = open(a.file, 'rb').read()[int(a.skip, 16):]
base = int(a.base, 16)
start = int(a.start, 16)
end = int(a.end, 16) if a.end else base + len(data)
md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_M68K_000 | capstone.CS_MODE_BIG_ENDIAN)
pc = start
while pc < end:
    off = pc - base
    chunk = data[off:off + 12]
    ins = next(md.disasm(chunk, pc), None)
    if ins is None:
        print(f'{pc:06x}: {chunk[:2].hex():<20} dc.w ${chunk[:2].hex()}')
        pc += 2
        continue
    print(f'{pc:06x}: {ins.bytes.hex():<20} {ins.mnemonic} {ins.op_str}')
    pc += ins.size
