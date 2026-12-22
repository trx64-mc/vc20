// The rig of the VIC-20's tests: a model of the register file and the ROM aperture of cores/vc20/rtl/trx/vc20_regs.vhd / vc20_glue.vhd, made-up cartridge images (cimg, crt_file) and
// the cartridge slot's helpers. Shared by test_vc20.cc and test_vc20_flash.cc.
#ifndef VC20_RIG_H
#define VC20_RIG_H
#include <algorithm>
#include "cbm_rig.h"
#include "drive_model.h"
#include "regset.h"
#include "cbm1541.h"
#include "videomode.h"
#include "picture.h"
#include "picmodes.h"
#include "hostshare.h"
#include "vc20_cart.h"

// The register file as the bench reads cores/vc20/rtl/trx/vc20_regs.vhd - literal numbers on purpose, so that a wrong constant in the product's
// own header is not shared with the model
#define T20_RAM_EXT   0x0A1
#define T20_RAM_RO    0x0A2
#define T20_SYSTEM    0x0A3
#define T20_STATUS    0x0A4
#define T20_ST_HELD   0x02
#define T20_FB_LATEST 0x0C0
#define T20_FRAME_SEQ 0x0C1
#define T20_FB_BASE   0x0C4
#define T20_FB_STRIDE 0x0C8
#define T20_FB_ADDR   0x01D00000u
#define T20_FB_STRIDE_BYTES 0x00100000u
#define T20_KBD_BUF   0x0277
#define T20_KBD_COUNT 0xC6

const CoreDesc *const core_table[] = { &vc20_desc, 0 };

struct Vc20Io;
static uint32_t reg32(Vc20Io &io, uint32_t r);

struct Vc20Io : CbmIo {
    Bytes basic, kernal, chr;
    DriveModel dm;                           // drive A, to read back the ROM it holds (T199)
    uint8_t ext_latched = 0;
    // T350 S12: the gateware's change map of the flash image (rtl/trx/vc20_dirty.vhd) as the app sees it: a piece is marked when the machine programs it (flash_poke); a write of CART_DIRTY_CMD
    // b0 tests the piece in CART_DIRTY_IDX and clears it, b1 clears "any"; reads: b0 the result, b1 any, b3 a flash command is running. A power cycle of the cartridge clears the map.
    std::vector<uint8_t> dirty = std::vector<uint8_t>(2048, 0);
    bool dirty_any = false, flash_busy = false, last_res = false;
    void flash_poke(uint32_t off, const void *p, uint32_t n)
    {
        memcpy(&ddr.at(off), p, n);
        for (uint32_t o = off / 4096; o <= (off + n - 1) / 4096; o++) dirty[o] = 1;
        dirty_any = true;
    }
    void on_wr(uint32_t reg, uint8_t v)
    {
        CbmIo::on_wr(reg, v);
        if (reg == 0x0D0 && (v & 2)) { std::fill(dirty.begin(), dirty.end(), 0); dirty_any = false; }
        if (reg == 0x0DA) {
            if (v & 1) { uint32_t i = regs[0x0D8] | (regs[0x0D9] << 8); last_res = i < 2048 && dirty[i]; if (i < 2048) dirty[i] = 0; }
            if (v & 2) dirty_any = false;
        }
    }
    uint8_t rd(uint32_t reg)
    {
        if (reg == 0x0DA) return (uint8_t)((last_res ? 1 : 0) | (dirty_any ? 2 : 0) | (flash_busy ? 8 : 0));
        return CbmIo::rd(reg);
    }
    bool deaf = false;                       // the aperture takes no writes (a core that is not there, or a window that is shut)
    Vc20Io() : CbmIo(T20_STATUS, T20_KBD_COUNT), basic(8192, 0), kernal(8192, 0), chr(4096, 0)
    {
        taken_in_reset = { T20_RAM_EXT, T20_RAM_RO, T20_SYSTEM };
    }
    void drv_wr(uint32_t off, uint8_t v) { dm.wr(off, v); }
    bool drv_present() { return dm.present; }
    uint8_t drv_rd(uint32_t off) { return dm.rd(off); }
    void ddr_abs_write(uint32_t addr, const void *p, uint32_t n) { dm.abs_write(addr, p, n); }
    void ddr_abs_read(uint32_t addr, void *p, uint32_t n) { dm.abs_read(addr, p, n); }
    uint8_t *drv_buffer(uint32_t bytes, uint32_t *phys) { return dm.buffer(bytes, phys); }
    void latch() { ext_latched = regs[T20_RAM_EXT]; }
    // BASIC's start pointer follows what is expanded: the 3K alone moves it to $0401, an 8K block to $1201, nothing leaves $1001
    uint16_t boot_txttab() { return (ext_latched & 0x0E) ? 0x1201 : (ext_latched & 0x01) ? 0x0401 : 0x1001; }
    // the aperture as the glue decodes it: +0 BASIC, +0x2000 KERNAL, +0x4000 CHAR (the 4 KB mirrored above)
    uint8_t *cell(uint32_t off)
    {
        off &= 0x7FFF;
        if (off < 0x2000) return &basic[off];
        if (off < 0x4000) return &kernal[off - 0x2000];
        if (off < 0x5000) return &chr[off - 0x4000];
        return 0;
    }
    void rom_write(uint32_t off, const void *p, uint32_t n)
    {
        events.push_back("rom_write");
        for (uint32_t i = 0; i < n && !deaf; i++) if (uint8_t *x = cell(off + i)) *x = ((const uint8_t *)p)[i];
    }
    void rom_read(uint32_t off, void *p, uint32_t n)
    {
        for (uint32_t i = 0; i < n; i++) { uint8_t *x = cell(off + i); ((uint8_t *)p)[i] = x ? *x : 0; }
    }
};

