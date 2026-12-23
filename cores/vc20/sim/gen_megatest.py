#!/usr/bin/env python3
"""T350: the bench program of the Mega-Cart (tb_vc20_mega) and the model it is checked against. No Commodore ROM, no cartridge image of anybody.

The 6502 program sits in the KERNAL window at $E000. It walks a table of 4 byte steps behind its code (kept in RAM at $02FA/$02FB, advanced BEFORE a step is
executed, so a step that resets the machine is not run twice). Reads and writes go through a stub in RAM (STA abs / LDA abs), so no access has a dummy cycle:
    1 a_lo a_hi v    write v to a
    2 a_lo a_hi v    read a, expect v under the mask of the last step 7 ($FF otherwise); counts the reads in $02F4/5, the mismatches in $02F8, and keeps the first one in
                     $02F0 got, $02F1 expected, $02F2/3 address
    3 a_lo a_hi v    poll: read a until it is v (a flash status is never $FF); a poll that does not end counts as a mismatch
    4 - - -          park ($02FC = 1): the bench resets the machine as the reset key does, the program goes on at the next step
    5 - - -          park ($02FC = 3): the bench takes the cartridge out and puts it in again (a power cycle of the cartridge) and clears the RAM windows
    6 n_lo n_hi -    delay: n loops of about 25 cycles
    7 - - mask       the mask of the next read
    8 s_lo s_hi -    burst: run the straight code at s (writes and reads back to back, so that a chip's time windows can be hit); it ends in a jump back
    9 - - n          op n ($02FC = $10 + n): the bench does what its table says (the dirty map, the busy flag ...) and writes $02FC = 0
    0                end ($02FC = 2)
The expected values come from the model below, written from VICE's src/vic20/cart/megacart.c (not from the VHDL), over a test image whose byte at offset o is
img_byte(o) = ((o * 0x9E3779B1) mod 2^32) >> 24, so that a byte of the wrong bank or address shows. Writes vc20_megatest_pkg.vhd."""
import sys

def img_byte(o):
    return ((o * 0x9E3779B1) & 0xFFFFFFFF) >> 24

IMG_SIZE = 0x200000

class Mega:
    """megacart.c: oe_flop, nvram_en_flop, bank_low_reg, bank_high_reg, cart_ram (32 KB), cart_nvram (8 KB)"""
    def __init__(s):
        s.ram = {}; s.ram5 = {}; s.nv = {}
        s.power()
    def power(s):
        s.low = 0; s.high = 0; s.oe = 0; s.nven = 1          # megacart_powerup
    def button(s):
        s.oe = 0                                               # megacart_reset, BUTTON_RESET
    def banks(s):
        return (s.low, s.high) if s.oe else (0x7F, 0x7F)
    def read(s, a):
        low, high = s.banks()
        rl, rh = bool(low & 0x80), bool(high & 0x80)
        if 0x2000 <= a < 0x8000:                               # megacart_blk123_read
            if not rl: return img_byte((a & 0x1FFF) | (low * 0x2000))
            if rh: return s.ram.get(a, 0)
            return 0xFF
        if 0xA000 <= a < 0xC000:                               # megacart_blk5_read
            if not rh: return img_byte(0x100000 + ((a & 0x1FFF) | (high * 0x2000)))
            if not rl: return img_byte((a & 0x1FFF) | (low * 0x2000))
            return s.ram5.get(a & 0x1FFF, 0)
        nv = None
        if 0x0400 <= a < 0x1000: nv = a & 0x0FFF
        elif 0x9800 <= a < 0xA000: nv = 0x1800 + (a & 0x7FF)
        if nv is not None:
            return s.nv.get(nv, 0) if s.nven else 0xFF
        raise ValueError(hex(a))
    def write(s, a, v):
        """returns True for a soft reset"""
        low, high = s.banks()
        rl, rh = bool(low & 0x80), bool(high & 0x80)
        wp_ok = bool(high & 0x40)
        if 0x2000 <= a < 0x8000:
            if wp_ok and rl and rh: s.ram[a] = v
            return False
        if 0xA000 <= a < 0xC000:
            if wp_ok and rl and rh: s.ram5[a & 0x1FFF] = v
            return False
        if 0x0400 <= a < 0x1000:
            if s.nven: s.nv[a & 0x0FFF] = v
            return False
        if 0x9800 <= a < 0x9C00:
            if s.nven: s.nv[0x1800 + (a & 0x3FF)] = v
            return False
        if 0x9C00 <= a < 0xA000:                                # megacart_io3_store
            if s.nven: s.nv[0x1C00 + (a & 0x3FF)] = v
            if (a & 0x180) == 0x080: s.high = v
            if (a & 0x180) == 0x100: s.low = v
            if (a & 0x180) == 0x180:
                s.nven = 0 if (v & 1) else 1; s.high = v; s.low = v
            if a & 0x200:
                s.oe = 1 - s.oe                                 # SOFTWARE_RESET: megacart_reset toggles oe_flop
                return True
        return False
    def clear_windows(s):
        s.ram = {}; s.ram5 = {}; s.nv = {}

