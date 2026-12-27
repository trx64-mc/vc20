// T350: the cartridge slot of the VIC-20, the application's part (the gateware is cores/vc20/rtl/trx/vc20_cart.vhd and its megacart.vhd; the registers are the block "cart" of
// gateware.toml). A person inserts a file: a .crt of VICE ("VIC20 CARTRIDGE", src/crt.c), a raw image, a plain ROM of 2 to 32 KB (VICE's generic cartridge,
// src/vic20/cart/vic20-generic.c). The file becomes the image in the DDR2 window at +0 and CART_TYPE / CART_MAP / CART_CTRL; the machine is held and power cycled with it and
// starts again, an eject is the same without the cartridge. The cartridge RAM and the battery memory are the machine's own arrays, reached through the RAM window in its
// memory-only mode ($0400-$0FFF, $2000-$7FFF, $9800-$9FFF, $A000-$BFFF). The Mega-Cart's battery memory is saved in the core's saves folder, in VICE's 8 KB layout.
//
// A type of cartridge is one row of `kinds`: its number (VICE's .crt type), its name, and what it needs from a file (plan) and from the DDR2 (load). A row without them is a cartridge
// this version cannot run: the loader of a .crt says which one it is and stops before it touches anything.
#include "vc20_cart.h"
#include "vc20_regs.h"
#include "vc20_flash.h"
#include "boot.h"
#include "cbm1541.h"
#include "corefolder.h"
#include "engines.h"
#include "ops_glue.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- plain cartridges: the forms ---------------------------------------------------------------------------------------------------------------------------------
// VICE's types of the generic cartridge (cartridge.h CARTRIDGE_VIC20_*): which blocks a file fills. The numbers are ours (the stored mount names them).
#define NOLAY 0xFFFF
const PlainForm cart_forms[] = {
    //  id  load addr  data   map  lay     lay2   rep    ext    label
    {  0, 0xB000,  2048,   8, 0x6000, NOLAY, true,  "",     "$B000 (2 KB)" },       // VICE mirrors it through its 8 KB (2 KB, 4 KB, 8 KB of block 5)
    {  1, 0x2000,  4096,   1, 0x0000, NOLAY, false, ".20",  "$2000" },
    {  2, 0x3000,  4096,   1, 0x1000, NOLAY, false, "",     "$3000" },
    {  3, 0x4000,  4096,   2, 0x2000, NOLAY, false, ".40",  "$4000" },
    {  4, 0x5000,  4096,   2, 0x3000, NOLAY, false, "",     "$5000" },
    {  5, 0x6000,  4096,   4, 0x4000, NOLAY, false, ".60",  "$6000" },
    {  6, 0x7000,  4096,   4, 0x5000, NOLAY, false, ".70",  "$7000" },
    {  7, 0xA000,  4096,   8, 0x6000, NOLAY, true,  ".a0",  "$A000" },
    {  8, 0xB000,  4096,   8, 0x6000, NOLAY, true,  ".b0",  "$B000" },
    {  9, 0x2000,  8192,   1, 0x0000, NOLAY, false, ".20",  "$2000" },
    { 10, 0x4000,  8192,   2, 0x2000, NOLAY, false, ".40",  "$4000" },
    { 11, 0x6000,  8192,   4, 0x4000, NOLAY, false, ".60",  "$6000" },
    { 12, 0xA000,  8192,   8, 0x6000, NOLAY, false, ".a0",  "$A000" },
    { 13, 0x2000, 16384,   3, 0x0000, NOLAY, false, ".20",  "$2000 and $4000" },
    { 14, 0x4000, 16384,   6, 0x2000, NOLAY, false, ".40",  "$4000 and $6000" },
    { 15, 0x6000, 16384,  12, 0x4000, 0x6000, false, ".60",  "$6000 and $A000" },
    { 16, 0,      16384,   9, 0x0000, 0x6000, false, "",     "$2000 and $A000" },
    { 17, 0,      16384,  10, 0x2000, 0x6000, false, "",     "$4000 and $A000" },
    { 18, 0,      32768,  15, 0x0000, NOLAY, false, "",     "$2000 to $7FFF and $A000" },
};
const int cart_nforms = (int)(sizeof(cart_forms) / sizeof(cart_forms[0]));

int cart_plain_classify(uint64_t size, uint16_t addr, const char *ext, PlainPick *out)
{
    memset(out, 0, sizeof(*out));
    out->form = -1;
    bool has_addr = (size & 0x7FF) == 2;
    if (!has_addr && (size & 0x7FF) != 0) {
        return CL_SIZE;
    }
    uint64_t data = size - (has_addr ? 2 : 0);
    int same[8], n = 0;
    for (int i = 0; i < cart_nforms && n < 8; i++) {
        if (cart_forms[i].bytes == data) {
            same[n++] = i;
        }
    }
    if (!n) {
        return CL_SIZE;
    }
    out->skip = has_addr ? 2 : 0;
    if (n == 1) {
        out->form = same[0];
        return CL_OK;
    }
    for (int i = 0; has_addr && addr && i < n; i++) {                       // the load address
        if (cart_forms[same[i]].addr == addr) {
            out->form = same[i];
            return CL_OK;
        }
    }
    for (int i = 0; ext && ext[0] && i < n; i++) {                          // the extension
        if (cart_forms[same[i]].ext[0] && !strcasecmp(cart_forms[same[i]].ext, ext)) {
            out->form = same[i];
            return CL_OK;
        }
    }
    if (data == 4096 || data == 8192) {                                     // VICE: "raw 4KB / 8KB binary images default to $a000"
        out->form = data == 4096 ? 7 : 12;
        return CL_OK;
    }
    out->ncand = n;                                                         // 16 KB: VICE says "could not determine type of cartridge"; here the person says
    memcpy(out->cand, same, sizeof(int) * (size_t)n);
    return CL_ASK;
}

bool cart_mega_fits(uint64_t size) { return size > 32768 + 2 && size <= 0x200000 && (size & 0x1FFF) == 0; }

// ---- the file ----------------------------------------------------------------------------------------------------------------------------------------------
static uint8_t g_raw[32768 + 2];          // the file's data (a plain image), and the stream buffer of the Mega-Cart's image
static uint8_t g_lay[32768];              // the plain image as the DDR2 holds it
static uint32_t g_bank_at[FL_MAX_CHIPS];  // a .crt: where the data of each packet CHIP is in the file

