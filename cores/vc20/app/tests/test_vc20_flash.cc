// T350 S10-S13: the flash cartridges (Final Expansion 3, Vic Flash Plugin, UltiMem) in the app: their rows, their images in the DDR2, and the write-back of what the machine programs
// into the image file. The write-back is proved against a file system that loses the power at the n-th write, sync, save or remove, for every n, in four ways of losing what was not
// synced (cut_policy), for a raw image and a .crt; after the next insert the image is the old or the new state, never a mix, and the machine has that state. Made-up images only.
#include "vc20_rig.h"
#include "vc20_flash.h"
#include <map>
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>
static void on_segv(int) { void *b[40]; int n = backtrace(b, 40); backtrace_symbols_fd(b, n, 2); _exit(139); }

typedef std::map<std::string, Bytes> FileMap;

// ---- a file system that loses the power ------------------------------------------------------------------------------------------------------------------------
// Wraps the rig's FakeFs. Every save, remove, file write and file sync is an operation, counted from arm(); at operation `cut_at` the power goes: what the card holds afterwards is the
// durable part (everything that was synced, every save and remove) plus, by `policy`, a part of the writes that were not synced:
//   0 none of them, 1 all of them, 2 every second one (they are not written in order), 3 all of them and the write that was cut half written
class CutFs;
class CutFile : public CoreFile {
public:
    CutFs *fs;
    CoreFile *in;
    std::string key;
    CutFile(CutFs *f, CoreFile *i, const std::string &k) : fs(f), in(i), key(k) { }
    uint64_t size() { return in->size(); }
    bool writable() { return in->writable(); }
    bool read(uint64_t off, void *buf, uint32_t len) { return in->read(off, buf, len); }
    bool write(uint64_t off, const void *buf, uint32_t len);
    bool sync();
};

class CutFs : public CoreFs {
public:
    FakeFs &lf;
    FileMap dur, crash;
    struct PW { std::string key; uint64_t off; Bytes d; };
    std::vector<PW> pend;
    int n = 0, cut_at = -1, policy = 0;
    bool cut = false;
    std::vector<std::string> trace;
    std::string jkey, ikey;
    explicit CutFs(FakeFs &f) : lf(f) { dur = lf.files; }
    void arm(int at, int pol)
    {
        dur = lf.files;
        pend.clear();
        n = 0;
        cut_at = at;
        policy = pol;
        cut = false;
        trace.clear();
    }
    std::string label(const std::string &key, const char *op) { return std::string(key == jkey ? "journal" : key == ikey ? "image" : "other") + ":" + op; }
    int gate(const std::string &key, const char *op)       // 0 go on, 1 this operation is the cut, 2 the power is gone
    {
        if (cut) return 2;
        n++;
        trace.push_back(label(key, op));
        return n == cut_at ? 1 : 0;
    }
    static void put_at(FileMap &m, const PW &w)
    {
        Bytes &v = m[w.key];
        if (v.size() < w.off + w.d.size()) v.resize((size_t)w.off + w.d.size());
        memcpy(v.data() + w.off, w.d.data(), w.d.size());
    }
    void crash_now()
    {
        crash = dur;
        for (size_t i = 0; i < pend.size(); i++) {
            if (policy == 1 || policy == 3 || (policy == 2 && (i & 1))) put_at(crash, pend[i]);
        }
        cut = true;
        lf.gone = true;
    }
    void drop_pending(const std::string &key)
    {
        for (size_t i = pend.size(); i-- > 0;) if (pend[i].key == key) pend.erase(pend.begin() + (long)i);
    }
    // the file operations
    bool do_write(const std::string &key, CoreFile *in, uint64_t off, const void *buf, uint32_t len)
    {
        int g = gate(key, "write");
        if (g == 2) return false;
        PW w = { key, off, Bytes((const uint8_t *)buf, (const uint8_t *)buf + len) };
        if (g == 1) {
            if (policy == 3) w.d.resize(len / 2);
            if (policy) pend.push_back(w);
            crash_now();
            return false;
        }
        if (!in->write(off, buf, len)) return false;
        pend.push_back(w);
        return true;
    }
    bool do_sync(const std::string &key, CoreFile *in)
    {
        int g = gate(key, "sync");
        if (g == 2) return false;
        if (g == 1) {
            crash_now();
            return false;
        }
        if (!in->sync()) return false;
        dur[key] = lf.files[key];
        drop_pending(key);
        return true;
    }
    bool save(const char *path, const void *buf, uint32_t len)
    {
        std::string k = lower(path);
        int g = gate(k, "save");
        if (g == 2) return false;
        if (g == 1) {
            if (policy == 1) dur[k] = Bytes((const uint8_t *)buf, (const uint8_t *)buf + len);
            if (policy >= 2) dur[k] = Bytes((const uint8_t *)buf, (const uint8_t *)buf + len / 2);
            drop_pending(k);
            crash_now();
            return false;
        }
        if (!lf.save(path, buf, len)) return false;
        dur[k] = lf.files[k];
        drop_pending(k);
        return true;
    }
    bool remove(const char *path)
    {
        std::string k = lower(path);
        int g = gate(k, "remove");
        if (g == 2) return false;
        if (g == 1) {
            if (policy == 1 || policy == 3) { dur.erase(k); drop_pending(k); }
            crash_now();
            return false;
        }
        if (!lf.remove(path)) return false;
        dur.erase(k);
        drop_pending(k);
        return true;
    }
    CoreFile *open(const char *path, bool rw)
    {
        CoreFile *in = lf.open(path, rw);
        return in ? new CutFile(this, in, lower(path)) : 0;
    }
    void close(CoreFile *f)
    {
        CutFile *cf = static_cast<CutFile *>(f);
        lf.close(cf->in);
        delete cf;
    }
    int list(const char *dir, FsEntry *out, int max) { return lf.list(dir, out, max); }
    bool stat(const char *path, uint64_t *size, bool *dir) { return lf.stat(path, size, dir); }
    int load(const char *path, void *buf, uint32_t max) { return lf.load(path, buf, max); }
    bool free_bytes(const char *path, uint64_t *out) { return lf.free_bytes(path, out); }
    bool writable(const char *path) { return lf.writable(path); }
    bool mkdir(const char *path) { return lf.mkdir(path); }
    bool rename(const char *a, const char *b) { return lf.rename(a, b); }
};
bool CutFile::write(uint64_t off, const void *buf, uint32_t len) { return fs->do_write(key, in, off, buf, len); }
bool CutFile::sync() { return fs->do_sync(key, in); }