MODE = sys.argv[2] if len(sys.argv) > 2 else "mega"
# CART_TYPE (VICE's .crt number), CART_MAP (the plain type's blocks), RAM_EXT (the memory expansion the app writes: b0 $0400, b1 $2000, b2 $4000, b3 $6000, b4 $A000)
KINDS = {"mega": (1, 0, 0), "plain": (0, 0x09, 0x06), "behr": (2, 0, 0x01), "rabbit": (6, 0, 0x06), "super": (7, 0, 0x06),
         "mikro": (8, 0, 0x06), "writenow": (9, 0, 0x06), "minimon": (10, 0, 0x06)}
# the flash cartridges (T350 S11, S12): gen_flash.py has their models and scenarios; the same CART_TYPE / CART_MAP, the memory expansion all on (the cartridge takes it over)
FLASH_KINDS = {"fe3": (5, 0, 0x1F), "fe3b": (5, 0, 0x1F), "fe3f": (5, 0, 0x1F), "vfp": (3, 0, 0x1F), "vfpf": (3, 0, 0x1F), "um": (4, 0, 0x1F), "umf": (4, 0, 0x1F),
               "um5": (4, 1, 0x1F), "um5f": (4, 1, 0x1F)}
KINDS.update(FLASH_KINDS)
CART_TYPE, CART_MAP, RAM_EXT = KINDS[MODE]

class Plain:
    """a plain image: the blocks for $2000 (image offset 0) and $A000 (24 KB) are shown (cart_map b0, b3), the memory expansion $2000 + $4000 (RAM_EXT 0x06) stays: the cartridge wins where both are"""
    def __init__(s): s.ram = {}
    def power(s): pass
    def button(s): pass
    def clear_windows(s): s.ram = {}
    def read(s, a):
        if 0x2000 <= a < 0x4000: return img_byte(a & 0x1FFF)
        if 0xA000 <= a < 0xC000: return img_byte(0x6000 + (a & 0x1FFF))
        if 0x4000 <= a < 0x6000: return s.ram.get(a, 0)
        return 0xFF
    def write(s, a, v):
        if 0x2000 <= a < 0x6000: s.ram[a] = v
        return False

class Expansion:
    """the memory expansion of the settings (RAM_EXT) that a cartridge of a plain ROM kind leaves alone; the kinds below say what they take over"""
    def __init__(s): s.xram = {}
    def power(s): pass
    def button(s): pass
    def clear_windows(s): s.xram = {}
    def blk(s, a):
        if 0x0400 <= a < 0x1000: return 0
        if 0x2000 <= a < 0x8000: return 1 + ((a - 0x2000) >> 13)
        if 0xA000 <= a < 0xC000: return 4
        return None
    def xread(s, a):
        b = s.blk(a)
        if b is not None and (RAM_EXT >> b) & 1: return s.xram.get(a, 0)
        return 0xFF
    def xwrite(s, a, v):
        b = s.blk(a)
        if b is not None and (RAM_EXT >> b) & 1: s.xram[a] = v

class BehrBonz(Expansion):
    """behrbonz.c: bank_reg, write_once, reset_mode; blk1 and blk3 read cart_rom[(a & 0x1fff) | (bank * 0x4000 + 0x2000)], blk2 and blk5 cart_rom[(a & 0x1fff) | (bank * 0x4000)]"""
    def __init__(s): Expansion.__init__(s); s.bank = 0; s.once = 1
    def power(s): s.bank = 0; s.once = 1
    def button(s): s.bank = 0; s.once = 1                       # behrbonz_reset with reset_mode BUTTON_RESET
    def read(s, a):
        if 0x2000 <= a < 0x4000 or 0x6000 <= a < 0x8000: return img_byte((a & 0x1FFF) | (s.bank * 0x4000 + 0x2000))
        if 0x4000 <= a < 0x6000 or 0xA000 <= a < 0xC000: return img_byte((a & 0x1FFF) | (s.bank * 0x4000))
        return s.xread(a)
    def write(s, a, v):
        if 0x9C00 <= a < 0xA000:                                  # behrbonz_io3_store
            if s.once:
                s.bank = v & 0x7F; s.once = 0
                return True                                        # machine_trigger_reset, reset_mode SOFTWARE_RESET: the bank stays
            return False
        s.xwrite(a, v); return False

class IoRom(Expansion):
    """rabbit.c and minimon.c: 2 KB of ROM in I/O-2 (first KB) and I/O-3 (second KB), a write goes nowhere"""
    def read(s, a):
        if 0x9800 <= a < 0xA000: return img_byte((a & 0x3FF) + (0x400 if a >= 0x9C00 else 0))
        return s.xread(a)
    def write(s, a, v):
        if not 0x9800 <= a < 0xA000: s.xwrite(a, v)
        return False

