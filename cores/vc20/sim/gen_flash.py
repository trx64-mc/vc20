"""T350 S11, S12: the models of the three flash cartridges (Final Expansion 3, Vic Flash Plugin, UltiMem) and the scenarios of the bench (tb_vc20_mega).

The models are written from VICE's source (src/vic20/cart/finalexpansion.c, vic-fp.c, ultimem.c, src/flash040core.c), not from the VHDL; the one place where they
differ on purpose is the bus: where VICE returns the last byte on the bus a read here gives $FF (the machine's open bus), and the RAM of the cartridge is zero at a power
cycle where VICE fills it with a pattern. The DDR2 window is the model's memory: the flash at 0, the RAM at RAM_BASE (FE3 0x80000, VFP 0x400000, UM 0x800000).

A flash chip is a state machine in VICE with alarms; the bench has no clock to compare with but the machine's own cycles, so the model is not timed except in the places
where a program can see time: a burst (step 8) is straight code of known cycles, a sector erase has its window of 50 cycles for more sectors and then a time of its own
(VICE's cycles divided by the core's SPEEDUP); between bursts the program only polls or delays. Anything the model cannot know (a step in the middle of an erase) is an error
of the generator, not of the core."""
import random

M32 = 0xFFFFFFFF
OPEN = 0xFF

def img_byte(o): return ((o * 0x9E3779B1) & M32) >> 24
def garb(o): return ((((o * 0x85EBCA6B) & M32) + 0x01234567) & M32) >> 24

# the ops of the bench (step 9): kind, a, b, c
OP_DIRTY, OP_ANY, OP_WON, OP_WOFF, OP_BUSY, OP_IDLE, OP_MARK, OP_QUIET = 1, 2, 3, 4, 5, 6, 7, 8

# VICE flash040core.c, flash_types[] (the three the cartridges use)
TYPES = {
    '040b': dict(size=0x80000, mfr=1, dev=0xA4, devaddr=1, m1=0x555, m2=0x2AA, mm=0x7FF, tog=0x40, smask=0x70000, tmo=50, tsect=1000000, tchip=8000000),
    '032b': dict(size=0x400000, mfr=1, dev=0x41, devaddr=1, m1=0x556, m2=0x2A9, mm=0x7FF, tog=0x44, smask=0x3F0000, tmo=50, tsect=1000000, tchip=64000000, swap=True),
    '064':  dict(size=0x800000, mfr=1, dev=0x7E, devaddr=2, m1=0xAAA, m2=0x555, mm=0xFFF, tog=0x40, smask=0x7F0000, tmo=50, tsect=500000, tchip=64000000),
}

class Gen(Exception):
    pass

