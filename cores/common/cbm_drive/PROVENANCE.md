# cores/common/cbm_drive: the built-in drive of the Commodore cores (T332)

One drive, a 1541, a 1571 or a 1581 as the app selects, the same files in `trx64-mc/c128`, `c264`, `c64scpu` and `vc20`.

| file | from |
|---|---|
| `mm_drive.vhd`, `mm_drive_cpu.vhd`, `drive_registers.vhd` | Gideon Zweijtzer's 1541ultimate, `fpga/1541/vhdl_source/` at `aa2ef5dc62b9ff73a87a1a90e15439c16308b49d` (GPL-3.0), in the state the C128 core used since T170 D8 |
| `cia_pkg.vhd`, `cia_timer.vhd`, `cia_registers.vhd`, `wd177x.vhd`, `stepper.vhd` | the same commit, unchanged |
| `tl_string_util_pkg.vhd` | the same commit, `target/simulation/packages/vhdl_source/` |
| `cbm_drive_l2.vhd` | ours: flat ports for a Verilog layer 2, the drive with `../drive_mem.vhd` in front of its memory port, and the GCR codec |

`../iec_reset.v` is ours: the RESET line of the serial port.
