#!/usr/bin/env python3
"""Differential test of the 68k->C instruction translation (development-time only).

Random 68000 instructions are translated by recomp.Gen into C, compiled into a harness and run from
random register states; the same instruction is executed by an independent reference CPU (unicorn /
QEMU M68000 model). Registers, condition codes and every written byte are compared.

  difftest.py [N] [seed]
"""
import os, sys, struct, random, subprocess
sys.path.insert(0, os.path.dirname(__file__))
import m68k, recomp
import numpy as np
import unicorn as U
from unicorn.m68k_const import *

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
OUT = os.path.join(ROOT, 'build', 'difftest')
CODE = 0x1000
GCC = r'C:\msys64\mingw64\bin\gcc.exe'

SKIP_OPS = {'bcc', 'bsr', 'dbcc', 'jsr', 'jmp', 'rts', 'rte', 'rtr', 'trap', 'trapv', 'stop', 'reset', 'illegal',
            'chk', 'move_to_sr', 'andi_sr', 'ori_sr', 'eori_sr', 'move_usp', 'move_from_sr', 'tas'}
UNDEF_NV = {'abcd', 'sbcd', 'nbcd'}


def pattern_mem():
    a = np.arange(1 << 24, dtype=np.uint64)
    return (((a * 2654435761) >> 16) & 0xFF).astype(np.uint8)


def pat(a):
    return ((a * 2654435761) >> 16) & 0xFF


def eff_addrs(i, regs):
    """effective addresses (32-bit, before any masking) touched by memory operands, from the initial regs"""
    R = {f'D{k}': regs[k] for k in range(8)}
    R.update({f'A{k}': regs[8 + k] for k in range(8)})
    out = []
    sz = i.sz or 2
    span = sz
    if i.op == 'movem':
        span = sz * bin((i.src if i.src.kind == 'reglist' else i.dst).val).count('1')
    for o in (i.src, i.dst):
        if o is None or not o.is_mem():
            continue
        x = lambda: (R[o.xreg] if o.xlong else m68k.s16(R[o.xreg] & 0xFFFF))
        k = o.kind
        if k == 'ind' or k == 'post': a = R[f'A{o.reg}']
        elif k == 'pre': a = R[f'A{o.reg}'] - span
        elif k == 'disp': a = R[f'A{o.reg}'] + o.disp
        elif k == 'idx': a = R[f'A{o.reg}'] + o.disp + x()
        elif k in ('absw', 'absl', 'pcdisp'): a = o.val
        elif k == 'pcidx': a = o.val + x()
        out.append((a & 0xFFFFFFFF if a >= 0 else a, span))
    return out


def gen_tests(n, rng):
    tests = []
    g = recomp.Gen(None, None)
    while len(tests) < n:
        code = bytes(rng.getrandbits(8) for _ in range(16))
        mem = lambda a, k: code[a - CODE:a - CODE + k] if 0 <= a - CODE and a - CODE + k <= 16 else None
        try:
            i = m68k.decode(mem, CODE)
        except m68k.DecodeError:
            continue
        if i.op in SKIP_OPS:
            continue
        ops = [o for o in (i.src, i.dst) if o is not None]
        if any(o.kind in ('idx', 'pcidx') for o in ops):
            # the reference (QEMU) honours 020 scale/full-format bits that a real 68000 ignores:
            # clear bits 8-10 of the extension words so both sides agree, then decode again
            code = bytearray(code)
            for k in range(2, 16, 2):
                code[k] &= 0xF8
            code = bytes(code)
            try:
                i = m68k.decode(mem, CODE)
            except m68k.DecodeError:
                continue
            if i.op in SKIP_OPS:
                continue
            ops = [o for o in (i.src, i.dst) if o is not None]
        if i.sz == 1 and any(o.kind in ('pre', 'post') and o.reg == 7 for o in ops):
            continue   # real 68000 steps A7 by 2 for bytes; the reference does not
        # trailer for the reference: move.w sr,$0F00.w (unicorn's SR register read misses lazy flags)
        n_ = i.size_bytes
        code = (code[:n_] + b'\x40\xF8\x0F\x00' + code[n_ + 4:])[:16]
        try:
            i = m68k.decode(mem, CODE)
        except m68k.DecodeError:
            continue

        g.tmp = 0
        L = g.ins(i, recomp.ALLF)
        if L is None:
            continue
        regs = [rng.getrandbits(32) if rng.random() < 0.6 else rng.choice([0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF,
                0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, rng.getrandbits(8)]) for _ in range(8)]
        # address registers inside RAM, mostly even
        regs += [0x40000 + (rng.getrandbits(15) & ~1) for _ in range(7)] + [0x60000 + (rng.getrandbits(12) & ~1)]
        ccr = rng.getrandbits(5)
        bad = False
        for a, span in eff_addrs(i, regs):
            if not (0x2000 <= a and a + span < 0x1000000) or (span > 1 and a & 1):
                bad = True
        if bad:
            continue
        tests.append((i, code, regs, ccr, L))
    return tests


