# VIC-20

The Commodore VIC-20 (VC-20) for TRX64U MultiCore on the C64 Ultimate and the Ultimate 64 Elite II (XC7A50T or XC7A100T).

| Core | Folder | Version |
|---|---|---|
| VIC-20 | `cores/vc20/` | 0.12.0 |

Each core is a large core: its own bitstream, its own `.cor`, its own app. State in the registry: maintained.

The VIC-20 with RAM expansion, cartridges, drive A as a 1541, 1571 or 1581 and the datasette port. The picture goes to HDMI and to the A/V port.

## New in 0.12.0

- **Apps on F6**: the core's menu has the page `Apps` as soon as an application with a page of its own is installed, for example the terminal (`terminal.u2a`). You add one in the File Browser of the host with **A** (MultiCore 0.4.1).
- **A USB stick comes back** after a failed transfer. Before, one failed read or write gave the stick up until a restart ([#575](https://github.com/Jondalar/TRX64U-MultiCore/issues/575)).
- **`SD` is on the screen only while an SD card is in.**
- Built with SDK 0.13.0. The bitstreams are those of 0.11.0.

## New in 0.11.0

Built with SDK 0.11.0. The LED choice, `Sync pause` and `Confirm time` are set in MultiCore host 0.4.1.

- **Case LEDs**: in F8 of the host (`LED 1` to `LED 3`) you choose what each LED shows. `Drive` follows the drive's own LED (drive A).
- **Optical sound**: the 3.5 mm audio jack is also an optical S/PDIF output (a mini-TOSLINK cable). It carries the sound of the core.
- **Steadier picture for capture devices**: the vertical sync now starts together with the horizontal sync.
- **`Sync pause` and `Confirm time`** follow the host's two settings (F8 of the host): how long the output stays off when the picture mode changes, and how long `Keep this picture?` waits for a key.
- **ROM versions**: the menu names a known dump, and the host's ROM import (F8 System > `Cores and ROMs`, key **I**) finds such a dump under any file name. No file is refused for its checksum.
- **A folder up** in the File Browser puts the cursor on the folder you came from.
- **Web page and scripts**: status panels show the machine and the media, the core describes its own operations, and files can be uploaded and downloaded while the core runs.
- **Bug report** in the core's F8 writes the report now. Before, it did nothing ([#563](https://github.com/Jondalar/TRX64U-MultiCore/issues/563)).

## New in 0.10.0

- **For both FPGAs**: a release holds one file for a board with the XC7A50T (`vc20.cor`) and one for a board with the XC7A100T (`vc20_100T.cor`), with the same version. F8 System of host 0.4.0 shows the board's FPGA. On the card the name is always `vc20.cor`.
- **`Reset` and `Restart Core`** are the first two rows of F1. `Reset` resets the machine. `Restart Core` starts the core completely new, as from the host's menu: the core, the ROMs and the settings. The files in the media slots stay in. This needs MultiCore 0.4.0; an older host loads the ROMs again and resets the machine. The rows `Reload ROMs, reset` and `Restart core` in F8 are gone.
- **A web page for the running core**: open the board's address in a browser and enter the PIN of the host's page. The page shows the core's menu, media and settings. The PIN and the access key for scripts are the host's, one for all cores built with this change; host 0.4.0 sets them (F8, tab Network).
- **One MultiCore folder**: the core finds the library of the network drives in the MultiCore folder of host 0.4.0, no longer only in the flash.

## ROMs

Not in this repository and not in a `.cor`. Put the KERNAL, BASIC and character ROMs into the core's ROM folder; VICE's file names are accepted and the menu names a
missing one.

## Cartridges

F1 Home has a slot **Cartridge**. Pick a file in the Library (or from the slot's list) and choose **Insert cartridge**: the machine is power cycled with the cartridge in it and starts
again. **Eject** in the slot's list takes it out, power cycles the machine and gives it back as Memory Expansion says. The core remembers the cartridge like a disk.

| File | What it is |
|---|---|
| `.crt` | VICE's container ("VIC20 CARTRIDGE"). Runs: Mega-Cart, plain cartridges, Behr Bonz, Vic Flash Plugin, UltiMem, Final Expansion 3, Rabbit Tape, Super Expander, Mikro Assembler, Write Now, Minimon |
| `.bin`, `.rom` | a raw image: 2 MB or any whole number of 8 KB banks up to it is a Mega-Cart; 2, 4, 8, 16 or 32 KB is a plain cartridge; 4 MB is a Vic Flash Plugin; 8 MB is an UltiMem. **Insert cartridge as...** asks what a file of that size is (a plain ROM at its place, Behr Bonz at 2 MB, Rabbit Tape or Minimon at 2 KB, Super Expander at 4 KB, Mikro Assembler or Write Now at 8 KB, Mega-Cart, Final Expansion 3 or UltiMem at 512 KB) |
| `.a0` `.20` `.40` `.60` `.70` `.b0` | a plain image that says in its name where it sits ($A000, $2000, $4000, $6000, $7000, $B000) |

- **Mega-Cart**: 2 MB of ROM, 32 KB of RAM, 8 KB of battery memory. It ignores Memory Expansion while it is in. The battery memory is saved in the core's `saves` folder as
  `<image name>.srm`, in VICE's 8 KB layout (the same file VICE reads), when it changed: every five seconds while the machine runs, and before a reset, an eject, a restart and leaving the core.
- **Plain cartridges** (VICE's generic cartridge): the place comes from the file's load address (two bytes in front of the data, the size is then 2 bytes more than a whole KB), else from the
  extension, else VICE's default: $A000 for 4 and 8 KB, $B000 for 2 KB. A 2 KB image, and a 4 KB one at $A000 or $B000, is mirrored through its 8 KB block, as VICE does for the end of block 5; other small images leave the rest of their block open. A 16 KB image that says nothing about
  its place is asked for once in a list ($2000 and $4000, $4000 and $6000, $6000 and $A000, $2000 and $A000, $4000 and $A000). Memory Expansion stays; a cartridge wins where it covers the same block.
- **Behr Bonz** (2 MB, 128 banks of 16 KB): the first write to $9C00-$9FFF sets the bank and resets the CPU, a second one does nothing until the reset key or a power cycle. Blocks 1, 2, 3 and 5 are its.
- **Rabbit Tape** and **Minimon** (2 KB): ROM at $9800-$9FFF. Minimon's switches are as VICE starts them (ROM on, programming off); its button is the reset key.
- **Super Expander** (4 KB ROM at $A000, 3 KB RAM at $0400) and **Mikro Assembler** (4 KB ROM at $6000 and 4 KB at $A000, 3 KB RAM at $0400): the 3 KB RAM is theirs whatever Memory Expansion says; the other blocks stay as it has them.
- **Write Now** (8 KB at $A000, and its KB at offset $1800 also at $9800).
- **Final Expansion 3** (512 KB flash, 512 KB RAM), **Vic Flash Plugin** (4 MB flash, 32 KB RAM) and **UltiMem** (512 KB or 8 MB flash; a 16 MB image is refused): the image is the content of the flash chip.
  A `.crt` has one packet of 8 KB for each 8 KB of the flash (64, 512, 1024), taken in the order they are in the file. A raw Final Expansion image smaller than 512 KB is taken as VICE does: below 32 KB
  at the end of the first 32 KB, else from the start, the rest of the flash erased (a size must be a whole number of 4 KB).
  **What the machine programs into the flash is written back into the image file**, the changed 4 KB pieces only: about five seconds after the last change (not while a flash command runs), and before a
  reset, an eject, a restart and leaving the core. A write goes through a journal, `<image name>.fjn` in the core's `saves` folder, that is written and read back before the image is touched, so a cut of the power
  leaves the image as it was or with all the changes, never half. The next insert of the file puts a journal that belongs to it into the image; the journal of another file of the same name is removed
  and the file is not touched. A write takes as much space on the card as the changes need again (a full 8 MB image: 8.4 MB for a moment) and, at 0.4 MB/s, about 41 seconds for a full 8 MB, during which the
  menu keeps working. An 8 MB UltiMem or a 4 MB Vic Flash Plugin is read whole at the insert (every 4 KB piece is checked once, so that only changed pieces are written later) and takes 9 MB or 4 MB + 32 KB
  of the DDR2 window (flash and RAM). A card without room for the journal gives a message and leaves the image as it was. **Insert cartridge read only** (or a read only file or card) writes nothing: the machine can
  still program its flash, until the eject, and the menu says so once.
- A file of another size, a broken `.crt`, a cartridge of another machine: the menu says what is wrong and nothing changes.

## Get it

Install from the host menu (F5 Download) once the core is in the [registry](https://github.com/trx64-mc/registry), or take the `.cor` of a
[release](https://github.com/trx64-mc/vc20/releases) and copy it to `cores/` on the USB stick or the SD card. `manifest.json` and `SHA256SUMS` beside it give its SHA-256.

## Build

[BUILD.md](BUILD.md). Everything the bitstream is built from is in this repository.

## Issues and changes

Report problems with this core in the [issues of TRX64U MultiCore](https://github.com/Jondalar/TRX64U-MultiCore/issues), not in this repository. [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

GPL-3.0 ([LICENSE](LICENSE)). Files copied from elsewhere keep their own notices ([LICENSING.md](LICENSING.md), [PROVENANCE.md](PROVENANCE.md)).
