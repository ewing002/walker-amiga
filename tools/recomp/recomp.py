#!/usr/bin/env python3
"""Walker static recompiler: 68000 machine code -> C (run once at development time).

  recomp.py --out gen gm gameover logo

Units: 'gm' (gmanager, always resident) and swappable modules (loaded at the same addresses).
Each unit becomes gen/<unit>.c with one C function per 68k subroutine, plus a dispatch table.
Calls inside a unit or into gm are direct C calls; calls into swappable module space from gm
and all computed calls go through rt_call()/rt_jump() (address -> function lookup).
"""
import argparse, os, sys, collections
sys.path.insert(0, os.path.dirname(__file__))
import m68k
from m68k import Op, Ins, DecodeError
import layout

ALLF = frozenset('XNZVC')
NZVC = frozenset('NZVC')
XNZVC = ALLF
NONE = frozenset()
CC_USES = [NONE, NONE, frozenset('CZ'), frozenset('CZ'), frozenset('C'), frozenset('C'), frozenset('Z'), frozenset('Z'),
           frozenset('V'), frozenset('V'), frozenset('N'), frozenset('N'), frozenset('NV'), frozenset('NV'),
           frozenset('NVZ'), frozenset('NVZ')]
CC_C = ['1', '0', '(!fC && !fZ)', '(fC || fZ)', '(!fC)', '(fC)', '(!fZ)', '(fZ)', '(!fV)', '(fV)', '(!fN)', '(fN)',
        '(fN == fV)', '(fN != fV)', '(!fZ && fN == fV)', '(fZ || fN != fV)']
MASK = {1: '0xFFu', 2: '0xFFFFu', 4: '0xFFFFFFFFu'}
BITS = {1: 8, 2: 16, 4: 32}
SFX = {1: 'B', 2: 'W', 4: 'L'}


# ----------------------------------------------------------------------------------------------
class Unit:
    def __init__(self, name):
        self.name = name
        self.regions = []            # (start, bytes, file)
        for fn, addr in layout.module_regions(name):
            data = open(os.path.join(layout.RAW, fn + '.bin'), 'rb').read()
            self.regions.append((addr, data, fn))
        self.entries = set()         # function entry addresses
        self.weak = set()            # candidate entries (dropped if they do not decode cleanly)
        self.funcs = {}              # entry -> Func
        self.ins = {}                # addr -> Ins | DecodeError

    def owns(self, a):
        return any(s <= a < s + len(d) for s, d, _ in self.regions)

    def read(self, a, n):
        for s, d, _ in self.regions:
            if s <= a and a + n <= s + len(d):
                return d[a - s:a - s + n]
        return None

    def region_name(self, a):
        for s, d, fn in self.regions:
            if s <= a < s + len(d):
                return f'{fn}+0x{a - s:x}'
        return '?'

    def decode(self, a):
        if a not in self.ins:
            if a & 1:
                self.ins[a] = DecodeError('odd address')
            else:
                try:
                    self.ins[a] = m68k.decode(self.read, a)
                except DecodeError as e:
                    self.ins[a] = e
        return self.ins[a]


class Project:
    def __init__(self, names):
        self.gm = Unit('gm')
        self.units = {'gm': self.gm}
        for n in names:
            if n != 'gm':
                self.units[n] = Unit(n)
        for n in list(self.units):
            for par in layout.PARENTS.get(n, []):
                if par not in self.units:
                    self.units[par] = Unit(par)
        for n, u in self.units.items():
            u.entries.update(layout.ENTRIES.get(n, []))
        self.log = []
        self.pending = []

    def owner(self, from_unit, a):
        """unit that owns address a as seen from from_unit (own module first, then gm)."""
        if from_unit.owns(a):
            return from_unit
        for par in layout.PARENTS.get(from_unit.name, []):
            if self.units[par].owns(a):
                return self.units[par]
        if self.gm.owns(a):
            return self.gm
        return None


# ----------------------------------------------------------------------------------------------
class Func:
    def __init__(self, unit, entry):
        self.unit, self.entry = unit, entry
        self.addrs = []              # instruction addresses (sorted)
        self.labels = set()
        self.bad = None              # (addr, error) when flow hit undecodable bytes
        self.suspicious = None       # reason why a guessed entry looks like data


def const_regs_step(ins, regs):
    """very small forward constant propagation on address registers (and data regs for moveq/move #)."""
    o, s, d = ins.op, ins.src, ins.dst

    def addr_of(op):
        if op.kind in ('absw', 'absl', 'pcdisp'):
            return op.val
        if op.kind == 'pcidx' and op.xreg in regs:
            x = regs[op.xreg]
            if not op.xlong:
                x = m68k.s16(x & 0xFFFF)
            return (op.val + x) & 0xFFFFFFFF
        if op.kind == 'ind' and f'A{op.reg}' in regs:
            return regs[f'A{op.reg}']
        if op.kind == 'disp' and f'A{op.reg}' in regs:
            return (regs[f'A{op.reg}'] + op.disp) & 0xFFFFFFFF
        return None

    def kill(op):
        if op is None:
            return
        if op.kind in ('D', 'A'):
            regs.pop(f'{op.kind}{op.reg}', None)
            if op.kind == 'A':
                regs.pop(f'B{op.reg}', None)
        if op.kind in ('post', 'pre'):
            regs.pop(f'A{op.reg}', None)
            regs.pop(f'B{op.reg}', None)

    # "An = known base + unknown index" (e.g. lea table(pc),a0 / adda.w d0,a0 / jmp (a0))
    if o in ('adda', 'add') and d is not None and d.kind == 'A' and s.kind != 'imm' and f'A{d.reg}' in regs:
        regs[f'B{d.reg}'] = regs.pop(f'A{d.reg}')
        return

    if o == 'lea':
        a = addr_of(s)
        regs.pop(f'B{d.reg}', None)
        if a is not None:
            regs[f'A{d.reg}'] = a
        else:
            regs.pop(f'A{d.reg}', None)
        return
    if o in ('movea', 'move', 'moveq') and d.kind in ('A', 'D') and ins.sz == 4 or o == 'moveq':
        if s.kind == 'imm':
            regs[f'{d.kind}{d.reg}'] = s.val
            return
        if s.kind in ('A', 'D') and f'{s.kind}{s.reg}' in regs:
            regs[f'{d.kind}{d.reg}'] = regs[f'{s.kind}{s.reg}']
            return
    if o in ('movem',):
        if ins.extra['dir'] == 'm2r':
            for k, r in m68k.regs_of_mask(ins.dst.val, False):
                regs.pop(f'{k}{r}', None)
        kill(s); kill(d)
        return
    if o in ('exg',):
        a, b = f'{s.kind}{s.reg}', f'{d.kind}{d.reg}'
        va, vb = regs.pop(a, None), regs.pop(b, None)
        if vb is not None: regs[a] = vb
        if va is not None: regs[b] = va
        return
    if o in ('bsr', 'jsr', 'trap'):
        regs.clear()
        return
    kill(s); kill(d)