class Chip:
    """flash040core.c. The sector erase and the chip erase end at settle() (a poll step); a burst can look at the chip while they run."""
    def __init__(s, sc, kind):
        s.sc = sc; s.k = kind; s.t = TYPES[kind]; s.reset()
    def reset(s):
        s.st = 'READ'; s.base = 'READ'; s.pb = 0; s.mask = set(); s.t0 = None; s.tstart = None
    def cyc(s, scn):                                  # the timer in cycles of the machine
        return max(scn // s.sc.speedup, 1)
    def now(s): return s.sc.now()
    def tick(s):
        now = s.now()
        if s.st == 'STMO':
            if now is None:
                s.to_sect(None)
            else:
                d = now - s.t0
                if d >= 64: s.to_sect(s.t0 + 51)
                elif d > 40: raise Gen('the model cannot tell if the sector erase window (50 cycles) is over: %d cycles' % d)
        if s.st in ('SECT', 'CHIP'):
            if now is None:
                raise Gen('a step while an erase runs')
            budget = s.cyc(s.t['tsect'] if s.st == 'SECT' else s.t['tchip'])
            if now - s.tstart > budget - 80:
                raise Gen('the burst is too long for the erase it runs in: %d of %d cycles' % (now - s.tstart, budget))
    def to_sect(s, at):
        s.st = 'SECT'; s.tstart = at
    def sector(s, a): return (a & s.t['smask']) >> 16
    def settle(s):
        """the end of an erase: what a poll waits for"""
        if s.st == 'STMO': s.to_sect(None)
        if s.st == 'SECT':
            for n in sorted(s.mask):
                s.sc.erase(n * 0x10000, 0x10000)
            s.mask = set(); s.st = s.base
        elif s.st == 'CHIP':
            s.sc.erase(0, s.t['size']); s.st = s.base
        elif s.st == 'SUSP':
            raise Gen('a poll in a suspended erase')
        elif s.st == 'PROGERR':
            raise Gen('a poll in a program error')
    def store(s, a, v):
        s.tick()
        t = s.t; st = s.st
        m1 = (a & t['mm']) == t['m1']; m2 = (a & t['mm']) == t['m2']
        if st == 'READ':
            if m1 and v == 0xAA: s.st = 'MAGIC1'
        elif st == 'MAGIC1':
            s.st = 'MAGIC2' if (m2 and v == 0x55) else s.base
        elif st == 'MAGIC2':
            if m1:
                if v == 0x90: s.st = 'AUTO'; s.base = 'AUTO'
                elif v == 0xF0: s.st = 'READ'; s.base = 'READ'
                elif v == 0xA0: s.st = 'PROG'
                elif v == 0x80: s.st = 'EMAGIC1'
                else: s.st = s.base
            else:
                s.st = s.base
        elif st == 'PROG':
            old = s.sc.mem[a]; new = old & v
            s.sc.mem[a] = new; s.sc.touch(a, a + 1); s.pb = v
            s.sc.dmark(a >> 12, 1)
            s.st = s.base if new == v else 'PROGERR'
        elif st == 'EMAGIC1':
            s.st = 'EMAGIC2' if (m1 and v == 0xAA) else s.base
        elif st == 'EMAGIC2':
            s.st = 'ESEL' if (m2 and v == 0x55) else s.base
        elif st == 'ESEL':
            if m1 and v == 0x10:
                s.st = 'CHIP'; s.pb = 0; s.tstart = s.now()
                if s.tstart is None: s.tstart = 0
            elif v == 0x30:
                s.mask.add(s.sector(a)); s.pb = 0; s.st = 'STMO'; s.t0 = s.now()
            else:
                s.st = s.base
        elif st == 'STMO':
            if v == 0x30:
                s.mask.add(s.sector(a))
            else:
                s.st = s.base; s.mask = set()
        elif st == 'SECT':
            if v == 0xB0: s.st = 'SUSP'
        elif st == 'SUSP':
            if v == 0x30: s.st = 'SECT'; s.tstart = s.now()
        elif st in ('PROGERR', 'AUTO'):
            if m1 and v == 0xAA: s.st = 'MAGIC1'
            if v == 0xF0: s.st = 'READ'; s.base = 'READ'
    def read(s, a):
        """(value, mask): the mask is $FF but where a bit is the clock's"""
        s.tick()
        t = s.t; st = s.st
        if st == 'AUTO':
            if t.get('swap') and (a & 0xFF) < 4: a = (0, 2, 1, 3)[a & 3]
            if (a & 0xFF) == 0: return t['mfr'], 0xFF
            if (a & 0xFF) == t['devaddr']: return t['dev'], 0xFF
            if (a & 0xFF) == 2: return 0, 0xFF
            return s.sc.mem[a], 0xFF
        if st == 'PROGERR':
            return ((s.pb ^ 0x80) & 0x80) | 0x20, 0xBF
        if st in ('SUSP', 'CHIP', 'SECT', 'STMO'):
            v = s.pb; s.pb ^= t['tog']
            if st != 'STMO': v |= 0x08
            return v, 0xFF
        return s.sc.mem[a], 0xFF

class Sc:
    """the scenario: the model's DDR2 content, the dirty map, the cartridge, and the way steps and bursts are written"""
    def __init__(s, G, flash_size, ram_base, ram_size, alloc, speedup):
        s.G = G; s.speedup = speedup; s.fs = flash_size; s.rb = ram_base; s.rs = ram_size
        s.mem = bytearray(img_byte(o) for o in range(flash_size)) + bytearray(garb(o) for o in range(flash_size, alloc))
        G.mem_layout = (flash_size, ram_base, ram_size, alloc, speedup); G.mem_model = s.mem
        s.dirty = set(); s.any = False; s.burst = None; s.cart = None; s.wset = None; s.wrange = None
        s.zero_ram()
    # the model
    def now(s): return None if s.burst is None else s.burst.cyc
    def touch(s, lo, hi): s.G.touched.append((lo, hi))
    def zero_ram(s):
        s.mem[s.rb:s.rb + s.rs] = bytes(s.rs); s.touch(s.rb, s.rb + s.rs)
    def erase(s, lo, n):
        s.mem[lo:lo + n] = b'\xff' * n; s.touch(lo, lo + n); s.dmark(lo >> 12, n >> 12)
    def dmark(s, lo, cnt):
        for p in range(lo, lo + cnt): s.dirty.add(p)
        if s.wset is not None:
            for p in range(lo, lo + cnt):
                if s.wrange[0] <= p < s.wrange[0] + s.wrange[1]: s.wset.add(p)
        s.any = True
    # steps
    def W(s, a, v):
        s.cart.write(a, v)
        if s.burst is not None: s.burst.w(a, v)
        else: s.G.steps.append((1, a, v))
    def R(s, a):
        val, mask = s.cart.read(a)
        if s.burst is not None:
            s.burst.r(a, val, mask)
        else:
            if mask != 0xFF: s.G.steps.append((7, 0, mask))
            s.G.steps.append((2, a, val)); s.G.nreads += 1
        return val
    def P(s, a):                                      # poll until $FF: the erase ends
        assert s.burst is None
        s.cart.chip.settle()
        s.G.steps.append((3, a, 0xFF))
    def D(s, n):                                      # n loops of about 25 cycles
        assert s.burst is None
        s.cart.chip.tick()
        s.G.steps.append((6, n, 0))
    def cancel_ok(s):
        c = s.cart.chip
        if c.st == 'STMO': c.to_sect(None)
        if c.st == 'SECT' and c.cyc(c.t['tsect']) < 900: raise Gen('the reset may come after the erase')
        if c.st == 'CHIP' and c.cyc(c.t['tchip']) < 900: raise Gen('the reset may come after the erase')
    def BTN(s):
        assert s.burst is None
        s.cancel_ok()
        s.cart.reset(); s.G.steps.append((4, 0, 0))
    def PWR(s):
        assert s.burst is None
        s.cancel_ok()
        s.cart.power(); s.G.steps.append((5, 0, 0))
        s.dirty = set(); s.any = False
    def begin(s):
        assert s.burst is None
        s.burst = s.G.Burst(); return s.burst
    def end(s):
        b = s.burst
        s.G.bursts.append(b); s.G.steps.append((8, b, 0))
        s.burst = None
    def OP(s, kind, a=0, b=0, c=0):
        assert s.burst is None
        if s.cart.chip.st in ('STMO', 'SECT', 'CHIP') and kind not in (OP_BUSY, OP_IDLE): raise Gen('an op while an erase runs')
        s.G.ops.append((kind, a, b, c)); s.G.steps.append((9, 0, len(s.G.ops) - 1))
    # ops
    def dirty_check(s, lo, cnt):
        """the bench tests the pieces and clears them; the model says which are marked"""
        off = len(s.G.dstr)
        for p in range(lo, lo + cnt):
            s.G.dstr.append('1' if p in s.dirty else '0'); s.dirty.discard(p)
        s.OP(OP_DIRTY, lo, cnt, off)
    def any_check(s, clear):
        s.OP(OP_ANY, 1 if s.any else 0, 1 if clear else 0)
        if clear: s.any = False
    def watch_on(s, lo, cnt):
        s.wrange = (lo, cnt); s.wset = set(p for p in s.dirty if lo <= p < lo + cnt)
        s.OP(OP_WON, lo, cnt)
    def watch_off(s):
        off = len(s.G.dstr); lo, cnt = s.wrange
        for p in range(lo, lo + cnt): s.G.dstr.append('1' if p in s.wset else '0')
        for p in s.wset: s.dirty.discard(p)
        s.wset = None
        s.OP(OP_WOFF, lo, cnt, off)
    def busy_now(s):
        c = s.cart.chip
        if c.st == 'STMO': c.to_sect(None)
        if c.st in ('SECT', 'CHIP'):
            if c.cyc(c.t['tsect'] if c.st == 'SECT' else c.t['tchip']) < 900: raise Gen('the erase may be over at the op')
            return 1
        return 1 if c.st == 'SUSP' else 0
    def busy(s, v=None): s.OP(OP_BUSY, s.busy_now() if v is None else v)
    def idle(s): s.OP(OP_IDLE)


# ---- the cartridges ---------------------------------------------------------------------------------------------------
class Cart:
    RAM = 0
    def ram(s, f): return s.sc.mem[s.RAM + f]
    def ramw(s, f, v):
        s.sc.mem[s.RAM + f] = v; s.sc.touch(s.RAM + f, s.RAM + f + 1)

class FE3(Cart):
    """finalexpansion.c: 512 KB flash (29F040B) at 0, 512 KB RAM at 0x80000, registers A and B at $9C02, $9C03"""
    RAM = 0x80000
    def __init__(s, sc):
        s.sc = sc; sc.cart = s; s.chip = Chip(sc, '040b'); s.ra = 0; s.rb = 0; s.lock = 1
    def power(s): s.reset(); s.sc.zero_ram()
    def reset(s): s.chip.reset(); s.ra = 0; s.rb = 0; s.lock = 1
    def locked(s): return bool(s.rb & 0x80) or ((s.ra & 0xE0) == 0 and s.lock)
    def calc(s, a, bank, base):
        f = (a & 0x1FFF) | (bank * 0x8000) | base
        if s.rb & 0x20: f ^= 0x2000
        if s.rb & 0x40: f ^= 0x4000
        return f
    def blk0_read(s, a):
        if s.rb & 1: return None
        mode = s.ra & 0xE0
        if mode in (0x60, 0x80, 0xC0, 0x40, 0xA0): return s.ram(s.calc(a, 0, 0))
        return None
    def blk0_write(s, a, v):
        if s.rb & 1: return
        mode = s.ra & 0xE0; f = s.calc(a, 0, 0)
        if mode in (0x60, 0x80, 0xC0):
            if not (s.ra & 1): s.ramw(f, v)
        elif mode in (0x40, 0xA0): s.ramw(f, v)
    def io_read(s, a, blk, base, sel):
        mode = s.ra & 0xE0
        if mode in (0x20, 0x40, 0xA0): bank = s.ra & 0x0F
        elif mode == 0x60: bank = 0 if sel else 1
        elif mode == 0x80: bank = 1
        elif mode == 0xC0: bank = 2 if sel else 1
        else: bank = 0
        f = s.calc(a, bank, base)
        if mode == 0x00: return s.chip.read(f) if blk == 5 else None
        if mode in (0x20, 0x40): return s.chip.read(f)
        if mode == 0x60: return s.chip.read(f) if sel else (s.ram(f), 0xFF)
        if mode in (0x80, 0xC0, 0xA0): return (s.ram(f), 0xFF)
        return None
    def io_write(s, a, v, blk, base, sel):
        mode = s.ra & 0xE0
        if mode in (0x20, 0xA0): bank = s.ra & 0x0F
        elif mode in (0x00, 0x40): bank = 1
        elif mode in (0x60, 0x80): bank = 2 if sel else 1
        elif mode == 0xC0: bank = 1
        else: bank = 0
        f = s.calc(a, bank, base)
        if mode == 0x20: s.chip.store(f, v)
        elif mode in (0x60, 0x00, 0x80, 0xC0, 0x40, 0xA0): s.ramw(f, v)
    def read(s, a):
        """(value, mask) of a CPU read the cartridge answers; $FF where VICE returns the last byte on the bus"""
        r = s.read_(a)
        if r is None: return OPEN, 0xFF
        if isinstance(r, tuple): return r
        return r, 0xFF
    def read_(s, a):
        if 0x0400 <= a < 0x1000: return s.blk0_read(a)
        blks = ((0x2000, 1, 0x0000, 0x02), (0x4000, 2, 0x2000, 0x04), (0x6000, 3, 0x4000, 0x08), (0xA000, 5, 0x6000, 0x10))
        for lo, blk, base, selbit in blks:
            if lo <= a < lo + 0x2000:
                if blk == 5: s.lock = 1
                if s.rb & (1 << {1: 1, 2: 2, 3: 3, 5: 4}[blk]): return None
                return s.io_read(a, blk, base, s.ra & selbit)
        if 0x9C00 <= a < 0xA000:
            if not s.locked():
                if (a & 3) == 2: return s.ra
                if (a & 3) == 3: return s.rb
            return None
        return None
    def write(s, a, v):
        if 0x0400 <= a < 0x1000: s.blk0_write(a, v); return False
        blks = ((0x2000, 1, 0x0000, 0x02), (0x4000, 2, 0x2000, 0x04), (0x6000, 3, 0x4000, 0x08), (0xA000, 5, 0x6000, 0x10))
        for lo, blk, base, selbit in blks:
            if lo <= a < lo + 0x2000:
                if blk == 5: s.lock = 0
                if s.rb & (1 << {1: 1, 2: 2, 3: 3, 5: 4}[blk]): return False
                s.io_write(a, v, blk, base, s.ra & selbit)
                return False
        if 0x9C00 <= a < 0xA000 and not s.locked():
            if (a & 3) == 2: s.ra = v
            elif (a & 3) == 3: s.rb = v
        return False

class VFP(Cart):
    """vic-fp.c: 4 MB flash (29F032B, A0/A1 swapped in the autoselect) at 0, 32 KB RAM at 0x400000, bank register (even) and configuration register (odd) at $9800-$9BFF"""
    RAM = 0x400000
    def __init__(s, sc):
        s.sc = sc; sc.cart = s; s.chip = Chip(sc, '032b'); s.bank = 0; s.cfg = 0x40
    def power(s): s.reset(); s.sc.zero_ram()
    def reset(s): s.chip.reset(); s.bank = 0; s.cfg = 0x40
    def read(s, a):
        c = s.cfg
        if 0x0400 <= a < 0x1000:
            return (s.ram((a & 0x1FFF) + 0x2000), 0xFF) if (c & 0x18) == 0x08 else (OPEN, 0xFF)
        if 0x2000 <= a < 0x4000:
            return (s.ram(a), 0xFF) if (c & 0x18) == 0x18 else (OPEN, 0xFF)
        if 0x4000 <= a < 0x8000: return s.ram(a), 0xFF
        if 0xA000 <= a < 0xC000:
            if c & 0x20: return s.ram(a & 0x1FFF), 0xFF
            return s.chip.read((a & 0x1FFF) | ((s.bank | ((c & 1) << 8)) << 13))
        if 0x9800 <= a < 0x9C00:
            if c & 0x80: return OPEN, 0xFF
            return (c if a & 1 else s.bank), 0xFF
        return OPEN, 0xFF
    def write(s, a, v):
        c = s.cfg
        if 0x0400 <= a < 0x1000:
            if (c & 0x18) == 0x08: s.ramw((a & 0x1FFF) + 0x2000, v)
        elif 0x2000 <= a < 0x4000:
            if (c & 0x18) == 0x18: s.ramw(a, v)
        elif 0x4000 <= a < 0x8000: s.ramw(a, v)
        elif 0xA000 <= a < 0xC000:
            if c & 0x40: pass
            elif c & 0x20: s.ramw(a & 0x1FFF, v)
            else: s.chip.store((a & 0x1FFF) | ((s.bank | ((c & 1) << 8)) << 13), v)
        elif 0x9800 <= a < 0x9C00:
            if not (c & 0x80):
                if a & 1: s.cfg = v & 0xF9
                else: s.bank = v
        return False

class UM(Cart):
    """ultimem.c: 8 MB flash (S29GL064N) and 1 MB RAM, or (small) 512 KB flash (29F040B) and 512 KB RAM; 16 registers at $9FF0; RAM at 0x800000"""
    RAM = 0x800000
    RESET = (6, 0, 64, 0x11, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 0, 0, 0)
    def __init__(s, sc, small):
        s.sc = sc; sc.cart = s; s.small = small
        s.rom_size = 0x80000 if small else 0x800000; s.ram_size = 0x80000 if small else 0x100000
        s.chip = Chip(sc, '040b' if small else '064'); s.u = list(s.RESET); s.u[3] = 0x12 if small else 0x11
    def power(s): s.reset(True); s.sc.zero_ram()
    def reset(s, hard=True):
        s.chip.reset()
        if hard:
            s.u = list(s.RESET); s.u[3] = 0x12 if s.small else 0x11
    def st(s, shift, reg): return (reg >> shift) & 3
    def addr(s, r): return (s.u[r + 1] << 21) | (s.u[r] << 13)
    def acc(s, a, state, r, w, v=None, off=None):
        """one block: state 0 off, 1 flash, 2 RAM read only, 3 RAM; off = the offset in the 8 KB (or the place in the I/O address) when the block is not a plain 8 KB"""
        o = ((a & 0x1FFF) if off is None else off) + s.addr(r)
        if state == 0: return OPEN, 0xFF
        if state == 1:
            o &= s.rom_size - 1
            if w: s.chip.store(o, v); return None
            return s.chip.read(o)
        o &= s.ram_size - 1
        if w:
            if state == 3: s.ramw(o, v)
            return None
        return s.ram(o), 0xFF
    def io3_seq(s, off):
        u = s.u
        if off == 0x355: u[16] = 1 if u[16] == 0 else 0
        elif off == 0x3AA: u[16] = 2 if u[16] == 1 else 0
        elif off == 0x301:
            if u[16] == 2: u[0] &= ~0x80
            u[16] = 0
        elif off >= 0x300: u[16] = 0
    def read(s, a):
        u = s.u
        if 0x0400 <= a < 0x1000: return s.acc(a, u[1] & 3, 4, False)
        if 0x2000 <= a < 0x4000: return s.acc(a, (u[2] >> 0) & 3, 8, False)
        if 0x4000 <= a < 0x6000: return s.acc(a, (u[2] >> 2) & 3, 10, False)
        if 0x6000 <= a < 0x8000: return s.acc(a, (u[2] >> 4) & 3, 12, False)
        if 0xA000 <= a < 0xC000: return s.acc(a, (u[2] >> 6) & 3, 14, False)
        if 0x9800 <= a < 0x9C00: return s.acc(a, (u[1] >> 2) & 3, 6, False, off=((a - 0x9800) | 0x1800))
        if 0x9C00 <= a < 0xA000:
            off = a - 0x9C00
            if u[0] & 0x80:
                s.io3_seq(off)
                if off >= 0x3F0: return OPEN, 0xFF
            elif off >= 0x3F0:
                return u[off & 0xF], 0xFF
            return s.acc(a, (u[1] >> 4) & 3, 6, False, off=(off | 0x1C00))
        return OPEN, 0xFF
    def write(s, a, v):
        u = s.u
        if 0x0400 <= a < 0x1000: s.acc(a, u[1] & 3, 4, True, v)
        elif 0x2000 <= a < 0x4000: s.acc(a, (u[2] >> 0) & 3, 8, True, v)
        elif 0x4000 <= a < 0x6000: s.acc(a, (u[2] >> 2) & 3, 10, True, v)
        elif 0x6000 <= a < 0x8000: s.acc(a, (u[2] >> 4) & 3, 12, True, v)
        elif 0xA000 <= a < 0xC000: s.acc(a, (u[2] >> 6) & 3, 14, True, v)
        elif 0x9800 <= a < 0x9C00: s.acc(a, (u[1] >> 2) & 3, 6, True, v, off=((a - 0x9800) | 0x1800))
        elif 0x9C00 <= a < 0xA000:
            off = a - 0x9C00
            if u[0] & 0x80:
                s.io3_seq(off)
                if off >= 0x3F0: return False
            elif off >= 0x3F0:
                r = off & 0xF
                mask = (0xC7, 0x3F, 0xFF, 0, 0xFF, 7, 0xFF, 7, 0xFF, 7, 0xFF, 7, 0xFF, 7, 0xFF, 7)[r]
                v &= mask
                if r == 0:
                    v |= 6
                    if v & 0x40:
                        u[0] = v & ~0x40; s.chip.reset()          # the soft reset of the machine: the registers stay, the flash chip is reset
                        return True
                elif r == 3: return False
                elif r in (7, 9, 11, 13, 15):
                    if s.small: v = 0
                elif r in (6, 8, 10, 12, 14):
                    if s.small: v &= 0x3F
                u[r] = v
                return False
            s.acc(a, (u[1] >> 4) & 3, 6, True, v, off=(off | 0x1C00))
        return False


# ---- the scenarios ----------------------------------------------------------------------------------------------------
BLOCKS = ((0x0400, 0x1000), (0x2000, 0x4000), (0x4000, 0x6000), (0x6000, 0x8000), (0xA000, 0xC000))

def probe(sc, lo, hi, w=True, tag=0, mid=False):
    """a block: its first byte, its last (and a place in the middle); then a write at each and a read of each"""
    ads = [lo, hi - 1] + ([lo + ((hi - lo) // 3) + (tag * 37 & 0xFF)] if mid else [])
    for a in ads: sc.R(a)
    if w:
        for i, a in enumerate(ads): sc.W(a, ((0x31 + tag) ^ (0x6D * i)) & 0xFF)
        for a in ads: sc.R(a)

class Adapter:
    """how a flash cartridge shows an offset of its flash at one CPU address (the registers it needs are written on the way)"""

class FE3Ad(Adapter):
    name = 'fe3'; chip = '040b'; M1 = 0x555; M2 = 0x2AA; size = 0x80000; nsect = 8
    def __init__(s, sc): s.sc = sc
    def setup(s, X):
        c = s.sc.cart; bank = (X >> 15) & 15
        if c.locked(): s.sc.W(0xA001, 0x5C)
        if c.ra != (0x20 | bank): s.sc.W(0x9C02, 0x20 | bank)
        if c.rb != 0: s.sc.W(0x9C03, 0)
        return (0x2000, 0x4000, 0x6000, 0xA000)[(X >> 13) & 3] + (X & 0x1FFF)
    def ram_page(s):                                  # (the registers, the page's hi byte) of a page of RAM
        c = s.sc.cart
        if c.locked(): s.sc.W(0xA001, 0x5C)
        if c.ra != 0xA5: s.sc.W(0x9C02, 0xA5)
        if c.rb != 0: s.sc.W(0x9C03, 0)
        return 0x44
    def back(s): pass

class VFPAd(Adapter):
    name = 'vfp'; chip = '032b'; M1 = 0x556; M2 = 0x2A9; size = 0x400000; nsect = 64
    def __init__(s, sc): s.sc = sc
    def setup(s, X):
        c = s.sc.cart; cfg = (X >> 21) & 1
        if c.cfg != cfg: s.sc.W(0x9801, cfg)
        if c.bank != ((X >> 13) & 0xFF): s.sc.W(0x9800, (X >> 13) & 0xFF)
        return 0xA000 + (X & 0x1FFF)
    def ram_page(s): return 0x50                      # RAM at $4000-$7FFF is there whatever the configuration says

class UMAd(Adapter):
    def __init__(s, sc, small):
        s.sc = sc; s.small = small; s.name = 'um5' if small else 'um'
        s.chip = '040b' if small else '064'; s.M1 = 0x555 if small else 0xAAA; s.M2 = 0x2AA if small else 0x555
        s.size = 0x80000 if small else 0x800000; s.nsect = 8 if small else 128
    def setup(s, X):
        c = s.sc.cart; u = c.u
        if u[0] & 0x80: s.sc.W(0x9F55, 0); s.sc.W(0x9FAA, 0); s.sc.W(0x9F01, 0)
        if u[2] & 0xC0 != 0x40: s.sc.W(0x9FF2, (u[2] & 0x3F) | 0x40)
        if u[14] != (X >> 13) & 0xFF: s.sc.W(0x9FFE, (X >> 13) & 0xFF)
        if not s.small and u[15] != (X >> 21) & 7: s.sc.W(0x9FFF, (X >> 21) & 7)
        return 0xA000 + (X & 0x1FFF)
    def soft(s):                                      # the UltiMem's own reset (register 0 b6): the registers stay, the chip is reset
        s.sc.W(0x9FF0, 0x41)
    def ram_page(s):
        c = s.sc.cart; u = c.u
        if u[2] & 0x30 != 0x30: s.sc.W(0x9FF2, (u[2] & 0xCF) | 0x30)      # BLK3 RAM
        if u[12] != 3: s.sc.W(0x9FFC, 3)
        if u[13] != 0: s.sc.W(0x9FFD, 0)
        return 0x70

def flash_ops(sc, ad, rnd):
    """the chip's commands through the cartridge: autoselect, byte program, program over bits, error and its end, sector and chip erase with the poll and the toggle bits,
    several sectors in the window, an abort, a suspend, a write during an erase, a reset and a power cycle during one, the dirty map and the busy flag"""
    c = sc.cart; ch = c.chip; M1, M2 = ad.M1, ad.M2
    W, R = sc.W, sc.R
    def wr(X, v): W(ad.setup(X), v)
    def rd(X): return R(ad.setup(X))
    def C(v):                                         # the command prefix and the command byte
        wr(M1, 0xAA); wr(M2, 0x55); wr(M1, v)
    def ERASE_PRE():                                  # the first five writes of an erase
        C(0x80); wr(M1, 0xAA); wr(M2, 0x55)
    def old(X): return sc.mem[X]
    sz = ad.size; secs = ad.nsect
    # 1. autoselect and its end; reads of data in between do not end it
    C(0x90)
    for X in (0, 1, 2, 3, 4, 5, 0x80, 0xFF, 0x100, 0x101, 0x102, 0x103, 0x2000, 0x2001, 0x2002, 0x10000, 0x10001, 0x10002, 0x10003, 0x18000, 0x18001): rd(X)
    wr(0, 0xF0); [rd(X) for X in (0, 1, 2, 3, 0x1000)]
    C(0x90); rd(0); rd(1); C(0xF0); rd(0); rd(1)      # the reset by the sequence
    C(0x90); wr(0x1234, 0xF0); rd(1); C(0x90); rd(0x30001)
    wr(0x7777, 0xF0)
    sc.dirty_check(0, sz >> 12)
    sc.any_check(True)
    # 2. byte program: the bits only go down, an error shows in the status and ends with F0 or by the sequence
    Xs = [0x1000, 0x1001, 0x1FFF, 0x2000, 0x8000, 0xFFFF, 0x10000, 0x1FFFF, 0x3FFF0 & (sz - 1), (sz >> 1) + 0x123, sz - 1, sz - 0x1001]
    for X in Xs:
        o = old(X); v = o & rnd.randrange(256)
        rd(X); C(0xA0); wr(X, v); rd(X)
        # a second program over it: more zeros
        v2 = v & rnd.randrange(256); C(0xA0); wr(X, v2); rd(X)
    sc.dirty_check(0, sz >> 12)
    for i, X in enumerate((0x4000, 0x4001, sz - 0x2000, 0x20000 + 77)):
        o = old(X)
        if o == 0xFF: continue
        v = (o ^ 0xFF) | (1 << (i % 8)) if (o ^ 0xFF) & 0xFF else 0xFF
        C(0xA0); wr(X, v)                            # a bit that is 0 in the byte goes to 1: the program fails
        rd(X); rd(X); rd(X + 1)                       # the status (bit 6 is the clock's), data is not there
        if i % 2 == 0: wr(X, 0xF0)
        else: C(0xF0)
        rd(X); rd(X + 1)
    # an error without the F0: the next command sequence brings the chip back (the sequence works from the error state)
    X = 0x4100; o = old(X)
    if o != 0xFF:
        C(0xA0); wr(X, 0xFF if o != 0xFF else 0); rd(X); C(0x90); rd(0); rd(1); C(0xF0); rd(X)
    # 3. the sequence broken in every way: nothing happens
    wr(M1, 0xAA); wr(M1 + 1, 0x55); wr(M1, 0xA0); wr(0x5000, 0x00); rd(0x5000)          # the second byte at the wrong address
    wr(M1, 0xAA); wr(M2, 0x54); wr(M1, 0xA0); wr(0x5000, 0x00); rd(0x5000)
    wr(M2, 0xAA); wr(M2, 0x55); wr(M1, 0xA0); wr(0x5000, 0x00); rd(0x5000)
    wr(M1, 0xAA); wr(M2, 0x55); wr(M2, 0xA0); wr(0x5000, 0x00); rd(0x5000)               # the command at the second address
    wr(M1, 0xAB); wr(M2, 0x55); wr(M1, 0xA0); wr(0x5000, 0x00); rd(0x5000)
    wr(M1, 0xAA); rd(0x5001); wr(M2, 0x55); rd(0x5002); wr(M1, 0x90); rd(0); rd(1); wr(0, 0xF0)      # reads do not end a sequence
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x91); wr(0x5000, 0x00); rd(0x5000)
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0xF0); wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x90); rd(1); wr(0, 0xF0)
    C(0x80); wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x20); wr(0x5000, 0x00); rd(0x5000)      # an erase sequence that does not end in 10 / 30
    C(0x80); wr(M1, 0xAA); wr(M2, 0x54); wr(M1, 0x10); rd(0x5000)
    C(0x80); wr(M1, 0xAB); wr(M2, 0x55); wr(M1, 0x10); rd(0x5000)
    C(0x80); wr(M1, 0x55); rd(0x5000)
    C(0x80); wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x30 if False else 0x11); rd(0x5000)   # 11 is neither
    # 4. a program in the state "autoselect" comes back to it
    C(0x90); C(0xA0); wr(0x6000, old(0x6000) & 0x3C); rd(0); rd(1); rd(0x6000); wr(0, 0xF0); rd(0x6000)
    sc.dirty_check(0, sz >> 12)
    # 5. a sector erase, one: cached data, then the erase, the poll, FF; the neighbours stay
    sec = 2; S0 = sec * 0x10000
    for X in (S0, S0 + 1, S0 + 0x8000, S0 + 0xFFFF, S0 - 1, S0 + 0x10000):
        rd(X)
    C(0xA0); wr(S0 + 0x40, old(S0 + 0x40) & 0x0F)
    ERASE_PRE(); wr(S0 + 0x1234, 0x30)
    sc.busy()
    sc.P(ad.setup(S0 + 0x77))
    for X in (S0, S0 + 1, S0 + 0x40, S0 + 0x8000, S0 + 0xFFFF, S0 - 1, S0 + 0x10000, S0 + 0x10001): rd(X)
    sc.busy(0)
    sc.dirty_check(0, sz >> 12)
    sc.any_check(True)
    # the erased sector takes a program exactly, a second time with new zeros
    C(0xA0); wr(S0 + 5, 0x5A); rd(S0 + 5); C(0xA0); wr(S0 + 5, 0x58); rd(S0 + 5); C(0xA0); wr(S0 + 5, 0x59); rd(S0 + 5); wr(0, 0xF0)
    sc.dirty_check(S0 >> 12, 16)
    # 6. several sectors in the window of 50 cycles, the status in the window and after it, a write during the erase, the end
    secA, secB, secC = 1, 4, secs - 1
    for sx in (secA, secB, secC, 0, 3):
        for X in (sx * 0x10000 + 3, sx * 0x10000 + 0xFFFC): rd(X)
    ERASE_PRE()
    XA, XB, XC = secA * 0x10000 + 0x100, secB * 0x10000 + 0x200, secC * 0x10000 + 0x300
    b = sc.begin()
    wr(XA, 0x30); wr(XB, 0x30); wr(XC, 0x30)          # three sectors in the window of 50 cycles
    b.wait(14)                                        # the window is over
    rd(XA); rd(XA); rd(XB); rd(XC)                    # DQ3 set, DQ6 toggles
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0xA0); wr(XA + 7, 0x00)       # a command during the erase: ignored
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x10)          # a chip erase in a sector erase: ignored
    rd(XA + 9)
    sc.end()
    sc.busy()
    sc.P(ad.setup(XB + 5))
    for sx in range(secs):
        if sx in (secA, secB, secC, 0, 3, 5): rd(sx * 0x10000 + 3); rd(sx * 0x10000 + 0xFFFC)
    sc.busy(0)
    sc.dirty_check(0, sz >> 12)
    # one sector, and the status in the window (DQ3 clear, DQ6 toggling) and after it (DQ3 set)
    XD = 6 * 0x10000 % sz + 0x400
    rd(XD); rd(XD + 1)
    ERASE_PRE()
    b = sc.begin()
    wr(XD, 0x30)
    rd(XD); rd(XD); rd(XD)
    b.wait(14)
    rd(XD); rd(XD); rd(XD + 2)
    sc.end()
    sc.P(ad.setup(XD + 3))
    rd(XD); rd(XD + 1)
    sc.dirty_check(0, sz >> 12)
    # 7. a write that is not 30 in the window ends the erase before it began
    for X in (0x30003, 0x30004): rd(X)
    ERASE_PRE()
    b = sc.begin()
    wr(0x30100, 0x30); wr(0x30100, 0x00); rd(0x30003); rd(0x30003)
    sc.end()
    sc.D(40)
    for X in (0x30003, 0x30004, 0x3FFFF): rd(X)
    sc.dirty_check(0, sz >> 12)
    ERASE_PRE()
    b = sc.begin()
    wr(0x30100, 0x30); wr(0x50100, 0x30); wr(0x50100, 0xB0); rd(0x30003)
    sc.end()
    sc.D(40)
    for X in (0x30003, 0x50004): rd(X)
    # 8. suspend and resume
    ERASE_PRE()
    XS = 0x10000 * min(5, secs - 1) + 0x80
    for X in (XS + 1, XS + 2, XS + 0xFF00): rd(X)
    b = sc.begin()
    wr(XS, 0x30)
    b.wait(24)
    wr(XS, 0xB0)                                      # suspend: only 30 goes on
    rd(XS); rd(XS); rd(XS + 1)
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0xA0); wr(XS + 9, 0x00)
    rd(XS)
    wr(XS, 0x30)                                      # resume
    rd(XS); rd(XS)
    sc.end()
    sc.P(ad.setup(XS + 1))
    for X in (XS + 1, XS + 2, XS + 0xFF00): rd(X)
    sc.dirty_check(0, sz >> 12)
    # 9. a reset key during an erase (the sector stays), a power cycle during a chip erase (the flash stays)
    XR = 0x10000 * 3 + 0x40
    rd(XR); rd(XR + 1)
    C(0xA0); wr(XR, old(XR) & 0xF0); rd(XR)
    ERASE_PRE(); wr(XR + 5, 0x30)
    sc.BTN()
    for X in (XR, XR + 1, XR + 0x1000, 0, 1): rd(X)
    sc.dirty_check(0, sz >> 12)
    C(0x80); wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x10)
    sc.PWR()
    for X in (XR, XR + 1, XR + 0x1000, 0, 1, sz - 1): rd(X)
    sc.dirty_check(0, sz >> 12)
    # a reset in the autoselect state and in a program error
    C(0x90); sc.BTN(); rd(0); rd(1); rd(2)
    X = 0x4200
    if old(X) != 0xFF:
        C(0xA0); wr(X, 0xFF); rd(X); sc.BTN(); rd(X)
    # 10. the chip erase: busy, the poll, the dirty map of all, then programs on erased flash
    for X in (0, 0x12345 % sz, sz - 1, sz >> 1): rd(X)
    ERASE_PRE(); wr(M1, 0x10)
    sc.busy()
    sc.P(ad.setup(0x100))
    sc.busy(0)
    for X in (0, 1, 0x12345 % sz, sz >> 1, sz - 2, sz - 1): rd(X)
    sc.dirty_check(0, sz >> 12)
    sc.any_check(False); sc.any_check(True); sc.any_check(False)
    for X in (0x77, 0x2001 + 0x10000, sz - 3):
        C(0xA0); wr(X, 0xA5); rd(X); C(0xA0); wr(X, 0x25); rd(X); C(0xA0); wr(X, 0xA6); rd(X); wr(0, 0xF0)
    sc.dirty_check(0, sz >> 12)
    # 11. the cartridge's own reset (UltiMem register 0 b6) puts the chip back into its read state, in autoselect and in a program error; the flash stays
    if hasattr(ad, 'soft'):
        C(0x90); rd(0); rd(1); ad.soft(); rd(0); rd(1); rd(2)
        X = 0x4300; C(0xA0); wr(X, 0x0F); rd(X); C(0xA0); wr(X, 0xF0); rd(X); ad.soft(); rd(X)
        ERASE_PRE(); wr(0x20000 + 9, 0x30)
        ad.soft()                                     # the erase never comes
        rd(0x20000 + 9); rd(0x20000 + 10)

