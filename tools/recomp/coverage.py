#!/usr/bin/env python3
"""coverage.py <unit...>: which bytes of each code file the control-flow discovery reached, plus
candidate entry points (pc-relative/absolute references into unreached bytes that decode cleanly)."""
import sys, os
sys.path.insert(0, os.path.dirname(__file__))
import recomp, m68k

proj = recomp.Project(sys.argv[1:])
recomp.discover(proj)
for n, u in proj.units.items():
    for start, data, fn in u.regions:
        cov = bytearray(len(data))
        for f in u.funcs.values():
            for a in f.addrs:
                i = u.ins[a]
                if start <= a < start + len(data):
                    for k in range(i.size_bytes):
                        if a - start + k < len(data): cov[a - start + k] = 1
        c = sum(cov)
        if not c: continue
        print(f'{n}:{fn} covered {c}/{len(data)} bytes ({100*c/len(data):.1f}%)')
        # uncovered gaps inside the covered span
        gaps = []; k = 0; last = max(i for i in range(len(data)) if cov[i])
        while k < last:
            if not cov[k]:
                j = k
                while j < last and not cov[j]: j += 1
                if j - k >= 16: gaps.append((k, j))
                k = j
            else: k += 1
        for a, b in gaps[:60]:
            print(f'   gap {start+a:06X}-{start+b:06X} ({b-a} bytes)  first: {data[a:a+8].hex()}')
