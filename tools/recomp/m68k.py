"""Own MC68000 instruction decoder producing structured operands for the static recompiler.

decode(mem, pc) -> Ins | None   (mem: callable(addr, n) -> bytes, or a Memory object with .read)
"""
from dataclasses import dataclass, field
from typing import Optional, List

SZ = {1: 'b', 2: 'w', 4: 'l'}
CC = ['t', 'f', 'hi', 'ls', 'cc', 'cs', 'ne', 'eq', 'vc', 'vs', 'pl', 'mi', 'ge', 'lt', 'gt', 'le']


@dataclass
class Op:
    kind: str                 # D A ind post pre disp idx absw absl pcdisp pcidx imm sr ccr usp reglist
    reg: int = 0
    disp: int = 0
    xreg: str = ''            # index register 'D3' / 'A2'
    xlong: bool = False
    val: int = 0              # immediate value / absolute or pc-relative address / reglist mask

    def is_mem(self):
        return self.kind in ('ind', 'post', 'pre', 'disp', 'idx', 'absw', 'absl', 'pcdisp', 'pcidx')

    def __str__(self):
        k = self.kind
        if k == 'D': return f'd{self.reg}'
        if k == 'A': return f'a{self.reg}' if self.reg != 7 else 'sp'
        if k == 'ind': return f'(a{self.reg})'
        if k == 'post': return f'(a{self.reg})+'
        if k == 'pre': return f'-(a{self.reg})'
        if k == 'disp': return f'{self.disp}(a{self.reg})'
        if k == 'idx': return f'{self.disp}(a{self.reg},{self.xreg.lower()}.{"l" if self.xlong else "w"})'
        if k == 'absw': return f'${self.val:x}.w'
        if k == 'absl': return f'${self.val:x}.l'
        if k == 'pcdisp': return f'${self.val:x}(pc)'
        if k == 'pcidx': return f'${self.val:x}(pc,{self.xreg.lower()}.{"l" if self.xlong else "w"})'
        if k == 'imm': return f'#${self.val:x}'
        if k == 'reglist': return f'<{self.val:04x}>'
        return k


@dataclass
class Ins:
    pc: int
    size_bytes: int
    op: str                   # mnemonic base, e.g. 'move', 'add', 'bcc', 'dbcc', 'scc'
    sz: int = 0               # operand size 1/2/4 (0 = n/a)
    src: Optional[Op] = None
    dst: Optional[Op] = None
    cc: int = 0               # condition code index for bcc/dbcc/scc
    target: int = 0           # branch target
    extra: dict = field(default_factory=dict)

    @property
    def next(self):
        return self.pc + self.size_bytes

    def __str__(self):
        m = self.op
        if m in ('bcc', 'dbcc', 'scc'):
            m = {'bcc': 'b', 'dbcc': 'db', 'scc': 's'}[m] + CC[self.cc]
            if self.op == 'bcc' and self.cc == 0: m = 'bra'
        if self.sz and self.op not in ('bcc', 'bsr', 'dbcc'):
            m += '.' + SZ[self.sz]
        ops = [str(o) for o in (self.src, self.dst) if o is not None]
        if self.op in ('bcc', 'bsr', 'dbcc'):
            ops.append(f'${self.target:x}')
        return (m + ' ' + ', '.join(ops)).strip()


class DecodeError(Exception):
    pass


def s8(v): return v - 0x100 if v & 0x80 else v
def s16(v): return v - 0x10000 if v & 0x8000 else v
def s32(v): return v - 0x100000000 if v & 0x80000000 else v


class _R:
    def __init__(self, mem, pc):
        self.mem, self.start, self.pc = mem, pc, pc

    def w(self):
        b = self.mem(self.pc, 2)
        if b is None or len(b) < 2:
            raise DecodeError('out of range')
        self.pc += 2
        return (b[0] << 8) | b[1]

    def l(self):
        return (self.w() << 16) | self.w()


def _ea(r: _R, mode, reg, sz):
    if mode == 0: return Op('D', reg)
    if mode == 1: return Op('A', reg)
    if mode == 2: return Op('ind', reg)
    if mode == 3: return Op('post', reg)
    if mode == 4: return Op('pre', reg)
    if mode == 5: return Op('disp', reg, disp=s16(r.w()))
    if mode == 6:
        epc = r.pc
        e = r.w()
        xr = ('A' if e & 0x8000 else 'D') + str((e >> 12) & 7)
        return Op('idx', reg, disp=s8(e & 0xFF), xreg=xr, xlong=bool(e & 0x800))
    if mode == 7:
        if reg == 0: return Op('absw', val=s16(r.w()) & 0xFFFFFFFF)
        if reg == 1: return Op('absl', val=r.l())
        if reg == 2:
            epc = r.pc
            return Op('pcdisp', val=(epc + s16(r.w())) & 0xFFFFFFFF)
        if reg == 3:
            epc = r.pc
            e = r.w()
            xr = ('A' if e & 0x8000 else 'D') + str((e >> 12) & 7)
            return Op('pcidx', val=(epc + s8(e & 0xFF)) & 0xFFFFFFFF, xreg=xr, xlong=bool(e & 0x800))
        if reg == 4:
            if sz == 1: return Op('imm', val=r.w() & 0xFF)
            if sz == 2: return Op('imm', val=r.w())
            if sz == 4: return Op('imm', val=r.l())
            raise DecodeError('imm without size')
    raise DecodeError('bad ea')