def flash_burst_ops(sc, ad, rnd):
    """the dirty map while the machine programs, and a program next to a program in one cache line"""
    c = sc.cart; ch = c.chip; M1, M2 = ad.M1, ad.M2
    W, R = sc.W, sc.R
    def wr(X, v): W(ad.setup(X), v)
    def rd(X): return R(ad.setup(X))
    # erase the lot, so that programs are exact
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x80); wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x10)
    sc.P(ad.setup(0x10))
    sc.dirty_check(0, ad.size >> 12); sc.any_check(True)
    # programs back to back in one burst: cache lines, the posted writes, the status of every one
    X0 = 0x2000 + 0x10000 * 2
    b = sc.begin()
    for i in range(6):
        wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0xA0); wr(X0 + i, 0x80 + 5 * i)
        rd(X0 + i)
    for i in range(6): rd(X0 + i)
    sc.end()
    for i in range(6): rd(X0 + i)
    sc.dirty_check(X0 >> 12, 4)
    # the same while the bench tests and clears the pieces: every piece programmed must be seen by a test (OP watch)
    ps = [0x0040, 0x1040, 0x2040, 0x3040, 0x8041, 0x9042, 0xA043, 0xB044]
    lo = 0; cnt = 16
    sc.watch_on(lo, cnt)
    for rep in range(3):
        b = sc.begin()
        for i, X in enumerate(ps[:4 + 4 * (rep % 2)]):
            wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0xA0); wr(X + rep, 0x60 + i + 16 * rep)
        b.wait(40)
        for i, X in enumerate(ps[:4 + 4 * (rep % 2)]): rd(X + rep)
        sc.end()
        sc.D(200)
    sc.watch_off()
    sc.any_check(True)
    # then a program per step while it watches, and one erase
    sc.watch_on(0, 32)
    for k in range(5):
        X = 0x1000 * (k * 5 + 1) + 0x11
        C = lambda v: (wr(M1, 0xAA), wr(M2, 0x55), wr(M1, v))
        C(0xA0); wr(X, 0x3C + k); rd(X)
    wr(M1, 0xAA); wr(M2, 0x55); wr(M1, 0x80); wr(M1, 0xAA); wr(M2, 0x55); wr(0x10000, 0x30)
    sc.P(ad.setup(0x10010))
    sc.watch_off()