class RamRom3K(Expansion):
    """superexpander.c and mikroassembler.c: cart_ram[(a & 0x0fff) - 0x400] for RAM123 whatever the expansion says; the ROM blocks are the subclass's"""
    def __init__(s): Expansion.__init__(s); s.cram = {}
    def clear_windows(s): Expansion.clear_windows(s); s.cram = {}
    def read(s, a):
        if 0x0400 <= a < 0x1000: return s.cram.get(a, 0)
        r = s.rom(a)
        return s.xread(a) if r is None else r
    def write(s, a, v):
        if 0x0400 <= a < 0x1000: s.cram[a] = v
        elif s.rom(a) is None: s.xwrite(a, v)
        return False

class SuperExpander(RamRom3K):
    def rom(s, a):
        if 0xA000 <= a < 0xC000: return img_byte(a & 0x0FFF)                       # superexpander_blk5_read
        return None

class Mikro(RamRom3K):
    def rom(s, a):
        if 0x6000 <= a < 0x8000: return img_byte(a & 0x0FFF)                       # mikroassembler_blk3_read
        if 0xA000 <= a < 0xC000: return img_byte((a & 0x0FFF) + 0x1000)           # mikroassembler_blk5_read
        return None

class WriteNow(Expansion):
    """writenow.c: blk5 reads cart_rom[a & 0x1fff]; I/O-2 reads cart_rom[0x1800 + (a & 0x3ff)]"""
    def read(s, a):
        if 0xA000 <= a < 0xC000: return img_byte(a & 0x1FFF)
        if 0x9800 <= a < 0x9C00: return img_byte(0x1800 + (a & 0x3FF))
        return s.xread(a)
    def write(s, a, v):
        if not (0xA000 <= a < 0xC000 or 0x9800 <= a < 0x9C00): s.xwrite(a, v)
        return False

class Burst:
    """straight code of a step 8: the cycles are counted (the chip's windows are in cycles of the machine) and the reads are checked against the model by the same code
    as a step 2. ops: ('w', a, v) ('r', a, e, mask) ('wait', n) ('fill', hi, k) ('check', hi, k)"""
    def __init__(s): s.ops = []; s.cyc = 0; s.addr = None
    def w(s, a, v): s.ops.append(('w', a, v)); s.cyc += 6
    def r(s, a, e, mask=0xFF):
        s.ops.append(('r', a, e, mask)); s.cyc += 12 if mask == 0xFF else 14
    def wait(s, n): s.ops.append(('wait', n)); s.cyc += 5 * n + 1
    def raw(s, code, cyc, fix=()): s.ops.append(('raw', bytes(code), cyc, tuple(fix))); s.cyc += cyc
    def fill(s, hi, k): s.ops.append(('fill', hi, k)); s.cyc += 256 * 14
    def check(s, hi, k): s.ops.append(('check', hi, k)); s.cyc += 256 * 21
    def asm(s, A):
        s.addr = A.base + len(A.code)
        for o in s.ops:
            if o[0] == 'w':
                A.e(0xA9, o[2], 0x8D, o[1] & 0xFF, o[1] >> 8)
            elif o[0] == 'r':
                _, a, e, mask = o
                fail = [0xA9, e, 0x85, 0xF9, 0xA9, a & 0xFF, 0x85, 0xFD, 0xA9, a >> 8, 0x85, 0xFE, 0xA5, 0xF5, 0x20, 0, 0]
                if mask == 0xFF:
                    A.e(0xAD, a & 0xFF, a >> 8, 0x85, 0xF5, 0xC9, e, 0xF0, len(fail))       # LDA a, STA $F5, CMP #e, BEQ ok
                else:
                    A.e(0xAD, a & 0xFF, a >> 8, 0x85, 0xF5, 0x29, mask, 0xC9, e & mask, 0xF0, len(fail))
                p = len(A.code) + 15
                A.e(*fail); A.absf.append((p, 'failsub'))
            elif o[0] == 'raw':
                base = len(A.code); A.e(*o[1])
                for off, lab in o[3]: A.absf.append((base + off, lab))
            elif o[0] == 'wait':
                A.e(0xA2, o[1], 0xCA, 0xD0, 0xFD)
            elif o[0] == 'fill':
                A.e(0xA2, 0x00, 0x8A, 0x49, o[2], 0x9D, 0x00, o[1], 0xE8, 0xD0, 0xF7)
            elif o[0] == 'check':
                A.e(0xA2, 0x00, 0xBD, 0x00, o[1], 0x85, 0xF5, 0x8A, 0x49, o[2], 0xC5, 0xF5, 0xF0, 13,
                    0x85, 0xF9, 0x86, 0xFD, 0xA9, o[1], 0x85, 0xFE, 0xA5, 0xF5, 0x20, 0, 0, 0xE8, 0xD0, 0xE4)
                A.absf.append((len(A.code) - 5, 'failsub'))
        A.jmp('loop')


