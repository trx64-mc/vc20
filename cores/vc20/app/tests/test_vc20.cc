// T83 on the generic application: the VIC-20 descriptor (cores/vc20/app/lib/vc20.cc) against a model of the register block and the ROM aperture of
// cores/vc20/rtl/trx/vc20_regs.vhd / vc20_glue.vhd. The three ROMs at the C64's aperture offsets, the memory expansion as two register settings
// written only while the machine is held, Reset and Reload ROMs, a .prg run (reset, READY, relink to the start of BASIC the machine states,
// RUN or SYS typed) and loaded without a reset, Freeze's PAUSED bit. The descriptor and its operations are the real ones.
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

int main()
{
    const Bytes want_b = pattern(1, 8192), want_k = pattern(2, 8192), want_c = pattern(3, 4096);
    OpResult res;

    // ---- the start: ROMs at the C64's aperture offsets, put with the machine held; the expansion registers written in that hold; released last
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        CHECK(r.io.basic == want_b);
        CHECK(r.io.kernal == want_k);
        CHECK(r.io.chr == want_c);
        CHECK_STR(ev_first(r.io.events), "mode_reset");
        CHECK_STR(ev_last(r.io.events), "mode_unreset");
        CHECK_EQ(r.io.reset_releases, 1);
        int last_rom = -1, rel = -1;
        for (size_t i = 0; i < r.io.events.size(); i++) {
            if (r.io.events[i] == "rom_write") last_rom = (int)i;
            if (r.io.events[i] == "mode_unreset") rel = (int)i;
        }
        CHECK(last_rom >= 0 && last_rom < rel);                  // every ROM byte went in before the machine was released
        bool ext_written = false;
        for (auto &w : r.io.log) ext_written = ext_written || w.reg == T20_RAM_EXT;
        CHECK(ext_written);                                      // the start writes the expansion once, in the hold
        CHECK_EQ(r.io.bad_writes, 0);
        CHECK_EQ(r.io.regs[T20_RAM_EXT], 0);
        CHECK_EQ(r.io.regs[T20_RAM_RO], 0);
        // the picture (T119, T272): the buffers announced to the core, the layer set up for 224 x 283 (VIC-20 pixels 1:1, 5 : 3 wide) as vc20_regs.vhd resets them
        CHECK_EQ(vc20_desc.video.w, 224);
        CHECK_EQ(vc20_desc.video.h, 283);
        CHECK_EQ(vc20_desc.video.scale, 3);
        CHECK_EQ(vc20_desc.video.aspect_x, 5);
        CHECK_EQ(vc20_desc.video.aspect_y, 3);
        CHECK_EQ(vc20_desc.video.nbuf, 4);
        CHECK(!r.vid->own_picture());
        CHECK_EQ(reg32(r.io, T20_FB_BASE), T20_FB_ADDR);
        CHECK_EQ(reg32(r.io, T20_FB_STRIDE), T20_FB_STRIDE_BYTES);
        r.vid->show();
        CHECK_EQ(r.px.last(PX_SIZE), (283u << 16) | 224u);
        CHECK_EQ(r.px.last(PX_STRIDE), 448u);
        CHECK_EQ(r.px.last(PX_POS), (115u << 16) | 400u);                       // 1120 x 849 centred on 1920 x 1080
        CHECK_EQ(r.px.last(PX_CTRL), Video::ctrl_value(3, true));
        CHECK_EQ(r.px.last(PX_FRONT), T20_FB_ADDR);
        r.io.regs[T20_FB_LATEST] = 0x82;
        r.io.regs[T20_FRAME_SEQ] = 7;
        CHECK(r.vid->poll());
        CHECK_EQ(r.px.last(PX_BACK), T20_FB_ADDR + 2 * T20_FB_STRIDE_BYTES);
        // a ROM the core does not take (read-back differs) and a blob of the wrong size are refused by the operation, with the reason
        {
            OpIn in = in_blob("data", want_c.data(), (uint32_t)want_c.size());
            Bytes other = pattern(8, 4096);                          // not what the aperture holds, so that a write that did not happen shows
            OpIn in_other = in_blob("data", other.data(), (uint32_t)other.size());
            r.io.deaf = true;
            CHECK_EQ(ops_call(&r.c, "vc20.put_char", &in_other, 1, &res), OPE_FAILED);
            CHECK(strstr(res.msg, "read-back") != 0 && strstr(res.msg, "CHAR") != 0);
            r.io.deaf = false;
            OpIn small = in_blob("data", want_c.data(), 4000);
            CHECK_EQ(ops_call(&r.c, "vc20.put_char", &small, 1, &res), OPE_FAILED);
            CHECK(strstr(res.msg, "4000") != 0);
            CHECK_EQ(ops_call(&r.c, "vc20.put_char", &in, 1, &res), OPE_OK);
        }
        // Freeze: C64_STOP raises the descriptor's PAUSED bit in time
        CbmFreezeOps ops(&r.io, &vc20_desc);
        Freeze f(vc20_desc.freeze, &ops);
        CHECK(f.enter());
        CHECK(ops.logs.empty());
        f.leave();
        CHECK(!r.io.stopped);
    }

    // ---- T316 S1, S2: the System Mode row. No stored value: PAL (register 0, family PAL, 224 x 283); NTSC and a reset: register 1, family NTSC 60, 200 x 244; back to PAL
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        CHECK_EQ(r.io.regs[T20_SYSTEM], 0);
        int s = -1, h = -1;
        CHECK(video_unpack(video_current, &s, &h));
        CHECK_EQ(s, VID_SYS_PAL50);
        r.vid->show();
        CHECK_EQ(r.px.last(PX_SIZE), (283u << 16) | 224u);
        r.quiet();
        r.st->set(r.st->find("System Mode"), 1);
        char msg[160];
        CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.regs[T20_SYSTEM], 1);
        CHECK_EQ(r.io.bad_writes, 0);                                // written in the hold
        CHECK(video_unpack(video_current, &s, &h));
        CHECK_EQ(s, VID_SYS_NTSC60);
        PictureModes pm;
        picture_modes(&r.c, &pm);
        char foot[240];
        picmodes_info(&pm, foot, sizeof(foot));
        CHECK(strstr(foot, "The rate follows the System Mode: NTSC 60 Hz.") != 0);
        r.vid->show();
        CHECK_EQ(r.px.last(PX_SIZE), (244u << 16) | 200u);
        r.st->set(r.st->find("System Mode"), 0);
        CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.regs[T20_SYSTEM], 0);
        CHECK(video_unpack(video_current, &s, &h));
        CHECK_EQ(s, VID_SYS_PAL50);
        r.vid->show();
        CHECK_EQ(r.px.last(PX_SIZE), (283u << 16) | 224u);
    }

    // ---- T316 S2 (D6): no System Mode in vc20.cfg: the host's [Video] System is the default where its label maps (NTSC 60 Hz -> NTSC, PAL 50 Hz -> PAL; PAL 60 Hz
    // maps to a value the VC-20 lacks -> PAL); a System Mode stored in vc20.cfg wins. The start writes SYSTEM in the hold (T20_SYSTEM before mode_unreset).
    {
        struct Case { const char *host, *core; int want; const char *what; };
        const Case cases[] = {
            { "[Video]\nSystem=NTSC 60 Hz\n", 0, 1, "host NTSC 60 Hz" },
            { "[Video]\nSystem=PAL 50 Hz\n", 0, 0, "host PAL 50 Hz" },
            { "[Video]\nSystem=PAL 60 Hz\n", 0, 0, "host PAL 60 Hz (no such value here)" },
            { "[Video]\nSystem=NTSC 60 Hz\n", "[VIC-20 Settings]\nJiffyDOS=Off\n", 1, "host NTSC 60 Hz, vc20.cfg without System Mode" },
            { "[Video]\nSystem=PAL 50 Hz\n", "[VIC-20 Settings]\nSystem Mode=NTSC\n", 1, "vc20.cfg NTSC over host PAL 50 Hz" },
            { 0, "[VIC-20 Settings]\nSystem Mode=NTSC\n", 1, "vc20.cfg NTSC, no host.cfg" },
        };
        for (const Case &k : cases) {
            Rig r(k.host ? k.host : "[Setup]\nWizard=none\n", k.core);
            r.roms();
            CHECK(r.boot());
            int nwr = 0;
            for (size_t i = 0; i < r.io.log.size(); i++) if (r.io.log[i].reg == T20_SYSTEM) nwr++;
            CHECK(nwr >= 1);                                                  // the start wrote SYSTEM
            CHECK_EQ(r.io.regs[T20_SYSTEM], k.want);
            CHECK_EQ(r.io.bad_writes, 0);                                     // in the hold
            CHECK_EQ(r.io.reset_releases, 1);
            int s = -1, h = -1;
            CHECK(video_unpack(video_current, &s, &h));
            CHECK_EQ(s, k.want ? VID_SYS_NTSC60 : VID_SYS_PAL50);
            r.vid->show();
            CHECK_EQ(r.px.last(PX_SIZE), k.want ? ((244u << 16) | 200u) : ((283u << 16) | 224u));
            printf("System Mode start: %s -> SYSTEM %d\n", k.what, r.io.regs[T20_SYSTEM]);
        }
    }

    // ---- T316 D8: System Mode NTSC puts the NTSC KERNAL (a row of its own, VICE's name beside ours, T289); without its file the PAL KERNAL and a notice that
    // names the file; PAL puts the PAL KERNAL as before. JiffyDOS takes its NTSC form likewise. Synthetic bytes only.
    {
        const char *D = "/usb0/roms/vc20";
        const Bytes ntsc_k = pattern(11, 8192), jiffy_k = pattern(9, 8192), jiffy_nk = pattern(13, 8192), stock_d = pattern(5, 32768), jiffy_d = pattern(7, 32768);
        auto has_name = [](const RomSpec &s, const char *n) { bool f = false; for (int i = 0; i < ROM_NAMES_MAX && s.names[i]; i++) f = f || !strcmp(s.names[i], n); return f; };
        // the ROM list names the new rows
        CHECK_STR(vc20_desc.roms[2].role, "NTSC KERNAL");
        CHECK_STR(vc20_desc.roms[2].put_op, "vc20.put_ntsc_kernal");
        CHECK(has_name(vc20_desc.roms[2], "kernal.901486-06.bin") && has_name(vc20_desc.roms[2], "kernal-ntsc.bin"));
        CHECK_STR(vc20_desc.roms[6].role, "JiffyDOS VC-20 NTSC KERNAL");
        CHECK(has_name(vc20_desc.roms[6], "jiffydos-vc20-ntsc.bin"));
        auto ntsc = [](Rig &r, int v) { r.st->set(r.st->find("System Mode"), v); };
        // NTSC with VICE's file: the start puts the NTSC KERNAL, no notice
        {
            Rig r;
            r.roms();
            r.fs.put(std::string(D) + "/kernal.901486-06.bin", ntsc_k);
            ntsc(r, 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == ntsc_k);
            CHECK(r.io.basic == want_b && r.io.chr == want_c);
            CHECK(!r.c.notice_pending);
            CHECK_EQ(r.io.bad_writes, 0);                                     // in the hold
            printf("NTSC KERNAL: NTSC, kernal.901486-06.bin there -> the NTSC KERNAL\n");
        }
        // NTSC with our name
        {
            Rig r;
            r.roms();
            r.fs.put(std::string(D) + "/kernal-ntsc.bin", ntsc_k);
            ntsc(r, 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == ntsc_k);
        }
        // NTSC without the file: the PAL KERNAL, and the notice names the file
        {
            Rig r;
            r.roms();
            ntsc(r, 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == want_k);
            CHECK(r.c.notice_pending);
            CHECK(strstr(r.c.notice, "NTSC KERNAL (kernal.901486-06.bin) not found - using PAL") != 0);
            printf("NTSC KERNAL: NTSC, no file -> PAL KERNAL, notice \"%s\"\n", r.c.notice);
        }
        // PAL unchanged: the PAL KERNAL though the NTSC file is there, no notice; the switch acts at the reset, both ways
        {
            Rig r;
            r.roms();
            r.fs.put(std::string(D) + "/kernal.901486-06.bin", ntsc_k);
            CHECK(r.boot());
            CHECK(r.io.kernal == want_k);
            CHECK(!r.c.notice_pending);
            ntsc(r, 1);
            CHECK(r.io.kernal == want_k);                                     // taken at the reset, not live
            char msg[160];
            CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
            CHECK(r.io.kernal == ntsc_k);
            CHECK_EQ(r.io.regs[T20_SYSTEM], 1);
            ntsc(r, 0);
            CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
            CHECK(r.io.kernal == want_k);
            CHECK(!r.c.notice_pending);
            OpResult x;
            ntsc(r, 1);
            CHECK_EQ(ops_call(&r.c, "machine.reload_roms", 0, 0, &x), OPE_OK); // a reload in NTSC: the PAL file goes in first, the reset puts the NTSC one again
            CHECK(r.io.kernal == ntsc_k);
            printf("NTSC KERNAL: PAL -> PAL KERNAL; reset in NTSC -> NTSC KERNAL; PAL again -> PAL KERNAL\n");
        }
        // JiffyDOS On in NTSC: its NTSC form; without it and without the NTSC KERNAL the PAL JiffyDOS KERNAL and a notice (D12 below); Off again: the NTSC stock KERNAL
        {
            Rig r;
            r.roms();
            r.fs.put(std::string(D) + "/kernal.901486-06.bin", ntsc_k);
            r.fs.put(std::string(D) + "/1541.rom", stock_d);
            r.fs.put(std::string(D) + "/jiffydos-1541.bin", jiffy_d);
            r.fs.put(std::string(D) + "/jiffydos-vc20.bin", jiffy_k);
            r.fs.put(std::string(D) + "/jiffydos-vc20-ntsc.bin", jiffy_nk);
            ntsc(r, 1);
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == jiffy_nk && r.io.dm.rom() == jiffy_d);
            CHECK(!r.c.notice_pending);
            ntsc(r, 0);
            char msg[160];
            CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
            CHECK(r.io.kernal == jiffy_k && r.io.dm.rom() == jiffy_d);       // PAL: the PAL JiffyDOS KERNAL
            r.st->set(r.st->find("JiffyDOS"), 0);
            ntsc(r, 1);
            CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
            CHECK(r.io.kernal == ntsc_k && r.io.dm.rom() == stock_d);
            Rig q;
            q.roms();
            q.fs.put(std::string(D) + "/1541.rom", stock_d);
            q.fs.put(std::string(D) + "/jiffydos-1541.bin", jiffy_d);
            q.fs.put(std::string(D) + "/jiffydos-vc20.bin", jiffy_k);
            ntsc(q, 1);
            q.st->set(q.st->find("JiffyDOS"), 1);
            CHECK(q.boot());
            CHECK(q.io.kernal == jiffy_k && q.io.dm.rom() == jiffy_d);
            CHECK(q.c.notice_pending && strstr(q.c.notice, "NTSC JiffyDOS KERNAL (jiffydos-vc20-ntsc.bin) not found - using PAL") != 0);
            printf("NTSC KERNAL: JiffyDOS NTSC -> its NTSC KERNAL; PAL -> the PAL one; NTSC without its file and without the NTSC KERNAL -> PAL JiffyDOS KERNAL, notice\n");
            // T316 D12: NTSC, JiffyDOS On, no NTSC JiffyDOS KERNAL but the NTSC KERNAL there: the stock NTSC KERNAL and the stock 1541 (no half switch), notice
            Rig w;
            w.roms();
            w.fs.put(std::string(D) + "/kernal.901486-06.bin", ntsc_k);
            w.fs.put(std::string(D) + "/1541.rom", stock_d);
            w.fs.put(std::string(D) + "/jiffydos-1541.bin", jiffy_d);
            w.fs.put(std::string(D) + "/jiffydos-vc20.bin", jiffy_k);
            ntsc(w, 1);
            w.st->set(w.st->find("JiffyDOS"), 1);
            CHECK(w.boot());
            CHECK(w.io.kernal == ntsc_k && w.io.dm.rom() == stock_d);
            CHECK(w.c.notice_pending && strstr(w.c.notice, "NTSC JiffyDOS KERNAL (jiffydos-vc20-ntsc.bin) not found - using the NTSC KERNAL without JiffyDOS") != 0);
            ntsc(w, 0);
            char wmsg[160];
            CHECK_EQ(boot_cold_reset(&w.c, wmsg, sizeof(wmsg)), 0);
            CHECK(w.io.kernal == jiffy_k && w.io.dm.rom() == jiffy_d);       // PAL: JiffyDOS again
            printf("NTSC KERNAL: JiffyDOS NTSC without its file, the NTSC KERNAL there -> stock NTSC KERNAL and 1541, notice (%s); PAL -> JiffyDOS PAL\n", w.c.notice);
        }
    }

    // ---- the names the old application tried: VICE's PAL KERNAL name, the sixth CHAR name, a Commodore part name for BASIC
    {
        Rig r;
        r.fs.put("/usb0/roms/vc20/basic-901486-01.bin", pattern(1, 8192));
        r.fs.put("/usb0/roms/vc20/kernal.901486-07.bin", pattern(2, 8192));
        r.fs.put("/usb1/roms/vc20/chargen-901460-02.bin", pattern(3, 4096));      // another root: the roots are searched one by one
        CHECK(r.boot());
        CHECK(r.io.basic == want_b && r.io.kernal == want_k && r.io.chr == want_c);
    }
    // ---- T316 D10: VICE's NTSC KERNAL alone is no PAL KERNAL: the scan names the missing KERNAL (the start waits for it, boot_start)
    {
        Rig r;
        r.fs.put("/usb0/roms/vc20/basic-901486-01.bin", pattern(1, 8192));
        r.fs.put("/usb0/roms/vc20/kernal.901486-06.bin", pattern(2, 8192));
        r.fs.put("/usb0/roms/vc20/chargen-901460-02.bin", pattern(3, 4096));
        RomResult rr[ROMS_MAX];
        char summary[300];
        CHECK_EQ(rom_scan(&r.fs, vc20_desc.folder, vc20_desc.roms, vc20_desc.nroms, rr, summary, sizeof(summary), 0), ROM_MISSING);
        CHECK_STR(vc20_desc.roms[1].role, "KERNAL");
        CHECK_EQ(rr[1].status, ROM_MISSING);                                  // the start waits for it (boot_start), nothing is put
        CHECK_EQ(rr[2].status, ROM_FOUND);                                    // the same file is still the NTSC KERNAL
        CHECK(strstr(summary, "KERNAL") != 0);
        printf("PAL KERNAL: only kernal.901486-06.bin -> KERNAL missing, no start (%s)\n", summary);
    }
    // ---- a CHAR file of the wrong size is told at once, by name; nothing starts
    {
        Rig r;
        r.roms();
        r.fs.put("/usb0/roms/vc20/char.bin", Bytes(8192, 1));
        RomResult rr[ROMS_MAX];
        char summary[300];
        CHECK_EQ(rom_scan(&r.fs, vc20_desc.folder, vc20_desc.roms, vc20_desc.nroms, rr, summary, sizeof(summary), 0), ROM_WRONG_SIZE);
        CHECK(strstr(summary, "CHAR") != 0 && strstr(summary, "4096") != 0);
    }

    // ---- the settings: every expansion reaches RAM_EXT with its bits, written while the machine is held, taken with a reset
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        static const uint8_t bits[] = { 0x00, 0x01, 0x02, 0x06, 0x0E, 0x0F, 0x1F };
        char msg[200];
        for (int e = 0; e < 7; e++) {
            r.quiet();
            r.expansion(e);
            CHECK_EQ(r.io.regs[T20_RAM_EXT], e ? bits[e - 1] : bits[e]);        // choosing alone writes nothing: it is the next reset's
            r.io.regs[T20_RAM_EXT] = 0xEE;                                        // so that a missing write is seen
            CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
            CHECK_EQ(r.io.regs[T20_RAM_EXT], bits[e]);
            CHECK_EQ(r.io.bad_writes, 0);
            CHECK_STR(ev_first(r.io.events), "mode_reset");
            CHECK_STR(ev_last(r.io.events), "mode_unreset");
        }
        // block 5 as a ROM is the read-only bit of the $A000 block; as RAM it is off
        r.st->set(r.st->find("Block 5 ($A000), when expanded"), 1);
        CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.regs[T20_RAM_RO], 0x10);
        r.st->set(r.st->find("Block 5 ($A000), when expanded"), 0);
        CHECK_EQ(boot_cold_reset(&r.c, msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.regs[T20_RAM_RO], 0x00);
        // a reset does not touch the ROMs (Reset never writes them), Reload ROMs does
        r.quiet();
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK(std::find(r.io.events.begin(), r.io.events.end(), "rom_write") == r.io.events.end());
        r.fs.put("/usb0/roms/vc20/kernal.bin", pattern(9, 8192));
        CHECK_EQ(ops_call(&r.c, "machine.reload_roms", 0, 0, &res), OPE_OK);
        CHECK(r.io.kernal == pattern(9, 8192));
        CHECK_STR(ev_first(r.io.events), "mode_reset");
        CHECK_STR(ev_last(r.io.events), "mode_unreset");
    }

    // ---- Run PRG: unexpanded, a BASIC program at $1001 is relinked in place, the pointers follow, RUN is typed after the editor is up
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.fs.put("/usb0/games/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/games/two.prg", &res), OPE_OK);
        CHECK(ops_state(&r.c, "vc20.pending") != 0);
        CHECK_EQ(r.io.ram[T20_KBD_COUNT], 0);                    // the operation itself put nothing in and typed nothing
        r.menu.closed();
        CHECK(!ops_state(&r.c, "vc20.pending"));
        CHECK_STR(ev_first(r.io.events), "stop");                  // (the menu's own stop), then the reset
        CHECK(r.io.released);
        CHECK_EQ(r.w(0x1001), 0x1007);
        CHECK_EQ(r.w(0x1007), 0x100D);
        CHECK_EQ(r.io.ram[0x1009], 20);
        for (int p : { 0x2D, 0x2F, 0x31 }) CHECK_EQ(r.w(p), 0x100F);
        CHECK_EQ(r.io.ram[T20_KBD_COUNT], 4);
        CHECK(r.keys() == "RUN\r");
        CHECK(!r.io.typed_early);
        CHECK(!r.c.notice_pending);
        const char *prog = ops_state(&r.c, "vc20.program");
        CHECK(prog && !strcmp(prog, "two.prg"));
    }
    // ... with 8K at $2000 the machine says $1201: the same file is moved there and its links with it
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.expansion(2);
        r.quiet();
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        r.menu.closed();
        CHECK_EQ(r.io.regs[T20_RAM_EXT], 0x02);
        CHECK_EQ(r.w(0x2B), 0x1201);
        CHECK_EQ(r.w(0x1201), 0x1207);                             // the links moved by $200
        CHECK_EQ(r.w(0x1207), 0x120D);
        CHECK_EQ(r.io.ram[0x1209], 20);
        for (int p : { 0x2D, 0x2F, 0x31 }) CHECK_EQ(r.w(p), 0x120F);
        CHECK(r.keys() == "RUN\r");
        CHECK(!r.io.typed_early);
    }
    // ... with the 3K alone $0401
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.expansion(1);
        r.quiet();
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        r.menu.closed();
        CHECK_EQ(r.w(0x2B), 0x0401);
        CHECK_EQ(r.w(0x0401), 0x0407);
        for (int p : { 0x2D, 0x2F, 0x31 }) CHECK_EQ(r.w(p), 0x040F);
        CHECK(r.keys() == "RUN\r");
    }
    // a machine-language file goes where it says and SYS starts it there; a .P00 carries 0x1A bytes before the load address
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.fs.put("/usb0/ml.prg", prg(0x1C00, { 0x60, 0x60 }));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/ml.prg", &res), OPE_OK);
        r.menu.closed();
        CHECK(r.io.ram[0x1C00] == 0x60 && r.io.ram[0x1C01] == 0x60);
        CHECK(r.keys() == "SYS7168\r");
        Bytes p00(0x1A, 0);
        Bytes f = basic_prg(0x1001);
        p00.insert(p00.end(), f.begin(), f.end());
        r.fs.put("/usb0/x.P00", p00);
        CHECK_EQ(r.menu.action(".p00", 0, "/usb0/x.P00", &res), OPE_OK);
        r.menu.closed();
        CHECK_EQ(r.io.ram[0x1009], 20);
        CHECK(r.keys() == "RUN\r");
    }
    // a file that is no program is refused before the machine is touched: no reset, nothing typed
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.fs.put("/usb0/tiny.prg", Bytes{ 0x01, 0x10 });
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/tiny.prg", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "not a program") != 0);
        r.fs.put("/usb0/huge.prg", Bytes(0x1001D, 1));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/huge.prg", &res), OPE_FAILED);
        Bytes wrap(0xF000, 3);
        wrap[0] = 0x01; wrap[1] = 0x20;                             // $2001 + 61438 bytes runs past $FFFF
        r.fs.put("/usb0/wrap.prg", wrap);
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/wrap.prg", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "past $FFFF") != 0);
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/missing.prg", &res), OPE_FAILED);
        CHECK_EQ(r.io.reset_asserts, 1);                           // the start's, and no other
        CHECK(!ops_state(&r.c, "vc20.pending"));
        CHECK_EQ(r.io.ram[T20_KBD_COUNT], 0);
    }
    // the machine is held while the menu runs the operation: it does not reach READY there, the program waits for the menu to close
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        for (int i = 0; i < 80; i++) r.io.delay_ms(50);            // 4 s of the menu: the machine is stopped
        CHECK(!r.io.booted);
        CHECK(ops_state(&r.c, "vc20.pending") != 0);
        r.menu.closed();
        CHECK(r.io.booted);
        CHECK_EQ(r.w(0x1001), 0x1007);
    }
    // a machine that never reaches READY: nothing is placed, nothing typed, and the reason waits on the screen of the next menu
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.io.boot_ms = 600000;
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        uint32_t t0 = r.io.t;
        r.menu.closed();
        CHECK(!ops_state(&r.c, "vc20.pending"));
        CHECK(r.c.notice_pending && strstr(r.c.notice, "READY") != 0);
        CHECK(r.io.t - t0 < 7000);
        CHECK_EQ(r.io.ram[T20_KBD_COUNT], 0);
    }
    // a reset while the program waits ends the wait; a second program replaces the first
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.quiet();
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        r.fs.put("/usb0/ml.prg", prg(0x1C00, { 0x60 }));
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        CHECK(ops_state(&r.c, "vc20.pending") != 0);
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK(ops_state(&r.c, "vc20.pending") == 0);
        r.menu.closed();
        CHECK(r.keys() == "");                                     // it never came
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/two.prg", &res), OPE_OK);
        CHECK_EQ(r.menu.action(".prg", 0, "/usb0/ml.prg", &res), OPE_OK);
        r.menu.closed();
        CHECK(r.keys() == "SYS7168\r");
        CHECK_EQ(r.io.ram[0x1009], 0);                             // the first one was replaced, not run as well
    }

    // ---- Load PRG: the bytes go in as the machine is - no reset, no hold, nothing typed; BASIC is relinked to the start the machine states
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.expansion(2);
        CHECK_EQ(boot_cold_reset(&r.c, res.msg, sizeof(res.msg)), 0);     // the machine now runs with 8K: BASIC at $1201
        r.io.delay_ms(r.io.boot_ms + r.io.editor_ms + 50);
        r.quiet();
        int rs = r.io.reset_asserts;
        r.fs.put("/usb0/two.prg", basic_prg(0x1001));
        CHECK_EQ(r.menu.action(".prg", 1, "/usb0/two.prg", &res), OPE_OK);
        CHECK_EQ(r.io.reset_asserts, rs);
        CHECK(!ops_state(&r.c, "vc20.pending"));
        CHECK_EQ(r.w(0x1201), 0x1207);
        for (int p : { 0x2D, 0x2F, 0x31 }) CHECK_EQ(r.w(p), 0x120F);
        CHECK_EQ(r.io.ram[T20_KBD_COUNT], 0);
        CHECK(r.keys() == "");
        // before BASIC has set its pointer the library refuses: the machine says $0000, which cannot be right
        r.io.ram[0x2B] = 0; r.io.ram[0x2C] = 0;
        CHECK_EQ(r.menu.action(".prg", 1, "/usb0/two.prg", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "cannot be right") != 0);
    }

    // ---- the descriptor's table: what the old application offered and nothing it did not
    {
        CHECK_STR(vc20_desc.folder, "vc20");
        CHECK_STR(vc20_desc.cor_name, "VIC-20");
        CHECK_EQ(vc20_desc.nroms, 10);                                  // BASIC, KERNAL, NTSC KERNAL (T316 D8), CHAR, the 1541's and the three JiffyDOS rows (T199, T316 D8)
        CHECK(!vc20_desc.roms[2].required && !vc20_desc.roms[4].required && !vc20_desc.roms[5].required && !vc20_desc.roms[6].required && !vc20_desc.roms[7].required);
        CHECK_EQ(vc20_desc.nsettings, 11);                              // five of the core (two expansion, System Mode T316, JiffyDOS, the Datasette port T214), the four of the drive and the LED Load Indicator (T159)
        CHECK_EQ(vc20_desc.ntasks, 12);                                  // Reset, Reload, and the drive's Reset / Create x5 / Save x4
        CHECK_STR(vc20_desc.tasks[0].label, "Reset");
        CHECK_STR(vc20_desc.tasks[1].label, "Reload ROMs, reset");
        CHECK(vc20_desc.tasks[0].closes_menu && vc20_desc.tasks[1].closes_menu);   // a reset from the menu closes it
        CHECK(desc_has_capability(&vc20_desc, "drive_a") && desc_has_capability(&vc20_desc, "iec"));
        CHECK(!desc_has_capability(&vc20_desc, "tape") && !desc_has_capability(&vc20_desc, "cartridge") && !desc_has_capability(&vc20_desc, "sid_sockets"));
        CHECK_EQ(vc20_desc.freeze.reg_status, T20_STATUS);
        CHECK_EQ(vc20_desc.freeze.mask, T20_ST_HELD);
    }
    // ---- T199 JiffyDOS: synthetic bytes only (clean room)
    {
        const char *D = "/usb0/roms/vc20";
        const Bytes stock_d = pattern(5, 32768), jiffy_d = pattern(7, 32768), jiffy_k = pattern(9, 8192);
        auto put_jk = [&](Rig &r) { r.fs.put(std::string(D) + "/jiffydos-vc20.bin", jiffy_k); };
        auto put_jd = [&](Rig &r) { r.fs.put(std::string(D) + "/jiffydos-1541.bin", jiffy_d); };
        auto put_sd = [&](Rig &r) { r.fs.put(std::string(D) + "/1541.rom", stock_d); };
        auto cold = [&](Rig &r) { OpResult x; return ops_call(&r.c, "machine.cold_reset", 0, 0, &x); };
        CHECK_STR(vc20_desc.roms[5].role, "JiffyDOS VC-20 KERNAL");
        CHECK_STR(vc20_desc.roms[7].role, "JiffyDOS 1541 ROM");
        CHECK_STR(vc20_desc.roms[5].names[0], "jiffydos-vc20.bin");
        CHECK_STR(vc20_desc.roms[7].names[0], "jiffydos-1541.bin");
        // S1: without the files: stock start, no error; the setting On changes nothing either
        {
            Rig r;
            r.roms(); put_sd(r);
            CHECK(r.boot());
            CHECK(r.io.kernal == want_k);
            CHECK(r.io.dm.rom() == stock_d);
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(cold(r) == 0);
            CHECK(r.io.kernal == want_k && r.io.dm.rom() == stock_d);
        }
        // S2 + S4: On with both files: after the reset the KERNAL and drive A hold the JiffyDOS bytes; Off: stock again
        {
            Rig r;
            r.roms(); put_sd(r); put_jk(r); put_jd(r);
            CHECK(r.boot());
            CHECK(r.io.kernal == want_k && r.io.dm.rom() == stock_d);          // Off (default): stock, though the files are there
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(r.io.kernal == want_k);                                       // taken at the reset, not live
            CHECK_EQ(cold(r), 0);
            CHECK(r.io.kernal == jiffy_k);
            CHECK(r.io.dm.rom() == jiffy_d);
            CHECK(r.io.basic == want_b && r.io.chr == want_c);                  // nothing else moved
            r.st->set(r.st->find("JiffyDOS"), 0);
            CHECK_EQ(cold(r), 0);
            CHECK(r.io.kernal == want_k);
            CHECK(r.io.dm.rom() == stock_d);
        }
        // S2: the start itself with On (a boot, whatever the order the files came in)
        {
            Rig r;
            r.roms(); put_sd(r); put_jk(r); put_jd(r);
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == jiffy_k && r.io.dm.rom() == jiffy_d);
        }
        // S3: only one of the pair: both stay stock, one line names the missing file
        {
            Rig r;
            r.roms(); put_sd(r); put_jk(r);
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(r.boot());
            CHECK(r.io.kernal == want_k && r.io.dm.rom() == stock_d);
            OpResult x; OpIn in = in_int("value", 1);
            CHECK_EQ(ops_call(&r.c, "vc20.set_jiffy", &in, 1, &x), OPE_OK);
            CHECK(std::string(x.msg).find("JiffyDOS 1541 ROM not supplied") != std::string::npos);
            Rig q;
            q.roms(); put_sd(q); put_jd(q);
            q.st->set(q.st->find("JiffyDOS"), 1);
            CHECK(q.boot());
            CHECK(q.io.kernal == want_k && q.io.dm.rom() == stock_d);
            OpResult y; OpIn in2 = in_int("value", 1);
            CHECK_EQ(ops_call(&q.c, "vc20.set_jiffy", &in2, 1, &y), OPE_OK);
            CHECK(std::string(y.msg).find("JiffyDOS VC-20 KERNAL not supplied") != std::string::npos);
        }
        // S5: the setting survives a restart of the core (.cfg)
        {
            Rig r;
            r.roms();
            r.st->set(r.st->find("JiffyDOS"), 1);
            CHECK(r.st->save());
            Settings back(vc20_desc.settings, vc20_desc.nsettings, vc20_desc.store, &r.fs, "/sd/cores/vc20.cfg", 0);
            back.load();
            CHECK_EQ(back.value(back.find("JiffyDOS")), 1);
        }
    }
    // ---- base 3.3 (svc_board.h): a library puts one ROM role back (machine.put_builtin_rom, by the put operation of the role) and has the media written back first
    // (media.flush_for_core); neither holds nor releases the machine. (T239.3 P1-8: these checks were made on the trx64u descriptor; boot.cc is the base's.)
    {
        Rig r;
        r.roms();
        CHECK(r.boot());
        r.io.events.clear();
        OpIn in = in_str("put_op", "vc20.put_kernal");
        CHECK_EQ(ops_call(&r.c, "machine.put_builtin_rom", &in, 1, &res), OPE_OK);
        CHECK_EQ(count_prefix(r.io.events, "rom_write"), 1);                // the KERNAL only, not BASIC and not the character ROM
        CHECK_EQ(count_prefix(r.io.events, "mode_reset"), 0);
        r.io.events.clear();
        in = in_str("put_op", "vc20.put_nothing");                          // no role of the core is put by it
        CHECK_EQ(ops_call(&r.c, "machine.put_builtin_rom", &in, 1, &res), OPE_FAILED);
        CHECK(strstr(res.msg, "vc20.put_nothing") != 0);
        CHECK(r.io.events.empty());
        r.fs.remove("/usb0/roms/vc20/kernal.bin");                          // the file of the role is gone: the same refusal as the reload gives, the machine untouched
        in = in_str("put_op", "vc20.put_kernal");
        CHECK_EQ(ops_call(&r.c, "machine.put_builtin_rom", &in, 1, &res), OPE_FAILED);
        CHECK(r.io.events.empty());
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);   // nothing mounted: nothing to write
    }
    // ---- T216 D16: a descriptor with a rom_key loads the ROMs again at the Reset that follows a change of the key, and only then
    {
        static uint32_t key;
        struct K { static uint32_t get(CoreCtx *) { return key; } };
        CoreDesc d = vc20_desc;
        d.rom_key = K::get;
        Rig r;
        r.c.desc = &d;
        r.roms();
        key = 1;
        CHECK(r.boot());
        r.io.events.clear();
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);        // the key is the one the ROMs were put for
        CHECK_EQ(count_prefix(r.io.events, "rom_write"), 0);
        key = 2;                                                                    // the model changed
        r.io.events.clear();
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK_EQ(count_prefix(r.io.events, "rom_write"), 3);
        CHECK_STR(ev_last(r.io.events), "mode_unreset");
        r.io.events.clear();
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);        // the next one has nothing to load
        CHECK_EQ(count_prefix(r.io.events, "rom_write"), 0);
        key = 3;                                                                    // a file gone: the Reset refuses like the reload, the machine keeps running
        r.fs.remove("/usb0/roms/vc20/char.bin");
        r.io.events.clear();
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_FAILED);
        CHECK(r.io.events.empty());
        r.fs.put("/usb0/roms/vc20/char.bin", pattern(3, 4096));                     // still not loaded for key 3: the next Reset loads
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK_EQ(count_prefix(r.io.events, "rom_write"), 3);
    }

    // ---- T350 S5, S4: a Mega-Cart image (2 MB) from the menu: the machine is held and power cycled with it, the RAM windows are cleared, the image is in the DDR2 whole, type, map and
    // present are written in that order, the machine starts over; Memory Expansion stays as it was set; the eject gives the machine back
    {
        Rig &r = *cart_rig("/sd/cores/vc20.cor");
        r.expansion(3);                                                          // +16K
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_RAM_EXT], 0x06);
        const Bytes mega = cimg(0x200000, 1);
        r.fs.put("/usb0/carts/mega.bin", mega);
        dirty_windows(r);
        r.quiet();
        r.io.log.clear();
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/mega.bin", &res), OPE_OK);
        CHECK(same_at(r, 0, mega.data(), mega.size()));
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 1);
        CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
        CHECK(windows_clear(r));
        int pulse = log_find(r, T20_CART_CTRL, 2), type = log_find(r, T20_CART_TYPE, 0), map = log_find(r, T20_CART_MAP, 0);
        int present = -1;
        for (size_t i = 0; i < r.io.log.size(); i++) if (r.io.log[i].reg == T20_CART_CTRL && r.io.log[i].v == 1) present = (int)i;
        CHECK(pulse >= 0 && type > pulse && map >= type && present > map);       // a power cycle first, present last
        CHECK(count_prefix(r.io.events, "mode_reset") >= 1);
        CHECK_STR(ev_last(r.io.events), "mode_unreset");
        CHECK_EQ(r.io.regs[T20_RAM_EXT], 0x06);                                  // the setting is as it was: a cartridge does not change it
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "mega.bin");
        CHECK_STR(vc20_desc.mount_slots->spec(&r.c, 1), "/usb0/carts/mega.bin");
        // S4: the battery memory is written to the card when it changed, in VICE's 8 KB layout, in the core's saves folder; not when it did not
        r.io.ram[0x0400] = 0x11; r.io.ram[0x0FFF] = 0x22; r.io.ram[0x9800] = 0x33; r.io.ram[0x9FFF] = 0x44;
        r.io.ram[0x2000] = 0xAB;                                                 // the cartridge's RAM is not saved
        size_t saves = r.fs.save_sizes.size();
        CHECK(vc20_media_pending(&r.c));
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.save_sizes.size(), saves + 1);
        CHECK_EQ(r.fs.save_sizes.back(), 8192u);
        Bytes sv(8192);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/mega.srm", sv.data(), 8192), 8192);
        int nz = 0;
        for (int i = 0; i < 8192; i++) nz += sv[i] != 0;
        CHECK(sv[0x0400] == 0x11 && sv[0x0FFF] == 0x22 && sv[0x1800] == 0x33 && sv[0x1FFF] == 0x44 && nz == 4);
        CHECK(!vc20_media_pending(&r.c));
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.save_sizes.size(), saves + 1);                             // unchanged: not written again
        // the service writes what changed within five seconds, the machine running
        r.io.ram[0x0401] = 0x66;
        r.io.delay_ms(5100);
        CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.save_sizes.size(), saves + 2);
        // "Restart core" clears the RAM window: the battery memory is in its file before and in the machine after; the cartridge's own RAM is cleared; the cartridge is power cycled
        r.io.ram[0x0400] = 0x77;
        r.io.log.clear();
        char msg[240];
        CHECK_EQ(boot_restart(&r.c, msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.ram[0x0400], 0x77);
        CHECK_EQ(r.io.ram[0x0401], 0x66);
        CHECK_EQ(r.io.ram[0x0FFF], 0x22);
        CHECK_EQ(r.io.ram[0x9800], 0x33);
        CHECK_EQ(r.io.ram[0x9FFF], 0x44);
        CHECK_EQ(r.io.ram[0x2000], 0);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/mega.srm", sv.data(), 8192), 8192);
        CHECK_EQ(sv[0x0400], 0x77);
        CHECK(log_find(r, T20_CART_CTRL, 2) >= 0);
        CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
        // a write protected card: the save fails and says what to do, the machine is not reset over it, nothing is lost
        r.io.ram[0x0400] = 0x99;
        r.fs.read_only = true;
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_FAILED);
        CHECK(strstr(res.msg, "write protection") != 0 && strstr(res.msg, "mega.srm") != 0);
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_FAILED);
        CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 1);
        CHECK_EQ(r.io.ram[0x0400], 0x99);
        r.fs.read_only = false;
        // the same card in a core that is started anew: the battery memory is there again
        Rig &r2 = *cart_rig("/sd/cores/vc20.cor");
        r2.fs.put("/usb0/carts/mega.bin", mega);
        Bytes saved(8192);
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/mega.srm", saved.data(), 8192), 8192);
        r2.fs.put("/sd/cores/vc20/saves/mega.srm", saved);
        CHECK_EQ(r2.menu.action(".bin", 0, "/usb0/carts/mega.bin", &res), OPE_OK);
        CHECK(r2.io.ram[0x0400] == 0x99 && r2.io.ram[0x0401] == 0x66 && r2.io.ram[0x0FFF] == 0x22 && r2.io.ram[0x9800] == 0x33 && r2.io.ram[0x9FFF] == 0x44);
        CHECK(!vc20_media_pending(&r2.c));                                       // what was loaded is what the file has
        // the stored mount: the slot's spec puts the same cartridge back at the start, with the machine held and no reset
        const char *spec = vc20_desc.mount_slots->spec(&r.c, 1);
        Rig &r3 = *cart_rig("/sd/cores/vc20.cor");
        r3.fs.put("/usb0/carts/mega.bin", mega);
        r3.fs.put("/sd/cores/vc20/saves/mega.srm", saved);
        r3.quiet();
        r3.c.media_restoring = true;
        CHECK_EQ(vc20_desc.mount_slots->mount(&r3.c, 1, spec, msg, sizeof(msg)), 0);
        r3.c.media_restoring = false;
        CHECK_EQ(count_prefix(r3.io.events, "mode_unreset"), 0);
        CHECK_EQ(r3.io.regs[T20_CART_CTRL], 1);
        CHECK_EQ(r3.io.ram[0x0400], 0x99);
        // eject: the battery memory is saved first, the cartridge and every window are gone, the machine is as the settings say
        r.io.ram[0x0402] = 0x5E;
        r.io.log.clear();
        CHECK_EQ(ops_run_bound(&r.c, vc20_desc.media[1].eject_op, vc20_desc.media[1].eject_bind, vc20_desc.media[1].neject_bind, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/mega.srm", sv.data(), 8192), 8192);
        CHECK_EQ(sv[0x0402], 0x5E);
        CHECK(ops_state(&r.c, "vc20.cartridge") == 0);
        CHECK(vc20_desc.mount_slots->spec(&r.c, 1) == 0);
        CHECK_EQ(r.io.regs[T20_CART_CTRL], 0);
        CHECK(windows_clear(r));
        CHECK(log_find(r, T20_CART_CTRL, 2) >= 0);
        CHECK_EQ(r.io.regs[T20_RAM_EXT], 0x06);
        CHECK_STR(ev_last(r.io.events), "mode_unreset");
    }

    // ---- T350: every load starts clean. A Mega-Cart with battery memory, then another image: nothing of the first one in the machine, the RAM, the DDR2 window it shows, or the other's file
    {
        Rig &r = *cart_rig("/sd/cores/vc20.cor");
        const Bytes m1 = cimg(0x200000, 1), m2 = cimg(0x200000, 77), p8 = cimg(8192, 5);
        r.fs.put("/usb0/carts/one.bin", m1);
        r.fs.put("/usb0/carts/two.bin", m2);
        r.fs.put("/usb0/carts/prog.a0", p8);
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/one.bin", &res), OPE_OK);
        r.io.ram[0x0400] = 0x31; r.io.ram[0x9800] = 0x32; r.io.ram[0x2000] = 0x33; r.io.ram[0xA000] = 0x34;
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/two.bin", &res), OPE_OK);      // the first one's battery memory is saved, then it is gone
        Bytes sv(8192);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/one.srm", sv.data(), 8192), 8192);
        CHECK(sv[0x0400] == 0x31 && sv[0x1800] == 0x32);
        CHECK(windows_clear(r));
        CHECK(same_at(r, 0, m2.data(), m2.size()));
        CHECK(!vc20_media_pending(&r.c));
        r.io.ram[0x0403] = 0x41;
        CHECK_EQ(r.menu.action(".a0", 0, "/usb0/carts/prog.a0", &res), OPE_OK);        // a plain image after a Mega-Cart: its own file gets the battery memory, not the plain one
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/two.srm", sv.data(), 8192), 8192);
        CHECK_EQ(sv[0x0403], 0x41);
        CHECK(windows_clear(r));
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 0);
        CHECK_EQ(r.io.regs[T20_CART_MAP], 8);
        CHECK(all_at(r, 0, 0x6000, 0xFF) && same_at(r, 0x6000, p8.data(), 8192));
        { uint64_t sz; bool dir; CHECK(!r.fs.stat("/sd/cores/vc20/saves/prog.srm", &sz, &dir)); }
        CHECK(!vc20_media_pending(&r.c));
        r.io.ram[0x0404] = 0x42;                                                       // no battery memory in a plain cartridge: nothing to save
        size_t saves = r.fs.save_sizes.size();
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.save_sizes.size(), saves);
    }

    // ---- T350: a save file that is not 8 KB is somebody else's: it stays as it is, the cartridge starts empty and says so
    {
        Rig &r = *cart_rig("/sd/cores/vc20.cor");
        r.fs.put("/usb0/carts/mega.bin", cimg(0x200000, 1));
        r.fs.put("/sd/cores/vc20/saves/mega.srm", Bytes(100, 0xEE));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/mega.bin", &res), OPE_OK);
        CHECK(r.c.notice_pending && strstr(r.c.notice, "not 8 KB") != 0);
        CHECK_EQ(r.io.ram[0x0400], 0);
        r.io.ram[0x0400] = 0x12;
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        Bytes b(100);
        CHECK_EQ(r.fs.load("/sd/cores/vc20/saves/mega.srm", b.data(), 100), 100);
        CHECK(b[0] == 0xEE && b[99] == 0xEE);
    }

    // ---- T350 S6: plain images. Each form of VICE's generic cartridge, from the load address, the extension or the size, and where the memory expansion and the machine stay
    {
        struct Case { const char *name; size_t bytes; int load_addr; uint8_t map; uint32_t lay; uint32_t len; int rep; };
        // name (its extension), size of the data, load address in the file (-1: none), CART_MAP, where in the 32 KB the data starts, how long, repeats until the 8 KB block is full
        const Case cases[] = {
            { "a.bin", 8192, -1, 8, 0x6000, 8192, 0 },                 // 8 KB with nothing that says: $A000 (VICE)
            { "b.rom", 4096, -1, 8, 0x6000, 4096, 1 },                 // 4 KB the same, mirrored into the block
            { "c.bin", 2048, -1, 8, 0x6000, 2048, 1 },                 // 2 KB: $B000, mirrored
            { "d.20", 8192, -1, 1, 0x0000, 8192, 0 },
            { "e.40", 8192, -1, 2, 0x2000, 8192, 0 },
            { "f.60", 8192, -1, 4, 0x4000, 8192, 0 },
            { "g.a0", 8192, -1, 8, 0x6000, 8192, 0 },
            { "h.20", 4096, -1, 1, 0x0000, 4096, 0 },                  // 4 KB at $2000: the rest of the block open
            { "i.70", 4096, -1, 4, 0x5000, 4096, 0 },                  // $7000: the upper half of block 3
            { "j.b0", 4096, -1, 8, 0x6000, 4096, 1 },
            { "k.bin", 8192, 0x4000, 2, 0x2000, 8192, 0 },             // the load address wins
            { "l.20", 8192, 0x6000, 4, 0x4000, 8192, 0 },              // ... over the extension
            { "m.bin", 4096, 0x3000, 1, 0x1000, 4096, 0 },
            { "n.bin", 4096, 0x5000, 2, 0x3000, 4096, 0 },
            { "o.bin", 2048, 0xB000, 8, 0x6000, 2048, 1 },
            { "p.bin", 8192, 0x1234, 8, 0x6000, 8192, 0 },             // an address that names nothing: the default
            { "q.20", 16384, -1, 3, 0x0000, 16384, 0 },                // 16 KB: $2000 and $4000
            { "r.40", 16384, -1, 6, 0x2000, 16384, 0 },
            { "s.bin", 16384, 0x6000, 12, 0x4000, 16384, 0 },          // $6000 and $A000, in two pieces of the image
            { "t.bin", 32768, -1, 15, 0x0000, 32768, 0 },
            { "u.bin", 32768, 0x2000, 15, 0x0000, 32768, 0 },
        };
        Rig &r = *cart_rig();
        r.expansion(3);
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        for (const Case &k : cases) {
            Bytes data = cimg(k.bytes, 9), file;
            if (k.load_addr >= 0) { file.push_back((uint8_t)k.load_addr); file.push_back((uint8_t)(k.load_addr >> 8)); }
            file.insert(file.end(), data.begin(), data.end());
            std::string path = std::string("/usb0/carts/") + k.name, ext = strrchr(k.name, '.');
            r.fs.put(path, file);
            r.io.log.clear();
            int rc = r.menu.action(ext.c_str(), ext == ".rom" ? 1 : 0, path.c_str(), &res);
            if (rc != OPE_OK) printf("FAIL %s: %s\n", k.name, res.msg);
            CHECK_EQ(rc, OPE_OK);
            CHECK_EQ(r.io.regs[T20_CART_TYPE], 0);
            CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
            if (r.io.regs[T20_CART_MAP] != k.map) printf("FAIL %s: map %d\n", k.name, r.io.regs[T20_CART_MAP]);
            CHECK_EQ(r.io.regs[T20_CART_MAP], k.map);
            Bytes lay(32768, 0xFF);
            if (k.rep) for (uint32_t o = 0; o < 8192; o += (uint32_t)k.bytes) memcpy(&lay[k.lay + o], data.data(), k.bytes);
            else if (k.bytes == 16384 && k.map == 12) { memcpy(&lay[0x4000], data.data(), 8192); memcpy(&lay[0x6000], data.data() + 8192, 8192); }
            else memcpy(&lay[k.lay], data.data(), k.bytes);
            if (!same_at(r, 0, lay.data(), lay.size())) printf("FAIL %s: the image differs\n", k.name);
            CHECK(same_at(r, 0, lay.data(), lay.size()));
            CHECK_EQ(r.io.regs[T20_RAM_EXT], 0x06);                    // the memory expansion stays as set
        }
        // a plain cartridge has no battery memory; the eject gives every block of the machine back
        CHECK_EQ(ops_call(&r.c, "vc20.cart_eject", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_CTRL], 0);
    }

    // ---- T350 S6: a 16 KB file that says nothing about its place: the menu asks once, in a list; nothing changes before the answer; the answer inserts it; through REST it is refused with what to do
    {
        Rig &r = *cart_rig();
        const Bytes d16 = cimg(16384, 3), old = cimg(8192, 4);
        r.fs.put("/usb0/carts/old.a0", old);
        r.fs.put("/usb0/carts/sixteen.bin", d16);
        CHECK_EQ(r.menu.action(".a0", 0, "/usb0/carts/old.a0", &res), OPE_OK);
        r.io.log.clear();
        r.c.menu_op = 1;                                                              // the menu is calling
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/sixteen.bin", &res), OPE_OK);
        r.c.menu_op = 0;
        CHECK_EQ(r.c.want_prompt.kind, 3);
        CHECK_STR(r.c.want_prompt.op, "vc20.cart_place");
        CHECK_STR(r.c.want_prompt.src, "vc20.cart_places");
        const char *rows = ops_state(&r.c, "vc20.cart_places");
        int n = 0;
        for (const char *p = rows; p && *p; p++) n += *p == '\n';
        CHECK_EQ(n, 5);
        CHECK(strstr(rows, "16\t$2000 and $A000") != 0 && strstr(rows, "13\t$2000 and $4000") != 0);
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "old.a0");                       // the old cartridge is still in
        CHECK(log_find(r, T20_CART_CTRL, 0) < 0);
        CHECK(same_at(r, 0x6000, old.data(), 8192));
        OpIn ans[2] = { in_int("phase", 0), in_str("answer", "16") };
        CHECK_EQ(ops_call(&r.c, "vc20.cart_place", ans, 2, &res), OPE_OK);
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "sixteen.bin");
        CHECK_EQ(r.io.regs[T20_CART_MAP], 9);                                         // $2000 and $A000
        CHECK(same_at(r, 0, d16.data(), 8192) && same_at(r, 0x6000, d16.data() + 8192, 8192) && all_at(r, 0x2000, 0x4000, 0xFF));
        // what the person chose is part of the stored mount: it comes back without the question
        const char *spec = vc20_desc.mount_slots->spec(&r.c, 1);
        CHECK_STR(spec, "form16 /usb0/carts/sixteen.bin");
        char msg[240];
        CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
        CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, "form13 /usb0/carts/sixteen.bin", msg, sizeof(msg)), 0);
        CHECK_EQ(r.io.regs[T20_CART_MAP], 3);
        CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, "form9 /usb0/carts/sixteen.bin", msg, sizeof(msg)), 1);   // a place that does not fit this file
        CHECK(strstr(msg, "no longer fits") != 0);
        // REST / RPC: no list to show
        CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
        CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, "/usb0/carts/sixteen.bin", msg, sizeof(msg)), 1);
        CHECK(strstr(msg, "does not say where it sits") != 0 && strstr(msg, ".20") != 0);
        CHECK(ops_state(&r.c, "vc20.cartridge") == 0);
        CHECK_EQ(ops_call(&r.c, "vc20.cart_place", ans, 2, &res), OPE_FAILED);       // nothing is waiting
    }

    // ---- T350 S13: what is wrong with a file is said, and the cartridge that is in stays in
    {
        Rig &r = *cart_rig();
        const Bytes ok = cimg(8192, 6);
        r.fs.put("/usb0/carts/ok.a0", ok);
        CHECK_EQ(r.menu.action(".a0", 0, "/usb0/carts/ok.a0", &res), OPE_OK);
        auto bad = [&](const char *name, const Bytes &data, const char *ext, const char *want, const char *want2) {
            std::string path = std::string("/usb0/carts/") + name;
            r.fs.put(path, data);
            r.io.log.clear();
            int rc = r.menu.action(ext, 0, path.c_str(), &res);
            if (rc != OPE_FAILED || !strstr(res.msg, want) || (want2 && !strstr(res.msg, want2))) printf("FAIL %s: rc %d \"%s\"\n", name, rc, res.msg);
            CHECK_EQ(rc, OPE_FAILED);
            CHECK(strstr(res.msg, want) != 0);
            if (want2) CHECK(strstr(res.msg, want2) != 0);
            CHECK(strchr(res.msg, '\n') == 0);                                          // one line
            CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "ok.a0");                     // the slot is as it was ...
            CHECK(same_at(r, 0x6000, ok.data(), 8192));
            CHECK(log_find(r, T20_CART_CTRL, 0) < 0 && log_find(r, T20_CART_TYPE, 0) < 0);   // ... and no register was touched
        };
        bad("odd.bin", cimg(3000, 1), ".bin", "3000 bytes", "2, 4, 8, 16 or 32 KB");
        bad("tiny.bin", cimg(100, 1), ".bin", "100 bytes", 0);
        bad("big.bin", cimg(0x200000 + 8192, 1), ".bin", "bytes", 0);
        bad("mid.bin", cimg(0x20000 + 4096, 1), ".bin", "bytes", 0);                      // not a whole number of 8 KB banks
        // the types of VICE's table that this version cannot run: one line, which cartridge it is
        const char *names[] = { "Vic Flash Plugin", "UltiMem", "Final Expansion 3" };
        for (int t = 3; t <= 5; t++) {
            char nm[32];
            snprintf(nm, sizeof(nm), "type%d.crt", t);
            bad(nm, crt_file(t, { { 0, 0xA000, cimg(8192, 1) } }), ".crt", names[t - 3], "cannot run it yet");
        }
        bad("unknown.crt", crt_file(77, { { 0, 0xA000, cimg(8192, 1) } }), ".crt", "type 77", "does not know");
        bad("c64.crt", crt_file(0, { { 0, 0x8000, cimg(8192, 1) } }, "C64 CARTRIDGE   "), ".crt", "C64 cartridge file", "not a VIC-20 one");
        bad("plus4.crt", crt_file(0, { { 0, 0x8000, cimg(8192, 1) } }, "PLUS4 CARTRIDGE "), ".crt", "PLUS4 cartridge file", 0);
        bad("empty.crt", crt_file(0, {}), ".crt", "holds no ROM", 0);
        bad("rom9000.crt", crt_file(0, { { 0, 0x9000, cimg(4096, 1) } }), ".crt", "$9000", 0);
        bad("over.crt", crt_file(0, { { 0, 0x3000, cimg(8192, 1) } }), ".crt", "runs over", 0);
        std::vector<ChipSpec> c255, c256;
        for (int i = 0; i < 255; i++) c255.push_back({ i, 0x8000, cimg(8192, (uint32_t)i) });
        bad("mega255.crt", crt_file(1, c255), ".crt", "255 of 256", 0);
        c255[100].data.resize(4096);
        bad("megashort.crt", crt_file(1, c255), ".crt", "Bank 100", "4096 bytes");
        Bytes cut = crt_file(1, { { 0, 0xA000, cimg(8192, 1) } });
        cut.resize(cut.size() - 100);
        bad("cut.crt", cut, ".crt", "cut off", 0);
        c255[100].data = cimg(8192, 100);
        c255.push_back({ 255, 0x8000, cimg(8192, 255) });                              // all 256, then the end of the file is cut away
        Bytes cutm = crt_file(1, c255);
        cutm.resize(cutm.size() - 5000);
        bad("cutmega.crt", cutm, ".crt", "255 of 256", "cut off");
        // a file that is not there (a stored mount whose stick is out): said by name, the slot as it was
        CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, "/usb0/carts/missing.bin", res.msg, (int)sizeof(res.msg)), 1);
        CHECK(strstr(res.msg, "Cannot open") != 0 && strstr(res.msg, "missing.bin") != 0);
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "ok.a0");
    }

    // ---- T350 S10: the ROM types (Behr Bonz, Rabbit Tape, Super Expander, Mikro Assembler, Write Now, Minimon), each from its .crt and from its raw file
    {
        struct RomT { int type; const char *name; int nchips, chip; };
        static const RomT rts[] = { { 2, "Behr Bonz", 256, 8192 }, { 6, "Rabbit Tape", 1, 2048 }, { 7, "Super Expander", 1, 4096 },
                                    { 8, "Mikro Assembler", 2, 4096 }, { 9, "Write Now", 1, 8192 }, { 10, "Minimon", 1, 2048 } };
        for (const RomT &t : rts) {
            Rig &r = *cart_rig();
            char msg[240];
            std::vector<ChipSpec> chips;
            Bytes want;
            for (int i = 0; i < t.nchips; i++) {
                Bytes d = cimg((size_t)t.chip, (uint32_t)(t.type * 31 + i));
                chips.push_back({ t.nchips > 1 ? 255 - i : 0, 0xA000, d });             // the bank numbers and load addresses of the packets are not looked at (VICE)
                want.insert(want.end(), d.begin(), d.end());
            }
            // the .crt: the type from the header, the packets in the order they come in, the windows of an earlier cartridge cleared
            r.fs.put("/usb0/carts/t.crt", crt_file(t.type, chips));
            dirty_windows(r);
            CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/t.crt", &res), OPE_OK);
            CHECK_EQ(r.io.regs[T20_CART_TYPE], t.type);
            CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
            CHECK_EQ(r.io.regs[T20_CART_MAP], 0);
            CHECK(same_at(r, 0, want.data(), want.size()));
            CHECK(windows_clear(r));
            CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "t.crt");
            CHECK_STR(vc20_desc.mount_slots->spec(&r.c, 1), "/usb0/carts/t.crt");
            CHECK(!vc20_media_pending(&r.c));
            CHECK_EQ(ops_call(&r.c, "vc20.cart_eject", 0, 0, &res), OPE_OK);
            CHECK_EQ(r.io.regs[T20_CART_CTRL], 0);
            // a ROM of the wrong size in the packets, a packet missing: one line that names the cartridge, the slot stays empty
            std::vector<ChipSpec> wrong = chips;
            wrong[0].data.resize((size_t)t.chip / 2);
            r.fs.put("/usb0/carts/w.crt", crt_file(t.type, wrong));
            CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/w.crt", &res), OPE_FAILED);
            CHECK(strstr(res.msg, t.name) != 0 && strstr(res.msg, "bytes") != 0);
            if (t.nchips > 1) {
                std::vector<ChipSpec> less(chips.begin(), chips.end() - 1);
                r.fs.put("/usb0/carts/l.crt", crt_file(t.type, less));
                CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/l.crt", &res), OPE_FAILED);
                CHECK(strstr(res.msg, t.name) != 0 && strstr(res.msg, "ROMs") != 0);
            }
            CHECK(ops_state(&r.c, "vc20.cartridge") == 0);
            // the raw file: the same size as a plain ROM or the Mega-Cart, so "Insert cartridge" takes that, "Insert cartridge as..." asks and the answer names the type
            r.fs.put("/usb0/carts/t.bin", want);
            r.c.menu_op = 1;
            int arc = r.menu.action(".bin", 1, "/usb0/carts/t.bin", &res);
            if (arc != OPE_OK) printf("type %d: rc %d \"%s\"\n", t.type, arc, res.msg);
            CHECK_EQ(arc, OPE_OK);
            r.c.menu_op = 0;
            CHECK_EQ(r.c.want_prompt.kind, 3);
            CHECK(strstr(ops_state(&r.c, "vc20.cart_places"), t.name) != 0);
            CHECK(ops_state(&r.c, "vc20.cartridge") == 0);                               // nothing is in before the answer
            char ansv[8];
            snprintf(ansv, sizeof(ansv), "%d", 100 + t.type);
            OpIn ans[2] = { in_int("phase", 0), in_str("answer", ansv) };
            dirty_windows(r);
            CHECK_EQ(ops_call(&r.c, "vc20.cart_place", ans, 2, &res), OPE_OK);
            CHECK_EQ(r.io.regs[T20_CART_TYPE], t.type);
            CHECK(same_at(r, 0, want.data(), want.size()));
            CHECK(windows_clear(r));
            char want_spec[80];
            snprintf(want_spec, sizeof(want_spec), "form%d /usb0/carts/t.bin", 100 + t.type);
            CHECK_STR(vc20_desc.mount_slots->spec(&r.c, 1), want_spec);
            // the stored mount puts it back without the question; a size that does not fit the type is said
            CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
            CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, want_spec, msg, sizeof(msg)), 0);
            CHECK_EQ(r.io.regs[T20_CART_TYPE], t.type);
            CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
            Bytes longer = want;
            longer.push_back(0);
            r.fs.put("/usb0/carts/t.bin", longer);
            CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, want_spec, msg, sizeof(msg)), 1);
            CHECK(strstr(msg, "no longer fits") != 0);
            // "Insert cartridge" on the raw file: what it always was
            r.fs.put("/usb0/carts/t.bin", want);
            CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/t.bin", &res), OPE_OK);
            CHECK_EQ(r.io.regs[T20_CART_TYPE], t.type == 2 ? 1 : 0);                     // 2 MB is the Mega-Cart's, 2 to 8 KB a plain ROM
            delete &r;
        }
        // one type after another: nothing of the first survives, the registers are the second's
        Rig &r = *cart_rig();
        r.fs.put("/usb0/carts/m.bin", cimg(0x200000, 5));
        r.fs.put("/usb0/carts/rabbit.crt", crt_file(6, { { 0, 0x9800, cimg(2048, 9) } }));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/m.bin", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 1);
        dirty_windows(r);
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/rabbit.crt", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 6);
        CHECK(windows_clear(r));
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "rabbit.crt");
        delete &r;
    }

    // ---- T350 S13, S5: a .crt of the types that run: the Mega-Cart (256 packets of 8 KB, in the order they come in, whatever their bank numbers say) and the plain one (packets by address)
    {
        Rig &r = *cart_rig();
        std::vector<ChipSpec> chips;
        Bytes want;
        for (int i = 0; i < 256; i++) {
            Bytes d = cimg(8192, (uint32_t)i * 13 + 1);
            chips.push_back({ 255 - i, (i & 1) ? 0xA000 : 0x8000, d });             // bank numbers backwards: VICE does not look at them
            want.insert(want.end(), d.begin(), d.end());
        }
        r.fs.put("/usb0/carts/mega.crt", crt_file(1, chips));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/mega.crt", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 1);
        CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
        CHECK(same_at(r, 0, want.data(), want.size()));
        CHECK_STR(ops_state(&r.c, "vc20.cartridge"), "mega.crt");
        // plain: a 4 KB chip at $2000 and an 8 KB one at $A000
        const Bytes a = cimg(4096, 21), b = cimg(8192, 22);
        r.fs.put("/usb0/carts/plain.crt", crt_file(0, { { 0, 0x2000, a }, { 0, 0xA000, b } }));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/plain.crt", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 0);
        CHECK_EQ(r.io.regs[T20_CART_MAP], 9);
        Bytes lay(32768, 0xFF);
        memcpy(&lay[0], a.data(), 4096);
        memcpy(&lay[0x6000], b.data(), 8192);
        CHECK(same_at(r, 0, lay.data(), lay.size()));
        CHECK(windows_clear(r));
        // two chips of 4 KB at $B000 and $A000, and a chip at $7000: blocks and places as VICE's generic_crt_attach has them
        const Bytes c1 = cimg(4096, 31), c2 = cimg(4096, 32), c3 = cimg(4096, 33);
        r.fs.put("/usb0/carts/three.crt", crt_file(0, { { 0, 0xB000, c1 }, { 0, 0xA000, c2 }, { 0, 0x7000, c3 } }));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/three.crt", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_MAP], 12);
        Bytes lay2(32768, 0xFF);
        memcpy(&lay2[0x7000], c1.data(), 4096);
        memcpy(&lay2[0x6000], c2.data(), 4096);
        memcpy(&lay2[0x5000], c3.data(), 4096);
        CHECK(same_at(r, 0, lay2.data(), lay2.size()));
        // a raw Mega-Cart image smaller than 2 MB: the banks it has, the rest reads $FF (nothing of the earlier image)
        const Bytes m1 = cimg(0x100000, 5);
        r.fs.put("/usb0/carts/small.bin", m1);
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/small.bin", &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 1);
        CHECK(same_at(r, 0, m1.data(), m1.size()) && all_at(r, 0x100000, 0x100000, 0xFF));
    }

    // ---- T350: the slot in the descriptor: what Home, the browser and the 1541's action show
    {
        CHECK_EQ(vc20_desc.nmedia, 3);
        CHECK_STR(vc20_desc.media[0].name, "Program");
        CHECK_STR(vc20_desc.media[1].name, "Cartridge");
        CHECK_STR(vc20_desc.media[1].mount, "Insert cartridge");
        CHECK_STR(vc20_desc.media[1].eject_op, "vc20.cart_eject");
        CHECK(vc20_desc.media[1].eject_closes);
        CHECK_EQ(vc20_desc.mount_slots->n, 2);
        CHECK_STR(vc20_desc.mount_slots->names[0], "Drive A");
        CHECK_STR(vc20_desc.mount_slots->names[1], "Cartridge");
        const char *exts[] = { ".crt", ".bin", ".rom", ".a0", ".20", ".40", ".60", ".70", ".b0" };
        for (const char *e : exts) {
            bool found = false;
            for (int i = 0; i < vc20_desc.nfiletypes; i++) {
                if (strcmp(vc20_desc.filetypes[i].ext, e)) continue;
                const FileType &ft = vc20_desc.filetypes[i];
                for (int k = 0; k < ft.nactions; k++) {
                    const FileAction &ins = ft.actions[k];
                    found = found || (!strcmp(ins.label, "Insert cartridge") && !strcmp(ins.op, "vc20.cart_load") && ins.closes_menu && !ins.size_in);
                }
                // a raw file that can be several things has "as..." too
                bool raw = !strcmp(e, ".bin") || !strcmp(e, ".rom");
                const FileAction &last = ft.actions[ft.nactions - 1];
                CHECK_EQ(!strcmp(last.op, "vc20.cart_load_as"), raw);
            }
            CHECK(found);
            CHECK(strstr(vc20_desc.media[1].exts, e) != 0);
        }
        // a .rom of 2 MB must not offer the 1541 ROM action: that one is for the sizes of a 1541 ROM only
        for (int i = 0; i < vc20_desc.nfiletypes; i++) {
            if (strcmp(vc20_desc.filetypes[i].ext, ".rom")) continue;
            const FileAction &set = vc20_desc.filetypes[i].actions[0];
            CHECK_STR(set.label, "Set as 1541 ROM");
            CHECK_EQ(set.nsize_in, 2);
            CHECK(set.size_in[0] == 16384 && set.size_in[1] == 32768);
        }
        // the table of forms: every size has its forms, numbers are the index, a place is named once per size
        for (int i = 0; i < cart_nforms; i++) CHECK_EQ(cart_forms[i].id, i);
        PlainPick pk;
        CHECK_EQ(cart_plain_classify(16384, 0, "", &pk), CL_ASK);
        CHECK_EQ(pk.ncand, 5);
        CHECK_EQ(cart_plain_classify(16384, 0, ".A0", &pk), CL_ASK);                   // .a0 names no 16 KB form
        CHECK_EQ(cart_plain_classify(16384, 0, ".20", &pk), CL_OK);
        CHECK_EQ(cart_plain_classify(16386, 0x4000, "", &pk), CL_OK);
        CHECK_EQ(pk.form, 14);
        CHECK_EQ(pk.skip, 2u);
        CHECK_EQ(cart_plain_classify(8193, 0, "", &pk), CL_SIZE);
        CHECK_EQ(cart_plain_classify(6144, 0, "", &pk), CL_SIZE);
        CHECK_EQ(cart_plain_classify(0, 0, "", &pk), CL_SIZE);
        CHECK(!cart_mega_fits(32770) && cart_mega_fits(40960) && cart_mega_fits(0x200000) && !cart_mega_fits(0x200000 + 8192) && !cart_mega_fits(0x20000 + 4096));
    }
    DONE("test_vc20");
}