def scen_flashf(sc, ad, rnd):
    flash_ops(sc, ad, rnd)
    flash_burst_ops(sc, ad, rnd)


# ---- Final Expansion 3: the registers and the modes -------------------------------------------------------------------------
def fe3_unlock(sc):
    if sc.cart.locked(): sc.W(0xA001, 0x5C)

def fe3_regs(sc, a, b=0):
    fe3_unlock(sc)
    if sc.cart.ra != a: sc.W(0x9C02, a)
    if sc.cart.rb != b: sc.W(0x9C03, b)

def scen_fe3(sc, rnd):
    R, W = sc.R, sc.W
    # 1. the start mode and its lock: block 5 shows the flash, nothing else answers, the registers are locked until a write to block 5
    for a in (0x9C02, 0x9C03, 0x9C00, 0x9C01, 0x9FFE, 0x9FFF, 0x2000, 0x3FFF, 0x4000, 0x7FFF, 0x0400, 0x0FFF): R(a)
    W(0x9C02, 0x20); W(0x9C03, 0x11); R(0x9C02); R(0x9C03)
    for a in (0xA000, 0xA555, 0xB123, 0xBFFF): R(a)
    W(0xA000, 0x11)                                   # the write is to the RAM, the registers are open
    for a in (0x9C02, 0x9C03, 0x9D02, 0x9E03, 0x9FFE, 0x9FFF, 0x9C06, 0x9C07, 0x9C00, 0x9C01, 0x9C04, 0x9FFC): R(a)
    W(0x9C00, 0x77); W(0x9C01, 0x66); R(0x9C00); R(0x9C01); R(0x9C02); R(0x9C03)
    W(0x9E06, 0x00); R(0x9C02)                         # a mirror writes the register too
    W(0x9D07, 0x00); R(0x9C03)
    R(0xA123); R(0x9C02); R(0x9C03)                    # a read of block 5 locks again
    W(0x9C02, 0xFF); R(0x9C02)
    W(0xBFFF, 0x12); R(0x9C02); R(0x9C03)
    R(0xA000); R(0xA001); W(0x9F02, 0x45); R(0x9C02)   # start mode, locked: the read of block 5 holds the lock
    # in another mode the registers are never locked
    W(0xA000, 0); W(0x9C02, 0x40); R(0xA000); R(0x9C02); W(0x9C02, 0x20); R(0xBFFF); R(0x9C02); R(0x9C03)
    # 2. every mode, a set of low bits each, the five blocks
    combos = []
    for mode in range(8):
        lows = {0: (0, 0x1F), 1: (0, 1, 5, 0xF, 0x10), 2: (0, 1, 5, 0xF, 0x10), 5: (0, 1, 5, 0xF, 0x10), 7: (0, 0x1F)}.get(mode, (0, 1, 0x0E, 0x10, 0x1F))
        for lw in lows: combos.append((mode << 5) | lw)
    rnd.shuffle(combos)
    for t, A in enumerate(combos):
        fe3_regs(sc, A, 0)
        for blk, (lo, hi) in enumerate(BLOCKS):
            probe(sc, lo, hi, True, t + blk, mid=(t % 5 == 0))
    # a register A of start mode set while the registers are open: the lock holds from the next read of block 5
    fe3_regs(sc, 0x00, 0); R(0x2000); R(0xA010); R(0x9C02)