steps = []
bursts = []                                  # the straight code of step 8: Burst objects of gen_flash.py, placed behind the program
ops = []                                     # what the bench does for step 9: (kind, a, b, c); gen_flash.py says what the kinds are
dstr = []                                    # the bench's expected answers of the dirty map checks, '0' / '1'
touched = []                                 # (lo, hi) of the DDR2 bytes the scenario changed, for the final check of the whole DDR2 content
mem_layout = None                            # (flash size, RAM base, RAM size, allocated size, speedup): set by gen_flash.py
mem_model = None                             # the model's DDR2 content (bytearray): set by gen_flash.py
nreads = 0
m = {"mega": Mega, "plain": Plain, "behr": BehrBonz, "rabbit": IoRom, "minimon": IoRom, "super": SuperExpander, "mikro": Mikro, "writenow": WriteNow}.get(MODE, lambda: None)()
def W(a, v):
    steps.append((1, a, v)); m.write(a, v)
def R(a):
    global nreads
    steps.append((2, a, m.read(a))); nreads += 1
def BTN():
    steps.append((4, 0, 0)); m.button()
def PWR():
    steps.append((5, 0, 0)); m.power(); m.clear_windows()

if MODE == "mega":
    # 1. after a power-up: both banks read $7F whatever the registers hold; the registers can be set, the banks are off until a soft reset
    R(0xA000); R(0xBFFF); R(0x2000); R(0x7FFF)
    W(0x0400, 0x5A); R(0x0400); W(0x0FFF, 0xA5); R(0x0FFF); W(0x9800, 0x11); R(0x9800); W(0x9BFF, 0x22); R(0x9BFF); W(0x9FFF, 0x33); R(0x9FFF)
    W(0x9D00, 0x11); W(0x9C80, 0x22); R(0x2000); R(0xA000)
    W(0x9E00, 0x00)                                                 # soft reset: the banks are on
    R(0x2000); R(0x7FFF); R(0xA000); R(0xBFFF)
    W(0x9E00, 0x00)                                                 # a second one: off again
    R(0x2000); R(0xA000)
    W(0x9E00, 0x00)
    # 2. every bank of both halves, every block of $2000-$7FFF, at places that name the bank
    for k in range(128):
        W(0x9D00, k); W(0x9C80, 0x80)                               # low bank k, the high register says "RAM" so $A000 shows the low half
        R(0x2000 + ((k * 0x1D5 + 7) & 0x1FFF) + (k % 3) * 0x2000)
        R(0xA000 + ((k * 0x2F1 + 3) & 0x1FFF))
    for k in range(128):
        W(0x9C80, k); W(0x9D00, 0x00)                               # high bank k at $A000
        R(0xA000 + ((k * 0x13B + 11) & 0x1FFF))
    # 3. the RAM: mapped when both registers say RAM, written only with bit 6 of the high bank
    W(0x9D00, 0x80); W(0x9C80, 0xC0)
    blocks = [0x2000, 0x3FFF, 0x4000, 0x5FFF, 0x6000, 0x7FFF, 0xA000, 0xBFFF]
    for i, a in enumerate(blocks): R(a)                              # a read of RAM nobody wrote
    for i, a in enumerate(blocks): W(a, 0x40 + i)
    for i, a in enumerate(blocks): R(a)
    W(0x9C80, 0x80)                                                 # write protected
    for i, a in enumerate(blocks): W(a, 0x90 + i)
    for i, a in enumerate(blocks): R(a)
    W(0x9C80, 0x40)                                                 # high ROM at $A000, low RAM with the high half ROM at $2000: nothing answers
    R(0x2000); R(0x7FFF); R(0xA000)
    W(0x9D00, 0x05); R(0x2000); R(0xA000)                           # low ROM
    W(0x9D00, 0x80); W(0x9C80, 0xC0)
    for i, a in enumerate(blocks): R(a)                              # the RAM kept what it held
    # 4. the battery memory: switched off by $9D80 bit 0, which also sets both bank registers
    W(0x9D80, 0x01)
    R(0x0400); R(0x9800); R(0x9C00); R(0x0FFF)
    W(0x0400, 0x77); W(0x9800, 0x78)
    W(0x9D80, 0x00)
    R(0x0400); R(0x0FFF); R(0x9800); R(0x9BFF); R(0x9FFF)
    # 5. the reset key: the banks are off, the registers and the battery memory stay; the cartridge's own reset turns the banks on again
    W(0x9D00, 0x21); W(0x9C80, 0xC2)
    BTN()
    R(0xA000); R(0x2000); R(0x0400)
    W(0x9E00, 0x00)
    R(0x2000); R(0xA000)
    W(0x9D80, 0x01)                                                  # the battery memory off
    BTN()
    R(0x0400)                                                        # a reset leaves it off (VICE)
    # 6. a power cycle of the cartridge (taken out, put in) and the RAM windows cleared: nothing of the old state
    PWR()
    R(0xA000); R(0x2000); R(0x0400); R(0x9800); R(0x0FFF)
    W(0x9E00, 0x00)
    R(0x2000); R(0xA000)                                             # registers were cleared: bank 0 of both halves
    W(0x9D00, 0x80); W(0x9C80, 0xC0)
    R(0x2000); R(0xA000); R(0x7FFF)

