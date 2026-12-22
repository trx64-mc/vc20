# VIC-20

The Commodore VIC-20 (VC-20) for TRX64U MultiCore on the C64 Ultimate and the Ultimate 64 Elite II (XC7A50T).

| Core | Folder | Version |
|---|---|---|
| VIC-20 | `cores/vc20/` | 0.6.0 |

Each core is a large core: its own bitstream, its own `.cor`, its own app. State in the registry: maintained.

The VIC-20 with RAM expansion, cartridges, drive A as a 1541, 1571 or 1581 and the datasette port. The picture goes to HDMI and to the A/V port.

## ROMs

Not in this repository and not in a `.cor`. Put the KERNAL, BASIC and character ROMs into the core's ROM folder; VICE's file names are accepted and the menu names a
missing one.

## Get it

Install from the host menu (F5 Download) once the core is in the [registry](https://github.com/trx64-mc/registry), or take the `.cor` of a
[release](https://github.com/trx64-mc/vc20/releases) and copy it to `cores/` on the USB stick or the SD card. `manifest.json` and `SHA256SUMS` beside it give its SHA-256.

## Build

[BUILD.md](BUILD.md). Everything the bitstream is built from is in this repository.

## Issues and changes

Report problems with this core in this repository's issues. [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

GPL-3.0 ([LICENSE](LICENSE)). Files copied from elsewhere keep their own notices ([LICENSING.md](LICENSING.md), [PROVENANCE.md](PROVENANCE.md)).