struct CartKind;
struct CartPlan {
    const CartKind *kind;
    uint8_t map;
    int form;                             // plain: the form
    int cand[16];                         // the choice when the file does not say: the index of a plain form, or 100 + the number of a type
    int ncand;
    bool um512;                           // UltiMem with 512 KB (CART_MAP b0)
};
struct CartIn {
    CoreCtx *c;
    CoreFile *f;
    uint64_t size;
    bool crt;
    uint64_t chips_at;                    // a .crt: where the first CHIP packet is
    const char *path;
    int form;                             // a form the person picked (or the stored mount names): an index of cart_forms, or 100 + a type's number; -1 none
    bool ask;                             // "Insert cartridge as": a raw file with more than one possible reading is asked about
    bool ro;                              // "Insert cartridge read only": what the machine programs into a flash cartridge is not written into the file
    char *msg;
    int msglen;
};
struct CartKind {
    uint8_t id;                           // VICE's .crt type, also CART_TYPE
    const char *name;
    bool battery;                         // has the 8 KB battery memory
    bool flash;                           // a flash cartridge: what the machine programs is written back into the image file (vc20_flash.cc)
    bool (*raw_fits)(uint64_t size);      // a raw image of this size is this type
    int (*plan)(CartIn &in, CartPlan &pl);   // reads the file, decides: 0 it is, 1 it is not (the reason in in.msg), 2 the person has to choose (pl.cand)
    int (*load)(CartIn &in, CartPlan &pl);   // the image into the DDR2: 0, or 1 and the reason
};
static const CartKind *find_kind(uint32_t id);

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

static int fail_read(CartIn &in)
{
    snprintf(in.msg, (size_t)in.msglen, "Cannot read %s. Is the medium still there?", in.path);
    return 1;
}

