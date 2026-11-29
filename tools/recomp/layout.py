"""Memory layout of Walker modules, as established from the loader code (Walker / gmanager.ppp).

  gmanager.ppp  -> G            (public RAM; position independent, so G is our choice)
  gmanager.ppd  -> G + 0x6412   (directly after .ppp)
  gmanager.ppc  -> 0x1000       (chip)
  module .ppp   -> G + 0x71E8   (directly after gmanager.ppp+.ppd)
  module .ppd   -> after module .ppp
  module .ppc   -> 0x7000       (chip, may contain code at fixed addresses)
"""
import os

G = 0x201000            # gmanager load address (WHDLoad: ExpMem+$1000; any value works, code is PIC)
MOD_BASE = G + 0x71E8
CHIP_MOD = 0x7000

RAW = os.path.join(os.path.dirname(__file__), '..', '..', 'raw')


def _size(name):
    return os.path.getsize(os.path.join(RAW, name + '.bin'))


LEVEL_PPP = G + 0x69200     # nwlevN.ppp (after nwalker.ppp+.ppd), address taken from the running game
LEVEL_PPC = 0x19B00         # nwlevN.ppc (after nwalker.ppc in chip RAM)

# units that run while another swappable unit is loaded and call it directly
PARENTS = {f'nwlev{n}': ['nwalker'] for n in range(1, 5)}


SPEECH_BASE = 0x100000      # speech buffer (the NoSpeech loader passes a2 = 0; ours passes this chip RAM address)


def module_regions(mod):
    """list of (file, load_addr) for a module (excluding gmanager)."""
    if mod == 'speech':
        return [('speech.ppp', SPEECH_BASE)]
    if mod.startswith('nwlev'):
        return [(f'{mod}.ppp', LEVEL_PPP), (f'{mod}.ppc', LEVEL_PPC)]
    if mod == 'gm':
        return [('gmanager.ppp', G), ('gmanager.ppd', G + _size('gmanager.ppp')), ('gmanager.ppc', 0x1000)]
    regs = []
    addr = MOD_BASE
    for ext in ('ppp', 'ppd'):
        fn = f'{mod}.{ext}'
        if os.path.exists(os.path.join(RAW, fn + '.bin')):
            regs.append((fn, addr))
            addr += _size(fn)
    fn = f'{mod}.ppc'
    if os.path.exists(os.path.join(RAW, fn + '.bin')):
        regs.append((fn, CHIP_MOD))
    return regs


# Known entry points per unit (address list). More are found by control flow / constant propagation.
ENTRIES = {
    'gm': [G,
           G + 0x1D6,       # debug start: gm main loop, game-over branch (used by --start gameover)
           G + 0x1F6],      # end-sequence branch (--start ends)
    'gameover': [MOD_BASE],
    'logo': [CHIP_MOD,
             0x7A10],         # copied to free RAM and run there before frontend.ppc overwrites $7000
    'frontend': [MOD_BASE],
    'nwalker': [MOD_BASE],
    'ends': [MOD_BASE],
}

assert G + 0x71E8 == MOD_BASE


def _speech_entries():
    # speech.ppp starts with a table of sentence routines (BE32 file offsets from $14 on, ends at the first 0)
    b = open(os.path.join(RAW, 'speech.ppp.bin'), 'rb').read()
    out, o = [], 0x14
    while o + 4 <= len(b):
        v = int.from_bytes(b[o:o + 4], 'big')
        if v == 0 or v >= len(b):
            break
        out.append(SPEECH_BASE + v)
        o += 4
    return out


if os.path.exists(os.path.join(RAW, 'speech.ppp.bin')):
    ENTRIES['speech'] = _speech_entries()


# 68k routines replaced by native C implementations (src/native_*.c). Calls to these addresses
# (direct or through rt_call) go to the named C function; the 68k body is not emitted.
REPLACE = {
    ('gm', G + 0x51DA): 'nat_gm_dos',      # disk/DOS dispatcher: d0=0 -> load file a0 to a1
    ('gm', G + 0x61FA): 'nat_gm_unpack',   # RNC unpack with key d0, a0 -> a1
}


# Entry points found at run time (computed calls into code the static discovery could not see).
# The native build appends to this file when started with --learn; one "unit 0xADDR" per line.
LEARNED = os.path.join(os.path.dirname(__file__), 'entries_learned.txt')
if os.path.exists(LEARNED):
    for line in open(LEARNED):
        parts = line.split('#')[0].split()
        if len(parts) == 2:
            ENTRIES.setdefault(parts[0], []).append(int(parts[1], 16))