def write_c(tests, path):
    with open(path, 'w') as f:
        f.write('#include "rt.h"\n')
        for n, (i, code, regs, ccr, L) in enumerate(tests):
            f.write(f'/* {i} */\nstatic void t{n}(void) {{ {" ".join(L)} }}\n')
        f.write('typedef void (*tf)(void);\nconst tf tests[] = {')
        f.write(','.join(f't{n}' for n in range(len(tests))))
        f.write('};\nconst unsigned ntests = %d;\n' % len(tests))


HARNESS = r'''
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void (*tf)(void);
extern const tf tests[]; extern const unsigned ntests;
volatile int rt_irq_pending; int trapped;
static uint32_t wlog[4096]; static int nw;
void rt_test_log(uint32_t a, int n) { for (int k = 0; k < n && nw < 4096; k++) wlog[nw++] = (a + k) & 0xFFFFFF; }
uint32_t hw_read8(uint32_t a) { return MEM[a]; }
uint32_t hw_read16(uint32_t a) { return (MEM[a] << 8) | MEM[a + 1]; }
void hw_write8(uint32_t a, uint32_t v) { MEM[a] = v; }
void hw_write16(uint32_t a, uint32_t v) { MEM[a] = v >> 8; MEM[a + 1] = v; }
void rt_poll(void) {}
void rt_trap(int n, uint32_t r) { (void)n; (void)r; trapped = 1; }
void rt_rte(void) {} void rt_stop(void) {} void rt_reset(void) {}
static uint8_t pat(uint32_t a) { return (uint8_t)(((uint64_t)a * 2654435761u) >> 16); }
int main(int argc, char **argv)
{
    MEM = malloc(1 << 24);
    for (uint32_t a = 0; a < (1u << 24); a++) MEM[a] = pat(a);
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    for (unsigned t = 0; t < ntests; t++) {
        uint32_t st[17]; uint8_t code[16];
        if (fread(st, 4, 17, in) != 17 || fread(code, 1, 16, in) != 16) return 1;
        memcpy(MEM + 0x1000, code, 16);
        D0 = st[0]; D1 = st[1]; D2 = st[2]; D3 = st[3]; D4 = st[4]; D5 = st[5]; D6 = st[6]; D7 = st[7];
        A0 = st[8]; A1 = st[9]; A2 = st[10]; A3 = st[11]; A4 = st[12]; A5 = st[13]; A6 = st[14]; A7 = st[15];
        rt_set_sr(0x2700 | st[16]); nw = 0; trapped = 0;
        tests[t]();
        uint32_t r[19] = { D0, D1, D2, D3, D4, D5, D6, D7, A0, A1, A2, A3, A4, A5, A6, A7, rt_get_sr() & 0x1F, (uint32_t)trapped, (uint32_t)nw };
        fwrite(r, 4, 19, out);
        for (int k = 0; k < nw; k++) { uint32_t w[2] = { wlog[k], MEM[wlog[k]] }; fwrite(w, 4, 2, out); }
        for (int k = 0; k < nw; k++) MEM[wlog[k]] = pat(wlog[k]);
        for (int k = 0; k < 16; k++) MEM[0x1000 + k] = pat(0x1000 + k);
    }
    fclose(out);
    return 0;
}
'''


def run_c(tests):
    os.makedirs(OUT, exist_ok=True)
    write_c(tests, os.path.join(OUT, 'tests_gen.c'))
    open(os.path.join(OUT, 'harness.c'), 'w').write(HARNESS)
    exe = os.path.join(OUT, 'difftest.exe')
    src = [os.path.join(OUT, 'harness.c'), os.path.join(OUT, 'tests_gen.c'), os.path.join(ROOT, 'src', 'rt', 'cpu.c')]
    env = dict(os.environ, PATH=r'C:\msys64\mingw64\bin;' + os.environ['PATH'])
    subprocess.check_call([GCC, '-O1', '-w', '-DRT_TEST', '-DHW_BASE=0x2000000u', '-I' + os.path.join(ROOT, 'src', 'rt'),
                           '-o', exe] + src, env=env)
    with open(os.path.join(OUT, 'in.bin'), 'wb') as f:
        for i, code, regs, ccr, L in tests:
            f.write(struct.pack('<17I', *regs, ccr) + code)
    subprocess.check_call([exe, os.path.join(OUT, 'in.bin'), os.path.join(OUT, 'out.bin')], env=env)
    res = []
    with open(os.path.join(OUT, 'out.bin'), 'rb') as f:
        for _ in tests:
            r = struct.unpack('<19I', f.read(76))
            w = {}
            for _ in range(r[18]):
                a, v = struct.unpack('<2I', f.read(8))
                w[a] = v
            res.append((list(r[:16]), r[16], r[17], w))
    return res


