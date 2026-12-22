// T350 S12: the write-back of the flash cartridges. The design and the argument for every cut of the power are in vc20_flash.h.
#include "vc20_flash.h"
#include "vc20_regs.h"
#include "corefolder.h"
#include "engines.h"
#include <stdio.h>
#include <string.h>

// ---- CRC32 (the zlib one) ------------------------------------------------------------------------------------------------------------------------------------
uint32_t fl_crc32(uint32_t crc, const void *p, uint32_t n)
{
    static uint32_t tab[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) {
                v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            }
            tab[i] = v;
        }
        made = true;
    }
    const uint8_t *b = (const uint8_t *)p;
    crc = ~crc;
    while (n--) {
        crc = tab[(crc ^ *b++) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// ---- the images -----------------------------------------------------------------------------------------------------------------------------------------------
static FlashImg g_img[2];                    // the one in the slot and the one being planned (fl_commit swaps)
static int g_cur = 0;
FlashImg *fl_next() { return &g_img[1 - g_cur]; }
static FlashImg &cur() { return g_img[g_cur]; }
bool fl_active() { return cur().on; }

bool fl_piece_pos(const FlashImg &im, uint32_t p, uint64_t *off)
{
    if (p >= im.pieces) {
        return false;
    }
    uint64_t f = (uint64_t)p * FL_PIECE;
    if (im.crt) {
        uint32_t chip = p >> 1;
        if (chip >= im.nchips) {
            return false;
        }
        *off = (uint64_t)im.chip_at[chip] + (p & 1) * FL_PIECE;
        return true;
    }
    if (f < im.raw_off || f + FL_PIECE > (uint64_t)im.raw_off + im.file_size) {
        return false;
    }
    *off = f - im.raw_off;
    return true;
}

void fl_note_load(FlashImg &im, uint32_t flash_off, const uint8_t *data, uint32_t n)
{
    for (uint32_t o = 0; o + FL_PIECE <= n; o += FL_PIECE) {
        uint32_t p = (flash_off + o) / FL_PIECE;
        uint64_t pos;
        if (p < im.pieces && fl_piece_pos(im, p, &pos)) {
            im.piece_crc[p] = fl_crc32(0, data + o, FL_PIECE);
        }
    }
}

// ---- the state of the write-back --------------------------------------------------------------------------------------------------------------------------------
enum { FP_IDLE = 0, FP_SCAN, FP_JWRITE, FP_JFOOT, FP_JVERIFY, FP_APPLY, FP_REMOVE };
struct Wb {
    int phase;
    uint8_t pend[FL_MAX_PIECES / 8];         // pieces taken from the gateware and not yet in the image
    uint32_t npend;
    uint32_t cursor;                         // scan: the next piece; journal write: the next piece to write
    uint32_t rec, nrec;                      // journal records done, in the journal
    uint32_t crc;                            // running CRC of the journal
    uint64_t jpos;
    bool ro, ro_told, outside_told, fail_told, armed, jn_open, saving;
    uint32_t last_ms, check_ms, retry_ms;
    char jpath[FS_PATH_MAX], ipath[FS_PATH_MAX];
};
static Wb g_wb;
static uint8_t g_rec[FL_JN_REC];             // a journal record
static uint8_t g_pa[FL_PIECE];               // a piece

static bool bit_get(const uint8_t *m, uint32_t i) { return (m[i >> 3] >> (i & 7)) & 1; }
static void bit_set(uint8_t *m, uint32_t i) { m[i >> 3] = (uint8_t)(m[i >> 3] | (1u << (i & 7))); }

static void fl_tell(CoreCtx *c, const char *text)
{
    snprintf(c->notice, sizeof(c->notice), "%s", text);
    c->notice_pending = true;
    printf("[vc20] %s\n", text);
}

static const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// <core folder>/saves/<image name>.fjn; with no core folder beside the image
bool fl_journal_path(CoreCtx *c, const char *image, char *out, int n)
{
    char file[200];
    const char *name = base_of(image);
    if (strlen(name) + 5 > sizeof(file)) {
        return false;
    }
    snprintf(file, sizeof(file), "%s.fjn", name);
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

struct FlGuard {
    CoreFs *fs;
    CoreFile *f;
    FlGuard(CoreFs *s, CoreFile *x) : fs(s), f(x) { }
    ~FlGuard()
    {
        if (f) {
            fs->close(f);
        }
    }
};

// ---- the gateware's change map ----------------------------------------------------------------------------------------------------------------------------------
// 1: the piece was marked (and is not any more), 0: it was not, -1: the gateware does not answer
static int hw_take(CoreCtx *c, uint32_t piece)
{
    CoreIo *io = c->io;
    io->wr(VC20_CART_DIRTY_IDX, (uint8_t)(piece & 0xFF));
    io->wr(VC20_CART_DIRTY_IDX + 1, (uint8_t)(piece >> 8));
    io->wr(VC20_CART_DIRTY_CMD, 1);
    for (int i = 0; i < 2000; i++) {
        uint8_t r = io->rd(VC20_CART_DIRTY_CMD);
        if (!(r & 4)) {
            return r & 1;
        }
        io->delay_us(2);
    }
    return -1;
}
static uint8_t hw_state(CoreCtx *c) { return c->io->rd(VC20_CART_DIRTY_CMD); }
static void hw_clear_any(CoreCtx *c) { c->io->wr(VC20_CART_DIRTY_CMD, 2); }

// ---- the identity -------------------------------------------------------------------------------------------------------------------------------------------------
static uint32_t ident_start(const FlashImg &im)
{
    uint8_t b[13];
    put32(b, (uint32_t)im.file_size);
    put32(b + 4, (uint32_t)(im.file_size >> 32));
    b[8] = im.type;
    put32(b + 9, im.frame_crc);
    return fl_crc32(0, b, sizeof(b));
}
static uint32_t ident_fold(uint32_t id, uint32_t piece_crc)
{
    uint8_t b[4];
    put32(b, piece_crc);
    return fl_crc32(id, b, 4);
}
// from the table: the pieces the file has and the journal does not carry
static uint32_t ident_table(const FlashImg &im, const uint8_t *jset)
{
    uint32_t id = ident_start(im);
    for (uint32_t p = 0; p < im.pieces; p++) {
        uint64_t pos;
        if (!bit_get(jset, p) && fl_piece_pos(im, p, &pos)) {
            id = ident_fold(id, im.piece_crc[p]);
        }
    }
    return id;
}
// from the file: -1 when it cannot be read
static int ident_file(CoreCtx *c, const FlashImg &im, const char *image, const uint8_t *jset, uint32_t *out)
{
    FlGuard g(c->fs, c->fs->open(image, false));
    if (!g.f) {
        return -1;
    }
    uint32_t id = ident_start(im);
    for (uint32_t p = 0; p < im.pieces; p++) {
        uint64_t pos;
        if (bit_get(jset, p) || !fl_piece_pos(im, p, &pos)) {
            continue;
        }
        if (!g.f->read(pos, g_pa, FL_PIECE)) {
            return -1;
        }
        id = ident_fold(id, fl_crc32(0, g_pa, FL_PIECE));
    }
    *out = id;
    return 0;
}

// ---- the journal ----------------------------------------------------------------------------------------------------------------------------------------------------
struct JnHead {
    uint32_t type, count, pieces, ident, frame;
    uint64_t size;
};
static void head_make(uint8_t *h, const FlashImg &im, uint32_t count, uint32_t ident)
{
    memset(h, 0, FL_JN_HEAD);
    memcpy(h, "VC20FJN1", 8);
    put32(h + 8, 1);
    put32(h + 12, im.type);
    put32(h + 16, (uint32_t)im.file_size);
    put32(h + 20, (uint32_t)(im.file_size >> 32));
    put32(h + 24, im.pieces);
    put32(h + 28, count);
    put32(h + 32, ident);
    put32(h + 36, im.frame_crc);
}
static bool head_read(const uint8_t *h, JnHead *o)
{
    if (memcmp(h, "VC20FJN1", 8) || get32(h + 8) != 1) {
        return false;
    }
    o->type = get32(h + 12);
    o->size = (uint64_t)get32(h + 16) | (uint64_t)get32(h + 20) << 32;
    o->pieces = get32(h + 24);
    o->count = get32(h + 28);
    o->ident = get32(h + 32);
    o->frame = get32(h + 36);
    return true;
}

// Reads the journal's records from `*rec` on, at most `max`: the CRC runs on, `jset` gets the pieces. 0 ok, 1 a record that is not one of this image's, -1 cannot read.
static int jn_scan(CoreFile *f, const FlashImg &im, uint32_t count, uint32_t max, uint32_t *rec, uint32_t *crc, uint8_t *jset)
{
    for (uint32_t i = 0; i < max && *rec < count; i++, (*rec)++) {
        if (!f->read(FL_JN_HEAD + (uint64_t)*rec * FL_JN_REC, g_rec, FL_JN_REC)) {
            return -1;
        }
        *crc = fl_crc32(*crc, g_rec, FL_JN_REC);
        uint32_t p = get32(g_rec);
        uint64_t pos;
        if (!fl_piece_pos(im, p, &pos)) {
            return 1;
        }
        if (jset) {
            bit_set(jset, p);
        }
    }
    return 0;
}

// The footer against the journal: its size, its magic, its count, its CRC. 0 complete, 1 not a complete journal of this image (a cut while it was written, or another file).
static int jn_footer(CoreFile *f, const JnHead &h, uint32_t crc)
{
    uint8_t ft[FL_JN_FOOT];
    if (f->size() != FL_JN_SIZE(h.count)) {
        return 1;
    }
    if (!f->read(FL_JN_HEAD + (uint64_t)h.count * FL_JN_REC, ft, sizeof(ft))) {
        return -1;
    }
    if (memcmp(ft, "JEND", 4) || get32(ft + 4) != h.count) {
        return 1;
    }
    if (crc != get32(ft + 8)) {
        return 1;
    }
    return 0;
}

// The whole journal of the image `im`: 0 complete (h, jset filled), 1 not complete or not of this kind, -1 io error
static int jn_validate(CoreCtx *c, const char *jpath, const FlashImg &im, JnHead *h, uint8_t *jset)
{
    FlGuard g(c->fs, c->fs->open(jpath, false));
    if (!g.f) {
        return -1;
    }
    uint8_t hd[FL_JN_HEAD];
    if (g.f->size() < FL_JN_HEAD + FL_JN_FOOT) {
        return 1;
    }
    if (!g.f->read(0, hd, sizeof(hd))) {
        return -1;
    }
    if (!head_read(hd, h) || h->count == 0 || h->count > FL_MAX_PIECES) {
        return 1;
    }
    uint32_t rec = 0, crc = fl_crc32(0, hd, sizeof(hd));
    memset(jset, 0, FL_MAX_PIECES / 8);
    if (g.f->size() != FL_JN_SIZE(h->count)) {
        return 1;
    }
    int rc = jn_scan(g.f, im, h->count, h->count, &rec, &crc, jset);
    if (rc) {
        return rc;
    }
    return jn_footer(g.f, *h, crc);
}

// ---- apply: the records of a complete journal into the image file ------------------------------------------------------------------------------------------------
// One slice: `FL_SLICE` records from g_wb.rec. 0 more, 1 done (synced), -1 failed
static int apply_slice(CoreCtx *c, FlashImg &im, const char *jpath, const char *image, uint32_t count, uint32_t *rec, bool *io_err)
{
    FlGuard j(c->fs, c->fs->open(jpath, false));
    FlGuard t(c->fs, c->fs->open(image, true));
    *io_err = true;
    if (!j.f || !t.f || !t.f->writable()) {
        return -1;
    }
    for (uint32_t i = 0; i < FL_SLICE && *rec < count; i++, (*rec)++) {
        if (!j.f->read(FL_JN_HEAD + (uint64_t)*rec * FL_JN_REC, g_rec, FL_JN_REC)) {
            return -1;
        }
        uint32_t p = get32(g_rec);
        uint64_t pos;
        if (!fl_piece_pos(im, p, &pos) || !t.f->write(pos, g_rec + 4, FL_PIECE)) {
            return -1;
        }
        im.piece_crc[p] = fl_crc32(0, g_rec + 4, FL_PIECE);
    }
    if (*rec >= count && !t.f->sync()) {
        return -1;
    }
    *io_err = false;
    return *rec >= count ? 1 : 0;
}

// A complete journal of this image: apply it, then remove it. 0 done, 1 failed (msg)
static int jn_apply_all(CoreCtx *c, FlashImg &im, const char *jpath, const char *image, uint32_t count, char *msg, int msglen)
{
    uint32_t rec = 0;
    int rc;
    bool err;
    while ((rc = apply_slice(c, im, jpath, image, count, &rec, &err)) == 0) {
    }
    if (rc < 0) {
        snprintf(msg, (size_t)msglen, "The changes saved for this cartridge could not be written into %s. Remove the write protection or free some space, then insert it again.", base_of(image));
        return 1;
    }
    c->fs->remove(jpath);
    return 0;
}

// ---- the insert ----------------------------------------------------------------------------------------------------------------------------------------------------------
int fl_insert_recover(CoreCtx *c, const char *image, bool ro, bool *ro_out, char *msg, int msglen)
{
    FlashImg &im = *fl_next();
    char jpath[FS_PATH_MAX];
    *ro_out = ro;
    if (!ro) {
        CoreFile *f = c->fs->open(image, true);
        *ro_out = !f || !f->writable();
        if (f) {
            c->fs->close(f);
        }
    }
    if (!fl_journal_path(c, image, jpath, sizeof(jpath))) {
        if (!*ro_out) {
            fl_tell(c, "The name of this cartridge is too long for a save file. Changes made by the machine are not saved.");
            *ro_out = true;
        }
        return 0;
    }
    uint64_t sz = 0;
    bool dir = false;
    if (!c->fs->stat(jpath, &sz, &dir) || dir) {
        return 0;
    }
    static uint8_t jset[FL_MAX_PIECES / 8];
    JnHead h;
    int rc = jn_validate(c, jpath, im, &h, jset);
    if (rc < 0) {
        snprintf(msg, (size_t)msglen, "The changes saved for this cartridge could not be read from %s. Is the card still there?", jpath);
        return 1;
    }
    if (rc > 0) {                                                           // never complete: the image was not touched for it
        c->fs->remove(jpath);
        return 0;
    }
    if (*ro_out) {                                                          // it cannot be applied now: it stays on the card
        fl_tell(c, "Changes saved for this cartridge wait on the card. Insert it with write access to put them into its image file.");
        return 0;
    }
    uint32_t id = 0;
    if (ident_file(c, im, image, jset, &id) < 0) {
        snprintf(msg, (size_t)msglen, "Cannot read %s. Is the medium still there?", image);
        return 1;
    }
    if (h.type != im.type || h.size != im.file_size || h.pieces != im.pieces || h.frame != im.frame_crc || h.ident != id) {      // identity
        c->fs->remove(jpath);
        fl_tell(c, "Changes saved for another file of this name were found on the card and discarded. This cartridge file was not changed.");
        return 0;
    }
    return jn_apply_all(c, im, jpath, image, h.count, msg, msglen);
}

void fl_commit(CoreCtx *c, const char *image, bool ro)
{
    g_cur = 1 - g_cur;
    FlashImg &im = cur();
    im.on = true;
    memset(&g_wb, 0, sizeof(g_wb));
    g_wb.ro = ro;
    snprintf(g_wb.ipath, sizeof(g_wb.ipath), "%s", image);
    if (!fl_journal_path(c, image, g_wb.jpath, sizeof(g_wb.jpath))) {
        g_wb.ro = true;
    }
    g_wb.check_ms = g_wb.last_ms = c->io->now_ms();
    hw_clear_any(c);                                                        // what the load did is not a change of the machine
}

void fl_forget()
{
    cur().on = false;
    memset(&g_wb, 0, sizeof(g_wb));
}

// ---- the service ------------------------------------------------------------------------------------------------------------------------------------------------------
static void saving_on(CoreCtx *c)
{
    if (!g_wb.saving && c->saving) {
        g_wb.saving = true;
        if (c->saving_depth++ == 0) {
            c->saving(c, true);
        }
    }
}
static void saving_off(CoreCtx *c)
{
    if (g_wb.saving) {
        g_wb.saving = false;
        if (c->saving && --c->saving_depth == 0) {
            c->saving(c, false);
        }
    }
}

// a step failed: what the person is told, and what is kept
static int wb_fail(CoreCtx *c, const char *text, char *msg, int msglen, bool journal_to_drop)
{
    if (journal_to_drop) {
        c->fs->remove(g_wb.jpath);                                         // an incomplete journal is nothing, the image has not been touched
    }
    if (msg) {
        snprintf(msg, (size_t)msglen, "%s", text);
    }
    if (!g_wb.fail_told) {
        g_wb.fail_told = true;
        fl_tell(c, text);
    }
    g_wb.phase = FP_IDLE;
    g_wb.retry_ms = c->io->now_ms() + 30000;
    saving_off(c);
    return -1;
}

static bool next_pend(uint32_t from, uint32_t *p)
{
    for (uint32_t i = from; i < cur().pieces; i++) {
        if (bit_get(g_wb.pend, i)) {
            *p = i;
            return true;
        }
    }
    return false;
}

static int step_scan(CoreCtx *c, char *msg, int msglen)
{
    FlashImg &im = cur();
    uint32_t tested = 0, found = 0;
    for (; g_wb.cursor < im.pieces && tested < 512 && found < FL_SLICE; g_wb.cursor++, tested++) {
        int t = hw_take(c, g_wb.cursor);
        if (t < 0) {
            return wb_fail(c, "The cartridge does not answer. Its changes are not saved yet.", msg, msglen, false);
        }
        if (!t) {
            continue;
        }
        found++;
        uint64_t pos;
        if (!fl_piece_pos(im, g_wb.cursor, &pos)) {
            if (!g_wb.outside_told) {
                g_wb.outside_told = true;
                fl_tell(c, "The cartridge was programmed outside of its image file. That part is not saved.");
            }
            continue;
        }
        c->io->ddr_read(g_wb.cursor * FL_PIECE, g_pa, FL_PIECE);
        if (fl_crc32(0, g_pa, FL_PIECE) != im.piece_crc[g_wb.cursor] && !bit_get(g_wb.pend, g_wb.cursor)) {
            bit_set(g_wb.pend, g_wb.cursor);
            g_wb.npend++;
        }
    }
    if (g_wb.cursor < im.pieces) {
        return 1;
    }
    if (!g_wb.npend) {
        g_wb.phase = FP_IDLE;
        g_wb.armed = false;
        return 0;
    }
    // the journal: the room first, then its header
    uint64_t need = FL_JN_SIZE(g_wb.npend), room = 0;
    if (c->fs->free_bytes(g_wb.jpath, &room) && room < need) {
        char t[220];
        snprintf(t, sizeof(t), "Not enough space on the card to save the changes of the cartridge (%u KB needed). The image file was not changed. Free some space.", (unsigned)((need + 1023) >> 10));
        return wb_fail(c, t, msg, msglen, false);
    }
    if (c->cor_path[0]) {
        corefolder_ensure(c->fs, c->cor_path);
    }
    uint8_t hd[FL_JN_HEAD];
    head_make(hd, im, g_wb.npend, ident_table(im, g_wb.pend));
    if (!c->fs->save(g_wb.jpath, hd, sizeof(hd))) {
        return wb_fail(c, "The changes of the cartridge could not be saved. Free some space or remove the write protection of the card; the image file was not changed.", msg, msglen, true);
    }
    g_wb.nrec = g_wb.npend;
    g_wb.rec = 0;
    g_wb.cursor = 0;
    g_wb.jpos = FL_JN_HEAD;
    g_wb.crc = fl_crc32(0, hd, sizeof(hd));
    g_wb.phase = FP_JWRITE;
    saving_on(c);
    return 1;
}

static int step_jwrite(CoreCtx *c, char *msg, int msglen)
{
    static const char why[] = "The changes of the cartridge could not be saved. Free some space or remove the write protection of the card; the image file was not changed.";
    FlGuard g(c->fs, c->fs->open(g_wb.jpath, true));
    if (!g.f || !g.f->writable()) {
        return wb_fail(c, why, msg, msglen, true);
    }
    for (uint32_t i = 0; i < FL_SLICE && g_wb.rec < g_wb.nrec; i++) {
        uint32_t p;
        if (!next_pend(g_wb.cursor, &p)) {
            return wb_fail(c, why, msg, msglen, true);
        }
        put32(g_rec, p);
        c->io->ddr_read(p * FL_PIECE, g_rec + 4, FL_PIECE);
        if (!g.f->write(g_wb.jpos, g_rec, FL_JN_REC)) {
            return wb_fail(c, why, msg, msglen, true);
        }
        g_wb.crc = fl_crc32(g_wb.crc, g_rec, FL_JN_REC);
        g_wb.jpos += FL_JN_REC;
        g_wb.cursor = p + 1;
        g_wb.rec++;
    }
    if (g_wb.rec >= g_wb.nrec) {
        g_wb.phase = FP_JFOOT;
    }
    return 1;
}

static int step_jfoot(CoreCtx *c, char *msg, int msglen)
{
    FlGuard g(c->fs, c->fs->open(g_wb.jpath, true));
    uint8_t ft[FL_JN_FOOT];
    memcpy(ft, "JEND", 4);
    put32(ft + 4, g_wb.nrec);
    put32(ft + 8, g_wb.crc);
    if (!g.f || !g.f->writable() || !g.f->write(g_wb.jpos, ft, sizeof(ft)) || !g.f->sync()) {
        return wb_fail(c, "The changes of the cartridge could not be saved. Free some space or remove the write protection of the card; the image file was not changed.", msg, msglen, true);
    }
    g_wb.rec = 0;
    g_wb.crc = 0;
    g_wb.phase = FP_JVERIFY;
    return 1;
}

// the journal is read back whole before the image is touched
static int step_jverify(CoreCtx *c, char *msg, int msglen)
{
    FlGuard g(c->fs, c->fs->open(g_wb.jpath, false));
    uint8_t hd[FL_JN_HEAD];
    JnHead h;
    bool ok = g.f && g.f->read(0, hd, sizeof(hd)) && head_read(hd, &h) && h.count == g_wb.nrec;
    if (ok && g_wb.rec == 0) {
        g_wb.crc = fl_crc32(0, hd, sizeof(hd));
    }
    if (ok && jn_scan(g.f, cur(), g_wb.nrec, FL_SLICE, &g_wb.rec, &g_wb.crc, 0) != 0) {
        ok = false;
    }
    if (ok && g_wb.rec >= g_wb.nrec && jn_footer(g.f, h, g_wb.crc) != 0) {
        ok = false;
    }
    if (!ok) {
        return wb_fail(c, "The changes of the cartridge were not written to the card correctly. The image file was not changed.", msg, msglen, true);
    }
    if (g_wb.rec >= g_wb.nrec) {
        g_wb.rec = 0;
        g_wb.phase = FP_APPLY;
    }
    return 1;
}

static int step_apply(CoreCtx *c, char *msg, int msglen)
{
    bool err;
    int rc = apply_slice(c, cur(), g_wb.jpath, g_wb.ipath, g_wb.nrec, &g_wb.rec, &err);
    if (rc < 0) {
        g_wb.jn_open = true;                                                // the journal is complete: the next insert, or the next try, applies it
        return wb_fail(c, "The cartridge image could not be written. The changes stay on the card and are put into the image the next time it is inserted.", msg, msglen, false);
    }
    if (rc > 0) {
        g_wb.phase = FP_REMOVE;
    }
    return 1;
}

static int step_remove(CoreCtx *c)
{
    c->fs->remove(g_wb.jpath);                                              // not removed: the journal is complete and applied, the next insert applies it again and removes it
    memset(g_wb.pend, 0, sizeof(g_wb.pend));
    g_wb.npend = 0;
    g_wb.phase = FP_IDLE;
    g_wb.armed = false;
    g_wb.fail_told = false;
    g_wb.jn_open = false;
    saving_off(c);
    return 0;
}

// One slice. 1: more to do, 0: done, -1: failed
static int step(CoreCtx *c, char *msg, int msglen)
{
    switch (g_wb.phase) {
    case FP_SCAN: return step_scan(c, msg, msglen);
    case FP_JWRITE: return step_jwrite(c, msg, msglen);
    case FP_JFOOT: return step_jfoot(c, msg, msglen);
    case FP_JVERIFY: return step_jverify(c, msg, msglen);
    case FP_APPLY: return step_apply(c, msg, msglen);
    case FP_REMOVE: return step_remove(c);
    default: return 0;
    }
}

// A complete journal left by a failed apply: put into the image first. 0, or -1 and the reason
static int resume_journal(CoreCtx *c, char *msg, int msglen)
{
    static uint8_t jset[FL_MAX_PIECES / 8];
    JnHead h;
    char t[240];
    if (jn_validate(c, g_wb.jpath, cur(), &h, jset) != 0) {
        g_wb.jn_open = false;
        return 0;                                                           // not there or not complete: nothing of it can be applied
    }
    if (jn_apply_all(c, cur(), g_wb.jpath, g_wb.ipath, h.count, t, sizeof(t))) {
        if (msg) {
            snprintf(msg, (size_t)msglen, "%s", t);
        }
        return -1;
    }
    for (uint32_t p = 0; p < cur().pieces; p++) {                           // what the journal carried is in the image now
        if (bit_get(jset, p) && bit_get(g_wb.pend, p)) {
            g_wb.pend[p >> 3] = (uint8_t)(g_wb.pend[p >> 3] & ~(1u << (p & 7)));
            g_wb.npend--;
        }
    }
    g_wb.jn_open = false;
    return 0;
}

static void start_job(CoreCtx *c)
{
    g_wb.phase = FP_SCAN;
    g_wb.cursor = 0;
    hw_clear_any(c);                                                        // cleared first: a piece marked while the scan runs sets it again
    if (g_wb.npend) {                                                       // taken before, not written yet: the scan finds the rest, the journal gets all
        saving_on(c);
    }
}

bool fl_pending(CoreCtx *c)
{
    if (!cur().on || g_wb.ro) {
        return false;
    }
    return g_wb.phase != FP_IDLE || g_wb.npend || g_wb.jn_open || g_wb.armed || (hw_state(c) & 2);
}

int fl_flush(CoreCtx *c, char *msg, int msglen)
{
    if (!cur().on || g_wb.ro) {
        return 0;
    }
    if (g_wb.phase == FP_IDLE) {
        uint8_t r = hw_state(c);
        if (!(r & 2) && !g_wb.armed && !g_wb.npend && !g_wb.jn_open) {
            return 0;
        }
        for (int i = 0; i < 200 && (hw_state(c) & 8); i++) {                 // a flash command is running: it is given a moment to end, the machine goes on after it
            c->io->delay_ms(10);
        }
        if (g_wb.jn_open && resume_journal(c, msg, msglen)) {
            return 1;
        }
        start_job(c);
    }
    int rc;
    while ((rc = step(c, msg, msglen)) > 0) {
    }
    return rc < 0 ? 1 : 0;
}

void fl_poll(CoreCtx *c)
{
    if (!cur().on) {
        return;
    }
    uint32_t now = c->io->now_ms();
    if (g_wb.phase != FP_IDLE) {
        step(c, 0, 0);
        return;
    }
    if (now - g_wb.check_ms < 250) {
        return;
    }
    g_wb.check_ms = now;
    uint8_t r = hw_state(c);
    if (g_wb.ro) {
        if (r & 2) {
            hw_clear_any(c);
            if (!g_wb.ro_told) {
                g_wb.ro_told = true;
                fl_tell(c, "The cartridge was changed, but its image file is read only. The change is lost when the cartridge is ejected.");
            }
        }
        return;
    }
    if (r & 2) {
        hw_clear_any(c);
        g_wb.armed = true;
        g_wb.last_ms = now;
    }
    if (r & 8) {
        g_wb.last_ms = now;
    }
    if ((g_wb.armed || g_wb.npend || g_wb.jn_open) && now - g_wb.last_ms >= FL_QUIET_MS && now >= g_wb.retry_ms && !(r & 8)) {
        if (g_wb.jn_open && resume_journal(c, 0, 0)) {
            g_wb.retry_ms = now + 30000;
            return;
        }
        start_job(c);
    }
}