def scan_code_pointers(proj: Project):
    """Data tables that hold routine addresses (e.g. a level's object-type table: init/update routine
    offsets from the module base). Any 32-bit value in a unit's files that, as an absolute address or as
    an offset from the unit's first file, lands right after an rts/rte in the unit's own memory is taken
    as a guessed entry point (validated like all guessed entries)."""
    for u in proj.units.values():
        if not u.regions:
            continue
        base, first, _ = u.regions[0]
        n = 0
        for start, data, fn in u.regions:
            for o in range(0, len(data) - 3, 2):
                v = int.from_bytes(data[o:o + 4], 'big')
                for t in (v, base + v if 0 < v < len(first) else None):
                    if t is None or t & 1 or not u.owns(t):
                        continue
                    prev = u.read(t - 2, 2)
                    if (prev in (bytes.fromhex('4e75'), bytes.fromhex('4e73')) or (u.name.startswith('nwlev') and v >= 0x400)) and t not in u.entries:
                        u.weak.add(t)
                        n += 1
        if u.name.startswith('nwlev') and os.environ.get('RECOMP_NOSWEEP') is None:
            # level code is reached through object tables built at run time: also guess every address
            # right after an rts/rte (validated like the other guesses)
            m = 0
            for start, data, fn in u.regions:
                for o in range(2, len(data) - 3, 2):
                    if data[o - 2:o] in (b'Nu', b'Ns'):
                        t = start + o
                        if t not in u.entries and u.owns(t):
                            u.weak.add(t)
                            m += 1
            proj.log.append(f'{u.name}: {m} post-rts guesses')
        proj.log.append(f'{u.name}: {n} routine pointers found in data tables')


def discover(proj: Project):
    """fixpoint over all units: find functions, their instructions and call targets.
    Weak (guessed) entries are explored first in isolation; only if their flow decodes cleanly and
    looks like code are they and the entries they reference committed."""
    changed = True
    rejected = set()
    while changed:
        changed = False
        for u in list(proj.units.values()):
            for e in sorted(u.entries | u.weak):
                if e in u.funcs or (u.name, e) in rejected:
                    continue
                weak = e not in u.entries
                proj.pending = []
                f = explore(proj, u, e)
                if weak and (f.bad or f.suspicious):
                    u.weak.discard(e)
                    rejected.add((u.name, e))
                    proj.log.append(f'{u.name}: rejected guessed entry {e:06X} ({f.bad[1] if f.bad else f.suspicious})')
                    continue
                for ow, t, w in proj.pending:
                    if t not in ow.entries and (ow.name, t) not in rejected:
                        (ow.weak if w else ow.entries).add(t)
                u.funcs[e] = f
                u.entries.add(e)
                changed = True


def is_runtime_slot(proj, u, target):
    """a call target that is all zeros in the file: a slot the game fills at run time (e.g. a
    jmp-table to engine routines written into the level file) -> leave it to run-time dispatch"""
    ow = proj.owner(u, target)
    return ow is not None and ow.read(target, 4) == bytes(4)


def add_entry(proj, u, target, weak=False, why=''):
    ow = proj.owner(u, target)
    if ow is None or is_runtime_slot(proj, u, target):
        return None
    proj.pending.append((ow, target, weak))
    return ow


def jump_table(u, i, regs):
    """jmp d(An,Xn) / jmp d(pc,Xn) whose base is a known constant pointing at a run of bra.w (or
    jmp.l) slots -> list of slot addresses."""
    s = i.src
    if s.kind == 'idx' and f'A{s.reg}' in regs:
        base = (regs[f'A{s.reg}'] + s.disp) & 0xFFFFFFFF
    elif s.kind == 'pcidx':
        base = s.val
    elif s.kind == 'ind' and f'B{s.reg}' in regs:
        base = regs[f'B{s.reg}']
    else:
        return None

    def word(a):
        w = u.read(a, 2)
        return None if w is None else (w[0] << 8) | w[1]

    def kind_at(a):      # slot formats: bra.w x | jmp x.l | bsr.w x + rts
        w = word(a)
        if w == 0x6000: return 'bra', 4
        if w == 0x4EF9: return 'jmp', 6
        if w == 0x6100 and word(a + 4) == 0x4E75: return 'bsr', 6
        return None, 0
    k0, stride = kind_at(base)
    if not stride:
        return None
    slots = []
    a = base
    while len(slots) < 256 and kind_at(a)[0] == k0:
        slots.append(a)
        a += stride
    return slots if len(slots) >= 2 else None


def offset_table(u, prev, i):
    """move.w T(pc,Dx.w),Dy ; jmp B(pc,Dy.w)  ->  targets B + (int16)T[k]"""
    s = i.src
    if prev is None or s.kind != 'pcidx' or not s.xreg.startswith('D'):
        return None
    ps = prev.src
    if not (prev.op == 'move' and prev.sz == 2 and ps is not None and ps.kind == 'pcidx'
            and prev.dst.kind == 'D' and f'D{prev.dst.reg}' == s.xreg):
        return None
    T, B = ps.val, s.val
    n = (B - T) // 2 if T < B and B - T <= 512 else 64
    targets = []
    for k in range(n):
        w = u.read(T + 2 * k, 2)
        if w is None:
            break
        t = (B + m68k.s16((w[0] << 8) | w[1])) & 0xFFFFFFFF
        if t & 1 or not u.owns(t) or isinstance(u.decode(t), DecodeError):
            if n == 64:
                break
            continue
        targets.append(t)
    return sorted(set(targets)) or None


