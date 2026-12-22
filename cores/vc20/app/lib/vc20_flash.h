// T350 S11-S13: the write-back of the flash cartridges (Final Expansion 3, Vic Flash Plugin, UltiMem). What the machine programs into the flash chip lands in the DDR2 window; the gateware
// marks every 4 KB piece it changed (rtl/trx/vc20_dirty.vhd, CART_DIRTY_*). This file takes the marked pieces and puts them into the image file so that a cut of the power leaves the
// image as it was or as it will be, never a mix:
//
//   1. the marked pieces (test and clear, one register command each) are the work: a bitmap of 2048 bits, no piece is held in memory;
//   2. a redo journal "<image name>.fjn" in the core's saves folder is written: header, one record per piece (number + 4 KB), footer (count + CRC of all before it); synced, read back;
//   3. the pieces go from the journal into the image file in place (raw offset, or through the CHIP positions of a .crt); synced;
//   4. the journal is removed.
//
// At the insert of an image a complete journal that belongs to it is applied (all records again: writing a piece twice is the same as once) and removed; any other is removed without
// touching the image. The journal belongs to an image when its size, its type, the frame of a .crt (header and CHIP headers) and the CRC of every piece of the image that the journal does
// NOT carry are the same as the journal says (the "identity"). Those pieces are never written by an apply, so the identity holds in every cut, also when part of the records is in the
// image already. The pieces the journal carries are the machine's own change; a file that differs from the original only there is the same cartridge in another state of its flash.
#ifndef VC20_FLASH_H
#define VC20_FLASH_H

#include "ctx.h"
#include "fsif.h"

#define FL_PIECE 4096u                       // the unit of the gateware's change map
#define FL_MAX_PIECES 2048u                  // 8 MB
#define FL_SLICE 8u                          // pieces per call of the service (32 KB, about 80 ms at 0.4 MB/s)
#define FL_QUIET_MS 5000u                    // after the last change
#define FL_MAX_CHIPS 1024u                   // CHIP packets of 8 KB of the largest image that has them (8 MB)

// Where the pieces of the flash are in the image file, and the CRC of each as the file holds it now.
struct FlashImg {
    bool on;
    bool crt;
    uint8_t type;                            // VICE's .crt number
    uint32_t pieces;                         // 4 KB pieces of the flash (512 KB: 128, 4 MB: 1024, 8 MB: 2048)
    uint64_t file_size;
    uint32_t raw_off;                        // raw file: the flash offset of its first byte (Final Expansion: a file below 32 KB sits at the end of the first 32 KB)
    uint32_t nchips;                         // .crt: packets CHIP of 8 KB
    uint32_t frame_crc;                      // .crt: header and CHIP headers
    uint32_t chip_at[FL_MAX_CHIPS];          // .crt: where the data of each packet is in the file
    uint32_t piece_crc[FL_MAX_PIECES];       // CRC32 of each piece that is in the file (flash view)
};

uint32_t fl_crc32(uint32_t crc, const void *p, uint32_t n);
FlashImg *fl_next();                         // the image that is being planned (not yet in the slot)
bool fl_piece_pos(const FlashImg &im, uint32_t piece, uint64_t *off);      // where the piece is in the file; false: the file has no such piece
void fl_note_load(FlashImg &im, uint32_t flash_off, const uint8_t *data, uint32_t n);   // the flash view of what was put into the DDR2: the CRC of each piece the file has

// The insert: a journal for the image that is about to be put in (fl_next()). `ro`: the person inserts it read only. Sets *ro_out when the image cannot be written (a read only file or
// card). 0, or 1 and the reason: the insert must not go on (the changes are on the card and the image could not take them).
int fl_insert_recover(CoreCtx *c, const char *image, bool ro, bool *ro_out, char *msg, int msglen);
void fl_commit(CoreCtx *c, const char *image, bool ro);   // fl_next() is now in the slot
void fl_forget();                                         // the slot is empty

// The write-back of the cartridge in the slot. fl_flush: all of it, now (before reset, eject, restart, leaving); 0, or 1 and the reason. fl_poll: one slice of work (and the quiet time).
int fl_flush(CoreCtx *c, char *msg, int msglen);
bool fl_pending(CoreCtx *c);
void fl_poll(CoreCtx *c);
bool fl_active();                                         // a flash cartridge is in the slot

// The size of a journal of `n` pieces, and the group of the names: tests and the documents.
#define FL_JN_HEAD 64u
#define FL_JN_REC (4u + FL_PIECE)
#define FL_JN_FOOT 12u
#define FL_JN_SIZE(n) (FL_JN_HEAD + (uint64_t)(n) * FL_JN_REC + FL_JN_FOOT)
bool fl_journal_path(CoreCtx *c, const char *image, char *out, int n);

#endif