// A packet CHIP of a .crt (VICE crt.c crt_read_chip_header): at `pos`. 1: here is one and `pos` moves behind it; 0: the end (no more room for a header, or no CHIP there: VICE
// takes that as the end of the packets too); -1: a CHIP whose size does not hold together or whose data is not all in the file (a file that is cut off).
struct Chip {
    uint16_t type, bank, start, size;
    uint64_t data;                         // where the data is in the file
};
static int chip_next(CartIn &in, uint64_t *pos, Chip *ch)
{
    uint8_t h[16];
    if (*pos + 16 > in.size || !in.f->read(*pos, h, 16) || memcmp(h, "CHIP", 4)) {
        return 0;
    }
    uint32_t total = be32(h + 4), size = be16(h + 14), start = be16(h + 12);
    if (total < 16 || size > total - 16 || start + size > 0x10000 || *pos + 16 + size > in.size) {
        return -1;
    }
    ch->type = (uint16_t)be16(h + 8);
    ch->bank = (uint16_t)be16(h + 10);
    ch->start = (uint16_t)start;
    ch->size = (uint16_t)size;
    ch->data = *pos + 16;
    *pos += total;
    return 1;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// ---- plain ---------------------------------------------------------------------------------------------------------------------------------------------------
static bool plain_raw_fits(uint64_t size)
{
    PlainPick pk;
    return cart_plain_classify(size, 0, "", &pk) != CL_SIZE;
}

static void plain_compose(const PlainForm &f, const uint8_t *data, uint8_t *lay)
{
    memset(lay, 0xFF, 32768);                                              // nothing of an earlier image, an open bus where the file has no data
    if (f.rep) {
        for (uint32_t o = 0; o < 8192; o += f.bytes) {
            memcpy(lay + f.lay + o, data, f.bytes);
        }
    } else if (f.lay2 != NOLAY) {
        memcpy(lay + f.lay, data, 8192);
        memcpy(lay + f.lay2, data + 8192, 8192);
    } else {
        memcpy(lay + f.lay, data, f.bytes);
    }
}

// VICE generic_crt_attach: every CHIP lies in one of the blocks ($2000-$3FFF, $4000-$5FFF, $6000-$7FFF, $A000-$BFFF) and not over its end
static int plain_plan_crt(CartIn &in, CartPlan &pl)
{
    memset(g_lay, 0xFF, sizeof(g_lay));
    uint64_t pos = in.chips_at;
    Chip ch;
    int n = 0, more;
    uint8_t map = 0;
    while (n < 64 && (more = chip_next(in, &pos, &ch)) > 0) {
        uint32_t lay, end, bit;
        if (ch.start >= 0x2000 && ch.start < 0x8000) {
            bit = 1u << ((ch.start - 0x2000) >> 13);
            lay = ch.start - 0x2000;
            end = 0x2000 + (((ch.start - 0x2000) >> 13) + 1) * 0x2000;
        } else if (ch.start >= 0xA000 && ch.start < 0xC000) {
            bit = 8;
            lay = 0x6000 + (ch.start - 0xA000);
            end = 0xC000;
        } else {
            snprintf(in.msg, (size_t)in.msglen, "A ROM of this cartridge file sits at $%04X. A VIC-20 cartridge has ROM at $2000-$7FFF and $A000-$BFFF.", ch.start);
            return 1;
        }
        if (ch.start + ch.size > end) {
            snprintf(in.msg, (size_t)in.msglen, "A ROM of this cartridge file (%u bytes at $%04X) runs over the end of its 8 KB block.", ch.size, ch.start);
            return 1;
        }
        if (ch.size && !in.f->read(ch.data, g_lay + lay, ch.size)) {
            return fail_read(in);
        }
        map |= (uint8_t)bit;
        n++;
    }
    if (more < 0) {
        snprintf(in.msg, (size_t)in.msglen, "This cartridge file is cut off or broken in its ROM number %d.", n + 1);
        return 1;
    }
    if (!n) {
        snprintf(in.msg, (size_t)in.msglen, "This cartridge file holds no ROM.");
        return 1;
    }
    pl.map = map;
    pl.form = -1;
    return 0;
}

static int plain_plan(CartIn &in, CartPlan &pl)
{
    if (in.crt) {
        return plain_plan_crt(in, pl);
    }
    uint16_t addr = 0;
    if ((in.size & 0x7FF) == 2) {
        uint8_t a[2];
        if (!in.f->read(0, a, 2)) {
            return fail_read(in);
        }
        addr = (uint16_t)(a[0] | a[1] << 8);
    }
    const char *dot = strrchr(base_name(in.path), '.');
    PlainPick pk;
    int rc = cart_plain_classify(in.size, addr, dot ? dot : "", &pk);
    if (rc == CL_SIZE) {
        snprintf(in.msg, (size_t)in.msglen, "This file is %u bytes. A cartridge is 2, 4, 8, 16 or 32 KB, a Mega-Cart up to 2 MB, a flash cartridge 512 KB, 4 MB or 8 MB.", fs_size32(in.size));
        return 1;
    }
    if (in.form >= 0) {                                                     // the person has said where: it has to be a place for a file of this size
        uint32_t data = (uint32_t)in.size - pk.skip;
        if (in.form >= cart_nforms || cart_forms[in.form].bytes != data) {
            snprintf(in.msg, (size_t)in.msglen, "This file no longer fits the place it was inserted at. Insert it again.");
            return 1;
        }
        pk.form = in.form;
        rc = CL_OK;
    }
    if (rc == CL_ASK) {
        pl.ncand = pk.ncand;
        memcpy(pl.cand, pk.cand, sizeof(pk.cand));
        return 2;
    }
    const PlainForm &f = cart_forms[pk.form];
    if (!in.f->read(pk.skip, g_raw, f.bytes)) {
        return fail_read(in);
    }
    plain_compose(f, g_raw, g_lay);
    pl.map = f.map;
    pl.form = pk.form;
    return 0;
}

static int plain_load(CartIn &in, CartPlan &)
{
    in.c->io->ddr_write(0, g_lay, sizeof(g_lay));
    return 0;
}

// ---- Mega-Cart -----------------------------------------------------------------------------------------------------------------------------------------------
// 2 MB: the low half (128 banks of 8 KB) then the high half. A raw image is those bytes as they are (a smaller one fills the banks from the start, the rest reads $FF); a .crt
// has 256 packets CHIP of 8 KB, taken in the order they are in (VICE megacart.c megacart_crt_attach does not look at their bank numbers).
static int mega_plan(CartIn &in, CartPlan &pl)
{
    pl.map = 0;
    pl.form = -1;
    if (!in.crt) {
        return 0;
    }
    uint64_t pos = in.chips_at;
    Chip ch;
    int n = 0, more;
    while (n < 256 && (more = chip_next(in, &pos, &ch)) > 0) {
        if (ch.size != 0x2000) {
            snprintf(in.msg, (size_t)in.msglen, "A Mega-Cart has banks of 8 KB. Bank %d of this file is %u bytes.", n, ch.size);
            return 1;
        }
        g_bank_at[n++] = (uint32_t)ch.data;
    }
    if (n < 256) {
        snprintf(in.msg, (size_t)in.msglen, "This Mega-Cart file has %d of 256 banks. It is %s.", n, more < 0 ? "cut off" : "not complete");
        return 1;
    }
    return 0;
}

static int mega_load(CartIn &in, CartPlan &)
{
    CoreIo *io = in.c->io;
    if (in.crt) {
        for (int b = 0; b < 256; b++) {
            if (!in.f->read(g_bank_at[b], g_raw, 8192)) {
                return fail_read(in);
            }
            io->ddr_write((uint32_t)b * 8192, g_raw, 8192);
        }
        return 0;
    }
    for (uint32_t o = 0; o < 0x200000; o += 32768) {
        uint32_t n = o < in.size ? (in.size - o < 32768 ? (uint32_t)(in.size - o) : 32768u) : 0;
        if (n && !in.f->read(o, g_raw, n)) {
            return fail_read(in);
        }
        if (n < 32768) {
            memset(g_raw + n, 0xFF, 32768 - n);                           // nothing of an earlier image
        }
        io->ddr_write(o, g_raw, 32768);
    }
    return 0;
}

// ---- the ROM types: Behr Bonz, Rabbit Tape, Super Expander, Mikro Assembler, Write Now, Minimon -----------------------------------------------------------------
// The image is the ROM as VICE has it: `nchips` ROMs of `chip` bytes one after the other from +0 of the DDR2 window. A .crt carries them as packets CHIP in this order (VICE's
// *_crt_attach read the packets in turn and look at their size only), a raw file is exactly their total. The gateware (rtl/src/<type>.vhd) knows where each of them shows.
struct RomShape {
    uint8_t id;
    uint16_t nchips;
    uint16_t chip;
};
static const RomShape rom_shapes[] = {
    {  2, 256, 0x2000 },                   // Behr Bonz: 128 banks of 16 KB
    {  6,   1, 0x0800 },                   // Rabbit Tape: 2 KB at I/O-2 and I/O-3
    {  7,   1, 0x1000 },                   // Super Expander: 4 KB at block 5 (and 3 KB of RAM)
    {  8,   2, 0x1000 },                   // Mikro Assembler: 4 KB at block 3, 4 KB at block 5 (and 3 KB of RAM)
    {  9,   1, 0x2000 },                   // Write Now: 8 KB at block 5, 1 KB of it at I/O-2
    { 10,   1, 0x0800 },                   // Minimon: 2 KB at I/O-2 and I/O-3
};
static const RomShape *shape_of(uint32_t id)
{
    for (size_t i = 0; i < sizeof(rom_shapes) / sizeof(rom_shapes[0]); i++) {
        if (rom_shapes[i].id == id) {
            return &rom_shapes[i];
        }
    }
    return 0;
}
static bool fits_behr(uint64_t size) { return size == 0x200000; }
static bool fits_2k(uint64_t size) { return size == 0x800; }
static bool fits_4k(uint64_t size) { return size == 0x1000; }
static bool fits_8k(uint64_t size) { return size == 0x2000; }

static int rom_plan(CartIn &in, CartPlan &pl)
{
    const RomShape *sh = shape_of(pl.kind->id);
    uint32_t total = (uint32_t)sh->nchips * sh->chip;
    pl.map = 0;
    pl.form = -1;
    if (!in.crt) {
        if (in.size != total) {
            snprintf(in.msg, (size_t)in.msglen, "This file is %u bytes. A %s cartridge file is %u bytes.", fs_size32(in.size), pl.kind->name, (unsigned)total);
            return 1;
        }
        return 0;
    }
    uint64_t pos = in.chips_at;
    Chip ch;
    int n = 0, more;
    while (n < sh->nchips && (more = chip_next(in, &pos, &ch)) > 0) {
        if (ch.size != sh->chip) {
            snprintf(in.msg, (size_t)in.msglen, "A %s has ROMs of %u bytes. ROM %d of this file is %u bytes.", pl.kind->name, (unsigned)sh->chip, n + 1, ch.size);
            return 1;
        }
        g_bank_at[n++] = (uint32_t)ch.data;
    }
    if (n < sh->nchips) {
        snprintf(in.msg, (size_t)in.msglen, "This %s file has %d of %d ROMs. It is %s.", pl.kind->name, n, (int)sh->nchips, more < 0 ? "cut off" : "not complete");
        return 1;
    }
    return 0;
}

static int rom_load(CartIn &in, CartPlan &pl)
{
    const RomShape *sh = shape_of(pl.kind->id);
    CoreIo *io = in.c->io;
    if (in.crt) {
        for (int i = 0; i < sh->nchips; i++) {
            if (!in.f->read(g_bank_at[i], g_raw, sh->chip)) {
                return fail_read(in);
            }
            io->ddr_write((uint32_t)i * sh->chip, g_raw, sh->chip);
        }
        return 0;
    }
    uint32_t total = (uint32_t)sh->nchips * sh->chip;
    for (uint32_t o = 0; o < total; o += 32768) {
        uint32_t n = total - o < 32768 ? total - o : 32768u;
        if (!in.f->read(o, g_raw, n)) {
            return fail_read(in);
        }
        io->ddr_write(o, g_raw, n);
    }
    return 0;
}

// ---- the flash cartridges: Final Expansion 3, Vic Flash Plugin, UltiMem --------------------------------------------------------------------------------------
// The flash chip is the image: it lies at +0 of the DDR2 window, 512 KB, 4 MB or 8 MB. A .crt has a packet CHIP of 8 KB for each 8 KB of it (64, 512, 1024), in this order (VICE's
// *_crt_attach read them in turn and look at the size only). A raw file is the flash as it is; the Final Expansion takes a smaller one as VICE does (a file below 32 KB at the end of the
// first 32 KB, 4 KB aligned; a larger one from +0, the rest erased). UltiMem comes with 512 KB or 8 MB; VICE also knows 16 MB, which this core does not have.
static bool fits_fe3(uint64_t size) { return size >= 0x1000 && size <= 0x80000 && (size & 0xFFF) == 0; }
static bool fits_vfp(uint64_t size) { return size == 0x400000; }
static bool fits_um(uint64_t size) { return size == 0x80000 || size == 0x800000; }

static int flash_plan(CartIn &in, CartPlan &pl)
{
    FlashImg &im = *fl_next();
    memset(&im, 0, sizeof(im));
    im.type = pl.kind->id;
    im.file_size = in.size;
    im.crt = in.crt;
    pl.map = 0;
    pl.form = -1;
    uint32_t total = pl.kind->id == 5 ? 0x80000u : pl.kind->id == 3 ? 0x400000u : 0u;
    if (!in.crt) {
        if (in.size == 0x1000000 && pl.kind->id == 4) {
            snprintf(in.msg, (size_t)in.msglen, "This UltiMem image is 16 MB. This core has UltiMem with 512 KB or 8 MB.");
            return 1;
        }
        if (!pl.kind->raw_fits(in.size)) {
            snprintf(in.msg, (size_t)in.msglen, "This file is %u bytes. A %s image is %s.", fs_size32(in.size), pl.kind->name,
                     pl.kind->id == 5 ? "512 KB, or a smaller file of whole 4 KB blocks" : pl.kind->id == 3 ? "4 MB" : "512 KB or 8 MB");
            return 1;
        }
        if (!total) {
            total = (uint32_t)in.size;
        }
        im.raw_off = (pl.kind->id == 5 && in.size < 0x8000) ? 0x8000u - (uint32_t)in.size : 0;
    } else {
        uint64_t pos = in.chips_at;
        Chip ch;
        uint32_t n = 0;
        int more;
        while (n < 2049 && (more = chip_next(in, &pos, &ch)) > 0) {
            if (ch.size != 0x2000) {
                snprintf(in.msg, (size_t)in.msglen, "A %s has ROMs of 8 KB. ROM %u of this file is %u bytes.", pl.kind->name, (unsigned)n + 1, ch.size);
                return 1;
            }
            if (n < FL_MAX_CHIPS) {
                g_bank_at[n] = (uint32_t)ch.data;
            }
            n++;
        }
        if (more < 0) {
            snprintf(in.msg, (size_t)in.msglen, "This cartridge file is cut off or broken in its ROM number %u.", (unsigned)n + 1);
            return 1;
        }
        if (pl.kind->id == 4 && n >= 2048) {
            snprintf(in.msg, (size_t)in.msglen, "This UltiMem image is 16 MB. This core has UltiMem with 512 KB or 8 MB.");
            return 1;
        }
        if (pl.kind->id == 4 ? (n != 64 && n != 1024) : n < total / 0x2000) {
            if (pl.kind->id == 4) {
                snprintf(in.msg, (size_t)in.msglen, "This UltiMem file has %u ROMs of 8 KB. An UltiMem has 64 (512 KB) or 1024 (8 MB).", (unsigned)n);
            } else {
                snprintf(in.msg, (size_t)in.msglen, "This %s file has %u of %u ROMs of 8 KB. It is %s.", pl.kind->name, (unsigned)n, (unsigned)(total / 0x2000), "not complete");
            }
            return 1;
        }
        if (pl.kind->id != 4) {
            n = total / 0x2000;                                               // VICE reads the packets it needs and leaves the rest
        }
        total = n * 0x2000;
        im.nchips = n;
        memcpy(im.chip_at, g_bank_at, sizeof(uint32_t) * n);
        uint8_t h[64];
        if (!in.f->read(0, h, sizeof(h))) {
            return fail_read(in);
        }
        uint32_t hlen = be32(h + 0x10);
        uint32_t crc = 0;
        for (uint32_t o = 0; o < hlen; o += sizeof(h)) {
            uint32_t k = hlen - o < sizeof(h) ? hlen - o : (uint32_t)sizeof(h);
            if (!in.f->read(o, h, k)) {
                return fail_read(in);
            }
            crc = fl_crc32(crc, h, k);
        }
        for (uint32_t i = 0; i < n; i++) {
            if (!in.f->read(g_bank_at[i] - 16u, h, 16)) {
                return fail_read(in);
            }
            crc = fl_crc32(crc, h, 16);
        }
        im.frame_crc = crc;
    }
    im.pieces = total / FL_PIECE;
    pl.um512 = pl.kind->id == 4 && total == 0x80000;
    pl.map = pl.um512 ? 1 : 0;
    return 0;
}

static int flash_load(CartIn &in, CartPlan &)
{
    FlashImg &im = *fl_next();
    CoreIo *io = in.c->io;
    uint32_t total = im.pieces * FL_PIECE;
    for (uint32_t o = 0; o < total; o += 32768) {
        if (in.crt) {
            for (uint32_t k = 0; k < 4; k++) {
                if (!in.f->read(im.chip_at[o / 0x2000 + k], g_raw + k * 0x2000, 0x2000)) {
                    return fail_read(in);
                }
            }
        } else {
            memset(g_raw, 0xFF, 32768);                                       // erased where the file has nothing
            uint64_t lo = o > im.raw_off ? o : im.raw_off, hi = (uint64_t)im.raw_off + im.file_size;
            if (hi > o + 32768) {
                hi = o + 32768;
            }
            if (lo < hi && !in.f->read(lo - im.raw_off, g_raw + (lo - o), (uint32_t)(hi - lo))) {
                return fail_read(in);
            }
        }
        fl_note_load(im, o, g_raw, 32768);
        io->ddr_write(o, g_raw, 32768);
    }
    return 0;
}

// ---- the table -----------------------------------------------------------------------------------------------------------------------------------------------
// The types of VICE's cartridge.h (CARTRIDGE_VIC20_*, "the following must match the CRT IDs"). A row with no `plan` is a cartridge this version cannot run.
static const CartKind kinds[] = {
    {  0, "Plain cartridge",   false, false, plain_raw_fits, plain_plan, plain_load },
    {  1, "Mega-Cart",         true,  false, cart_mega_fits, mega_plan,  mega_load },
    {  2, "Behr Bonz",         false, false, fits_behr, rom_plan, rom_load },
    {  3, "Vic Flash Plugin",  false, true,  fits_vfp, flash_plan, flash_load },
    {  4, "UltiMem",           false, true,  fits_um, flash_plan, flash_load },
    {  5, "Final Expansion 3", false, true,  fits_fe3, flash_plan, flash_load },
    {  6, "Rabbit Tape",       false, false, fits_2k, rom_plan, rom_load },
    {  7, "Super Expander",    false, false, fits_4k, rom_plan, rom_load },
    {  8, "Mikro Assembler",   false, false, fits_8k, rom_plan, rom_load },
    {  9, "Write Now",         false, false, fits_8k, rom_plan, rom_load },
    { 10, "Minimon",           false, false, fits_2k, rom_plan, rom_load },
};
static const CartKind *find_kind(uint32_t id)
{
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        if (kinds[i].id == id) {
            return &kinds[i];
        }
    }
    return 0;
}