elif MODE == "plain":
    R(0x2000); R(0x3FFF); R(0xA000); R(0xBFFF); R(0x6000); R(0x7FFF); R(0x0400); R(0x9800)
    W(0x4000, 0x5A); R(0x4000); W(0x5FFF, 0xA5); R(0x5FFF); W(0x2000, 0x33); R(0x2000); W(0xA000, 0x44); R(0xA000)
    BTN()
    R(0x2000); R(0xBFFF); R(0x4000); R(0x5FFF); R(0x6000)
    PWR()
    R(0x2000); R(0xA000); R(0x4000)

elif MODE == "behr":
    spots = [0x2000, 0x3FFF, 0x4000, 0x5FFF, 0x6000, 0x7FFF, 0xA000, 0xBFFF, 0x2345, 0x4ABC, 0x6123, 0xB7F0]
    def RS():
        for a in spots: R(a)
    RS()                                                             # bank 0 after a power-up
    W(0x0400, 0x5A); R(0x0400); W(0x0FFF, 0xA5); R(0x0FFF); R(0x9800); R(0x9C00); R(0x9FFF)      # RAM123 of the memory expansion stays, the I/O is nobody's
    W(0x9C00, 5)                                                     # the first write: bank 5 and a reset of the CPU
    RS()
    W(0x9C10, 9); RS()                                               # once only
    W(0x9FFF, 0x33); RS()
    BTN(); RS()                                                      # the reset key: bank 0, the register can be written again
    for k in [1, 2, 3, 0x0F, 0x2A, 0x55, 0x40, 0x7F]:
        W(0x9C00 + ((k * 0x35) & 0x3FF), k); RS(); BTN()
    W(0x9D00, 0x80 | 0x11); RS()                                     # bit 7 is not part of the bank: bank 0x11
    PWR()                                                            # a power cycle
    RS(); R(0x0400)
    W(0x9C00, 0x21); RS()
elif MODE in ("rabbit", "minimon"):
    for a in [0x9800, 0x9BFF, 0x9C00, 0x9FFF, 0x9A55, 0x9D42, 0x9400 + 0x400, 0xA000, 0x2000, 0x0400]: R(a)
    W(0x9800, 0x11); W(0x9C00, 0x22); R(0x9800); R(0x9C00); R(0x9A00); R(0x9E00)      # a write goes nowhere
    W(0x2000, 0x5A); R(0x2000); W(0x5FFF, 0xA5); R(0x5FFF); W(0x4000, 0x33); R(0x4000); W(0x6000, 0x44); R(0x6000)   # the memory expansion stays
    for k in range(0, 0x400, 0x57): R(0x9800 + k); R(0x9C00 + k)
    BTN()
    for a in [0x9800, 0x9C00, 0x9FFF, 0x2000, 0x4000]: R(a)
    PWR()
    for a in [0x9800, 0x9BFF, 0x9C00, 0x9FFF, 0x2000, 0x4000]: R(a)
elif MODE in ("super", "mikro"):
    rom = [0xA000, 0xA7FF, 0xAFFF, 0xB000, 0xB7FF, 0xBFFF, 0xA123, 0xB456, 0x6000, 0x6FFF, 0x7000, 0x7FFF, 0x6ABC, 0x7123]
    for a in rom: R(a)
    for a in [0x0400, 0x07FF, 0x0800, 0x0BFF, 0x0C00, 0x0FFF]: R(a)                  # the 3 KB RAM, nobody wrote it
    for i, a in enumerate([0x0400, 0x07FF, 0x0800, 0x0BFF, 0x0C00, 0x0FFF]): W(a, 0x40 + i)
    for a in [0x0400, 0x07FF, 0x0800, 0x0BFF, 0x0C00, 0x0FFF]: R(a)
    for a in rom: W(a, 0x99)                                                         # the ROM takes no write
    for a in rom: R(a)
    for a in [0x0400, 0x0FFF]: R(a)
    W(0x2000, 0x5A); R(0x2000); W(0x5FFF, 0xA5); R(0x5FFF); W(0x4000, 0x33); R(0x4000)   # blocks 1 and 2 of the memory expansion stay
    R(0x9800); R(0x9C00)
    BTN()
    for a in [0x0400, 0x0800, 0x0FFF, 0xA000, 0xB000, 0x6000, 0x7000, 0x2000, 0x5FFF]: R(a)   # a reset keeps the RAM
    PWR()
    for a in [0x0400, 0x0800, 0x0FFF, 0xA000, 0xB000, 0x6000, 0x7000, 0x2000, 0x5FFF]: R(a)   # a power cycle does not
