#!/usr/bin/env python3
"""dr.py <dis-file> <start> <end>  : print a hex address range from a linear disassembly dump"""
import sys
lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
for l in open(sys.argv[1]):
    try: a = int(l.split(':')[0], 16)
    except ValueError: continue
    if lo <= a < hi: print(l.rstrip())