// What is the file: a .crt of this machine (the header "VIC20 CARTRIDGE "), a .crt of another (a text that says which), or a raw image.
static int plan_file(CartIn &in, CartPlan &pl)
{
    uint8_t h[0x40];
    in.crt = false;
    memset(pl.cand, 0, sizeof(pl.cand));
    pl.ncand = 0;
    if (in.size >= sizeof(h) && in.f->read(0, h, sizeof(h))) {
        if (!memcmp(h, "VIC20 CARTRIDGE ", 16)) {
            uint32_t hlen = be32(h + 0x10), type = be16(h + 0x16);
            if (hlen < sizeof(h) || hlen > in.size) {
                snprintf(in.msg, (size_t)in.msglen, "The header of this cartridge file is broken.");
                return 1;
            }
            in.crt = true;
            in.chips_at = hlen;
            const CartKind *k = find_kind(type);
            if (!k) {
                snprintf(in.msg, (size_t)in.msglen, "This is cartridge type %u of a VIC-20 .crt file. This core does not know it.", (unsigned)type);
                return 1;
            }
            if (!k->plan) {
                snprintf(in.msg, (size_t)in.msglen, "This is a %s cartridge (type %u). This version cannot run it yet.", k->name, (unsigned)type);
                return 1;
            }
            pl.kind = k;
            return k->plan(in, pl);
        }
        for (int p = 2; p <= 7; p++) {                                       // "C64 CARTRIDGE   ", "PLUS4 CARTRIDGE ", ...
            if (!memcmp(h + p, "CARTRIDGE", 9)) {
                char who[8];
                int n = 0;
                for (int i = 0; i < p && n < 7; i++) {
                    if (h[i] != ' ') {
                        who[n++] = (char)h[i];
                    }
                }
                who[n] = 0;
                snprintf(in.msg, (size_t)in.msglen, "This is a %s cartridge file, not a VIC-20 one.", who);
                return 1;
            }
        }
    }
    if (in.form >= 100) {                                                    // the person (or the stored mount) named the type
        const CartKind *k = find_kind((uint32_t)in.form - 100);
        if (!k || !k->plan || !k->raw_fits || !k->raw_fits(in.size)) {
            snprintf(in.msg, (size_t)in.msglen, "This file no longer fits the cartridge it was inserted as. Insert it again.");
            return 1;
        }
        pl.kind = k;
        return k->plan(in, pl);
    }
    if (in.ask && in.form < 0) {                                             // "Insert cartridge as": every reading of this file
        uint32_t data = (uint32_t)in.size - ((in.size & 0x7FF) == 2 ? 2 : 0);
        for (int i = 0; plain_raw_fits(in.size) && i < cart_nforms && pl.ncand < 16; i++) {
            if (cart_forms[i].bytes == data) {
                pl.cand[pl.ncand++] = i;
            }
        }
        for (size_t i = 1; i < sizeof(kinds) / sizeof(kinds[0]) && pl.ncand < 16; i++) {
            if (kinds[i].raw_fits && kinds[i].plan && kinds[i].raw_fits(in.size)) {
                pl.cand[pl.ncand++] = 100 + kinds[i].id;
            }
        }
        if (pl.ncand > 1) {
            return 2;
        }
        pl.ncand = 0;
    }
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        if (kinds[i].raw_fits && kinds[i].plan && kinds[i].raw_fits(in.size)) {
            pl.kind = &kinds[i];
            return kinds[i].plan(in, pl);
        }
    }
    if (in.size == 0x1000000) {
        snprintf(in.msg, (size_t)in.msglen, "This UltiMem image is 16 MB. This core has UltiMem with 512 KB or 8 MB.");
        return 1;
    }
    snprintf(in.msg, (size_t)in.msglen, "This file is %u bytes. A cartridge is 2, 4, 8, 16 or 32 KB, a Mega-Cart up to 2 MB, a flash cartridge 512 KB, 4 MB or 8 MB.", fs_size32(in.size));
    return 1;
}