def explore(proj, u, entry):
    f = Func(u, entry)
    seen = set()
    work = [(entry, {})]
    while work:
        a, regs = work.pop()
        prev = None
        while True:
            if a in seen:
                break
            if not u.owns(a):
                f.bad = f.bad or (a, 'flow leaves unit')
                break
            i = u.decode(a)
            if isinstance(i, DecodeError):
                f.bad = f.bad or (a, str(i))
                seen.add(a)
                break
            seen.add(a)
            o = i.op
            if not f.suspicious:
                raw = u.read(a, 2)
                if raw == bytes(2):
                    f.suspicious = f'zero word at {a:06X}'
                elif o in ('illegal', 'reset', 'stop', 'trapv', 'chk', 'abcd', 'sbcd', 'nbcd', 'movep', 'rtr'):
                    f.suspicious = f'{o} at {a:06X}'
            if o == 'bsr':
                add_entry(proj, u, i.target)
            elif o in ('jsr', 'jmp', 'pea'):
                t = None
                s = i.src
                if s.kind in ('absw', 'absl', 'pcdisp'):
                    t = s.val
                elif s.kind in ('ind', 'disp') and f'A{s.reg}' in regs:
                    t = (regs[f'A{s.reg}'] + (s.disp if s.kind == 'disp' else 0)) & 0xFFFFFFFF
                elif s.kind == 'pcidx' and s.xreg in regs:
                    x = regs[s.xreg] if s.xlong else m68k.s16(regs[s.xreg] & 0xFFFF)
                    t = (s.val + x) & 0xFFFFFFFF
                if t is not None:
                    i.extra['const_target'] = t
                    if o == 'jsr':
                        add_entry(proj, u, t)
                    elif o == 'pea':
                        add_entry(proj, u, t, weak=True)
            elif o == 'move' and i.sz == 4 and i.src.kind == 'A' and f'A{i.src.reg}' in regs                     and i.dst.is_mem() and not (i.dst.kind in ('absw', 'absl') and i.dst.val < 0x100):
                # code pointer stored to memory (callback / service table) -> candidate entry
                v = regs[f'A{i.src.reg}']
                if proj.owner(u, v) is not None and add_entry(proj, u, v, weak=True):
                    i.extra['code_ptr'] = v
            if o == 'move' and i.sz == 4 and i.dst.kind in ('absw', 'absl') and i.dst.val < 0x100:
                # exception vector install
                v = None
                if i.src.kind == 'A' and f'A{i.src.reg}' in regs:
                    v = regs[f'A{i.src.reg}']
                elif i.src.kind == 'imm':
                    v = i.src.val
                if v is not None and add_entry(proj, u, v):
                    i.extra['vector'] = (i.dst.val, v)
            const_regs_step(i, regs)
            before, prev = prev, i
            if o in ('rts', 'rte', 'rtr', 'illegal', 'stop' if False else '_'):
                break
            if o in ('bcc', 'jmp') and is_runtime_slot(proj, u, i.target if o == 'bcc' else (i.extra.get('const_target') or 0)):
                i.extra['slot'] = True
                if o == 'jmp' or i.cc == 0:
                    break
            if o == 'bcc' and not i.extra.get('slot'):
                if i.cc == 0:
                    a = i.target
                    continue
                if i.cc == 1:
                    break
                work.append((i.target, dict(regs)))
            elif o == 'bcc' and i.extra.get('slot'):
                pass
            elif o == 'dbcc':
                work.append((i.target, dict(regs)))
            elif o == 'jmp':
                t = i.extra.get('const_target')
                if t is None:
                    tab = jump_table(u, i, regs) or offset_table(u, before, i)
                    if tab:
                        i.extra['jtab'] = tab
                        for slot in tab:
                            work.append((slot, dict(regs)))
                    break
                if proj.owner(u, t) is u:
                    a = t
                    continue
                add_entry(proj, u, t)
                break
            a = i.next
    f.addrs = sorted(seen - {x for x in seen if isinstance(u.ins.get(x), DecodeError)})
    return f


# ----------------------------------------------------------------------------------------------
def flag_effects(i: Ins):
    """(uses, defs) of condition flags"""
    o = i.op
    if o in ('move', 'moveq', 'tst', 'clr', 'and', 'or', 'eor', 'not', 'mulu', 'muls', 'swap', 'ext', 'tas', 'chk'):
        return NONE, NZVC
    if o in ('add', 'sub', 'addq', 'subq'):
        if i.dst.kind == 'A':
            return NONE, NONE
        return NONE, XNZVC
    if o == 'neg':
        return NONE, XNZVC
    if o in ('addx', 'subx', 'negx'):
        return frozenset('XZ'), XNZVC
    if o in ('cmp', 'cmpa', 'cmpm', 'divu', 'divs'):
        return NONE, NZVC
    if o in ('btst', 'bchg', 'bclr', 'bset'):
        return NONE, frozenset('Z')
    if o in ('asl', 'asr', 'lsl', 'lsr'):
        return (frozenset('X') if i.src.kind == 'D' else NONE), XNZVC
    if o in ('rol', 'ror'):
        return NONE, NZVC
    if o in ('roxl', 'roxr'):
        return frozenset('X'), XNZVC
    if o in ('abcd', 'sbcd', 'nbcd'):
        return frozenset('XZ'), XNZVC
    if o in ('andi_ccr', 'ori_ccr', 'eori_ccr', 'andi_sr', 'ori_sr', 'eori_sr'):
        return ALLF, ALLF
    if o in ('move_to_ccr', 'move_to_sr', 'rtr'):
        return NONE, ALLF
    if o in ('move_from_sr',):
        return ALLF, NONE
    if o in ('bcc', 'scc', 'dbcc'):
        return CC_USES[i.cc], NONE
    if o in ('bsr', 'jsr', 'trap', 'stop', 'reset', 'rts', 'rte', 'jmp', 'illegal', 'trapv'):
        return ALLF, ALLF
    return NONE, NONE


ENTRY_LIVE = {}   # (unit name, entry) -> flags live at function entry


def call_uses(proj, f, i):
    """flags a call instruction needs: those live at the callee's entry (ALL if unknown)."""
    t = i.target if i.op == 'bsr' else i.extra.get('const_target')
    if t is None:
        return ALLF
    ow = proj.owner(f.unit, t)
    if ow is None or t not in ow.funcs:
        return ALLF
    return ENTRY_LIVE.get((ow.name, t), NONE)