elif MODE == "writenow":
    for a in [0xA000, 0xBFFF, 0xA123, 0xB456, 0x9800, 0x9BFF, 0x9A55, 0x9C00, 0x9FFF, 0x9D42, 0x2000, 0x0400]: R(a)
    W(0x9800, 0x11); W(0x9C00, 0x22); W(0xA000, 0x33); W(0xBFFF, 0x44)
    for a in [0x9800, 0x9C00, 0xA000, 0xBFFF]: R(a)
    W(0x2000, 0x5A); R(0x2000); W(0x5FFF, 0xA5); R(0x5FFF); W(0x4000, 0x33); R(0x4000); W(0x6000, 0x44); R(0x6000)
    for k in range(0, 0x400, 0x4B): R(0x9800 + k)
    for k in range(0, 0x2000, 0x1D7): R(0xA000 + k)
    BTN()
    for a in [0x9800, 0xA000, 0xBFFF, 0x2000, 0x4000]: R(a)
    PWR()
    for a in [0x9800, 0xA000, 0xBFFF, 0x2000, 0x4000, 0x9C00]: R(a)
elif MODE in FLASH_KINDS:
    import gen_flash
    gen_flash.run(MODE, sys.modules[__name__])

# ---- the 6502 program --------------------------------------------------------------------------------------------
class Asm:
    def __init__(s, base):
        s.base = base; s.code = bytearray(); s.labels = {}; s.rel = []; s.absf = []
    def e(s, *b): s.code.extend(b)
    def label(s, n): s.labels[n] = s.base + len(s.code)
    def br(s, op, n): s.e(op, 0); s.rel.append((len(s.code) - 1, n))
    def ab(s, op, n): s.e(op, 0, 0); s.absf.append((len(s.code) - 2, n))
    def jmp(s, n): s.ab(0x4C, n)
    def jsr(s, n): s.ab(0x20, n)
    def resolve(s):
        for pos, n in s.absf:
            a = s.labels[n]; s.code[pos] = a & 0xFF; s.code[pos + 1] = a >> 8
        for pos, n in s.rel:
            off = s.labels[n] - (s.base + pos + 1)
            assert -128 <= off < 128, (n, off)
            s.code[pos] = off & 0xFF