// ---- images -----------------------------------------------------------------------------------------------------------------------------------------------------
struct Img {
    const char *name;
    int type;
    bool crt;
    uint32_t flash;              // bytes of the flash
    uint32_t raw_off;
    std::string path;
    std::string spec;            // what the slot's mount takes
    Bytes file;
};
static Bytes flash_of(const Img &im, const Bytes &file)           // the flash as the DDR2 holds it
{
    Bytes v(im.flash, 0xFF);
    if (im.crt) {
        for (uint32_t i = 0; i < im.flash / 0x2000; i++) memcpy(&v[i * 0x2000], &file[0x40 + (size_t)i * (16 + 0x2000) + 16], 0x2000);
    } else {
        memcpy(&v[im.raw_off], file.data(), file.size());
    }
    return v;
}
static Img make_raw(const char *name, int type, size_t size, uint32_t flash, uint32_t seed)
{
    Img im;
    im.name = name; im.type = type; im.crt = false; im.flash = flash;
    im.raw_off = (type == 5 && size < 0x8000) ? 0x8000 - (uint32_t)size : 0;
    im.path = std::string("/usb0/carts/") + name + ".bin";
    im.spec = "form" + std::to_string(100 + type) + " " + im.path;
    im.file = cimg(size, seed);
    return im;
}
static Img make_crt(const char *name, int type, uint32_t chips, uint32_t seed, bool backwards = false)
{
    Img im;
    im.name = name; im.type = type; im.crt = true; im.flash = chips * 0x2000; im.raw_off = 0;
    im.path = std::string("/usb0/carts/") + name + ".crt";
    im.spec = im.path;
    std::vector<ChipSpec> cs;
    for (uint32_t i = 0; i < chips; i++) cs.push_back({ (int)(backwards ? chips - 1 - i : i), 0xA000, cimg(0x2000, seed + i) });
    im.file = crt_file(type, cs);
    return im;
}
// what the machine programs: bytes at a place in the flash
struct Prog { uint32_t off; Bytes data; };
static Bytes after(const Img &im, const Bytes &file, const std::vector<Prog> &progs)
{
    Bytes v = file;
    for (const Prog &p : progs) {
        for (uint32_t i = 0; i < p.data.size(); i++) {
            uint32_t fo = p.off + i;
            size_t pos;
            if (im.crt) pos = 0x40 + (size_t)(fo / 0x2000) * (16 + 0x2000) + 16 + fo % 0x2000;
            else pos = fo - im.raw_off;
            v[pos] = p.data[i];
        }
    }
    return v;
}
static std::vector<Prog> progs_of(const std::vector<uint32_t> &pieces, uint32_t seed)
{
    std::vector<Prog> v;
    for (uint32_t p : pieces) v.push_back({ p * 4096 + 17, cimg(300, seed + p) });
    return v;
}

struct Run {
    Rig *r;
    CutFs *cf;
};
static Run new_run(const FileMap *files, bool wrap)
{
    Rig *r = new Rig();
    snprintf(r->c.cor_path, sizeof(r->c.cor_path), "%s", "/sd/cores/vc20.cor");
    r->roms();
    if (files) for (auto &kv : *files) r->fs.put(kv.first, kv.second);
    CutFs *cf = 0;
    if (wrap) {
        cf = new CutFs(r->fs);
        r->c.fs = cf;
    }
    if (!r->boot()) printf("FAIL the flash rig does not boot\n"), g_fails++;
    return { r, cf };
}
static void drop(Run &u) { delete u.r; delete u.cf; u.r = 0; u.cf = 0; }
static int insert(Rig &r, const Img &im, char *msg, int n) { return vc20_desc.mount_slots->mount(&r.c, 1, im.spec.c_str(), msg, n); }
static const char *JN = "/sd/cores/vc20/saves/";
static std::string jpath_of(const Img &im) { return std::string(JN) + im.path.substr(im.path.rfind('/') + 1) + ".fjn"; }
static void program(Rig &r, const std::vector<Prog> &progs) { for (const Prog &p : progs) r.io.flash_poke(p.off, p.data.data(), (uint32_t)p.data.size()); }
static int state_of(const Bytes &got, const Bytes &old, const Bytes &nw)
{
    if (got == old) return 0;
    if (got == nw) return 1;
    return 2;
}
static const FileMap &files_of(Run &u) { return u.r->fs.files; }
// the card after a run of the write-back of `progs` into `im` that lost the power at operation `n` (policy `pol`); n < 0: no cut. *ops: the operations of the run, *jsync: the one that synced the journal
static FileMap flush_run(const Img &im, const FileMap &base, const std::vector<Prog> &progs, int n, int pol, int *ops, int *jsync)
{
    char msg[400];
    Run u = new_run(&base, true);
    insert(*u.r, im, msg, sizeof(msg));
    program(*u.r, progs);
    u.cf->jkey = lower(jpath_of(im));
    u.cf->ikey = lower(im.path);
    u.cf->arm(n, pol);
    vc20_media_flush(&u.r->c, msg, sizeof(msg));
    if (ops) *ops = u.cf->n;
    if (jsync) for (size_t i = 0; i < u.cf->trace.size(); i++) if (u.cf->trace[i] == "journal:sync") *jsync = (int)i + 1;
    FileMap out = n < 0 ? u.r->fs.files : u.cf->crash;
    drop(u);
    return out;
}