def scen_fe3b(sc, rnd):
    R, W = sc.R, sc.W
    cart = sc.cart
    # 3. the banks: the flash in the super ROM mode, the RAM in the super RAM mode (and RAM123 is bank 0)
    for k in range(16):
        fe3_regs(sc, 0x40 | k, 0)
        for a in (0x2000 + 0x123 * k, 0x5FFF - k, 0x6001 + 0x77 * k, 0xBFFF - 0x111 * k): R(a)
    for k in range(16):
        fe3_regs(sc, 0xA0 | k, 0)
        W(0x2000 + k, 0x10 + k); W(0x5FFF - k, 0x20 + k); W(0xA000 + 0x1000 * k % 0x2000, 0x30 + k)
    for k in range(16):
        fe3_regs(sc, 0xA0 | k, 0)
        R(0x2000 + k); R(0x5FFF - k); R(0xA000 + 0x1000 * k % 0x2000)
    fe3_regs(sc, 0xA0, 0)
    for a in (0x0400, 0x0FFF, 0x0800): W(a, 0xEE); R(a)
    fe3_regs(sc, 0xA7, 0)
    for a in (0x0400, 0x0FFF, 0x0800): R(a)           # RAM123 is bank 0 whatever the bank register says
    # a page of every bank written and checked by the program itself (a loop in the machine)
    for k in (0, 1, 7, 15):
        fe3_regs(sc, 0xA0 | k, 0)
        b = sc.begin(); b.fill(0x20 + k, 0x5A ^ k)
        for i in range(256): cart.write(((0x20 + k) << 8) | i, i ^ (0x5A ^ k))
        sc.end()
    for k in (0, 1, 7, 15):
        fe3_regs(sc, 0xA0 | k, 0)
        b = sc.begin(); b.check(0x20 + k, 0x5A ^ k); sc.end()
    # 4. register B: each bit alone and in sets, the blocks off, A13 and A14 inverted
    for A in (0x45, 0xA5, 0x65):
        for B in (0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x60, 0x1F, 0x7F, 0x15):
            fe3_regs(sc, A, B)
            for lo, hi in BLOCKS: R(lo + 0x2A3); R(hi - 1)
    # 5. register B bit 7 switches the registers off; only a reset key brings them back
    fe3_regs(sc, 0xA3, 0x80)
    R(0x9C02); R(0x9C03); W(0x9C02, 0x00); W(0x9C03, 0x00); R(0x9C02); R(0x9C03); R(0x2000); R(0xA000); R(0x0400)
    fe3_regs(sc, 0xA3, 0x80); W(0xA000, 1); R(0x9C02)
    sc.BTN()
    R(0x9C02); R(0xA000); R(0x2000); R(0x0400); W(0xA000, 0); R(0x9C02); R(0x9C03)
    fe3_regs(sc, 0xA2, 0x00)
    for lo, hi in BLOCKS: R(lo); R(hi - 1)             # RAM survives the reset key
    # 6. a power cycle: the RAM is zero again, the registers too
    W(0x0400, 0x99)                                    # (mode A2 is super RAM bank 2)
    sc.PWR()
    for a in (0x9C02, 0x9C03, 0x2000, 0xA000, 0x0400): R(a)
    fe3_regs(sc, 0xA2, 0x00)
    for lo, hi in BLOCKS: R(lo); R(hi - 1)
    # 7. VICE's fetest.asm: RAM/ROM mode, the low bit of a block's register selects the flash (bank 0) or the RAM (bank 1) for reads and the RAM bank 2 or 1 for writes
    fe3_regs(sc, 0x00, 0); fe3_unlock(sc)
    for y in range(20, -1, -1):
        fe3_regs(sc, 0xA1, 0); W(0xA000 + y, 0x31)
        fe3_regs(sc, 0xA2, 0); W(0xA000 + y, 0x32)
    fe3_regs(sc, 0x60, 0); W(0xA001, 0x17)
    fe3_regs(sc, 0x70, 0); W(0xA000, 0x17)
    for y in range(20, -1, -1): R(0xA000 + y)
    fe3_regs(sc, 0x60, 0)
    for y in range(10, -1, -1): R(0xA000 + y)
    fe3_regs(sc, 0xA2, 0)
    for y in range(10, -1, -1): R(0xA000 + y)
    # 8. fe3diag.asm: the modes RAM 1 and RAM 2 with all four selects set: read bank 1 write bank 2, and the reverse
    fe3_regs(sc, 0x80 | 0x1E, 0)
    for a in (0x2000, 0x2001, 0x4000, 0x6000, 0xA000, 0x0400): R(a)
    W(0x2000, 0x55); fe3_regs(sc, 0xC0 | 0x1E, 0); W(0x2001, 0x55); R(0x2000); R(0x2001)
    fe3_regs(sc, 0x80 | 0x1E, 0); R(0x2001); R(0x2000)
    fe3_regs(sc, 0xC0 | 0x1E, 0); R(0x2001); R(0x2000)
    # write protection (bit 0) of RAM123 and the RAM blocks (RO is for block 0 only), block disable bits as the diag sets them
    for lowbits in (0x11, 0x0E, 0x05, 0x1A):
        for Bv in (0x11, 0x0E, 0x05, 0x1A):
            fe3_regs(sc, 0x80 | lowbits, 0)
            for blk, (lo, hi) in enumerate(BLOCKS): W(lo + 9, 0x41 + blk); 
            fe3_regs(sc, 0x80 | lowbits, Bv)
            for blk, (lo, hi) in enumerate(BLOCKS): R(lo + 9)
    # 9. ROM mode with A13 / A14 and the bank, as the diag reads the flash
    for bank in (0, 1, 2, 15):
        for B in (0x00, 0x20, 0x40, 0x60):
            fe3_regs(sc, 0x40 | bank, B)
            for lo, hi in BLOCKS[1:]: R(lo); R(hi - 1)
    # 10. mode 7 (nothing): nothing answers
    fe3_regs(sc, 0xE0, 0)
    for lo, hi in BLOCKS: R(lo); R(hi - 1); W(lo, 0x12); R(lo)
    # 11. the VIC's and the VIAs' address space: the cartridge takes none of it (no access to the DDR2 at all)
    fe3_regs(sc, 0xA3, 0)
    sc.OP(OP_MARK)
    b = sc.begin()
    for a in (0x9000, 0x9001, 0x9002, 0x900F, 0x9110, 0x911F, 0x9120, 0x912F, 0x9400, 0x97FF):
        b.raw([0xAD, a & 0xFF, a >> 8], 4)
    sc.end()
    sc.OP(OP_QUIET, 0)