def build():
    A = Asm(0xE000)
    A.e(0x78, 0xD8, 0xA2, 0xFF, 0x9A)                                  # SEI CLD LDX #$FF TXS
    A.e(0xAD, 0xFF, 0x02, 0xC9, 0xA5); A.br(0xF0, 'cont')            # LDA $02FF CMP #$A5 BEQ cont
    A.e(0xA9, 0xA5, 0x8D, 0xFF, 0x02)                                  # first start: magic
    A.e(0xA9, 0, 0x8D, 0xFA, 0x02); tab_lo = len(A.code) - 5           # the table's address, patched below
    A.e(0xA9, 0, 0x8D, 0xFB, 0x02); tab_hi = len(A.code) - 5
    A.e(0xA9, 0x00, 0x8D, 0xF8, 0x02, 0x8D, 0xF4, 0x02, 0x8D, 0xF5, 0x02)
    A.label('cont')
    A.e(0xA9, 0x00, 0x8D, 0xFC, 0x02, 0xA9, 0xFF, 0x85, 0xF6)         # $02FC = 0, the mask $FF
    A.e(0xA9, 0x8D, 0x8D, 0xE0, 0x02, 0xA9, 0x60, 0x8D, 0xE3, 0x02)   # stub STA abs / RTS at $02E0
    A.e(0xA9, 0xAD, 0x8D, 0xE4, 0x02, 0xA9, 0x60, 0x8D, 0xE7, 0x02)   # stub LDA abs / RTS at $02E4
    A.label('loop')
    A.e(0xAD, 0xFA, 0x02, 0x85, 0xFB, 0xAD, 0xFB, 0x02, 0x85, 0xFC)  # pointer to $FB/$FC
    A.e(0xA0, 0x00, 0xB1, 0xFB); A.br(0xD0, 'go'); A.jmp('done')       # LDY #0 LDA ($FB),Y BNE go / done
    A.label('go')
    A.e(0xAA)                                                          # TAX: the kind
    A.e(0x18, 0xAD, 0xFA, 0x02, 0x69, 0x04, 0x8D, 0xFA, 0x02)         # pointer += 4, saved
    A.br(0x90, 'nc'); A.e(0xEE, 0xFB, 0x02); A.label('nc')
    A.e(0xC8, 0xB1, 0xFB, 0x85, 0xFD, 0xC8, 0xB1, 0xFB, 0x85, 0xFE, 0xC8, 0xB1, 0xFB, 0x85, 0xF9)   # $FD/$FE = address, $F9 = value
    for k, n in ((1, 'wr'), (2, 'rd'), (3, 'poll'), (4, 'park1'), (5, 'park3'), (6, 'dly'), (7, 'setm'), (8, 'burst'), (9, 'op')):
        A.e(0xE0, k); A.br(0xD0, 'n%d' % k); A.jmp(n); A.label('n%d' % k)
    A.jmp('done')
    A.label('wr'); A.e(0xA5, 0xFD, 0x8D, 0xE1, 0x02, 0xA5, 0xFE, 0x8D, 0xE2, 0x02, 0xA5, 0xF9, 0x20, 0xE0, 0x02); A.jmp('loop')
    A.label('rd'); A.e(0xA5, 0xFD, 0x8D, 0xE5, 0x02, 0xA5, 0xFE, 0x8D, 0xE6, 0x02, 0x20, 0xE4, 0x02)
    A.e(0xEE, 0xF4, 0x02); A.br(0xD0, 'nr'); A.e(0xEE, 0xF5, 0x02); A.label('nr')
    A.e(0x85, 0xF5, 0x25, 0xF6, 0x85, 0xF7, 0xA5, 0xF9, 0x25, 0xF6, 0xC5, 0xF7); A.br(0xF0, 'rdok')   # got and mask; expected and mask; CMP
    A.e(0xA5, 0xF5); A.jsr('failsub')
    A.label('rdok'); A.e(0xA9, 0xFF, 0x85, 0xF6); A.jmp('loop')
    A.label('failsub')                                                 # A = the byte read, $F9 expected, $FD/$FE address; keeps X
    A.e(0xEE, 0xF8, 0x02, 0xAC, 0xF8, 0x02, 0xC0, 0x01); A.br(0xD0, 'fr')
    A.e(0x8D, 0xF0, 0x02, 0xA5, 0xF9, 0x8D, 0xF1, 0x02, 0xA5, 0xFD, 0x8D, 0xF2, 0x02, 0xA5, 0xFE, 0x8D, 0xF3, 0x02)
    A.label('fr'); A.e(0x60)
    A.label('poll'); A.e(0xA5, 0xFD, 0x8D, 0xE5, 0x02, 0xA5, 0xFE, 0x8D, 0xE6, 0x02, 0xA9, 0x00, 0x85, 0xF2, 0x85, 0xF3)
    A.label('pl'); A.e(0x20, 0xE4, 0x02, 0xC5, 0xF9); A.br(0xF0, 'pdone')
    A.e(0xE6, 0xF2); A.br(0xD0, 'pl'); A.e(0xE6, 0xF3); A.br(0xD0, 'pl'); A.jsr('failsub')
    A.label('pdone'); A.jmp('loop')
    A.label('park1'); A.e(0xA9, 0x01, 0x8D, 0xFC, 0x02); A.jmp('spin')
    A.label('park3'); A.e(0xA9, 0x03, 0x8D, 0xFC, 0x02); A.jmp('spin')
    A.label('dly'); A.e(0xA5, 0xFD, 0x05, 0xFE); A.br(0xD0, 'dl2'); A.jmp('loop')
    A.label('dl2'); A.e(0xA5, 0xFD); A.br(0xD0, 'dl3'); A.e(0xC6, 0xFE); A.label('dl3'); A.e(0xC6, 0xFD); A.jmp('dly')
    A.label('setm'); A.e(0xA5, 0xF9, 0x85, 0xF6); A.jmp('loop')
    A.label('burst'); A.e(0x6C, 0xFD, 0x00)                            # JMP ($00FD)
    A.label('op'); A.e(0xA5, 0xF9, 0x18, 0x69, 0x10, 0x8D, 0xFC, 0x02)               # LDA $F9, CLC, ADC #$10 (not ORA: an op of 16 or more would name an op below 16)
    A.label('ow'); A.e(0xAD, 0xFC, 0x02); A.br(0xD0, 'ow'); A.jmp('loop')
    A.label('done'); A.e(0xA9, 0x02, 0x8D, 0xFC, 0x02)
    A.label('spin'); A.jmp('spin')
    for b in bursts: b.asm(A)
    tab_at = A.base + len(A.code)
    A.code[tab_lo + 1] = tab_at & 0xFF; A.code[tab_hi + 1] = tab_at >> 8
    A.resolve()
    tab = bytearray()
    for k, a, v in steps:
        assert k != 9 or v < 0xF0 - 0x10, 'too many ops'
        if k == 8: a = a.addr
        tab += bytes([k, a & 0xFF, a >> 8, v])
    tab += bytes([0, 0, 0, 0])
    rom = bytearray(0x2000)
    rom[0:len(A.code)] = A.code
    off = tab_at - 0xE000
    assert off + len(tab) < 0x1FFA, (off, len(tab), len(steps))
    rom[off:off + len(tab)] = tab
    rom[0x1FFC], rom[0x1FFD] = 0x00, 0xE0
    rom[0x1FFA], rom[0x1FFB] = A.labels['spin'] & 0xFF, A.labels['spin'] >> 8
    rom[0x1FFE], rom[0x1FFF] = A.labels['spin'] & 0xFF, A.labels['spin'] >> 8
    return rom, len(A.code), len(tab), tab_at

