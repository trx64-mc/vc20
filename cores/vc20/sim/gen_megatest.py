#!/usr/bin/env python3
"""T350: the bench program of the Mega-Cart (tb_vc20_mega) and the model it is checked against. No Commodore ROM, no cartridge image of anybody.

The 6502 program sits in the KERNAL window at $E000. It walks a table of 4 byte steps at $E100 (kept in RAM at $02FA/$02FB, advanced BEFORE a step is
executed, so a step that resets the machine is not run twice):
    1 a_lo a_hi v    write v to a
    2 a_lo a_hi v    read a, expect v; counts the reads in $02F4/5, the mismatches in $02F8, and keeps the first one in $02F0 got, $02F1 expected, $02F2/3 address
    4 - - -          park ($02FC = 1): the bench resets the machine as the reset key does, the program goes on at the next step
    5 - - -          park ($02FC = 3): the bench takes the cartridge out and puts it in again (a power cycle of the cartridge) and clears the RAM windows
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

steps = []
m = {"mega": Mega, "plain": Plain, "behr": BehrBonz, "rabbit": IoRom, "minimon": IoRom, "super": SuperExpander, "mikro": Mikro, "writenow": WriteNow}[MODE]()
nreads = 0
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

# ---- the 6502 program --------------------------------------------------------------------------------------------
TABLE = 0xE100
code = bytearray(); labels = {}; fix = []
def emit(*b): code.extend(b)
def label(n): labels[n] = len(code)
def br(op, n): emit(op, 0); fix.append((len(code) - 1, n))
def jmp(n): emit(0x4C, 0, 0); fix.append((len(code) - 2, n, 'abs'))
emit(0x78, 0xD8, 0xA2, 0xFF, 0x9A)                               # SEI CLD LDX #$FF TXS
emit(0xAD, 0xFF, 0x02, 0xC9, 0xA5); br(0xF0, 'cont')            # LDA $02FF CMP #$A5 BEQ cont
emit(0xA9, 0xA5, 0x8D, 0xFF, 0x02)                               # first start: magic
emit(0xA9, TABLE & 0xFF, 0x8D, 0xFA, 0x02, 0xA9, TABLE >> 8, 0x8D, 0xFB, 0x02)
emit(0xA9, 0x00, 0x8D, 0xF8, 0x02, 0x8D, 0xF4, 0x02, 0x8D, 0xF5, 0x02)
label('cont'); emit(0xA9, 0x00, 0x8D, 0xFC, 0x02)               # $02FC = 0
label('loop')
emit(0xAD, 0xFA, 0x02, 0x85, 0xFB, 0xAD, 0xFB, 0x02, 0x85, 0xFC) # pointer to $FB/$FC
emit(0xA0, 0x00, 0xB1, 0xFB); br(0xF0, 'done')                  # LDY #0 LDA ($FB),Y BEQ done
emit(0xAA)                                                       # TAX: the kind
emit(0x18, 0xAD, 0xFA, 0x02, 0x69, 0x04, 0x8D, 0xFA, 0x02)       # pointer += 4, saved
br(0x90, 'nc'); emit(0xEE, 0xFB, 0x02); label('nc')
emit(0xC8, 0xB1, 0xFB, 0x85, 0xFD, 0xC8, 0xB1, 0xFB, 0x85, 0xFE, 0xC8, 0xB1, 0xFB)   # $FD/$FE = address, A = value
emit(0xE0, 0x01); br(0xF0, 'wr')                                 # CPX #1 BEQ wr
emit(0xE0, 0x04); br(0xF0, 'park1')
emit(0xE0, 0x05); br(0xF0, 'park3')
emit(0x85, 0xF9, 0xA0, 0x00, 0xB1, 0xFD)                         # STA $F9 LDY #0 LDA ($FD),Y
emit(0xEE, 0xF4, 0x02); br(0xD0, 'nr'); emit(0xEE, 0xF5, 0x02); label('nr')
emit(0xC5, 0xF9); br(0xF0, 'loop')                               # CMP $F9 BEQ loop
emit(0xEE, 0xF8, 0x02, 0xAE, 0xF8, 0x02, 0xE0, 0x01); br(0xD0, 'loop')   # INC $02F8 LDX $02F8 CPX #1 BNE loop
emit(0x8D, 0xF0, 0x02, 0xA5, 0xF9, 0x8D, 0xF1, 0x02, 0xA5, 0xFD, 0x8D, 0xF2, 0x02, 0xA5, 0xFE, 0x8D, 0xF3, 0x02); jmp('loop')
label('wr'); emit(0xA0, 0x00, 0x91, 0xFD); jmp('loop')           # LDY #0 STA ($FD),Y
label('park1'); emit(0xA9, 0x01, 0x8D, 0xFC, 0x02); jmp('spin')
label('park3'); emit(0xA9, 0x03, 0x8D, 0xFC, 0x02); jmp('spin')
label('done'); emit(0xA9, 0x02, 0x8D, 0xFC, 0x02)
label('spin'); jmp('spin')
for f in fix:
    if len(f) == 3:
        a = 0xE000 + labels[f[1]]; code[f[0]] = a & 0xFF; code[f[0] + 1] = a >> 8
    else:
        off = labels[f[1]] - (f[0] + 1)
        assert -128 <= off < 128, f
        code[f[0]] = off & 0xFF
rom = bytearray(0x2000)
rom[0:len(code)] = code
assert len(code) < 0x100
tab = bytearray()
for k, a, v in steps:
    tab += bytes([k, a & 0xFF, a >> 8, v])
tab += bytes([0, 0, 0, 0])
assert TABLE - 0xE000 + len(tab) < 0x1FFA, len(tab)
rom[TABLE - 0xE000:TABLE - 0xE000 + len(tab)] = tab
rom[0x1FFC], rom[0x1FFD] = 0x00, 0xE0
rom[0x1FFA], rom[0x1FFB] = labels['spin'] & 0xFF, 0xE0
rom[0x1FFE], rom[0x1FFF] = labels['spin'] & 0xFF, 0xE0

out = ["-- generated by gen_megatest.py", "library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;",
       "package vc20_megatest_pkg is",
       "  type megarom_t is array (0 to 8191) of std_logic_vector(7 downto 0);",
       "  constant MEGA_READS : integer := %d;" % nreads,
       "  constant CART_TYPE : integer := %d;" % CART_TYPE,
       "  constant CART_MAP : integer := %d;" % CART_MAP,
       "  constant RAM_EXT : integer := %d;" % RAM_EXT,
       "  constant MEGA_STEPS : integer := %d;" % len(steps),
       "  function img_byte(o : natural) return std_logic_vector;",
       "  constant MEGA_KERNAL : megarom_t := ("]
out.append(",\n".join("    " + ", ".join('x"%02X"' % b for b in rom[i:i + 8]) for i in range(0, 0x2000, 8)))
out += ["  );", "end package;", "package body vc20_megatest_pkg is",
        "  function img_byte(o : natural) return std_logic_vector is",
        "    variable p : unsigned(63 downto 0);",
        "  begin",
        "    p := to_unsigned(o, 32) * x\"9E3779B1\";",
        "    return std_logic_vector(p(31 downto 24));",
        "  end function;", "end package body;", ""]
open(sys.argv[1] if len(sys.argv) > 1 else "vc20_megatest_pkg.vhd", "w").write("\n".join(out))
print("steps %d, reads %d, program %d bytes, table %d bytes" % (len(steps), nreads, len(code), len(tab)), file=sys.stderr)