# ---- Vic Flash Plugin -------------------------------------------------------------------------------------------------------
def scen_vfp(sc, rnd):
    R, W = sc.R, sc.W
    c = sc.cart
    for a in (0x9800, 0x9801, 0x9802, 0x9803, 0x9A00, 0x9A01, 0x9BFE, 0x9BFF, 0x9C00, 0x9FFF): R(a)
    for lo, hi in BLOCKS: probe(sc, lo, hi, True, 1, mid=True)      # the power-up configuration: RAM123 and block 1 off, blocks 2 and 3 RAM, block 5 flash and write protected
    W(0x9800, 0xA5); R(0x9800); R(0x9A00); R(0x9801); W(0x9801, 0xFF); R(0x9801); R(0x9BFF); W(0x9A01, 0x46); R(0x9801)
    W(0x9BFE, 0x3C); R(0x9800); R(0x9802); W(0x9801, 0x40)
    # RAM123 on: it is the RAM at +$2000, so it is also what block 1 shows at $2400 when block 1 is on
    W(0x9801, 0x18)
    W(0x2400, 0x6B); R(0x0400); W(0x0401, 0x6C); R(0x2401); W(0x0FFF, 0x6D); R(0x2FFF); R(0x0400)
    for cfg in range(0, 0x100):
        if cfg & 0x86: continue                       # bit 7 (the registers off) is its own test, bits 2 and 1 are not there
        W(0x9800, rnd.randrange(256)); W(0x9801, cfg)
        for lo, hi in BLOCKS[:4]: R(lo); R(hi - 1); W(lo + 5, 0x40 ^ cfg); R(lo + 5)
        R(0xA000); R(0xBFFF); W(0xA010, 0x77 ^ cfg); R(0xA010); R(0x9801)
    # the banks and A21
    W(0x9801, 0x00)
    for bank in (0, 1, 2, 0x7F, 0x80, 0xFE, 0xFF):
        for a21 in (0, 1):
            W(0x9800, bank); W(0x9801, a21)
            for a in (0xA000, 0xA123, 0xB7FF, 0xBFFF): R(a)
    # the write protection of block 5: with it set a write to the RAM or the flash does nothing
    W(0x9801, 0x60)                                   # RAM at block 5, protected
    W(0xA000, 0x99); R(0xA000)
    W(0x9801, 0x20); W(0xA000, 0x99); R(0xA000); W(0xBFFF, 0x98); R(0xBFFF)
    W(0x9801, 0x61); R(0xA000); W(0xA000, 0x55); W(0x9801, 0x21); R(0xA000)
    # a command sequence with the protection on does nothing, with it off the chip takes it
    W(0x9801, 0x00); W(0x9800, 0)
    X = 0x2000
    for wp in (0x40, 0x00):
        W(0x9801, wp)
        for a, v in ((0xA556, 0xAA), (0xA2A9, 0x55), (0xA556, 0xA0)): W(a, v)
        W(0xA000 + X % 0x2000, c.chip.sc.mem[X] & 0x7E); R(0xA000 + X % 0x2000); W(0x9801, 0x00); R(0xA000 + X % 0x2000)
    # the registers off (bit 7): nothing is read or written there until a reset
    W(0x9801, 0x08); W(0x2000, 0x31); W(0x9801, 0x88)
    R(0x9800); R(0x9801); W(0x9800, 0x12); W(0x9801, 0x00); R(0x9801); R(0x2000); W(0x2001, 0x32); R(0x2001)
    sc.BTN()
    R(0x9800); R(0x9801); R(0x2000); R(0x0400); R(0x4001); W(0x4001, 0x33); R(0x4001)
    W(0x9801, 0x38); R(0x2000)
    W(0x9801, 0x08); W(0x0400, 0x34); R(0x0400)
    sc.PWR()
    R(0x9801); W(0x9801, 0x08); R(0x0400); W(0x9801, 0x18); R(0x2000); R(0x4001); R(0x7FFF); R(0x4000)
    # the VIC's and the VIAs' address space is nobody's
    sc.OP(OP_MARK)
    b = sc.begin()
    for a in (0x9000, 0x9001, 0x900F, 0x9110, 0x911F, 0x9120, 0x912F, 0x9400, 0x97FF): b.raw([0xAD, a & 0xFF, a >> 8], 4)
    sc.end()
    sc.OP(OP_QUIET, 0)
    # what the RAM holds at the end is checked against the DDR2 as well
    W(0x9801, 0x18)
    for a in (0x4000, 0x5FFF, 0x6000, 0x7FFF, 0x2000, 0x3FFF, 0x0400, 0x0FFF, 0x2400): W(a, (a * 7 + 3) & 0xFF)
    for a in (0x4000, 0x5FFF, 0x6000, 0x7FFF, 0x2000, 0x3FFF, 0x0400, 0x0FFF, 0x2400): R(a)