# EA class checks
def _valid(mode, reg, allowed):
    """allowed: string of classes: d=Dn a=An m=(An),(An)+,-(An),d16,idx  b=abs  p=pc-rel  i=imm"""
    if mode == 0: return 'd' in allowed
    if mode == 1: return 'a' in allowed
    if mode in (2, 5, 6): return 'm' in allowed or 'c' in allowed
    if mode in (3,): return 'm' in allowed or '+' in allowed
    if mode in (4,): return 'm' in allowed or '-' in allowed
    if mode == 7:
        if reg in (0, 1): return 'm' in allowed or 'c' in allowed
        if reg in (2, 3): return 'p' in allowed
        if reg == 4: return 'i' in allowed
    return False


DATA_ALL = 'dmpi'        # any data-addressing mode
DATA_ALT = 'dm'          # data alterable
MEM_ALT = 'm'
ALL = 'dampi'
ALTERABLE = 'dam'
CONTROL = 'cp'           # (An), d16(An), idx, abs, pc-rel
CONTROL_ALT = 'c'


def decode(mem, pc) -> Ins:
    r = _R(mem, pc)
    w = r.w()
    top = w >> 12
    m_ea = (w >> 3) & 7
    r_ea = w & 7
    reg9 = (w >> 9) & 7

    def ea(sz, allowed):
        if not _valid(m_ea, r_ea, allowed):
            raise DecodeError(f'invalid ea {m_ea},{r_ea}')
        return _ea(r, m_ea, r_ea, sz)

    def done(op, **kw):
        return Ins(pc, r.pc - pc, op, **kw)

    sz2 = {0: 1, 1: 2, 2: 4}

    if top == 0:
        if w & 0x100 or (w & 0xF00) == 0x800:
            # bit ops / movep
            if w & 0x100 and m_ea == 1:
                opm = (w >> 6) & 7
                d16 = s16(r.w())
                szm = 2 if opm in (4, 6) else 4
                if opm in (4, 5):
                    return done('movep', sz=szm, src=Op('disp', r_ea, disp=d16), dst=Op('D', reg9))
                return done('movep', sz=szm, src=Op('D', reg9), dst=Op('disp', r_ea, disp=d16))
            t = (w >> 6) & 3
            name = ['btst', 'bchg', 'bclr', 'bset'][t]
            if w & 0x100:
                src = Op('D', reg9)
            else:
                src = Op('imm', val=r.w() & 0xFF)
            allowed = ('dmp' + ('i' if w & 0x100 else '')) if t == 0 else 'dm'
            dst = ea(1, allowed)
            return done(name, sz=4 if dst.kind == 'D' else 1, src=src, dst=dst)
        opc = (w >> 9) & 7
        s = (w >> 6) & 3
        names = {0: 'or', 1: 'and', 2: 'sub', 3: 'add', 5: 'eor', 6: 'cmp'}
        if opc not in names or s == 3:
            raise DecodeError('bad imm op')
        name = names[opc]
        if m_ea == 7 and r_ea == 4 and opc in (0, 1, 5):
            if s == 0:
                return done(name + 'i_ccr', sz=1, src=Op('imm', val=r.w() & 0xFF), dst=Op('ccr'))
            if s == 1:
                return done(name + 'i_sr', sz=2, src=Op('imm', val=r.w()), dst=Op('sr'))
            raise DecodeError('bad')
        sz = sz2[s]
        imm = _ea(r, 7, 4, sz)
        dst = ea(sz, 'dmp' if opc == 6 else 'dm') if opc == 6 else ea(sz, 'dm')
        return done(name, sz=sz, src=imm, dst=dst)

    if top in (1, 2, 3):
        sz = {1: 1, 3: 2, 2: 4}[top]
        src = ea(sz, ALL if sz != 1 else 'dmpi')
        dmode = (w >> 6) & 7
        if not _valid(dmode, reg9, 'dam' if sz != 1 else 'dm'):
            raise DecodeError('bad move dst')
        dst = _ea(r, dmode, reg9, sz)
        if dmode == 1:
            return done('movea', sz=sz, src=src, dst=dst)
        return done('move', sz=sz, src=src, dst=dst)

    if top == 4:
        if w == 0x4E70: return done('reset')
        if w == 0x4E71: return done('nop')
        if w == 0x4E72: return done('stop', src=Op('imm', val=r.w()))
        if w == 0x4E73: return done('rte')
        if w == 0x4E75: return done('rts')
        if w == 0x4E76: return done('trapv')
        if w == 0x4E77: return done('rtr')
        if w == 0x4AFC: return done('illegal')
        if (w & 0xFFF0) == 0x4E40: return done('trap', src=Op('imm', val=w & 15))
        if (w & 0xFFF8) == 0x4E50: return done('link', src=Op('A', r_ea), dst=Op('imm', val=s16(r.w()) & 0xFFFFFFFF))
        if (w & 0xFFF8) == 0x4E58: return done('unlk', src=Op('A', r_ea))
        if (w & 0xFFF8) == 0x4E60: return done('move_usp', sz=4, src=Op('A', r_ea), dst=Op('usp'))
        if (w & 0xFFF8) == 0x4E68: return done('move_usp', sz=4, src=Op('usp'), dst=Op('A', r_ea))
        if (w & 0xFFC0) == 0x4E80: return done('jsr', src=ea(0, CONTROL))
        if (w & 0xFFC0) == 0x4EC0: return done('jmp', src=ea(0, CONTROL))
        if (w & 0x1C0) == 0x1C0: return done('lea', sz=4, src=ea(4, CONTROL), dst=Op('A', reg9))
        if (w & 0x1C0) == 0x180: return done('chk', sz=2, src=ea(2, DATA_ALL), dst=Op('D', reg9))
        if (w & 0xFFC0) == 0x40C0: return done('move_from_sr', sz=2, src=Op('sr'), dst=ea(2, 'dm'))
        if (w & 0xFFC0) == 0x44C0: return done('move_to_ccr', sz=2, src=ea(2, DATA_ALL), dst=Op('ccr'))
        if (w & 0xFFC0) == 0x46C0: return done('move_to_sr', sz=2, src=ea(2, DATA_ALL), dst=Op('sr'))
        if (w & 0xFFC0) == 0x4800: return done('nbcd', sz=1, dst=ea(1, 'dm'))
        if (w & 0xFFF8) == 0x4840: return done('swap', sz=4, dst=Op('D', r_ea))
        if (w & 0xFFC0) == 0x4840: return done('pea', sz=4, src=ea(4, CONTROL))
        if (w & 0xFFF8) == 0x4880: return done('ext', sz=2, dst=Op('D', r_ea))
        if (w & 0xFFF8) == 0x48C0: return done('ext', sz=4, dst=Op('D', r_ea))
        if (w & 0xFB80) == 0x4880:
            sz = 4 if w & 0x40 else 2
            mask = r.w()
            if w & 0x400:   # mem -> regs
                src = ea(sz, 'c+p')
                return done('movem', sz=sz, src=src, dst=Op('reglist', val=mask), extra={'dir': 'm2r'})
            dst = ea(sz, 'c-')
            return done('movem', sz=sz, src=Op('reglist', val=mask), dst=dst, extra={'dir': 'r2m'})
        if (w & 0xFFC0) == 0x4AC0: return done('tas', sz=1, dst=ea(1, 'dm'))
        s = (w >> 6) & 3
        if s != 3:
            sz = sz2[s]
            sub = (w >> 8) & 0xF
            if sub == 0x0: return done('negx', sz=sz, dst=ea(sz, 'dm'))
            if sub == 0x2: return done('clr', sz=sz, dst=ea(sz, 'dm'))
            if sub == 0x4: return done('neg', sz=sz, dst=ea(sz, 'dm'))
            if sub == 0x6: return done('not', sz=sz, dst=ea(sz, 'dm'))
            if sub == 0xA: return done('tst', sz=sz, dst=ea(sz, 'dm'))
        raise DecodeError('bad 4xxx')

    if top == 5:
        s = (w >> 6) & 3
        if s == 3:
            cc = (w >> 8) & 15
            if m_ea == 1:
                d = s16(r.w())
                return done('dbcc', sz=2, cc=cc, src=Op('D', r_ea), target=(pc + 2 + d) & 0xFFFFFFFF)
            return done('scc', sz=1, cc=cc, dst=ea(1, 'dm'))
        sz = sz2[s]
        q = reg9 or 8
        dst = ea(sz, 'dam' if sz != 1 else 'dm')
        return done('subq' if w & 0x100 else 'addq', sz=sz, src=Op('imm', val=q), dst=dst)

    if top == 6:
        cc = (w >> 8) & 15
        d = w & 0xFF
        if d == 0:
            d = s16(r.w())
        elif d == 0xFF:
            raise DecodeError('bcc.l (020+)')
        else:
            d = s8(d)
        t = (pc + 2 + d) & 0xFFFFFFFF
        if cc == 1:
            return done('bsr', target=t)
        return done('bcc', cc=cc, target=t)

    if top == 7:
        if w & 0x100:
            raise DecodeError('bad moveq')
        return done('moveq', sz=4, src=Op('imm', val=s8(w & 0xFF) & 0xFFFFFFFF), dst=Op('D', reg9))

    if top in (8, 9, 0xB, 0xC, 0xD):
        opm = (w >> 6) & 7
        if top == 8:
            if opm == 3: return done('divu', sz=2, src=ea(2, DATA_ALL), dst=Op('D', reg9))
            if opm == 7: return done('divs', sz=2, src=ea(2, DATA_ALL), dst=Op('D', reg9))
            if (w & 0x1F0) == 0x100:
                if w & 8: return done('sbcd', sz=1, src=Op('pre', r_ea), dst=Op('pre', reg9))
                return done('sbcd', sz=1, src=Op('D', r_ea), dst=Op('D', reg9))
            name = 'or'
        elif top == 0xC:
            if opm == 3: return done('mulu', sz=2, src=ea(2, DATA_ALL), dst=Op('D', reg9))
            if opm == 7: return done('muls', sz=2, src=ea(2, DATA_ALL), dst=Op('D', reg9))
            if (w & 0x1F0) == 0x100:
                if w & 8: return done('abcd', sz=1, src=Op('pre', r_ea), dst=Op('pre', reg9))
                return done('abcd', sz=1, src=Op('D', r_ea), dst=Op('D', reg9))
            if (w & 0x1F8) == 0x140: return done('exg', sz=4, src=Op('D', reg9), dst=Op('D', r_ea))
            if (w & 0x1F8) == 0x148: return done('exg', sz=4, src=Op('A', reg9), dst=Op('A', r_ea))
            if (w & 0x1F8) == 0x188: return done('exg', sz=4, src=Op('D', reg9), dst=Op('A', r_ea))
            name = 'and'
        elif top == 0xB:
            if opm in (3, 7):
                sz = 2 if opm == 3 else 4
                return done('cmpa', sz=sz, src=ea(sz, ALL), dst=Op('A', reg9))
            if opm < 3:
                sz = sz2[opm]
                return done('cmp', sz=sz, src=ea(sz, ALL if sz != 1 else DATA_ALL), dst=Op('D', reg9))
            sz = sz2[opm - 4]
            if m_ea == 1:
                return done('cmpm', sz=sz, src=Op('post', r_ea), dst=Op('post', reg9))
            return done('eor', sz=sz, src=Op('D', reg9), dst=ea(sz, 'dm'))
        else:
            name = 'sub' if top == 9 else 'add'
            if opm in (3, 7):
                sz = 2 if opm == 3 else 4
                return done(name + 'a', sz=sz, src=ea(sz, ALL), dst=Op('A', reg9))
            if opm >= 4 and m_ea in (0, 1):
                sz = sz2[opm - 4]
                if m_ea == 1:
                    return done(name + 'x', sz=sz, src=Op('pre', r_ea), dst=Op('pre', reg9))
                return done(name + 'x', sz=sz, src=Op('D', r_ea), dst=Op('D', reg9))
        # or/and/sub/add
        if opm < 3:
            sz = sz2[opm]
            allowed = DATA_ALL if name in ('or', 'and') else (ALL if sz != 1 else DATA_ALL)
            return done(name, sz=sz, src=ea(sz, allowed), dst=Op('D', reg9))
        if opm in (4, 5, 6):
            sz = sz2[opm - 4]
            return done(name, sz=sz, src=Op('D', reg9), dst=ea(sz, 'm'))
        raise DecodeError('bad arith')

    if top == 0xE:
        s = (w >> 6) & 3
        left = bool(w & 0x100)
        if s == 3:
            t = (w >> 9) & 3
            if w & 0x800:
                raise DecodeError('bitfield (020+)')
            name = ['as', 'ls', 'rox', 'ro'][t] + ('l' if left else 'r')
            return done(name, sz=2, src=Op('imm', val=1), dst=ea(2, 'm'))
        t = (w >> 3) & 3
        name = ['as', 'ls', 'rox', 'ro'][t] + ('l' if left else 'r')
        sz = sz2[s]
        if w & 0x20:
            cnt = Op('D', reg9)
        else:
            cnt = Op('imm', val=reg9 or 8)
        return done(name, sz=sz, src=cnt, dst=Op('D', r_ea))

    raise DecodeError(f'line {top:x}')


def regs_of_mask(mask, predec):
    """movem register list -> list of ('D'|'A', n) in memory order"""
    out = []
    for i in range(16):
        bit = (15 - i) if predec else i
        if mask & (1 << bit):
            out.append(('D' if i < 8 else 'A', i & 7))
    return out