REGS = [UC_M68K_REG_D0 + k for k in range(8)] + [UC_M68K_REG_A0 + k for k in range(8)]


def run_ref(tests, mem, on_result=None):
    state = {}

    def on_write(uc_, access, addr, size, value, ud):
        for k in range(size):
            state['w'].add(addr + k)
        if size > 1 and addr & 1:
            state['odd'] = True

    def on_read(uc_, access, addr, size, value, ud):
        if size > 1 and addr & 1 and addr >= 0x2000:
            state['odd'] = True

    def on_intr(uc_, intno, ud):
        state['trap'] = True
        uc_.emu_stop()

    def make():
        uc = U.Uc(U.UC_ARCH_M68K, U.UC_MODE_BIG_ENDIAN)
        uc.ctl_set_cpu_model(UC_CPU_M68K_M68000)
        uc.mem_map(0, 1 << 24)
        uc.mem_write(0, mem.tobytes())
        uc.hook_add(U.UC_HOOK_MEM_WRITE, on_write)
        uc.hook_add(U.UC_HOOK_MEM_READ, on_read)
        uc.hook_add(U.UC_HOOK_INTR, on_intr)

        def on_unmapped(uc_, access, addr, size, value, ud):
            state['unmapped'] = True
            base = addr & ~0xFFF
            for pg in (base, (addr + size - 1) & ~0xFFF):
                try:
                    uc_.mem_map(pg, 0x1000)
                except U.UcError:
                    pass
            return True
        uc.hook_add(U.UC_HOOK_MEM_UNMAPPED, on_unmapped)
        return uc

    uc = make()
    out = []
    for i, code, regs, ccr, L in tests:
        state.update(w=set(), odd=False, trap=False, unmapped=False)
        uc.mem_write(CODE, code)
        uc.reg_write(UC_M68K_REG_SR, 0x2700 | ccr)   # first: changing S would swap A7
        for r, v in zip(REGS, regs):
            uc.reg_write(r, v)
        uc.reg_write(UC_M68K_REG_PC, CODE)
        err = None
        try:
            uc.emu_start(CODE, CODE + i.size_bytes + 4, timeout=20000)
        except U.UcError as e:
            err = str(e)
        pc = uc.reg_read(UC_M68K_REG_PC)
        rr = [uc.reg_read(r) & 0xFFFFFFFF for r in REGS]
        sr = uc.mem_read(0xF01, 1)[0] & 0x1F
        state['w'].discard(0xF00); state['w'].discard(0xF01)
        w = {a: uc.mem_read(a, 1)[0] for a in state['w'] if a < (1 << 24)}
        skip = err or state['trap'] or state['odd'] or state['unmapped'] or pc != CODE + i.size_bytes + 4 or any(a >= (1 << 24) for a in state['w'])
        uc.mem_write(0xF00, mem[0xF00:0xF02].tobytes())
        out.append((rr, sr, w, skip))
        if on_result:
            on_result(len(out) - 1, out[-1])
            if err or state['trap'] or state['unmapped']:
                return out     # the reference is unreliable after a fault: let a fresh process continue
        # restore memory
        for a in state['w']:
            if a < (1 << 24):
                uc.mem_write(a, bytes([mem[a]]))
        uc.mem_write(CODE, mem[CODE:CODE + 16].tobytes())
        if err:
            uc = make()       # the reference does not recover cleanly from faults
        elif skip:
            # exceptions push frames and read vectors without write hooks: restore those areas
            uc.mem_write(0, mem[0:0x400].tobytes())
            uc.mem_write(0x5F000, mem[0x5F000:0x62000].tobytes())
    return out


def ref_worker():
    """child process: python difftest.py --ref <in.pkl> <out.pkl-prefix> <start>"""
    import pickle
    tests = pickle.load(open(sys.argv[2], 'rb'))
    start = int(sys.argv[4])
    mem = pattern_mem()
    res_path = sys.argv[3]
    f = open(res_path, 'ab')
    # results are flushed after every test, so a native crash loses only the current test
    def cb(k, r):
        pickle.dump((start + k, r), f)
        f.flush()
    run_ref(tests[start:], mem, cb)
    f.close()