static int count_prefix(const std::vector<std::string> &ev, const char *p)
{
    int n = 0;
    for (auto &e : ev) n += e.compare(0, strlen(p), p) == 0;
    return n;
}

static Bytes pattern(int role, size_t n)
{
    Bytes v(n);
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(i * 7 + role * 61 + (i >> 8));
    return v;
}

static uint32_t reg32(Vc20Io &io, uint32_t r) { return io.regs[r] | (io.regs[r + 1] << 8) | (io.regs[r + 2] << 16) | ((uint32_t)io.regs[r + 3] << 24); }

struct Rig {
    Vc20Io io;
    FakeFs fs;
    PxRec px;
    CoreCtx c;
    Settings *st;
    Video *vid;
    CbmMenu menu;
    HostCfgLayer *hl = 0;
    // host_cfg / core_cfg: the text of /Flash/trx/host.cfg and of vc20.cfg; either one makes the settings start as the board's does (HostCfgLayer, settings_start, run.cc)
    Rig(const char *host_cfg = 0, const char *core_cfg = 0)
    {
        memset(&c, 0, sizeof(c));
        c.desc = &vc20_desc; c.io = &io; c.fs = &fs;
        if (host_cfg) fs.put_text(HOSTSHARE_CFG_PATH, host_cfg);
        if (core_cfg) fs.put_text("/sd/cores/vc20.cfg", core_cfg);
        if (host_cfg || core_cfg) hl = new HostCfgLayer(&fs);
        st = new Settings(vc20_desc.settings, vc20_desc.nsettings, vc20_desc.store, &fs, "/sd/cores/vc20.cfg", hl);
        if (hl) settings_start(st, SS_NORMAL); else st->load();
        c.settings = st;
        vid = new Video(vc20_desc.video, &px, &io);
        vid->set_gateware(true);                    // the board's pixel layer scales (0x4F04 answers): System Mode's op moves the picture (PX_POS 400 -> 624 on 1920 x 1080 for 200 wide) only then
        c.video = vid;
        menu = { &c, &io, &vc20_desc, "vc20.service", "vc20.pending" };
    }
    void roms(const char *dir = "/usb0/roms/vc20", const char *b = "basic.bin", const char *k = "kernal.bin", const char *ch = "char.bin")
    {
        fs.put(std::string(dir) + "/" + b, pattern(1, 8192));
        fs.put(std::string(dir) + "/" + k, pattern(2, 8192));
        fs.put(std::string(dir) + "/" + ch, pattern(3, 4096));
    }
    bool boot()
    {
        BoundedUi ui;
        BootResult r = boot_start(&c, &ui);
        io.delay_ms(io.boot_ms + io.editor_ms + 50);
        return r == BOOT_RUNNING && io.ready;
    }
    void expansion(int e) { st->set(st->find("Memory Expansion (at next reset)"), e); }
    void quiet() { io.events.clear(); io.log.clear(); io.bad_writes = 0; io.typed_early = false; }
    std::string keys() { return std::string((const char *)&io.ram[T20_KBD_BUF], io.ram[T20_KBD_COUNT]); }
    uint16_t w(uint32_t a) { return (uint16_t)(io.ram[a] | (io.ram[a + 1] << 8)); }
};