// ---- the machine's side --------------------------------------------------------------------------------------------------------------------------------------
// Power cycle of the cartridge: a rising edge of CART_CTRL b1 clears its registers, its battery memory switch and the image cache. The pulse is held for a few clocks of the core.
static void hw_power_cycle(CoreCtx *c, bool present)
{
    c->io->wr(VC20_CART_CTRL, (uint8_t)(present ? VC20_CART_PRESENT : 0));
    c->io->wr(VC20_CART_CTRL, (uint8_t)(VC20_CART_PWR | (present ? VC20_CART_PRESENT : 0)));
    c->io->delay_us(20);
    c->io->wr(VC20_CART_CTRL, (uint8_t)(present ? VC20_CART_PRESENT : 0));
}

// The RAM the cartridge has or takes over, zero (a power-on): the memory expansion's blocks and the battery memory's two windows. The machine is held.
static void hw_clear_windows(CoreCtx *c)
{
    static const uint8_t zero[4096] = { 0 };
    static const struct { uint32_t a, n; } win[] = { { 0x0400, 0x0C00 }, { 0x2000, 0x6000 }, { 0x9800, 0x0800 }, { 0xA000, 0x2000 } };
    c->io->ram_memonly(true);
    for (size_t i = 0; i < sizeof(win) / sizeof(win[0]); i++) {
        for (uint32_t o = 0; o < win[i].n; o += sizeof(zero)) {
            uint32_t n = win[i].n - o < sizeof(zero) ? win[i].n - o : (uint32_t)sizeof(zero);
            c->io->ram_write(win[i].a + o, zero, n);
        }
    }
    c->io->ram_memonly(false);
}

