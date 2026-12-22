# The files tools/rtl_check.py reads for the VIC-20's TOML A (cores/vc20/app/gateware.toml); the list of cores/vc20/mono/build_mono.tcl (the flat build), relative to host/.
set common ../cores/common
set vic ../cores/vc20/rtl
read_vhdl -library work [list \
  $vic/src/t65/T65_Pack.vhd $vic/src/t65/T65_ALU.vhd $vic/src/t65/T65_MCode.vhd $vic/src/t65/T65.vhd \
  $vic/src/vc20_via6522.vhd $vic/src/vic20_clocks.vhd $vic/src/vic20_keyboard.vhd $vic/src/m6561.vhd \
  $vic/trx/vc20_ram.vhd $vic/src/megacart.vhd $vic/src/behrbonz.vhd $vic/src/rabbit.vhd $vic/src/minimon.vhd $vic/src/superexpander.vhd $vic/src/mikroassembler.vhd $vic/src/writenow.vhd $vic/trx/vc20_flash.vhd $vic/trx/vc20_fe3.vhd $vic/trx/vc20_vfp.vhd $vic/trx/vc20_ultimem.vhd $vic/trx/vc20_dirty.vhd $vic/trx/vc20_cartmem.vhd $vic/trx/vc20_cart.vhd $vic/src/vic20.vhd $vic/trx/vc20_glue.vhd $vic/trx/vc20_regs.vhd $vic/trx/vc20_pixw.vhd $vic/trx/vc20_core.vhd ]
read_verilog ../cores/vc20/layer2_vc20.v $common/iec_bus.v ../cores/vc20/pot_port.v ../cores/c1541/drive_leds_map.v