# ---- UltiMem -----------------------------------------------------------------------------------------------------------------
def scen_um(sc, rnd, small):
    R, W = sc.R, sc.W
    c = sc.cart; u = c.u
    def regw(r, v): W(0x9FF0 + r, v)
    def regr(r): R(0x9FF0 + r)
    ramsize = 0x80000 if small else 0x100000
    # 1. the registers: the values after the power-up, every register written with a pattern and read back
    for r in range(16): regr(r)
    for r in range(16):
        regw(r, 0xFF); regr(r)
    regw(0, 0x06)
    for r in range(16):
        regw(r, 0xFF - r); regr(r)
    for r in range(16): regw(r, 0x00); regr(r)
    regw(0, 0x01); regr(0); regw(0, 0x00); regr(0)
    for r in range(1, 16): regw(r, (r * 0x1D + 3) & 0xFF); regr(r)
    sc.BTN()
    for r in range(16): regr(r)                        # a reset key restores them
    # 2. the areas: each of the seven in each state with a bank, probe at the ends
    areas = (('RAM123', 1, 0, 4, 0x0400, 0x1000), ('BLK1', 2, 0, 8, 0x2000, 0x4000), ('BLK2', 2, 2, 10, 0x4000, 0x6000), ('BLK3', 2, 4, 12, 0x6000, 0x8000),
             ('BLK5', 2, 6, 14, 0xA000, 0xC000), ('IO2', 1, 2, 6, 0x9800, 0x9C00), ('IO3', 1, 4, 6, 0x9C00, 0x9FF0))
    banks = [(0, 0), (1, 0), (0x7F, 0), (0x80, 0), (0xFF, 0), (0x34, 1), (0xFF, 3), (0x12, 4), (0xFF, 7), (0x00, 7)]
    for name, reg, shift, br, lo, hi in areas:
        for state in range(4):
            for bl, bh in rnd.sample(banks, 3):
                regw(1, 0); regw(2, 0)
                regw(1 if reg == 1 else 2, state << shift)
                regw(br, bl); regw(br + 1, bh)
                R(lo); R(hi - 1); W(lo + 3, 0x71 + state); R(lo + 3); W(hi - 1, 0x82 + bl & 0xFF); R(hi - 1)
    regw(1, 0); regw(2, 0x40)
    # the I/O areas share the bank register and the offset: IO2 shows the 1 KB at +$1800, IO3 the 1 KB at +$1C00
    regw(1, 0x3F); regw(2, 0); regw(6, 5); regw(7, 0)
    for a in (0x9800, 0x9BFF, 0x9C00, 0x9FEF, 0x9A55, 0x9D55): W(a, a & 0xFF ^ 0x21); R(a)
    for a in (0x9800, 0x9BFF, 0x9C00, 0x9FEF, 0x9A55, 0x9D55): R(a)
    # the I/O 3 area ends at $9FEF: $9FF0-$9FFF are the registers
    regw(1, 0x30); W(0x9FEF, 0x5E); R(0x9FEF); R(0x9FF1)
    # 3. the registers off by bit 7, on by $9F55, $9FAA, $9F01 (reads or writes, in order); anything else resets the sequence
    regw(1, 0x30); regw(6, 2); regw(7, 0); regw(0, 0x80)
    for r in range(16): regr(r)
    for r in range(1, 16): regw(r, 0x00)
    R(0x9FEF); W(0x9FEE, 0x44); R(0x9FEE)             # the I/O 3 RAM still answers
    for seq in (((0x9F55, 'r'), (0x9FAA, 'r'), (0x9F01, 'r')), ((0x9F55, 'w'), (0x9FAA, 'w'), (0x9F01, 'w')),
                ((0x9F55, 'r'), (0x9FAA, 'r'), (0x9F55, 'r'), (0x9F01, 'r')), ((0x9FAA, 'r'), (0x9F55, 'r'), (0x9F01, 'r')),
                ((0x9F55, 'r'), (0x9F55, 'r'), (0x9FAA, 'r'), (0x9F01, 'r')), ((0x9F55, 'r'), (0x9FAA, 'r'), (0x9F00, 'r'), (0x9F01, 'r')),
                ((0x9F55, 'r'), (0x9FAA, 'r'), (0x9E01, 'r'), (0x9F01, 'r')), ((0x9F55, 'w'), (0x9FAA, 'r'), (0x9F01, 'w')),
                ((0x9F55, 'r'), (0x9FAA, 'r'), (0x9FF0, 'r'), (0x9F01, 'r')), ((0x9F55, 'r'), (0x9FAA, 'r'), (0x9F02, 'r'), (0x9F01, 'r'))):
        if not (u[0] & 0x80): regw(0, 0x80)
        for a, k in seq:
            if k == 'r': R(a)
            else: W(a, 0x00)
        regr(0)
    # on again: a good sequence last
    for a in (0x9F55, 0x9FAA, 0x9F01): R(a)
    for r in range(16): regr(r)
    # 4. the soft reset: bit 6 of register 0, the registers and the RAM stay, the flash chip is reset
    regw(1, 0x33); regw(2, 0xFF); regw(4, 9); regw(6, 0x21); W(0x2010, 0x7A); W(0x0410, 0x7B)
    regw(0, 0x41)                                     # LED and reset: the machine restarts here, the registers stay
    for r in range(16): regr(r)
    R(0x2010); R(0x0410)
    # 5. the VICE test programs: banktest (every RAM bank holds its number, seen from the four blocks) and ramtest (the RAM wraps at its size)
    regw(1, 0x3F); regw(2, 0xFF)
    for r in range(4, 16): regw(r, 0)
    mx = ramsize // 0x2000 - 1
    code = [0xA2, mx, 0x8E, 0xF8, 0x9F, 0x8E, 0xFF, 0x3F, 0xCA, 0x10, 0xF7]                 # LDX #max; L: STX bank1; STX $3FFF; DEX; BPL L
    code += [0xA2, mx, 0x8E, 0xF8, 0x9F, 0x8E, 0xFA, 0x9F, 0x8E, 0xFC, 0x9F, 0x8E, 0xFE, 0x9F]   # LDX #max; L: the four bank registers = X
    fix = []
    for ad in (0x3FFF, 0x5FFF, 0x7FFF, 0xBFFF):                                             # CPX ad; BEQ ok; LDA ad; STX $F9; the address; JSR failsub
        code += [0xEC, ad & 0xFF, ad >> 8, 0xF0, 16, 0xAD, ad & 0xFF, ad >> 8, 0x86, 0xF9, 0xA9, ad & 0xFF, 0x85, 0xFD, 0xA9, ad >> 8, 0x85, 0xFE, 0x20, 0, 0]
        fix.append((len(code) - 2, 'failsub'))
    code += [0xCA, 0x10, (0x100 - (12 + 4 * 21 + 1 + 2)) & 0xFF]                            # DEX; BPL L
    b = sc.begin()
    b.raw(code, 2 + (mx + 1) * 13 + (mx + 1) * 50, fix)
    for x in range(mx, -1, -1): c.ramw(x * 0x2000 + 0x1FFF, x)
    for r, v in ((8, 0), (10, 0), (12, 0), (14, 0)): u[r] = 0                              # the loop ends with every bank register at 0
    u[8] = u[10] = u[12] = u[14] = 0
    sc.end()
    for x in (0, 1, mx, 7): regw(8, x); R(0x3FFF)
    # the RAM wraps at its size: bank number + size / 8 KB is the same bank
    regw(8, 5); W(0x2005, 0x91); regw(8, 5 + ramsize // 0x2000); R(0x2005)
    bk2 = 5 + 2 * (ramsize // 0x2000); regw(8, bk2 & 0xFF); regw(9, bk2 >> 8); R(0x2005); regw(9, 0)
    # 6. a power cycle: the registers, the RAM
    sc.PWR()
    for r in range(16): regr(r)
    regw(1, 3); regw(2, 0x7F)
    for a in (0x0400, 0x0FFF, 0x2000, 0x3FFF, 0x4000, 0x7FFF, 0x2010, 0x0410): R(a)
    # the VIC's and the VIAs' address space is nobody's
    sc.OP(OP_MARK)
    b = sc.begin()
    for a in (0x9000, 0x9001, 0x900F, 0x9110, 0x911F, 0x9120, 0x912F, 0x9400, 0x97FF): b.raw([0xAD, a & 0xFF, a >> 8], 4)
    sc.end()
    sc.OP(OP_QUIET, 0)
    # what the RAM holds at the end is checked against the DDR2 as well
    regw(1, 0x3F); regw(2, 0xFF)
    for r, v in ((4, 3), (8, 5), (10, 0x21), (12, 0x7F), (14, 0x11)): regw(r, v)
    for a in (0x0400, 0x0FFF, 0x2000, 0x3FFF, 0x4000, 0x5FFF, 0x6000, 0x7FFF, 0xA000, 0xBFFF, 0x9800, 0x9BFF): W(a, (a * 5 + 1) & 0xFF)
    for a in (0x0400, 0x0FFF, 0x2000, 0x3FFF, 0x4000, 0x5FFF, 0x6000, 0x7FFF, 0xA000, 0xBFFF, 0x9800, 0x9BFF): R(a)

# ---- the entry ---------------------------------------------------------------------------------------------------------------
def run(mode, G):
    rnd = random.Random(350 + sum(ord(ch) for ch in mode))
    base = mode.rstrip('fb')
    if base == 'fe3': sc = Sc(G, 0x80000, 0x80000, 0x80000, 0x100000, 1000); FE3(sc); ad = FE3Ad(sc)
    elif base == 'vfp': sc = Sc(G, 0x400000, 0x400000, 0x8000, 0x408000, 1000); VFP(sc); ad = VFPAd(sc)
    elif base == 'um': sc = Sc(G, 0x800000, 0x800000, 0x100000, 0x900000, 500); UM(sc, False); ad = UMAd(sc, False)
    elif base == 'um5': sc = Sc(G, 0x80000, 0x800000, 0x80000, 0x880000, 1000); UM(sc, True); ad = UMAd(sc, True)
    G.sc = sc
    if mode in ('fe3',): scen_fe3(sc, rnd)
    elif mode == 'fe3b': scen_fe3b(sc, rnd)
    elif mode == 'vfp': scen_vfp(sc, rnd)
    elif mode == 'um': scen_um(sc, rnd, False)
    elif mode == 'um5': scen_um(sc, rnd, True)
    else: scen_flashf(sc, ad, rnd)
    # the end: the chip idle (a poll or nothing running), the program ends
    if sc.cart.chip.st in ('STMO', 'SECT', 'CHIP'): sc.cart.chip.settle()
