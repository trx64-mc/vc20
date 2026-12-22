#!/bin/sh
# T350 S12: the dirty map behind the register block, random marks and commands on two clocks that are not related (tb_vc20_dirty.vhd), in GHDL.
#   container run --rm -v "$PWD":/w -w /w vc20-ghdl sh cores/vc20/sim/run_dirty.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
v=$root/cores/vc20/rtl
out=${OUT:-$here/build}
mkdir -p "$out"
G="nice -n 15 ghdl"
opts="--std=08 -fsynopsys -frelaxed -Wno-hide -Wno-shared -Wno-library"
cd "$out"
$G -i $opts --work=work $v/trx/vc20_dirty.vhd $v/trx/vc20_regs.vhd "$here/tb_vc20_dirty.vhd" > ghdl_import_dirty.log 2>&1 || { tail -20 ghdl_import_dirty.log; exit 1; }
$G -m $opts tb_vc20_dirty > ghdl_make_dirty.log 2>&1 || { tail -30 ghdl_make_dirty.log; exit 1; }
$G -r $opts tb_vc20_dirty --stop-time=${STOP:-20ms} --ieee-asserts=disable > run_dirty.log 2>&1 || true
grep -E "ok  |FAIL|PASS|error|Error" run_dirty.log | sed 's/^.*(report [a-z]*)://'
grep -q "PASS tb_vc20_dirty" run_dirty.log && ! grep -q "FAIL" run_dirty.log