// ---- T350: the cartridge slot. Made-up images only: byte i of cimg(n, seed) names itself, so a byte at the wrong place shows
#define T20_CART_CTRL 0x0D0
#define T20_CART_TYPE 0x0D1
#define T20_CART_MAP  0x0D2
static Bytes cimg(size_t n, uint32_t seed)
{
    Bytes v(n);
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)((((uint32_t)i + seed) * 0x9E3779B1u) >> 24);
    return v;
}
struct ChipSpec { int bank, start; Bytes data; };
// a .crt of VICE: the 64 byte header, then a packet CHIP (16 byte header, big endian) for each
static Bytes crt_file(int type, const std::vector<ChipSpec> &chips, const char *magic = "VIC20 CARTRIDGE ")
{
    Bytes v(0x40, 0);
    memcpy(&v[0], magic, 16);
    v[0x13] = 0x40;
    v[0x15] = 2;
    v[0x16] = (uint8_t)(type >> 8);
    v[0x17] = (uint8_t)type;
    for (auto &c : chips) {
        Bytes h(16, 0);
        memcpy(&h[0], "CHIP", 4);
        uint32_t total = 16 + (uint32_t)c.data.size();
        h[4] = (uint8_t)(total >> 24); h[5] = (uint8_t)(total >> 16); h[6] = (uint8_t)(total >> 8); h[7] = (uint8_t)total;
        h[10] = (uint8_t)(c.bank >> 8); h[11] = (uint8_t)c.bank;
        h[12] = (uint8_t)(c.start >> 8); h[13] = (uint8_t)c.start;
        h[14] = (uint8_t)(c.data.size() >> 8); h[15] = (uint8_t)c.data.size();
        v.insert(v.end(), h.begin(), h.end());
        v.insert(v.end(), c.data.begin(), c.data.end());
    }
    return v;
}
static bool same_at(Rig &r, uint32_t off, const uint8_t *p, size_t n) { return memcmp(&r.io.ddr[off], p, n) == 0; }
static bool all_at(Rig &r, uint32_t off, size_t n, uint8_t v)
{
    for (size_t i = 0; i < n; i++) if (r.io.ddr[off + i] != v) return false;
    return true;
}
static const uint32_t cart_windows[] = { 0x0400, 0x0FFF, 0x2000, 0x4000, 0x7FFF, 0x9800, 0x9BFF, 0x9FFF, 0xA000, 0xBFFF };
static void dirty_windows(Rig &r) { for (uint32_t a : cart_windows) r.io.ram[a] = 0x55; }
static bool windows_clear(Rig &r) { for (uint32_t a : cart_windows) if (r.io.ram[a] != 0) return false; return true; }
static int log_find(Rig &r, uint32_t reg, int mask_set, int from = 0)
{
    for (size_t i = (size_t)from; i < r.io.log.size(); i++) if (r.io.log[i].reg == reg && (r.io.log[i].v & mask_set) == mask_set) return (int)i;
    return -1;
}
static Rig *cart_rig(const char *cor = 0)
{
    Rig *r = new Rig();
    if (cor) snprintf(r->c.cor_path, sizeof(r->c.cor_path), "%s", cor);
    r->roms();
    if (!r->boot()) printf("FAIL the cartridge rig does not boot\n");
    return r;
}

#endif