def liveness(f: Func, proj=None):
    u = f.unit
    idx = {a: n for n, a in enumerate(f.addrs)}
    succ = {}
    for a in f.addrs:
        i = u.ins[a]
        s = []
        o = i.op
        if o in ('rts', 'rte', 'rtr', 'illegal'):
            pass
        elif o == 'bcc':
            if i.cc == 0:
                s = [i.target]
            elif i.cc != 1:
                s = [i.target, i.next]
        elif o == 'dbcc':
            s = [i.target, i.next]
        elif o == 'jmp':
            t = i.extra.get('const_target')
            if t is not None and t in idx:
                s = [t]
            elif i.extra.get('jtab'):
                s = list(i.extra['jtab'])
        else:
            s = [i.next]
        succ[a] = [x for x in s if x in idx]
        # successors outside the function (bad flow) are treated as exits
        i.extra['exit_live'] = len(succ[a]) < len(s)
    live_in = {a: NONE for a in f.addrs}
    live_out = {}
    changed = True
    while changed:
        changed = False
        for a in reversed(f.addrs):
            i = u.ins[a]
            uses, defs = flag_effects(i)
            if proj is not None and i.op in ('bsr', 'jsr'):
                uses = call_uses(proj, f, i)
            out = NONE
            if i.op in ('rts', 'rte', 'rtr', 'illegal') or (i.op == 'jmp' and not i.extra.get('jtab'))                     or i.extra.get('exit_live'):
                out = ALLF
            for s in succ[a]:
                out = out | live_in[s]
            nin = uses | (out - defs)
            live_out[a] = out
            if nin != live_in[a]:
                live_in[a] = nin
                changed = True
    f.live_in_entry = live_in.get(f.entry, ALLF)
    return live_out


def global_liveness(proj):
    """least fixpoint of per-function entry liveness across all units"""
    changed = True
    rounds = 0
    while changed:
        changed = False
        rounds += 1
        for u in proj.units.values():
            for e, f in u.funcs.items():
                liveness(f, proj)
                if ENTRY_LIVE.get((u.name, e)) != f.live_in_entry:
                    ENTRY_LIVE[(u.name, e)] = f.live_in_entry
                    changed = True
    return rounds


# ----------------------------------------------------------------------------------------------
def hx(v):
    return f'0x{v & 0xFFFFFFFF:X}u'


def sx(v):
    """signed C literal"""
    v = m68k.s32(v & 0xFFFFFFFF)
    return f'{v}' if v >= 0 else f'({v})'


def fname(unit, a):
    return f'f_{unit.name}_{a:06X}'


