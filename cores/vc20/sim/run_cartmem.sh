#!/bin/sh
# T350 S11, S12: the cache of the cartridge memory (vc20_cartmem) against a random DDR2 and random cycles, fills and empties (tb_vc20_cartmem.vhd), in GHDL.
#   container run --rm -v "$PWD":/w -w /w vc20-ghdl sh cores/vc20/sim/run_cartmem.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
v=$root/cores/vc20/rtl
out=${OUT:-$here/build}
mkdir -p "$out"
G="nice -n 15 ghdl"
opts="--std=08 -fsynopsys -frelaxed -Wno-hide -Wno-shared -Wno-library"
cd "$out"
$G -i $opts --work=work $v/trx/vc20_cartmem.vhd "$here/tb_vc20_cartmem.vhd" > ghdl_import_cartmem.log 2>&1 || { tail -20 ghdl_import_cartmem.log; exit 1; }
$G -m $opts tb_vc20_cartmem > ghdl_make_cartmem.log 2>&1 || { tail -30 ghdl_make_cartmem.log; exit 1; }
$G -r $opts tb_vc20_cartmem ${GEN} --stop-time=${STOP:-200ms} --ieee-asserts=disable > run_cartmem.log 2>&1 || true
grep -E "ok  |FAIL|PASS|error|Error" run_cartmem.log | sed 's/^.*(report [a-z]*)://' | cut -c1-300
grep -q "PASS tb_vc20_cartmem" run_cartmem.log && ! grep -q "FAIL" run_cartmem.log
