// T350: the cartridge slot of the VIC-20 (cores/vc20/rtl/trx/vc20_cart.vhd): what a person inserts is a file (a .crt of VICE, a raw image, a plain ROM of 2 to 32 KB), the
// app turns it into the image in the DDR2 window (at +0) and the registers CART_TYPE, CART_MAP, CART_CTRL. A type of cartridge is one row of the table in vc20_cart.cc (VICE's .crt
// number, its name, what it reads and how it is loaded); the rows of the types the gateware does not have yet say so, and the loader of a .crt names the cartridge it found.
#ifndef VC20_CART_H
#define VC20_CART_H

#include "ctx.h"
#include "desc.h"
#include "fsif.h"
#include "ops.h"

#define CART_NV_BYTES 8192             // VICE's file of the Mega-Cart's battery memory: $0400-$0FFF at +0x0400, $9800-$9FFF at +0x1800, the rest of the file is not used by the machine

// What the slot holds now. One per core app (Vc20State); everything is zero without a cartridge.
struct CartState {
    bool in;                               // a cartridge is in the slot
    bool ro;                               // it was inserted read only: a flash cartridge's changes are not written into its file
    bool ask_ro;                           // the file that is asked about is inserted read only
    uint8_t type;                          // VICE's .crt number of it (0: plain)
    uint8_t map;                           // plain: the 8 KB blocks it shows (b0 $2000, b1 $4000, b2 $6000, b3 $A000)
    int form;                              // plain: the form the person picked from the list, -1: the file said it
    char name[56];                         // for the menu
    char path[FS_PATH_MAX];                // where it came from (the stored mount)
    char spec[FS_PATH_MAX + 24];           // what the slot says it holds (MountSlots::spec)
    char ask_path[FS_PATH_MAX];            // a file whose place the person is asked for
    char places[480];                      // the rows of that list (picklist.h)
    bool nv_on;                            // this cartridge has battery memory
    bool nv_ok;                            // ... and its file is in use (it is there and 8 KB, or it was not there)
    bool nv_told;                          // the failure of its save was told
    char nv_path[FS_PATH_MAX];
    uint32_t nv_check_ms;
    uint8_t shadow[CART_NV_BYTES];         // the battery memory as it is in its file (or was put into the machine)
};

// The state of the app's one VIC-20 (vc20.cc).
CartState *vc20_cart_state(CoreCtx *c);

// ---- plain cartridges (VICE's generic cartridge, .crt type 0): the forms ------------------------------------------------------------------------------------
// The image of a plain cartridge is 32 KB in the DDR2, four blocks of 8 KB: $2000, $4000, $6000, $A000 (CART_MAP b0..b3 say which of them the machine sees; the rest of the
// memory expansion stays). A file is one of the forms below: a place in those blocks and a size. Pure: tests/ call these directly.
struct PlainForm {
    uint8_t id;                            // the number the stored mount carries ("form13 /usb0/x.rom")
    uint16_t addr;                         // the load address that names it (0: none does: it is picked from the list)
    uint32_t bytes;                        // of data
    uint8_t map;                           // the blocks it shows
    uint16_t lay;                          // where its data starts in the 32 KB
    uint16_t lay2;                         // a second 8 KB of data at this place (the 16 KB forms that are not in two neighbouring blocks), else 0xFFFF
    bool rep;                              // the data repeats until its 8 KB block is full (2 and 4 KB at the end of the VIC-20's block 5, as VICE mirrors them)
    const char *ext;                       // the extension that names it, "" none
    const char *label;                     // in the list
};
extern const PlainForm cart_forms[];
extern const int cart_nforms;

enum { CL_OK = 0, CL_ASK = 1, CL_SIZE = 2 };
struct PlainPick {
    int form;                              // CL_OK: the index in cart_forms
    uint32_t skip;                         // bytes of the file before the data (the load address: 2)
    int cand[8];                           // CL_ASK: the forms the person chooses from
    int ncand;
};
// Which form a file of `size` bytes is. `addr` is the file's first two bytes (little endian) and is only looked at when the size says there is a load address
// (size mod 2048 = 2); `ext` is the file name's extension with its dot (any case), or "". The place comes from the load address when it names one of the forms of that
// size, else from the extension, else a default as VICE has it ($A000 for 4 and 8 KB, $B000 for 2 KB); a 16 KB file with neither is CL_ASK, and a size that is no
// form is CL_SIZE.
int cart_plain_classify(uint64_t size, uint16_t addr, const char *ext, PlainPick *out);
// A Mega-Cart image: a whole number of 8 KB banks, more than a plain form can be, up to the 2 MB of its two halves.
bool cart_mega_fits(uint64_t size);

// ---- the slot's operations, states, hooks and mount slots (vc20.cc puts them in its descriptor) -----------------------------------------------------------
void vc20_cart_register(OpRegistry &r);        // vc20.cart_load, vc20.cart_place, vc20.cart_eject, machine.after_roms, the states vc20.cartridge and vc20.cart_places
int vc20_cart_cold_start(CoreCtx *c, char *msg, int msglen);                  // "Restart core": the cartridge is power cycled
int vc20_media_flush(CoreCtx *c, char *msg, int msglen);                      // the drive's write-back and the battery memory's save
bool vc20_media_pending(CoreCtx *c);
void vc20_cart_poll(CoreCtx *c);                                              // the service: the battery memory against its file every five seconds
extern const MountSlots vc20_mount_slots;                                     // Drive A and Cartridge

#endif
