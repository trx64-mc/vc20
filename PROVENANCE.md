# Provenance of VIC-20

| Path | Source |
|---|---|
| `cores/vc20/` | [Jondalar/TRX64U-MultiCore](https://github.com/Jondalar/TRX64U-MultiCore) `cores/vc20/` at commit `c086d4d7ab228ed04f967a069b6d9f789346a93e`: a plain copy, the history stays there. Written here: `core.toml`, `build.tcl`, `stage.toml`, `trx64.sources.toml`. Not taken: `mono/core.toml`, `mono/build.sh`, `mono/reports/` |
| `cores/c1541`, `cores/common`, `tools/vivado_lib.tcl`, `vendor/gideon`, `vendor/icepi` | the files the cores' builds read there, same paths, same commit |
| `tools/vc20_load.py`, `tools/vc20_load.sh` | the core's generators and helpers, same paths, same commit |
| `ci/`, `.github/`, `tools/` (the rest), `tests/`, `runners/`, `vivado/`, `docs/upstream/` | [trx64-mc/core-example](https://github.com/trx64-mc/core-example) `ab7db40`, changed to build from this repository's own files; a folder with a `FROM` names its older source |
| `cores/vc20/rtl/src/megacart.vhd` | [MiSTer-devel/VIC20_MiSTer](https://github.com/MiSTer-devel/VIC20_MiSTer) `rtl/megacart.v` (Alastair M. Robinson, Alexey Melnikov, GPL v2 or later), rewritten in VHDL; where it differs it behaves as VICE's `src/vic20/cart/megacart.c` (GPL v2 or later). Notice: [cores/vc20/rtl/NOTICE](cores/vc20/rtl/NOTICE) |
| `cores/vc20/rtl/src/{behrbonz,rabbit,minimon,superexpander,mikroassembler,writenow}.vhd` | written here from the behaviour of VICE's `src/vic20/cart/` files of the same names (GPL v2 or later), no code of them is used. Notice: [cores/vc20/rtl/NOTICE](cores/vc20/rtl/NOTICE) |
| `cores/vc20/rtl/trx/{vc20_flash,vc20_fe3,vc20_vfp,vc20_ultimem}.vhd` | written here from the behaviour of VICE's `src/flash040core.c`, `src/vic20/cart/finalexpansion.c`, `vic-fp.c` and `ultimem.c` (GPL v2 or later), no code of them is used. Notice: [cores/vc20/rtl/NOTICE](cores/vc20/rtl/NOTICE) |
| `cores/vc20/rtl/trx/vc20_dirty.vhd`, `cores/vc20/app/lib/vc20_flash.{cc,h}` | written here: the map of changed 4 KB pieces of a flash image and the app's write-back through a redo journal. VICE's flush of a flash image at detach (`finalexpansion_flush_image`, `vic_fp_flush_image`, `vic_um_flush_image`) is the behaviour it has to reach, not a source |
| `contract/` | the port list of the host top from [trx64-mc/sdk-foundation](https://github.com/trx64-mc/sdk-foundation) |
| the SDK, the build and emulator images | not in git: `sdk.pin` and `ci/images.env` name them by digest |

Files that equal a file of the foundation's kit are listed in `trx64.sources.toml` and `cores/<id>/trx64.sources.toml` with the block, the original path
and its SHA-256 (kit-0.1.0; the large-core host files, `gideon-io-misc` and the SD card port `sd-slow` are from kit-0.3.0). `trx64mc-cli outdated` compares them with newer kits.

## Notices of the third-party files

- [cores/vc20/mono/host/hdmi_enc/LICENSE-APACHE](cores/vc20/mono/host/hdmi_enc/LICENSE-APACHE)
- [cores/vc20/mono/host/hdmi_enc/LICENSE-MIT](cores/vc20/mono/host/hdmi_enc/LICENSE-MIT)
- [cores/vc20/rtl/NOTICE](cores/vc20/rtl/NOTICE)
- [vendor/gideon/LICENSE.txt](vendor/gideon/LICENSE.txt)
- [vendor/gideon/VENDOR.md](vendor/gideon/VENDOR.md)
- [vendor/icepi/LICENSE](vendor/icepi/LICENSE)
- [vendor/icepi/ORIGIN.md](vendor/icepi/ORIGIN.md)
- [vendor/icepi/hdmi/LICENSE-APACHE](vendor/icepi/hdmi/LICENSE-APACHE)
- [vendor/icepi/hdmi/LICENSE-MIT](vendor/icepi/hdmi/LICENSE-MIT)