def cyc_cost(i):
    """Approximate MC68000 execution time of one instruction, in CPU clock cycles: 4 per bus cycle
    (instruction words, operand reads/writes) plus the well-known internal extras. The generated code
    adds these up per basic block (rt_cyc), which is the port's time base: the hardware side (frame
    clock, timers, audio) advances with the cycles the program has spent, as on the real machine."""
    o = i.op
    sz = i.sz or 2
    acc = 8 if sz == 4 else 4
    s, d = i.src, i.dst
    smem = s is not None and s.is_mem()
    dmem = d is not None and d.is_mem()
    c = 4 * (i.size_bytes // 2)
    for op in (s, d):
        if op is not None and op.kind in ('pre', 'idx', 'pcidx'):
            c += 2
    if o == 'bsr':
        return 18
    if o == 'bcc':
        return 10
    if o == 'dbcc':
        return 10
    if o == 'rts':
        return 16
    if o in ('rte', 'rtr'):
        return 20
    if o == 'jsr':
        return c + 12
    if o == 'jmp':
        return c + 4
    if o == 'lea':
        return c
    if o == 'pea':
        return c + 8
    if o == 'link':
        return 16
    if o == 'unlk':
        return 12
    if o == 'movem':
        mask = s.val if s is not None and s.kind == 'reglist' else (d.val if d is not None and d.kind == 'reglist' else 0)
        n = bin(mask & 0xFFFF).count('1')
        to_reg = d is not None and d.kind == 'reglist'
        return c + n * acc + (4 if to_reg else 0)
    if o == 'movep':
        return 16 if sz == 2 else 24
    if smem:
        c += acc
    if dmem:
        if o in ('move', 'cmp', 'cmpa', 'cmpi', 'cmpm', 'tst', 'btst', 'chk'):
            c += acc
        else:
            c += 2 * acc                  # read-modify-write
    if o in ('mulu', 'muls'):
        return c + 50
    if o == 'divu':
        return c + 120
    if o == 'divs':
        return c + 140
    if o[:2] in ('as', 'ls', 'ro') and not dmem:
        n = s.val if s is not None and s.kind == 'imm' else 8
        return c + 2 + 2 * (n or 8) + (2 if sz == 4 else 0)
    if not dmem and d is not None and d.kind in ('D', 'A'):
        if o in ('add', 'sub', 'and', 'or', 'eor', 'cmp', 'adda', 'suba', 'cmpa', 'addi', 'subi', 'andi', 'ori',
                 'eori', 'cmpi', 'addq', 'subq'):
            if sz == 4:
                c += 2 if smem else 4
            elif d.kind == 'A':
                c += 4
        elif o in ('clr', 'not', 'neg', 'negx') and sz == 4:
            c += 2
        elif o in ('bset', 'bclr', 'bchg', 'btst'):
            c += 4
        elif o == 'exg':
            c += 2
    return c



class Gen:
    def __init__(self, proj, unit):
        self.p, self.u = proj, unit
        self.out = []
        self.externs = set()
        self.tmp = 0

    def t(self, prefix='t'):
        self.tmp += 1
        return f'{prefix}{self.tmp}'

    # ---------------- operands
    def idx(self, op):
        r = op.xreg
        return r if op.xlong else f'(uint32_t)(int32_t)(int16_t){r}'

    def ea_addr(self, op, sz, L):
        """returns C expression of the effective address; may append side-effect statements to L."""
        k = op.kind
        step = sz if not (sz == 1 and op.reg == 7) else 2
        if k == 'ind': return f'A{op.reg}'
        if k == 'post':
            v = self.t('ea')
            L.append(f'uint32_t {v} = A{op.reg}; A{op.reg} += {step};')
            return v
        if k == 'pre':
            L.append(f'A{op.reg} -= {step};')
            v = self.t('ea')
            L.append(f'uint32_t {v} = A{op.reg};')
            return v
        if k == 'disp':
            return f'(A{op.reg} + {sx(op.disp)})' if op.disp else f'A{op.reg}'
        if k == 'idx':
            return f'(A{op.reg} + {sx(op.disp)} + {self.idx(op)})'
        if k in ('absw', 'absl', 'pcdisp'):
            return hx(op.val)
        if k == 'pcidx':
            return f'({hx(op.val)} + {self.idx(op)})'
        raise ValueError(k)

    def operand(self, op, sz, L):
        """prepare operand; returns (read_expr, write_fn)"""
        k = op.kind
        if k == 'D':
            r = f'D{op.reg}'
            rd = r if sz == 4 else f'({r} & {MASK[sz]})'
            def wr(v, r=r):
                return f'{r} = {v};' if sz == 4 else f'SET{SFX[sz]}({r}, {v});'
            return rd, wr
        if k == 'A':
            r = f'A{op.reg}'
            rd = r if sz == 4 else f'({r} & {MASK[sz]})'
            def wr(v, r=r):
                return f'{r} = {v};'
            return rd, wr
        if k == 'imm':
            return hx(op.val & int(MASK[sz][:-1], 16)), None
        a = self.ea_addr(op, sz, L)
        if k not in ('ind', 'absw', 'absl', 'pcdisp') and not a.isidentifier():
            v = self.t('ea')
            L.append(f'uint32_t {v} = {a};')
            a = v
        rd = f'R{SFX[sz]}({a})'
        def wr(v, a=a):
            return f'W{SFX[sz]}({a}, {v});'
        return rd, wr

    # ---------------- flags
    def nz(self, r, sz, need, L):
        b = BITS[sz]
        if 'N' in need: L.append(f'fN = ({r} >> {b - 1}) & 1;')
        if 'Z' in need: L.append(f'fZ = ({r} == 0);')

    def logic_flags(self, r, sz, need, L):
        self.nz(r, sz, need, L)
        if 'V' in need: L.append('fV = 0;')
        if 'C' in need: L.append('fC = 0;')

    # ---------------- one instruction
    def ins(self, i: Ins, need):
        L = []
        o, sz, s, d = i.op, i.sz, i.src, i.dst
        M = MASK.get(sz, '')
        b = BITS.get(sz, 0)

        def val(expr, name='v'):
            v = self.t(name)
            L.append(f'uint32_t {v} = {expr};')
            return v

        if o in ('move',):
            rs, _ = self.operand(s, sz, L)
            v = val(rs)
            _, wd = self.operand(d, sz, L)
            L.append(wd(v))
            self.logic_flags(v, sz, need, L)
        elif o == 'moveq':
            L.append(f'D{d.reg} = {hx(s.val)};')
            self.logic_flags(f'D{d.reg}', 4, need, L)
        elif o == 'movea':
            rs, _ = self.operand(s, sz, L)
            L.append(f'A{d.reg} = {rs if sz == 4 else f"(uint32_t)(int32_t)(int16_t){rs}"};')
        elif o in ('add', 'sub', 'addq', 'subq') and d.kind == 'A':
            rs, _ = self.operand(s, sz, L)
            if sz == 2 and o in ('add', 'sub'):
                rs = f'(uint32_t)(int32_t)(int16_t){rs}'
            L.append(f'A{d.reg} {"+" if o.startswith("add") else "-"}= {rs};')
        elif o in ('adda', 'suba'):
            rs, _ = self.operand(s, sz, L)
            if sz == 2: rs = f'(uint32_t)(int32_t)(int16_t){rs}'
            L.append(f'A{d.reg} {"+" if o == "adda" else "-"}= {rs};')
        elif o in ('add', 'addq', 'sub', 'subq', 'cmp', 'cmpi', 'cmpm', 'cmpa'):
            add = o.startswith('add')
            csz = 4 if o == 'cmpa' else sz
            rs, _ = self.operand(s, sz, L)
            sv = val(rs if not (o == 'cmpa' and sz == 2) else f'(uint32_t)(int32_t)(int16_t){rs}', 's')
            rd, wd = self.operand(d, csz, L)
            dv = val(rd, 'd')
            M2, b2 = MASK[csz], BITS[csz]
            r = val(f'({dv} {"+" if add else "-"} {sv}) & {M2}' if csz != 4 else f'{dv} {"+" if add else "-"} {sv}', 'r')
            is_cmp = o.startswith('cmp')
            if not is_cmp:
                L.append(wd(r))
            self.nz(r, csz, need, L)
            if add:
                if 'V' in need: L.append(f'fV = ((({sv} ^ {r}) & ({dv} ^ {r})) >> {b2 - 1}) & 1;')
                if 'C' in need or 'X' in need: L.append(f'fC = ({r} < {sv});')
            else:
                if 'V' in need: L.append(f'fV = ((({sv} ^ {dv}) & ({r} ^ {dv})) >> {b2 - 1}) & 1;')
                if 'C' in need or ('X' in need and not is_cmp): L.append(f'fC = ({sv} > {dv});')
            if 'X' in need and not is_cmp: L.append('fX = fC;')
        elif o in ('addx', 'subx'):
            add = o == 'addx'
            rs, _ = self.operand(s, sz, L)
            sv = val(rs, 's')
            rd, wd = self.operand(d, sz, L)
            dv = val(rd, 'd')
            r = val(f'({dv} {"+" if add else "-"} {sv} {"+" if add else "-"} fX) & {M}', 'r')
            L.append(wd(r))
            if add:
                L.append(f'fC = (((uint64_t){dv} + {sv} + fX) >> {b}) & 1;')
                L.append(f'fV = ((({sv} ^ {r}) & ({dv} ^ {r})) >> {b - 1}) & 1;')
            else:
                L.append(f'fC = ((uint64_t){sv} + fX > {dv});')
                L.append(f'fV = ((({sv} ^ {dv}) & ({r} ^ {dv})) >> {b - 1}) & 1;')
            L.append('fX = fC;')
            L.append(f'fN = ({r} >> {b - 1}) & 1; if ({r}) fZ = 0;')
        elif o in ('neg', 'negx'):
            rd, wd = self.operand(d, sz, L)
            dv = val(rd, 'd')
            x = ' - fX' if o == 'negx' else ''
            r = val(f'(0u - {dv}{x}) & {M}', 'r')
            L.append(wd(r))
            if o == 'neg':
                self.nz(r, sz, need, L)
                if 'C' in need or 'X' in need: L.append(f'fC = ({dv} != 0);')
            else:
                L.append(f'fN = ({r} >> {b - 1}) & 1; if ({r}) fZ = 0;')
                L.append(f'fC = ({dv} != 0 || fX);')
            if 'V' in need or o == 'negx': L.append(f'fV = (({dv} & {r}) >> {b - 1}) & 1;')
            if 'X' in need or o == 'negx': L.append('fX = fC;')
        elif o in ('and', 'or', 'eor'):
            cop = {'and': '&', 'or': '|', 'eor': '^'}[o]
            rs, _ = self.operand(s, sz, L)
            sv = val(rs, 's')
            rd, wd = self.operand(d, sz, L)
            r = val(f'{rd} {cop} {sv}', 'r')
            L.append(wd(r))
            self.logic_flags(r, sz, need, L)
        elif o in ('andi_ccr', 'ori_ccr', 'eori_ccr', 'andi_sr', 'ori_sr', 'eori_sr'):
            cop = {'and': '&', 'or': '|', 'eor': '^'}[o.split('i_')[0]]
            if o.endswith('ccr'):
                L.append(f'rt_set_ccr(rt_get_sr() {cop} {hx(s.val)});')
            else:
                L.append(f'rt_set_sr(rt_get_sr() {cop} {hx(s.val)});')
        elif o == 'not':
            rd, wd = self.operand(d, sz, L)
            r = val(f'(~{rd}) & {M}', 'r')
            L.append(wd(r))
            self.logic_flags(r, sz, need, L)
        elif o == 'clr':
            _, wd = self.operand(d, sz, L)
            L.append(wd('0'))
            if 'N' in need: L.append('fN = 0;')
            if 'Z' in need: L.append('fZ = 1;')
            if 'V' in need: L.append('fV = 0;')
            if 'C' in need: L.append('fC = 0;')
        elif o == 'tst':
            rd, _ = self.operand(d, sz, L)
            r = val(rd, 'r')
            self.logic_flags(r, sz, need, L)
        elif o == 'tas':
            rd, wd = self.operand(d, 1, L)
            r = val(rd, 'r')
            self.logic_flags(r, 1, need, L)
            L.append(wd(f'{r} | 0x80'))
        elif o == 'ext':
            r = f'D{d.reg}'
            if sz == 2:
                L.append(f'SETW({r}, (uint32_t)(int32_t)(int8_t){r});')
                self.logic_flags(f'({r} & 0xFFFFu)', 2, need, L)
            else:
                L.append(f'{r} = (uint32_t)(int32_t)(int16_t){r};')
                self.logic_flags(r, 4, need, L)
        elif o == 'swap':
            r = f'D{d.reg}'
            L.append(f'{r} = ({r} >> 16) | ({r} << 16);')
            self.logic_flags(r, 4, need, L)
        elif o == 'exg':
            a, c = f'{s.kind}{s.reg}', f'{d.kind}{d.reg}'
            L.append(f'{{ uint32_t x = {a}; {a} = {c}; {c} = x; }}')
        elif o in ('mulu', 'muls'):
            rs, _ = self.operand(s, 2, L)
            r = f'D{d.reg}'
            if o == 'mulu':
                L.append(f'{r} = ({r} & 0xFFFFu) * {rs};')
            else:
                L.append(f'{r} = (uint32_t)((int32_t)(int16_t){r} * (int32_t)(int16_t){rs});')
            self.logic_flags(r, 4, need, L)
        elif o in ('divu', 'divs'):
            rs, _ = self.operand(s, 2, L)
            L.append(f'D{d.reg} = rt_{o}(D{d.reg}, {rs});')
        elif o == 'lea':
            a = self.ea_addr(s, 4, L)
            L.append(f'A{d.reg} = {a};')
        elif o == 'pea':
            a = self.ea_addr(s, 4, L)
            v = val(a, 'a')
            L.append(f'A7 -= 4; WL(A7, {v});')
        elif o == 'link':
            L.append(f'A7 -= 4; WL(A7, A{s.reg}); A{s.reg} = A7; A7 += {sx(d.val)};')
        elif o == 'unlk':
            L.append(f'A7 = A{s.reg}; A{s.reg} = RL(A7); A7 += 4;')
        elif o == 'movem':
            self.movem(i, L)
        elif o in ('btst', 'bchg', 'bclr', 'bset'):
            rs, _ = self.operand(s, 1, L)
            if d.kind == 'D':
                bit = val(f'{rs} & 31', 'bit')
                r = f'D{d.reg}'
                L.append(f'fZ = !(({r} >> {bit}) & 1);')
                if o == 'bchg': L.append(f'{r} ^= 1u << {bit};')
                if o == 'bclr': L.append(f'{r} &= ~(1u << {bit});')
                if o == 'bset': L.append(f'{r} |= 1u << {bit};')
            else:
                bit = val(f'{rs} & 7', 'bit')
                rd, wd = self.operand(d, 1, L)
                v = val(rd)
                L.append(f'fZ = !(({v} >> {bit}) & 1);')
                if o == 'bchg': L.append(wd(f'{v} ^ (1u << {bit})'))
                if o == 'bclr': L.append(wd(f'{v} & ~(1u << {bit})'))
                if o == 'bset': L.append(wd(f'{v} | (1u << {bit})'))
        elif o in ('asl', 'asr', 'lsl', 'lsr', 'rol', 'ror', 'roxl', 'roxr'):
            cnt = hx(s.val) if s.kind == 'imm' else f'(D{s.reg} & 63)'
            rd, wd = self.operand(d, sz, L)
            L.append(wd(f'rt_{o}({rd}, {cnt}, {sz})'))
        elif o in ('abcd', 'sbcd'):
            rs, _ = self.operand(s, 1, L)
            sv = val(rs, 's')
            rd, wd = self.operand(d, 1, L)
            L.append(wd(f'rt_{o}({rd}, {sv})'))
        elif o == 'nbcd':
            rd, wd = self.operand(d, 1, L)
            L.append(wd(f'rt_nbcd({rd})'))
        elif o == 'scc':
            _, wd = self.operand(d, 1, L)
            L.append(wd(f'{CC_C[i.cc]} ? 0xFFu : 0u'))
        elif o == 'move_from_sr':
            _, wd = self.operand(d, 2, L)
            L.append(wd('rt_get_sr()'))
        elif o == 'move_to_ccr':
            rs, _ = self.operand(s, 2, L)
            L.append(f'rt_set_ccr({rs});')
        elif o == 'move_to_sr':
            rs, _ = self.operand(s, 2, L)
            L.append(f'rt_set_sr({rs});')
        elif o == 'move_usp':
            if d.kind == 'usp':
                L.append(f'USP = A{s.reg};')
            else:
                L.append(f'A{d.reg} = USP;')
        elif o == 'movep':
            if s.kind == 'D':
                L.append(f'rt_movep_w(A{d.reg} + {sx(d.disp)}, D{s.reg}, {sz});')
            else:
                L.append(f'D{d.reg} = rt_movep_r(A{s.reg} + {sx(s.disp)}, D{d.reg}, {sz});')
        elif o == 'chk':
            rs, _ = self.operand(s, 2, L)
            L.append(f'rt_chk(D{d.reg}, {rs}, {hx(i.pc)});')
        elif o == 'nop':
            pass
        elif o == 'reset':
            L.append('rt_reset();')
        elif o == 'stop':
            L.append(f'rt_set_sr({hx(s.val)}); rt_stop();')
        elif o == 'trap':
            L.append(f'rt_trap({s.val}, {hx(i.next)});')
        elif o == 'trapv':
            L.append(f'if (fV) rt_trap(-7, {hx(i.next)});')
        else:
            return None   # control flow handled by caller
        return L

    def movem(self, i, L):
        sz = i.sz
        if i.extra['dir'] == 'r2m':
            d = i.dst
            regs = m68k.regs_of_mask(i.src.val, d.kind == 'pre')
            if d.kind == 'pre':
                a = self.t('ea')
                L.append(f'uint32_t {a} = A{d.reg};')
                for k, r in reversed(regs):
                    L.append(f'{a} -= {sz}; W{SFX[sz]}({a}, {k}{r});')
                L.append(f'A{d.reg} = {a};')
            else:
                a = self.t('ea')
                L.append(f'uint32_t {a} = {self.ea_addr(d, sz, L)};')
                for n, (k, r) in enumerate(regs):
                    L.append(f'W{SFX[sz]}({a} + {n * sz}, {k}{r});')
        else:
            s = i.src
            regs = m68k.regs_of_mask(i.dst.val, False)
            a = self.t('ea')
            if s.kind == 'post':
                L.append(f'uint32_t {a} = A{s.reg};')
            else:
                L.append(f'uint32_t {a} = {self.ea_addr(s, sz, L)};')
            for n, (k, r) in enumerate(regs):
                rd = f'RL({a} + {n * sz})' if sz == 4 else f'(uint32_t)(int32_t)(int16_t)RW({a} + {n * sz})'
                L.append(f'{k}{r} = {rd};')
            if s.kind == 'post':
                L.append(f'A{s.reg} = {a} + {len(regs) * sz};')

    # ---------------- calls
    def call_target(self, t):
        """C statement to call address t from this unit"""
        ow = self.p.owner(self.u, t)
        if ow is not None and (ow.name, t) in layout.REPLACE:
            n = layout.REPLACE[(ow.name, t)]
            self.externs.add(n)
            return f'{n}();'
        if ow is not None and t in ow.funcs:
            if ow is not self.u:
                self.externs.add(fname(ow, t))
            return f'{fname(ow, t)}();'
        return f'rt_call({hx(t)});'

    def func(self, f: Func):
        u = self.u
        live = liveness(f, self.p)
        if os.environ.get("RECOMP_ALLFLAGS"):
            live = {a: ALLF for a in live}
        labels = set()
        idx = set(f.addrs)
        for a in f.addrs:
            i = u.ins[a]
            if i.op in ('bcc', 'dbcc') and i.target in idx:
                labels.add(i.target)
            if i.op == 'jmp' and i.extra.get('const_target') in idx:
                labels.add(i.extra['const_target'])
            for slot in i.extra.get('jtab') or []:
                if slot in idx:
                    labels.add(slot)
        # fallthrough into non-adjacent code (overlapping/odd layouts) needs labels too
        for p_, a in zip(f.addrs, f.addrs[1:] + [None]):
            pi = u.ins[p_]
            if not self.ends_flow(pi) and pi.next != a and pi.next in idx:
                labels.add(pi.next)
        if f.addrs and f.addrs[0] != f.entry:
            labels.add(f.entry)
        W = self.out.append
        W(f'/* {u.region_name(f.entry)} */')
        W(f'void {fname(u, f.entry)}(void)')
        W('{')
        W(f'    POLL({hx(f.entry)});')        # safe point at every routine entry (bounds chains of short calls)
        if f.addrs and f.addrs[0] != f.entry:
            W(f'    goto L_{f.entry:06X};')
        prev = None
        cyc = 0                     # 68k cycles of the straight-line code since the last flush
        since_poll = 0              # ... and since the last safe point emitted (in layout order)

        def flush(pc):
            # add the cycles spent; after ~a raster line of straight-line code also emit a safe point, so
            # that long unrolled routines and chains of forward branches cannot hold up the hardware side
            # (display lines, interrupts) for long
            nonlocal cyc, since_poll
            if cyc:
                W(f'    rt_cyc += {cyc};')
                since_poll += cyc
                cyc = 0
            if since_poll >= 400:
                W(f'    POLL({hx(pc)});')
                since_poll = 0
        for a in f.addrs:
            i = u.ins[a]
            if prev is not None and prev.next != a and not self.ends_flow(prev):
                # previous instruction falls through to a non-adjacent address
                flush(prev.next)
                W(f'    goto L_{prev.next:06X};')
            if a in labels:
                flush(a)
                W(f'L_{a:06X}:')
            W(f'    /* {a:06X}  {i} */')
            need = live[a]
            cyc += cyc_cost(i)
            L = self.ins(i, need)
            if L is None:
                flush(i.pc)         # control flow: account for everything up to and including it
                L = self.ctrl(i, f, idx)
            if L:
                W('    { ' + ' '.join(L) + ' }')
            if cyc >= 400:
                flush(i.next)
            prev = i
        flush(prev.next if prev is not None else f.entry)
        if prev is not None and not self.ends_flow(prev):
            if prev.next in idx:
                W(f'    goto L_{prev.next:06X};')
            else:
                W(f'    rt_fallthrough({hx(prev.next)}); return;')
        W('}\n')
        if f.bad:
            self.p.log.append(f'{u.name}: func {f.entry:06X} flow hits {f.bad[1]} at {f.bad[0]:06X}')
        return labels

    @staticmethod
    def ends_flow(i):
        o = i.op
        if o in ('rts', 'rte', 'rtr', 'illegal'):
            return True
        if o == 'bcc' and i.cc == 0:
            return True
        if o == 'jmp':
            return True
        return False

    def ctrl(self, i, f, idx):
        o = i.op
        L = []
        if o == 'bcc':
            if i.cc == 1:
                return [f'/* bf */']
            back = i.target <= i.pc
            if i.target in idx:
                go = f'{f"POLL({hx(i.pc)}); " if back else ""}goto L_{i.target:06X};'
            else:
                go = f'{self.call_target(i.target)} return;'
                self.p.log.append(f'{self.u.name}: branch out of function at {i.pc:06X} -> {i.target:06X}')
            if i.cc == 0:
                L.append(go)
            else:
                L.append(f'if {CC_C[i.cc]} {{ {go} }}')
        elif o == 'dbcc':
            r = f'D{i.src.reg}'
            body = f'SETW({r}, {r} - 1); if (({r} & 0xFFFFu) != 0xFFFFu) {{ POLL({hx(i.pc)}); goto L_{i.target:06X}; }}'
            if i.cc == 1:
                L.append(f'{{ {body} }}')
            else:
                L.append(f'if (!{CC_C[i.cc]}) {{ {body} }}')
        elif o == 'bsr':
            L.append(f'PUSH_RET({hx(i.next)}); {self.call_target(i.target)} CHECK_RET({hx(i.next)});')
        elif o == 'jsr':
            t = i.extra.get('const_target')
            if t is not None:
                L.append(f'PUSH_RET({hx(i.next)}); {self.call_target(t)} CHECK_RET({hx(i.next)});')
            else:
                a = self.ea_addr(i.src, 4, L)
                v = self.t('a')
                L.append(f'uint32_t {v} = {a}; PUSH_RET({hx(i.next)}); rt_call({v}); CHECK_RET({hx(i.next)});')
        elif o == 'jmp':
            t = i.extra.get('const_target')
            if t is not None and t in idx:
                L.append(f'goto L_{t:06X};')
            elif t is not None:
                L.append(f'{self.call_target(t)} return;')
            elif i.extra.get('jtab'):
                a = self.ea_addr(i.src, 4, L)
                v = self.t('a')
                cases = ' '.join(f'case {hx(x)}: goto L_{x:06X};' for x in i.extra['jtab'] if x in idx)
                L.append(f'uint32_t {v} = ({a}) & ADDR_MASK; switch ({v}) {{ {cases} default: rt_jump({v}); return; }}')
            else:
                a = self.ea_addr(i.src, 4, L)
                v = self.t('a')
                L.append(f'uint32_t {v} = {a}; rt_jump({v}); return;')
        elif o == 'rts':
            L.append('A7 += 4; return;')
        elif o == 'rte':
            L.append('rt_rte(); return;')
        elif o == 'rtr':
            L.append('rt_set_ccr(RW(A7)); A7 += 6; return;')
        elif o == 'illegal':
            L.append(f'rt_illegal({hx(i.pc)}); return;')
        else:
            raise NotImplementedError(o)
        return L


def generate(proj, unit, outdir):
    g = Gen(proj, unit)
    body = []
    for e in sorted(unit.funcs):
        if (unit.name, e) in layout.REPLACE:
            continue
        g.out = []
        g.func(unit.funcs[e])
        body.extend(g.out)
    hdr = [f'/* generated by tools/recomp/recomp.py - unit {unit.name}; do not edit */',
           '#include "rt.h"', '']
    def fn_of(e):
        return layout.REPLACE.get((unit.name, e), fname(unit, e))
    decls = [f'void {fn_of(e)}(void);' for e in sorted(unit.funcs)]
    decls += [f'void {n}(void);' for n in sorted(g.externs - set(map(fn_of, unit.funcs)))]
    tab = [f'const rt_func_t rt_tab_{unit.name}[] = {{']
    def sig(e):
        b = (unit.read(e, 16) or b"").ljust(16, bytes(1))
        bs = chr(92)
        return '"' + ''.join(f'{bs}x{x:02x}' for x in b) + '"'
    def pcrel(e):
        f = unit.funcs[e]
        for a in f.addrs:
            i = unit.ins[a]
            if any(o is not None and o.kind in ('pcdisp', 'pcidx') for o in (i.src, i.dst)) or i.op in ('bsr',):
                return 1
        return 0
    tab += [f'    {{ {hx(e)}, {fn_of(e)}, (const uint8_t *){sig(e)}, {pcrel(e)} }},' for e in sorted(unit.funcs)]
    tab += ['};', f'const unsigned rt_tab_{unit.name}_n = {len(unit.funcs)};', '']
    # address ranges of all recompiled instructions (for the self-modifying-code detector)
    spans = set()
    for f in unit.funcs.values():
        for a in f.addrs:
            spans.add((a, a + unit.ins[a].size_bytes))
    merged = []
    for a, b in sorted(spans):
        if merged and a <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    tab += [f'const uint32_t rt_code_{unit.name}[] = {{'] + [f'    {hx(a)}, {hx(b)},' for a, b in merged] +            ['    0, 0', '};', f'const unsigned rt_code_{unit.name}_n = {len(merged)};', '']
    src = '\n'.join(hdr + decls + [''] + body + tab)
    open(os.path.join(outdir, f'{unit.name}.c'), 'w', encoding='ascii', errors='replace').write(src)
    return len(unit.funcs), sum(len(f.addrs) for f in unit.funcs.values())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('units', nargs='+')
    ap.add_argument('--out', default='gen')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    proj = Project(a.units)
    scan_code_pointers(proj)
    discover(proj)
    print('liveness rounds:', global_liveness(proj))
    for n, u in proj.units.items():
        nf, ni = generate(proj, u, a.out)
        print(f'{n:10s} functions={nf:5d} instructions={ni:6d}')
    with open(os.path.join(a.out, 'recomp.log'), 'w') as f:
        f.write('\n'.join(proj.log) + '\n')
    print(f'{len(proj.log)} log lines -> {a.out}/recomp.log')


if __name__ == '__main__':
    main()