// the battery memory, VICE's file layout (megacart.c: $0400-$0FFF is nvram 0x0400-0x0FFF, $9800-$9FFF is nvram 0x1800-0x1FFF)
static void nv_get(CoreCtx *c, uint8_t *file)
{
    c->io->ram_memonly(true);
    c->io->ram_read(0x0400, file + 0x0400, 0x0C00);
    c->io->ram_read(0x9800, file + 0x1800, 0x0800);
    c->io->ram_memonly(false);
}
static void nv_put(CoreCtx *c, const uint8_t *file)
{
    c->io->ram_memonly(true);
    c->io->ram_write(0x0400, file + 0x0400, 0x0C00);
    c->io->ram_write(0x9800, file + 0x1800, 0x0800);
    c->io->ram_memonly(false);
}

static void tell(CoreCtx *c, const char *text)
{
    snprintf(c->notice, sizeof(c->notice), "%s", text);
    c->notice_pending = true;
    printf("[vc20] %s\n", text);
}

// <core folder>/saves/<image name>.srm; with no core folder (a developer's start) beside the image
static bool nv_path_of(CoreCtx *c, const char *image, char *out, int n)
{
    char file[96];
    const char *name = base_name(image);
    const char *dot = strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    if (stem <= 0 || stem + 5 > (int)sizeof(file)) {
        return false;
    }
    memcpy(file, name, (size_t)stem);
    strcpy(file + stem, ".srm");
    if (c->cor_path[0] && corefolder_save_path(c->cor_path, file, out, n)) {
        return true;
    }
    int dir = (int)(name - image);
    if (dir + (int)strlen(file) + 1 > n) {
        return false;
    }
    memcpy(out, image, (size_t)dir);
    strcpy(out + dir, file);
    return true;
}

// The battery memory of the cartridge that has just been put in: its file into the machine, or nothing (a new cartridge starts empty). A file that is not 8 KB is somebody else's: it
// is left alone, the cartridge starts empty and nothing is saved over it.
static void nv_open(CoreCtx *c, CartState *st)
{
    memset(st->shadow, 0, sizeof(st->shadow));
    st->nv_ok = false;
    st->nv_told = false;
    st->nv_path[0] = 0;
    if (!st->nv_on) {
        return;
    }
    if (!nv_path_of(c, st->path, st->nv_path, (int)sizeof(st->nv_path))) {
        tell(c, "The name of this cartridge is too long for a save file. Its battery memory is not kept.");
        return;
    }
    uint64_t sz = 0;
    bool dir = false;
    if (c->fs->stat(st->nv_path, &sz, &dir)) {
        if (dir || sz != CART_NV_BYTES || c->fs->load(st->nv_path, st->shadow, CART_NV_BYTES) != (int)CART_NV_BYTES) {
            memset(st->shadow, 0, sizeof(st->shadow));
            tell(c, "The save file of this cartridge is not 8 KB or cannot be read. The battery memory starts empty and the file is left as it is.");
            return;
        }
        nv_put(c, st->shadow);
    }
    st->nv_ok = true;
}

static uint8_t g_cur[CART_NV_BYTES];                                        // the battery memory as the machine has it now

// The battery memory against its file: written when it changed
static int cart_flush(CoreCtx *c, char *msg, int msglen)
{
    CartState *st = vc20_cart_state(c);
    if (st->in && fl_flush(c, msg, msglen)) {                               // a flash cartridge's changes: the image file, through the journal
        return 1;
    }
    if (!st->in || !st->nv_on || !st->nv_ok) {
        return 0;
    }
    memcpy(g_cur, st->shadow, sizeof(g_cur));
    nv_get(c, g_cur);
    if (!memcmp(g_cur, st->shadow, sizeof(g_cur))) {
        return 0;
    }
    if (c->cor_path[0]) {
        corefolder_ensure(c->fs, c->cor_path);
    }
    if (!c->fs->save(st->nv_path, g_cur, CART_NV_BYTES)) {
        char t[200];
        snprintf(t, sizeof(t), "The battery memory of the cartridge could not be saved to %s. Free some space or remove the write protection, then try again.", st->nv_path);
        if (!st->nv_told) {
            st->nv_told = true;
            tell(c, t);
        }
        if (msg) {
            snprintf(msg, (size_t)msglen, "%s", t);
        }
        return 1;
    }
    memcpy(st->shadow, g_cur, sizeof(g_cur));
    st->nv_told = false;
    printf("[vc20] saved %s\n", st->nv_path);
    return 0;
}

// ---- insert, eject ---------------------------------------------------------------------------------------------------------------------------------------------
struct FileGuard {
    CoreCtx *c;
    CoreFile *f;
    ~FileGuard()
    {
        if (f) {
            c->fs->close(f);
        }
    }
};

static void forget(CartState *st)
{
    st->in = false;
    st->type = 0;
    st->map = 0;
    st->form = -1;
    st->name[0] = 0;
    st->path[0] = 0;
    st->spec[0] = 0;
    st->nv_on = st->nv_ok = st->nv_told = false;
    st->nv_path[0] = 0;
    st->ro = false;
    memset(st->shadow, 0, sizeof(st->shadow));
    fl_forget();
}

// The machine starts over with (or without) the cartridge, unless the caller holds it and lets it go itself (the stored mounts at the start)
static int restart(CoreCtx *c, char *msg, int msglen)
{
    return c->media_restoring ? 0 : boot_cold_reset(c, msg, msglen);
}

