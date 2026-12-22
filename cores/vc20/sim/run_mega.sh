#!/bin/sh
# T350 S1-S3, S10-S12: the cartridges in the VC-20 core (tb_vc20_mega.vhd, program and model from gen_megatest.py / gen_flash.py), in GHDL; no ROM, no image of anybody.
#   MODE=mega plain behr rabbit super mikro writenow minimon   the cartridges of plain ROM kinds and the Mega-Cart
#   MODE=fe3 fe3f vfp vfpf um umf um5 um5f   the flash cartridges: registers and modes (no 'f'), chip commands and the dirty map ('f')
#   container run --rm -v "$PWD":/w -w /w vc20-ghdl sh cores/vc20/sim/run_mega.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
v=$root/cores/vc20/rtl
out=${OUT:-$here/build}
mkdir -p "$out"
python3 "$here/gen_megatest.py" "$out/vc20_megatest_pkg.vhd" ${MODE:-mega}
G="nice -n 15 ghdl"
opts="--std=08 -fsynopsys -frelaxed -Wno-hide -Wno-shared -Wno-library"
cd "$out"
$G -i $opts --work=work \
  $v/src/t65/T65_Pack.vhd $v/src/t65/T65_ALU.vhd $v/src/t65/T65_MCode.vhd $v/src/t65/T65.vhd \
  $v/src/vc20_via6522.vhd $v/src/vic20_clocks.vhd $v/src/vic20_keyboard.vhd $v/src/m6561.vhd \
  $v/trx/vc20_ram.vhd $v/src/megacart.vhd $v/src/behrbonz.vhd $v/src/rabbit.vhd $v/src/minimon.vhd $v/src/superexpander.vhd $v/src/mikroassembler.vhd $v/src/writenow.vhd $v/trx/vc20_flash.vhd $v/trx/vc20_fe3.vhd $v/trx/vc20_vfp.vhd $v/trx/vc20_ultimem.vhd $v/trx/vc20_dirty.vhd $v/trx/vc20_cartmem.vhd $v/trx/vc20_cart.vhd $v/src/vic20.vhd $v/trx/vc20_glue.vhd $v/trx/vc20_regs.vhd $v/trx/vc20_pixw.vhd $v/trx/vc20_core.vhd \
  "$out/vc20_megatest_pkg.vhd" "$here/tb_vc20_mega.vhd" > ghdl_import_mega.log 2>&1 || { tail -20 ghdl_import_mega.log; exit 1; }
$G -m $opts tb_vc20_mega > ghdl_make_mega.log 2>&1 || { tail -30 ghdl_make_mega.log; exit 1; }
case ${MODE:-mega} in
  mega|plain|behr|rabbit|super|mikro|writenow|minimon) stop=400ms;; fe3|fe3b|vfp|um|um5) stop=3000ms;; *) stop=6000ms;;
esac
$G -r $opts tb_vc20_mega --stop-time=${STOP:-$stop} --ieee-asserts=disable > run_mega.log 2>&1 || true
grep -E "ok  |FAIL|PASS|error|Error|first|: step " run_mega.log | sed 's/^.*(report [a-z]*)://'
grep -q "PASS tb_vc20_mega" run_mega.log && ! grep -q "FAIL" run_mega.log