rom, ncode, ntab, tab_addr = build()

def runs_of(mem, spans):
    """the DDR2 content the model ends with, as runs of one value over the spans the scenario touched"""
    spans = sorted(spans); mer = []
    for lo, hi in spans:
        if mer and lo <= mer[-1][1]: mer[-1][1] = max(mer[-1][1], hi)
        else: mer.append([lo, hi])
    runs = []
    for lo, hi in mer:
        i = lo
        while i < hi:
            v = mem[i]; j = i + 1
            while j < hi and mem[j] == v: j += 1
            runs.append((i, j - i, v)); i = j
    return runs

def ints(name, vals):
    vals = list(vals) or [0]
    return ["  constant %s : int_arr(0 to %d) := (%s);" % (name, len(vals) - 1, ", ".join("%d => %d" % (i, v) for i, v in enumerate(vals)))]

if mem_layout is None:
    flash_size, ram_base, ram_size, alloc, speedup = 0x200000, 0x400000, 0, 0x200000, 1
else:
    flash_size, ram_base, ram_size, alloc, speedup = mem_layout
runs = runs_of(mem_model, touched) if mem_model is not None else []
out = ["-- generated by gen_megatest.py", "library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;",
       "package vc20_megatest_pkg is",
       "  type megarom_t is array (0 to 8191) of std_logic_vector(7 downto 0);",
       "  type int_arr is array (natural range <>) of integer;",
       "  constant MEGA_READS : integer := %d;" % nreads,
       "  constant CART_TYPE : integer := %d;" % CART_TYPE,
       "  constant CART_MAP : integer := %d;" % CART_MAP,
       "  constant RAM_EXT : integer := %d;" % RAM_EXT,
       "  constant MEGA_STEPS : integer := %d;" % len(steps),
       "  constant TAB_ADDR : integer := %d;" % tab_addr,
       "  constant BENCH_SPEEDUP : positive := %d;" % speedup,
       "  constant FLASH_SIZE : integer := %d;" % flash_size,
       "  constant RAM_BASE : integer := %d;" % ram_base,
       "  constant RAM_SIZE : integer := %d;" % ram_size,
       "  constant ALLOC : integer := %d;" % alloc,
       "  constant N_RUNS : integer := %d;" % len(runs),
       "  constant N_OPS : integer := %d;" % len(ops)]
out += ints("RUN_LO", [r[0] for r in runs]) + ints("RUN_LEN", [r[1] for r in runs]) + ints("RUN_VAL", [r[2] for r in runs])
out += ints("OP_KIND", [o[0] for o in ops]) + ints("OP_A", [o[1] for o in ops]) + ints("OP_B", [o[2] for o in ops]) + ints("OP_C", [o[3] for o in ops])
out += ["  constant DSTR : string(1 to %d) := \"%s\";" % (max(len(dstr), 1), "".join(dstr) or "0"),
        "  function img_byte(o : natural) return std_logic_vector;",
        "  function garb(o : natural) return integer;",
        "  constant MEGA_KERNAL : megarom_t := ("]
out.append(",\n".join("    " + ", ".join('x"%02X"' % b for b in rom[i:i + 8]) for i in range(0, 0x2000, 8)))
out += ["  );", "end package;", "package body vc20_megatest_pkg is",
        "  function img_byte(o : natural) return std_logic_vector is",
        "    variable p : unsigned(63 downto 0);",
        "  begin",
        "    p := to_unsigned(o, 32) * x\"9E3779B1\";",
        "    return std_logic_vector(p(31 downto 24));",
        "  end function;",
        "  function garb(o : natural) return integer is",
        "    variable p : unsigned(63 downto 0);",
        "    variable q : unsigned(31 downto 0);",
        "  begin",
        "    p := to_unsigned(o, 32) * x\"85EBCA6B\";",
        "    q := p(31 downto 0) + x\"01234567\";",
        "    return to_integer(q(31 downto 24));",
        "  end function;", "end package body;", ""]
open(sys.argv[1] if len(sys.argv) > 1 else "vc20_megatest_pkg.vhd", "w").write("\n".join(out))
print("steps %d, reads %d, program %d bytes, table %d bytes, %d bursts, %d ops, %d DDR2 runs" % (len(steps), nreads, ncode, ntab, len(bursts), len(ops), len(runs)), file=sys.stderr)