static void rows_of(CartState *st, const CartPlan &pl)
{
    st->places[0] = 0;
    size_t n = 0;
    bool mixed = false;                                                    // the list has types too: a plain place says so
    for (int i = 0; i < pl.ncand; i++) {
        mixed = mixed || pl.cand[i] >= 100;
    }
    for (int i = 0; i < pl.ncand; i++) {
        int id = pl.cand[i];
        char label[56];
        if (id >= 100) {
            snprintf(label, sizeof(label), "%s", find_kind((uint32_t)id - 100)->name);
        } else {
            snprintf(label, sizeof(label), "%s%s", mixed ? "Plain cartridge at " : "", cart_forms[id].label);
            id = cart_forms[id].id;
        }
        int w = snprintf(st->places + n, sizeof(st->places) - n, "%d\t%s\n", id, label);
        if (w < 0 || n + (size_t)w >= sizeof(st->places)) {
            break;
        }
        n += (size_t)w;
    }
}

// 0 inserted, 1 refused (msg), 2 the person is asked where it sits (st->places, st->ask_path)
static int cart_insert(CoreCtx *c, const char *path, int form, bool ask, bool ro, char *msg, int msglen)
{
    CartState *st = vc20_cart_state(c);
    FileGuard g = { c, c->fs->open(path, false) };
    if (!g.f) {
        snprintf(msg, (size_t)msglen, "Cannot open %s. Is the medium still there?", path);
        return 1;
    }
    CartIn in = { c, g.f, g.f->size(), false, 0, path, form, ask, ro, msg, msglen };
    CartPlan pl;
    memset(&pl, 0, sizeof(pl));
    int rc = plan_file(in, pl);                                            // nothing of the slot is touched until the file is known to be one
    if (rc == 2) {
        rows_of(st, pl);
        snprintf(st->ask_path, sizeof(st->ask_path), "%s", path);
        return 2;
    }
    if (rc) {
        return 1;
    }
    if (st->in && cart_flush(c, msg, msglen)) {                            // the old cartridge's battery memory and flash changes are in their files before anything of it goes
        return 1;
    }
    bool image_ro = ro;
    if (pl.kind->flash) {                                                   // changes saved for this image go into it before it is read; the file is not open meanwhile
        c->fs->close(g.f);
        g.f = 0;
        if (fl_insert_recover(c, path, ro, &image_ro, msg, msglen)) {
            return 1;
        }
        g.f = c->fs->open(path, false);
        if (!g.f) {
            snprintf(msg, (size_t)msglen, "Cannot open %s. Is the medium still there?", path);
            return 1;
        }
        in.f = g.f;
    }
    MediaLoading loading(c);
    if (!c->media_restoring) {
        c->desc->init(c, msg, msglen);                                     // hold
    }
    c->io->wr(VC20_CART_CTRL, 0);
    hw_power_cycle(c, false);
    hw_clear_windows(c);
    forget(st);                                                            // the slot is empty from here on, whatever the rest does
    mount_notify(c, 1);
    if (pl.kind->load(in, pl)) {
        char why[OP_MSG_MAX];
        snprintf(why, sizeof(why), "%s", msg);
        snprintf(msg, (size_t)msglen, "%s The cartridge slot is empty.", why);
        char ignored[OP_MSG_MAX];
        restart(c, ignored, (int)sizeof(ignored));                          // the machine is let go without a cartridge
        return 1;
    }
    st->type = pl.kind->id;
    st->map = pl.map;
    st->form = form;
    fs_short_name(st->name, sizeof(st->name), base_name(path));
    snprintf(st->path, sizeof(st->path), "%s", path);
    st->nv_on = pl.kind->battery;
    st->ro = ro;
    c->io->wr(VC20_CART_TYPE, st->type);
    c->io->wr(VC20_CART_MAP, st->map);
    c->io->wr(VC20_CART_CTRL, VC20_CART_PRESENT);
    st->in = true;
    if (pl.kind->flash) {
        fl_commit(c, path, image_ro);
    }
    nv_open(c, st);
    st->nv_check_ms = c->io->now_ms();
    mount_notify(c, 1);
    printf("[vc20] cartridge %s: %s, %u bytes\n", st->name, pl.kind->name, (unsigned)in.size);
    return restart(c, msg, msglen);
}

static int cart_eject(CoreCtx *c, char *msg, int msglen)
{
    CartState *st = vc20_cart_state(c);
    if (!st->in) {
        return 0;
    }
    if (cart_flush(c, msg, msglen)) {
        return 1;
    }
    if (!c->media_restoring) {
        c->desc->init(c, msg, msglen);
    }
    c->io->wr(VC20_CART_CTRL, 0);
    hw_power_cycle(c, false);
    hw_clear_windows(c);
    forget(st);
    mount_notify(c, 1);
    return restart(c, msg, msglen);
}

// The form a stored mount names: "form13 /usb0/x.rom"
static int spec_split(const char *spec, const char **path, bool *ro)
{
    int form = -1;
    *ro = false;
    if (!strncmp(spec, "form", 4) && spec[4] >= '0' && spec[4] <= '9') {
        form = (int)strtol(spec + 4, 0, 10);
        const char *sp = strchr(spec, ' ');
        spec = sp ? sp + 1 : spec + strlen(spec);
    }
    if (!strncmp(spec, "ro ", 3)) {                                         // "ro /usb0/x.crt": inserted read only
        *ro = true;
        spec += 3;
    }
    *path = spec;
    return form;
}

static int insert_checked(CoreCtx *c, const char *spec, char *msg, int msglen, bool menu, bool ask = false, bool ro_now = false)
{
    const char *path;
    bool ro;
    int form = spec_split(spec, &path, &ro);
    ro = ro || ro_now;
    CartState *st0 = vc20_cart_state(c);
    st0->ask_ro = ro;
    int rc = cart_insert(c, path, form, ask, ro, msg, msglen);
    if (rc != 2) {
        return rc;
    }
    CartState *st = vc20_cart_state(c);
    if (menu && c->menu_op) {
        ops_ask_list(c, "vc20.cart_place", 0, ask ? "Which cartridge is this?" : "Where does the cartridge sit?", "vc20.cart_places");
        return 0;
    }
    st->ask_path[0] = 0;
    snprintf(msg, (size_t)msglen, "This 16 KB cartridge does not say where it sits. Insert it from the menu and choose the place once, or name the file .20, .40 or .60.");
    return 1;
}