def run_ref_isolated(tests):
    import pickle
    os.makedirs(OUT, exist_ok=True)
    tp = os.path.join(OUT, 'tests.pkl'); rp = os.path.join(OUT, 'ref.pkl')
    pickle.dump([(i, c, r, cc, None) for i, c, r, cc, L in tests], open(tp, 'wb'))
    if os.path.exists(rp): os.remove(rp)
    start = 0
    crashed = set()
    while start < len(tests):
        rc = subprocess.call([sys.executable, '-I', os.path.abspath(__file__), '--ref', tp, rp, str(start)])
        done = {}
        if os.path.exists(rp):
            with open(rp, 'rb') as f:
                while True:
                    try:
                        k, r = pickle.load(f)
                        done[k] = r
                    except EOFError:
                        break
        nxt = max(done) + 1 if done else start
        if nxt >= len(tests):
            break
        if rc == 0:
            start = nxt               # child stopped on purpose after a fault
            continue
        crashed.add(nxt)          # the test being executed when the child died
        start = nxt + 1
    out = []
    for k in range(len(tests)):
        out.append(done.get(k, ([0] * 16, 0, {}, True)))
    print(f'reference crashed on {len(crashed)} tests: ' + ', '.join(str(tests[k][0]) for k in sorted(crashed)[:10]))
    return out


def known_ref_deviation(i):
    """cases where the reference is known to differ from a real 68000 (checked separately):
    - memory-form ASR/LSR are swapped and memory ASL gets V wrong in this QEMU version
    - BCD on invalid digits (valid range verified exhaustively by tools/bcdtest.c)
    - MOVEM reg->-(An) with An in the list: 68000 stores the initial An, QEMU the 68020 value"""
    if i.op in ('asl', 'asr', 'lsl', 'lsr') and i.dst.kind != 'D':
        return True
    if i.op in ('abcd', 'sbcd', 'nbcd'):
        return True
    if i.op == 'movem' and i.extra.get('dir') == 'r2m' and i.dst.kind == 'pre' and (i.src.val >> (7 - i.dst.reg)) & 1:
        return True
    return False


def main():
    if sys.argv[1:2] == ['--ref']:
        return ref_worker()
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 5000
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    rng = random.Random(seed)
    tests = gen_tests(n, rng)
    print(f'{len(tests)} tests generated')
    cres = run_c(tests)
    rres = run_ref_isolated(tests)
    fails = {}
    known = {}
    ok = skipped = 0
    for (i, code, regs, ccr, L), (cr, csr, ctrap, cw), (rr, rsr, rw, skip) in zip(tests, cres, rres):
        if skip or ctrap:
            skipped += 1
            continue
        fm = 0x1F
        if i.op in UNDEF_NV: fm &= ~0x0A
        if i.op in ('divu', 'divs') and (rsr & 2): fm = 0x13 & ~0x0C | 0x01   # overflow: N,Z undefined
        probs = []
        for k in range(16):
            if cr[k] != rr[k]:
                probs.append(f'{"DA"[k // 8]}{k % 8}: c={cr[k]:08x} ref={rr[k]:08x}')
        if (csr & fm) != (rsr & fm):
            probs.append(f'ccr c={csr:05b} ref={rsr:05b} (XNZVC, init {ccr:05b})')
        cwd = {a: v for a, v in cw.items() if a not in range(CODE, CODE + 16) or True}
        if set(cw) != set(rw) or any(cw[a] != rw[a] for a in rw if a in cw):
            probs.append(f'mem c={sorted((hex(a), v) for a, v in cw.items())[:6]} ref={sorted((hex(a), v) for a, v in rw.items())[:6]}')
        if probs and known_ref_deviation(i):
            known[i.op] = known.get(i.op, 0) + 1
            continue
        if probs:
            key = i.op + '.' + str(i.sz)
            fails.setdefault(key, []).append((str(i), regs, ccr, probs, L))
        else:
            ok += 1
    print(f'ok={ok} skipped={skipped} failing={sum(len(v) for v in fails.values())}')
    print('known reference (QEMU) deviations, not counted:', known)
    for k, v in sorted(fails.items(), key=lambda kv: -len(kv[1])):
        print(f'--- {k}: {len(v)} failures')
        for s, regs, ccr, probs, L in v[:2]:
            print('   ', s, '|', '; '.join(probs))
            print('      regs', ' '.join(f'{r:08x}' for r in regs[:8]), 'ccr', f'{ccr:05b}')
            print('      C:', ' '.join(L)[:300])


if __name__ == '__main__':
    main()