int main()
{
    setvbuf(stdout, 0, _IOLBF, 0);
    signal(SIGSEGV, on_segv);
    OpResult res;
    char msg[400];

    // ---- S10: the rows. Final Expansion 3, Vic Flash Plugin, UltiMem: from their .crt (packets in the order of the file, their numbers are not looked at) and from their raw files
    {
        Run u = new_run(0, false);
        Rig &r = *u.r;
        struct T { Img im; uint8_t map; } ts[] = {
            { make_crt("fe3", 5, 64, 11, true), 0 }, { make_crt("vfp", 3, 512, 12), 0 }, { make_crt("um8", 4, 1024, 13), 0 }, { make_crt("um512", 4, 64, 14), 1 },
            { make_raw("fe3r", 5, 0x80000, 0x80000, 21), 0 }, { make_raw("vfpr", 3, 0x400000, 0x400000, 22), 0 }, { make_raw("um8r", 4, 0x800000, 0x800000, 23), 0 },
            { make_raw("um512r", 4, 0x80000, 0x80000, 24), 1 },
            { make_raw("fe3_40k", 5, 40960, 0x80000, 25), 0 }, { make_raw("fe3_20k", 5, 20480, 0x80000, 26), 0 }, { make_raw("fe3_4k", 5, 4096, 0x80000, 27), 0 },
        };
        for (T &t : ts) {
            r.fs.put(t.im.path, t.im.file);
            dirty_windows(r);
            r.io.log.clear();
            CHECK_EQ(insert(r, t.im, msg, sizeof(msg)), 0);
            if (t.im.crt) {                                                     // the menu's own action for a .crt
                CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
                CHECK_EQ(r.menu.action(".crt", 0, t.im.path.c_str(), &res), OPE_OK);
            }
            Bytes want = flash_of(t.im, t.im.file);
            CHECK(same_at(r, 0, want.data(), want.size()));
            CHECK_EQ(r.io.regs[T20_CART_TYPE], t.im.type);
            CHECK_EQ(r.io.regs[T20_CART_MAP], t.map);
            CHECK_EQ(r.io.regs[T20_CART_CTRL], 1);
            CHECK(windows_clear(r));
            int pulse = log_find(r, T20_CART_CTRL, 2), type = log_find(r, T20_CART_TYPE, 0);
            int present = -1;
            for (size_t i = 0; i < r.io.log.size(); i++) if (r.io.log[i].reg == T20_CART_CTRL && r.io.log[i].v == 1) present = (int)i;
            CHECK(pulse >= 0 && type > pulse && present > type);               // the type is written before the cartridge is present
            CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
            if (t.im.crt) CHECK_EQ(r.io.regs[T20_CART_CTRL], 0);
        }
        // the raw 512 KB is a Mega-Cart, a Final Expansion 3 or an UltiMem: "Insert cartridge as..." asks; a size only one type can have needs no question
        r.fs.put("/usb0/carts/half.bin", cimg(0x80000, 3));
        r.c.menu_op = 1;
        CHECK_EQ(r.menu.action(".bin", 1, "/usb0/carts/half.bin", &res), OPE_OK);
        r.c.menu_op = 0;
        const char *rows = ops_state(&r.c, "vc20.cart_places");
        CHECK(strstr(rows, "Mega-Cart") && strstr(rows, "UltiMem") && strstr(rows, "Final Expansion 3"));
        char a5[8];
        snprintf(a5, sizeof(a5), "%d", 105);
        OpIn ans[2] = { in_int("phase", 0), in_str("answer", a5) };
        CHECK_EQ(ops_call(&r.c, "vc20.cart_place", ans, 2, &res), OPE_OK);
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 5);
        CHECK_STR(vc20_desc.mount_slots->spec(&r.c, 1), "form105 /usb0/carts/half.bin");
        CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
        r.fs.put("/usb0/carts/four.bin", cimg(0x400000, 3));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/four.bin", &res), OPE_OK);       // 4 MB: only a Vic Flash Plugin has it
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 3);
        r.fs.put("/usb0/carts/eight.bin", cimg(0x800000, 3));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/eight.bin", &res), OPE_OK);      // 8 MB: only an UltiMem
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 4);
        // refused with one line each; the slot stays as it was
        r.fs.put("/usb0/carts/sixteen.bin", Bytes(0x1000000, 0));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/sixteen.bin", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "UltiMem") && strstr(res.msg, "16 MB") && strstr(res.msg, "512 KB or 8 MB"));
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 4);
        std::vector<ChipSpec> c2048;
        for (int i = 0; i < 2048; i++) c2048.push_back({ i, 0xA000, Bytes(0x2000, (uint8_t)i) });
        r.fs.put("/usb0/carts/um16.crt", crt_file(4, c2048));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/um16.crt", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "16 MB") && strstr(res.msg, "UltiMem"));
        std::vector<ChipSpec> c100;
        for (int i = 0; i < 100; i++) c100.push_back({ i, 0xA000, Bytes(0x2000, (uint8_t)i) });
        r.fs.put("/usb0/carts/um100.crt", crt_file(4, c100));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/um100.crt", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "100 ROMs") && strstr(res.msg, "64") && strstr(res.msg, "1024"));
        std::vector<ChipSpec> c63(c100.begin(), c100.begin() + 63);
        r.fs.put("/usb0/carts/fe63.crt", crt_file(5, c63));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/fe63.crt", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "Final Expansion 3") && strstr(res.msg, "63 of 64"));
        std::vector<ChipSpec> c64(c100.begin(), c100.begin() + 64);
        c64[10].data.resize(4096);
        r.fs.put("/usb0/carts/fe10.crt", crt_file(5, c64));
        CHECK_EQ(r.menu.action(".crt", 0, "/usb0/carts/fe10.crt", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "ROM 11") && strstr(res.msg, "4096 bytes"));
        r.fs.put("/usb0/carts/bad4.bin", Bytes(0x400000 + 4096, 0));
        CHECK_EQ(r.menu.action(".bin", 0, "/usb0/carts/bad4.bin", &res), OPE_FAILED);
        CHECK(strstr(res.msg, "bytes") && strstr(res.msg, "flash cartridge"));
        CHECK_EQ(r.io.regs[T20_CART_TYPE], 4);
        // a raw file smaller than the Final Expansion: below 32 KB at the end of the first 32 KB, else from +0; the rest is erased
        const Img f20 = make_raw("fe3_20k", 5, 20480, 0x80000, 26);
        CHECK_EQ(insert(r, f20, msg, sizeof(msg)), 0);
        CHECK(same_at(r, 32768 - 20480, f20.file.data(), 20480) && all_at(r, 0, 32768 - 20480, 0xFF) && all_at(r, 32768, 0x80000 - 32768, 0xFF));
        drop(u);
    }

    // ---- S12: what the machine programs goes into the image file, only the changed pieces, five seconds after the last change; not while a flash command runs; not when the data are the same
    {
        Run u = new_run(0, false);
        Rig &r = *u.r;
        const Img im = make_raw("fe3r", 5, 0x80000, 0x80000, 31);
        r.fs.put(im.path, im.file);
        CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0);
        CHECK(!vc20_media_pending(&r.c));
        std::vector<Prog> pr = progs_of({ 3, 4, 90 }, 100);
        program(r, pr);
        CHECK(vc20_media_pending(&r.c));
        size_t w0 = r.fs.write_sizes.size();
        r.io.delay_ms(300);
        CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.write_sizes.size(), w0);                                            // not at once: the machine may be in the middle of it
        r.io.delay_ms(2000);
        r.io.flash_poke(5 * 4096 + 1, "x", 1);                                           // another change: the five seconds start again
        CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        r.io.delay_ms(300);
        CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        r.io.delay_ms(2500);
        CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.write_sizes.size(), w0);
        pr.push_back({ 5 * 4096 + 1, Bytes(1, 'x') });
        r.io.flash_busy = true;                                                          // a flash command is running: nothing is written
        r.io.delay_ms(6000);
        for (int i = 0; i < 20; i++) CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
        CHECK_EQ(r.fs.write_sizes.size(), w0);
        r.io.flash_busy = false;
        r.io.delay_ms(300);
        ops_call(&r.c, "vc20.service", 0, 0, &res);                                      // the quiet time starts when the command ended
        CHECK_EQ(r.fs.write_sizes.size(), w0);
        r.io.delay_ms(5100);
        size_t most = 0;
        int calls = 0;
        while (vc20_media_pending(&r.c) && calls < 600) {
            size_t b = r.fs.write_sizes.size();
            CHECK_EQ(ops_call(&r.c, "vc20.service", 0, 0, &res), OPE_OK);
            most = std::max(most, r.fs.write_sizes.size() - b);
            calls++;
            r.io.delay_ms(100);
        }
        CHECK(!vc20_media_pending(&r.c));
        CHECK(most <= FL_SLICE + 1);                                                      // a call writes one slice
        Bytes nw = after(im, im.file, pr);
        CHECK(r.fs.files[lower(im.path)] == nw);
        CHECK(!r.fs.has(jpath_of(im)));                                                   // the journal is gone
        CHECK(r.io.dirty_any == false);
        // the same bytes written again: nothing to do, the image is not touched
        r.io.flash_poke(3 * 4096 + 17, nw.data() + 3 * 4096 + 17, 300);
        r.io.delay_ms(300);
        ops_call(&r.c, "vc20.service", 0, 0, &res);
        r.io.delay_ms(5100);
        size_t w1 = r.fs.write_sizes.size(), s1 = r.fs.save_sizes.size();
        for (int i = 0; i < 6; i++) { ops_call(&r.c, "vc20.service", 0, 0, &res); r.io.delay_ms(1000); }
        CHECK(r.fs.write_sizes.size() == w1 && r.fs.save_sizes.size() == s1);
        CHECK(!vc20_media_pending(&r.c));
        // a piece that is written while the write goes on is written the next time
        r.io.flash_poke(7 * 4096, "A", 1);
        r.io.delay_ms(300);
        ops_call(&r.c, "vc20.service", 0, 0, &res);
        r.io.delay_ms(5100);
        ops_call(&r.c, "vc20.service", 0, 0, &res);                                      // the quiet time is over: the scan starts
        ops_call(&r.c, "vc20.service", 0, 0, &res);                                      // the scan took the piece, the journal is being written
        r.io.flash_poke(7 * 4096 + 1, "B", 1);                                           // changed again, after it was taken
        for (int i = 0; i < 600 && vc20_media_pending(&r.c); i++) { ops_call(&r.c, "vc20.service", 0, 0, &res); r.io.delay_ms(100); }
        CHECK(!vc20_media_pending(&r.c));
        CHECK(r.fs.files[lower(im.path)][7 * 4096] == 'A' && r.fs.files[lower(im.path)][7 * 4096 + 1] == 'B');
        // the eject, and the restart, write what is there at once
        r.io.flash_poke(9 * 4096, "E", 1);
        CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
        CHECK(r.fs.files[lower(im.path)][9 * 4096] == 'E');
        CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0);
        r.io.flash_poke(10 * 4096, "R", 1);
        CHECK_EQ(boot_restart(&r.c, msg, sizeof(msg)), 0);
        CHECK(r.fs.files[lower(im.path)][10 * 4096] == 'R');
        r.io.flash_poke(11 * 4096, "M", 1);
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);
        CHECK(r.fs.files[lower(im.path)][11 * 4096] == 'M');
        r.io.flash_poke(12 * 4096, "L", 1);
        CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
        CHECK(r.fs.files[lower(im.path)][12 * 4096] == 'L');
        // a card that cannot take the journal: the reset waits, the person is told, the image is as it was
        r.io.flash_poke(13 * 4096, "F", 1);
        r.fs.read_only = true;
        Bytes before = r.fs.files[lower(im.path)];
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_FAILED);
        CHECK(strstr(res.msg, "write protection") != 0);
        CHECK(r.fs.files[lower(im.path)] == before && !r.fs.has(jpath_of(im)));
        r.fs.read_only = false;
        CHECK_EQ(ops_call(&r.c, "machine.cold_reset", 0, 0, &res), OPE_OK);              // the piece was kept: it goes now
        CHECK(r.fs.files[lower(im.path)][13 * 4096] == 'F');
        drop(u);
    }

    // ---- S12: read only: the machine may program its flash until the eject, nothing is written, the menu says so in one line
    {
        for (int how = 0; how < 3; how++) {                                                // 0 "Insert cartridge read only", 1 a write protected card, 2 a stored mount with "ro"
            Run u = new_run(0, false);
            Rig &r = *u.r;
            const Img im = make_crt("fe3", 5, 64, 41);
            r.fs.put(im.path, im.file);
            if (how == 0) CHECK_EQ(r.menu.action(".crt", 1, im.path.c_str(), &res), OPE_OK);
            if (how == 1) { r.fs.read_only = true; CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0); }
            if (how == 2) CHECK_EQ(vc20_desc.mount_slots->mount(&r.c, 1, ("ro " + im.path).c_str(), msg, sizeof(msg)), 0);
            if (how != 1) CHECK_EQ(r.io.regs[T20_CART_TYPE], 5);
            if (how != 1) CHECK_STR(vc20_desc.mount_slots->spec(&r.c, 1), ("ro " + im.path).c_str());
            r.c.notice_pending = false;
            program(r, progs_of({ 2, 60 }, 7));
            CHECK(!vc20_media_pending(&r.c));
            r.io.delay_ms(5100);
            size_t w = r.fs.write_sizes.size(), sv = r.fs.save_sizes.size();
            ops_call(&r.c, "vc20.service", 0, 0, &res);
            r.io.delay_ms(300);
            ops_call(&r.c, "vc20.service", 0, 0, &res);
            CHECK(r.c.notice_pending && strstr(r.c.notice, "read only") != 0);
            CHECK(r.fs.write_sizes.size() == w && r.fs.save_sizes.size() == sv);
            CHECK_EQ(ops_call(&r.c, "media.flush_for_core", 0, 0, &res), OPE_OK);
            r.fs.read_only = false;
            CHECK_EQ(vc20_desc.mount_slots->eject(&r.c, 1, msg, sizeof(msg)), 0);
            CHECK(r.fs.files[lower(im.path)] == im.file && !r.fs.has(jpath_of(im)));
            drop(u);
        }
    }

    // ---- S12: a full card, a card that fails: a message, the image unchanged, no journal left; the change is kept and written when the card is right
    {
        Run u = new_run(0, false);
        Rig &r = *u.r;
        const Img im = make_raw("fe3r", 5, 0x80000, 0x80000, 51);
        r.fs.put(im.path, im.file);
        CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0);
        std::vector<Prog> pr = progs_of({ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, 9);
        program(r, pr);
        r.fs.free_space = 20000;                                                          // 11 pieces need 45 KB
        CHECK_EQ(vc20_media_flush(&r.c, msg, sizeof(msg)), 1);
        CHECK(strstr(msg, "Not enough space") && strstr(msg, "not changed"));
        CHECK(r.fs.files[lower(im.path)] == im.file && !r.fs.has(jpath_of(im)));
        r.fs.free_space = 1ull << 40;
        for (int budget = 0; budget < 30; budget += 3) {                                  // a card that stops taking writes: journal, then image
            r.fs.mut_budget = budget;
            r.fs.budget_mode = 0;
            int rc = vc20_media_flush(&r.c, msg, sizeof(msg));
            if (!rc) break;
            CHECK(strlen(msg) > 20);
            if (budget < 14) CHECK(r.fs.files[lower(im.path)] == im.file);                  // while the journal is not complete the image is as it was
        }
        r.fs.mut_budget = -1;
        r.c.notice_pending = false;
        CHECK_EQ(vc20_media_flush(&r.c, msg, sizeof(msg)), 0);
        CHECK(r.fs.files[lower(im.path)] == after(im, im.file, pr));
        CHECK(!r.fs.has(jpath_of(im)));
        drop(u);
    }

    // ---- S12: the machine programs flash the image file has no place for (a Final Expansion image of 20 KB, the rest of the 512 KB is erased flash): said once, nothing written
    {
        Run u = new_run(0, false);
        Rig &r = *u.r;
        const Img im = make_raw("fe3_20k", 5, 20480, 0x80000, 26);
        r.fs.put(im.path, im.file);
        CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0);
        program(r, progs_of({ 20, 100 }, 1));
        int w0 = r.fs.writes;
        CHECK_EQ(vc20_media_flush(&r.c, msg, sizeof(msg)), 0);
        CHECK(r.c.notice_pending && strstr(r.c.notice, "outside") != 0);
        CHECK(r.fs.files[lower(im.path)] == im.file && !r.fs.has(jpath_of(im)) && r.fs.writes == w0);
        drop(u);
    }

    // ---- S12 write-back: the proof. The power goes at the n-th operation, for every n, in the four ways; after the next insert the image is old or new and the machine has that state
    {
        struct Case { Img im; std::vector<uint32_t> pieces; };
        Case cases[] = {
            { make_raw("fe3r", 5, 0x80000, 0x80000, 61), { 0, 1, 5, 9, 33, 64, 100, 127 } },
            { make_crt("fe3", 5, 64, 62, true), { 0, 1, 2, 5, 9, 33, 64, 100, 126, 127 } },
            { make_raw("fe3r", 5, 0x80000, 0x80000, 63), {} },                              // 70 pieces: the journal is long
            { make_crt("fe3", 5, 64, 64), {} },
            { make_raw("fe3_20k", 5, 20480, 0x80000, 65), { 3, 5, 7 } },                   // a file that is smaller than the flash
            { make_crt("um8", 4, 1024, 66), { 0, 1, 1023, 2047 } },                         // the large images: 8 MB through 1024 packets, 4 MB raw
            { make_raw("vfpr", 3, 0x400000, 0x400000, 67), { 0, 513, 1023 } },
        };
        for (uint32_t p = 0; p < 70; p++) { cases[2].pieces.push_back(p * 1 + 20 > 127 ? p : p + 20); cases[3].pieces.push_back(p + 3); }
        static const char *pol_name[] = { "lost", "kept", "every second", "kept, last torn" };
        std::map<std::string, int> tab[4];           // phase -> count, per result (old, new, mix, and "image not the file")
        std::map<std::string, int> phases;
        int total = 0, bad = 0, mix = 0;
        for (Case &cs : cases) {
            Img &im = cs.im;
            FileMap base;
            base[lower(im.path)] = im.file;
            std::vector<Prog> pr = progs_of(cs.pieces, 5);
            const Bytes old = im.file, nw = after(im, old, pr);
            const Bytes fold = flash_of(im, old), fnew = flash_of(im, nw);
            // the run without a cut: the operations, and the new state
            int nops = 0, jsync = -1;
            std::vector<std::string> trace;
            {
                Run u = new_run(&base, true);
                CHECK_EQ(insert(*u.r, im, msg, sizeof(msg)), 0);
                program(*u.r, pr);
                u.cf->jkey = lower(jpath_of(im));
                u.cf->ikey = lower(im.path);
                u.cf->arm(-1, 0);
                CHECK_EQ(vc20_media_flush(&u.r->c, msg, sizeof(msg)), 0);
                CHECK(files_of(u).at(lower(im.path)) == nw);
                nops = u.cf->n;
                trace = u.cf->trace;
                drop(u);
            }
            for (int i = 0; i < nops; i++) if (trace[(size_t)i] == "journal:sync") jsync = i + 1;
            CHECK(jsync > 0);
            trace.push_back("end of the run");                                              // the last cut: the power goes right after the write-back returned
            for (int n = 1; n <= nops + 1; n++) {
                for (int pol = 0; pol < 4; pol++) {
                    Run u = new_run(&base, true);
                    CHECK_EQ(insert(*u.r, im, msg, sizeof(msg)), 0);
                    program(*u.r, pr);
                    u.cf->jkey = lower(jpath_of(im));
                    u.cf->ikey = lower(im.path);
                    u.cf->arm(n, pol);
                    int rc = vc20_media_flush(&u.r->c, msg, sizeof(msg));
                    if (n == nops + 1) u.cf->crash_now();
                    CHECK(rc == 1 || trace[(size_t)n - 1] == "journal:remove" || n == nops + 1);   // the cut is seen (a remove that does not happen cannot be)
                    FileMap crash = u.cf->crash;
                    drop(u);
                    // the next start: insert the same file
                    Run b = new_run(&crash, false);
                    int irc = insert(*b.r, im, msg, sizeof(msg));
                    const Bytes &got = files_of(b).at(lower(im.path));
                    int st = state_of(got, old, nw);
                    bool ok = irc == 0 && st != 2;
                    Bytes view(im.flash);
                    b.r->io.ddr_read(0, view.data(), im.flash);
                    ok = ok && view == (st == 0 ? fold : fnew);                              // the machine sees the state the file has
                    ok = ok && !b.r->fs.has(jpath_of(im));
                    if (n > jsync) ok = ok && st == 1;                                       // the journal was complete and on the card: the changes come
                    // it was not: the image is as it was; but the cut footer, when the card kept it though it was not synced, makes the journal complete
                    if (n < jsync) ok = ok && (st == 0 || (n == jsync - 1 && pol == 1 && st == 1));
                    total++;
                    if (!ok) {
                        bad++;
                        printf("FAIL cut %d (%s) policy %d (%s): rc %d, state %d\n", n, trace[(size_t)n - 1].c_str(), pol, pol_name[pol], irc, st);
                        g_fails++;
                    }
                    tab[st == 2 ? 2 : st][trace[(size_t)n - 1]]++;
                    mix += st == 2;
                    phases[trace[(size_t)n - 1]]++;
                    drop(b);
                }
            }
            printf("  %-8s %s %3d pieces: %d operations, cut at each, four ways\n", im.name, im.crt ? ".crt" : "raw ", (int)cs.pieces.size(), nops);
        }
        printf("  proof: %d cuts, %d not as required\n  phase (operation)       cuts   old   new   mix\n", total, bad);
        for (auto &kv : phases) printf("  %-22s %5d %5d %5d %5d\n", kv.first.c_str(), kv.second, tab[0][kv.first], tab[1][kv.first], tab[2][kv.first]);
        CHECK_EQ(bad, 0);
        CHECK_EQ(mix, 0);
    }

    // ---- S12: the power goes again while the next insert applies the journal: it is applied the time after, never a mix
    {
        Img im = make_crt("fe3", 5, 64, 71);
        FileMap base;
        base[lower(im.path)] = im.file;
        std::vector<uint32_t> pcs;
        for (uint32_t p = 0; p < 20; p++) pcs.push_back(p * 6);
        std::vector<Prog> pr = progs_of(pcs, 3);
        const Bytes old = im.file, nw = after(im, old, pr);
        // the first cut: the journal is complete and on the card (after its sync), the image is as it was
        int jsync = 0;
        FileMap first;
        {
            Run u = new_run(&base, true);
            insert(*u.r, im, msg, sizeof(msg));
            program(*u.r, pr);
            u.cf->jkey = lower(jpath_of(im));
            u.cf->ikey = lower(im.path);
            u.cf->arm(-1, 0);
            vc20_media_flush(&u.r->c, msg, sizeof(msg));
            for (size_t i = 0; i < u.cf->trace.size(); i++) if (u.cf->trace[i] == "journal:sync") jsync = (int)i + 1;
            drop(u);
            Run v = new_run(&base, true);
            insert(*v.r, im, msg, sizeof(msg));
            program(*v.r, pr);
            v.cf->jkey = lower(jpath_of(im));
            v.cf->ikey = lower(im.path);
            v.cf->arm(jsync + 1, 0);
            vc20_media_flush(&v.r->c, msg, sizeof(msg));
            first = v.cf->crash;
            drop(v);
        }
        CHECK(first.count(lower(jpath_of(im))) && first[lower(im.path)] == old);
        int ops2 = 0, bad = 0;
        {
            Run u = new_run(&first, true);
            u.cf->jkey = lower(jpath_of(im));
            u.cf->ikey = lower(im.path);
            u.cf->arm(-1, 0);
            CHECK_EQ(insert(*u.r, im, msg, sizeof(msg)), 0);
            CHECK(files_of(u).at(lower(im.path)) == nw);
            ops2 = u.cf->n;
            drop(u);
        }
        CHECK(ops2 > 20);
        for (int n = 1; n <= ops2; n++) {
            for (int pol = 0; pol < 4; pol++) {
                Run u = new_run(&first, true);
                u.cf->jkey = lower(jpath_of(im));
                u.cf->ikey = lower(im.path);
                u.cf->arm(n, pol);
                int rc = insert(*u.r, im, msg, sizeof(msg));
                bool last = u.cf->trace.size() >= (size_t)n && u.cf->trace[(size_t)n - 1] == "journal:remove";
                CHECK(rc == 1 || last);                                                     // the insert says it did not work (a remove that does not happen cannot be seen)
                if (rc == 1) CHECK(strstr(msg, "could not be written") != 0 || strstr(msg, "Cannot") != 0 || strstr(msg, "could not be read") != 0);
                FileMap crash = u.cf->crash;
                drop(u);
                Run b = new_run(&crash, false);
                CHECK_EQ(insert(*b.r, im, msg, sizeof(msg)), 0);
                bool ok = files_of(b).at(lower(im.path)) == nw && !b.r->fs.has(jpath_of(im));
                Bytes view(im.flash);
                b.r->io.ddr_read(0, view.data(), im.flash);
                ok = ok && view == flash_of(im, nw);
                if (!ok) { bad++; printf("FAIL second cut %d policy %d\n", n, pol); }
                drop(b);
            }
        }
        CHECK_EQ(bad, 0);
        printf("  second power cut while the journal is applied at the insert: %d operations x 4 ways, %d not as required\n", ops2, bad);
    }

    // ---- S12: "this very image": a journal of another file of the same name, also when part of its pieces are in the image already, is removed and the image is not touched
    {
        Img im = make_raw("fe3r", 5, 0x80000, 0x80000, 81);
        std::vector<uint32_t> pcs = { 4, 5, 6, 40, 41, 100 };
        std::vector<Prog> pr = progs_of(pcs, 3);
        const Bytes old = im.file, nw = after(im, old, pr);
        // the journal of this image, complete and on the card, the image as it was: the power went right after the sync of the journal
        FileMap base;
        base[lower(im.path)] = old;
        int jsync = 0;
        flush_run(im, base, pr, -1, 0, 0, &jsync);
        Bytes jn = flush_run(im, base, pr, jsync + 1, 0, 0, 0)[lower(jpath_of(im))];
        CHECK_EQ(jn.size(), (size_t)FL_JN_SIZE(pcs.size()));
        Bytes part = old;                                                                    // three of the six records applied
        for (int k = 0; k < 3; k++) memcpy(&part[pcs[(size_t)k] * 4096], &nw[pcs[(size_t)k] * 4096], 4096);
        struct Foreign { const char *what; Bytes file; bool applied; } cases[] = {
            { "this image", old, true },
            { "this image, part applied", part, true },
            { "another size", Bytes(old.begin(), old.end() - 4096), false },
            { "differs outside the journal's pieces", [&] { Bytes v = old; v[1000] ^= 1; return v; }(), false },
            { "differs outside, part applied", [&] { Bytes v = part; v[0x70000] ^= 0x80; return v; }(), false },
            { "differs in the last byte", [&] { Bytes v = old; v.back() ^= 1; return v; }(), false },
            { "another image of the same size", cimg(0x80000, 999), false },
        };
        for (auto &fc : cases) {
            Run u = new_run(0, false);
            u.r->fs.put(im.path, fc.file);
            u.r->fs.put(jpath_of(im), jn);
            int rc = insert(*u.r, im, msg, sizeof(msg));
            bool good = (rc == 0);
            good = good && (fc.applied ? u.r->fs.files[lower(im.path)] == nw : u.r->fs.files[lower(im.path)] == fc.file);
            good = good && !u.r->fs.has(jpath_of(im));
            if (!good) printf("FAIL journal against %s\n", fc.what);
            CHECK(good);
            if (!fc.applied) CHECK(u.r->c.notice_pending && strstr(u.r->c.notice, "another file") != 0);
            drop(u);
        }
        // a journal that is not complete or not right: removed, the image not touched
        struct Broken { const char *what; Bytes j; } br[] = {
            { "footer cut off", Bytes(jn.begin(), jn.end() - 5) },
            { "no footer", Bytes(jn.begin(), jn.end() - 12) },
            { "footer magic", [&] { Bytes v = jn; v[v.size() - 12] = 'X'; return v; }() },
            { "footer count", [&] { Bytes v = jn; v[v.size() - 8] ^= 1; return v; }() },
            { "CRC of the footer", [&] { Bytes v = jn; v[v.size() - 3] ^= 1; return v; }() },
            { "a data byte", [&] { Bytes v = jn; v[64 + 4 + 100] ^= 1; return v; }() },
            { "a piece number", [&] { Bytes v = jn; v[64] ^= 4; return v; }() },
            { "header", [&] { Bytes v = jn; v[3] = 'Q'; return v; }() },
            { "only the header", Bytes(jn.begin(), jn.begin() + 64) },
            { "empty", Bytes() },
        };
        for (auto &b : br) {
            Run u = new_run(0, false);
            u.r->fs.put(im.path, old);
            u.r->fs.put(jpath_of(im), b.j);
            int rc = insert(*u.r, im, msg, sizeof(msg));
            bool good = rc == 0 && u.r->fs.files[lower(im.path)] == old && !u.r->fs.has(jpath_of(im));
            if (!good) printf("FAIL broken journal: %s\n", b.what);
            CHECK(good);
            drop(u);
        }
        // read only: the journal waits on the card, the image is as it is
        {
            Run u = new_run(0, false);
            u.r->fs.put(im.path, old);
            u.r->fs.put(jpath_of(im), jn);
            CHECK_EQ(vc20_desc.mount_slots->mount(&u.r->c, 1, ("form105 ro " + im.path).c_str(), msg, sizeof(msg)), 0);
            CHECK(u.r->fs.files[lower(im.path)] == old && u.r->fs.has(jpath_of(im)));
            CHECK(strstr(u.r->c.notice, "write access") != 0);
            drop(u);
        }
    }

    // ---- S12: the time of a full write at 0.4 MB/s, and what a person sees: the menu is served between slices
    {
        Run u = new_run(0, false);
        Rig &r = *u.r;
        const Img im = make_raw("um8r", 4, 0x800000, 0x800000, 91);
        r.fs.put(im.path, im.file);
        CHECK_EQ(insert(r, im, msg, sizeof(msg)), 0);
        std::vector<uint32_t> all;
        for (uint32_t p = 0; p < 2048; p++) all.push_back(p);
        std::vector<Prog> pr = progs_of(all, 1);
        r.fs.write_ms = 80;                                                                  // 32 KiB in 80 ms: 0.4 MB/s
        r.fs.tick = [](void *a, uint32_t us) { ((Vc20Io *)a)->advance(us); };
        r.fs.tick_arg = &r.io;
        program(r, pr);
        r.io.delay_ms(300);
        ops_call(&r.c, "vc20.service", 0, 0, &res);
        r.io.delay_ms(5100);
        uint64_t t0 = r.io.us, longest = 0;
        int calls = 0;
        while (vc20_media_pending(&r.c) && calls < 5000) {
            uint64_t a = r.io.us;
            ops_call(&r.c, "vc20.service", 0, 0, &res);
            longest = std::max(longest, r.io.us - a);
            calls++;
        }
        double total = (double)(r.io.us - t0) / 1e6;
        printf("  full write of 8 MB (2048 pieces) at 0.4 MB/s: %.1f s in %d calls of the service, the longest call %.0f ms\n", total, calls, (double)longest / 1000.0);
        CHECK(!vc20_media_pending(&r.c));
        CHECK(r.fs.files[lower(im.path)] == after(im, im.file, pr));
        CHECK(total > 38 && total < 46);                                                    // the journal and the image: 2 x 8 MB (+ 8 KB of records' numbers)
        CHECK(longest <= 100000);
        drop(u);
    }
    DONE("test_vc20_flash");
}