// ---- operations, states ----------------------------------------------------------------------------------------------------------------------------------------
static const ArgSpec path_arg[] = { ARG_PATH("path") };
static const ArgSpec place_args[] = { ARG_INT("phase", 0, 100), ARG_STRING("answer", 64) };

static int op_cart_load(CoreCtx *c, const OpArgs &a, OpOut &o) { return insert_checked(c, a.s(0), o.msg, o.msglen, true) ? OPE_FAILED : OPE_OK; }
// "Insert cartridge as": a raw file that can be more than one thing (a plain ROM at several places, a Rabbit, a Super Expander, ...) is asked about
static int op_cart_load_as(CoreCtx *c, const OpArgs &a, OpOut &o) { return insert_checked(c, a.s(0), o.msg, o.msglen, true, true) ? OPE_FAILED : OPE_OK; }
// "Insert cartridge read only": what the machine programs into a flash cartridge is not written into the file
static int op_cart_load_ro(CoreCtx *c, const OpArgs &a, OpOut &o) { return insert_checked(c, a.s(0), o.msg, o.msglen, true, false, true) ? OPE_FAILED : OPE_OK; }

// The answer of the list: the form the person chose for the file asked about
static int op_cart_place(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    CartState *st = vc20_cart_state(c);
    if (!st->ask_path[0]) {
        snprintf(o.msg, o.msglen, "No cartridge is waiting for a place.");
        return OPE_FAILED;
    }
    char path[FS_PATH_MAX];
    snprintf(path, sizeof(path), "%s", st->ask_path);
    st->ask_path[0] = 0;
    int form = (int)strtol(a.s(1), 0, 10);
    if (form < 0 || (form >= cart_nforms && (form < 100 || !find_kind((uint32_t)form - 100)))) {
        snprintf(o.msg, o.msglen, "That is not a place for a cartridge.");
        return OPE_FAILED;
    }
    return cart_insert(c, path, form, false, st->ask_ro, o.msg, o.msglen) ? OPE_FAILED : OPE_OK;
}
static int op_cart_eject(CoreCtx *c, const OpArgs &, OpOut &o) { return cart_eject(c, o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }

// "Restart Core" under a host before 0.4.0 clears the machine's RAM through the window (desc [restart]) after the ROMs are in the files' place again: this is the hook between them (boot.cc reload). What the
// clear took from the cartridge, the battery memory, comes back from the copy that the flush before it made equal to the file. The machine is held.
static int op_after_roms(CoreCtx *c, const OpArgs &, OpOut &)
{
    CartState *st = vc20_cart_state(c);
    if (st->in && st->nv_on && st->nv_ok) {
        nv_put(c, st->shadow);
    }
    return OPE_OK;
}

static const char *state_cartridge(CoreCtx *c)
{
    CartState *st = vc20_cart_state(c);
    return st->in && st->name[0] ? st->name : 0;
}
static const char *state_places(CoreCtx *c) { return vc20_cart_state(c)->places; }

void vc20_cart_register(OpRegistry &r)
{
    r.add_op("vc20.cart_load", path_arg, 1, op_cart_load);
    r.add_op("vc20.cart_load_as", path_arg, 1, op_cart_load_as);
    r.add_op("vc20.cart_load_ro", path_arg, 1, op_cart_load_ro);
    r.add_op("vc20.cart_place", place_args, 2, op_cart_place);
    r.add_op("vc20.cart_eject", 0, 0, op_cart_eject);
    r.add_op("machine.after_roms", 0, 0, op_after_roms);
    r.add_state("vc20.cartridge", state_cartridge);
    r.add_state("vc20.cart_places", state_places);
}

// ---- hooks ---------------------------------------------------------------------------------------------------------------------------------------------------------
// "Restart Core" is a power-on of the machine, the cartridge in it too
int vc20_cart_cold_start(CoreCtx *c, char *, int)
{
    CartState *st = vc20_cart_state(c);
    if (st->in) {
        hw_power_cycle(c, true);
    }
    return 0;
}

static bool cart_pending(CoreCtx *c)
{
    CartState *st = vc20_cart_state(c);
    if (st->in && fl_pending(c)) {
        return true;
    }
    if (!st->in || !st->nv_on || !st->nv_ok) {
        return false;
    }
    memcpy(g_cur, st->shadow, sizeof(g_cur));
    nv_get(c, g_cur);
    return memcmp(g_cur, st->shadow, sizeof(g_cur)) != 0;
}

bool vc20_media_pending(CoreCtx *c) { return cbm1541_media_pending(c) || cart_pending(c); }

int vc20_media_flush(CoreCtx *c, char *msg, int msglen)
{
    int rc = cbm1541_media_flush(c, msg, msglen);
    if (rc) {
        return rc;
    }
    MediaSaving saving(c, cart_pending(c));
    return cart_flush(c, msg, msglen);
}

void vc20_cart_poll(CoreCtx *c)
{
    CartState *st = vc20_cart_state(c);
    if (st->in) {
        fl_poll(c);
    }
    if (!st->in || !st->nv_on || !st->nv_ok) {
        return;
    }
    uint32_t now = c->io->now_ms();
    if (now - st->nv_check_ms < 5000) {
        return;
    }
    st->nv_check_ms = now;
    char msg[100];
    cart_flush(c, msg, sizeof(msg));
}

// ---- the mount slots (T180 D2): Drive A and the cartridge ----------------------------------------------------------------------------------------------------
static const char *const slot_names[] = { "Drive A", "Cartridge" };
static const char *slot_spec(CoreCtx *c, int i)
{
    if (i == 0) {
        return cbm1541_slot_spec(c);
    }
    CartState *st = vc20_cart_state(c);
    if (!st->in || !st->path[0]) {
        return 0;
    }
    if (st->form >= 0 || st->ro) {                                         // what the person chose is part of what is in the slot
        char form[16] = "";
        if (st->form >= 0) {
            snprintf(form, sizeof(form), "form%d ", st->form);
        }
        snprintf(st->spec, sizeof(st->spec), "%s%s%s", form, st->ro ? "ro " : "", st->path);
        return st->spec;
    }
    return st->path;
}
static int slot_mount(CoreCtx *c, int i, const char *spec, char *msg, int msglen)
{
    return i == 0 ? cbm1541_slot_mount(c, spec, msg, msglen) : insert_checked(c, spec, msg, msglen, false);
}
static int slot_eject(CoreCtx *c, int i, char *msg, int msglen)
{
    return i == 0 ? cbm1541_slot_eject(c, msg, msglen) : cart_eject(c, msg, msglen);
}
const MountSlots vc20_mount_slots = { 2, slot_names, slot_spec, slot_mount, slot_eject, false };
