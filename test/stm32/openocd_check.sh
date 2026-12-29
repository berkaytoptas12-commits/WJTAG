#!/bin/bash
# Lets OpenOCD program the simulated STM32: shows that the simulation behaves
# as an independent driver expects. Needs a current OpenOCD.
# usage: openocd_check.sh <openocd> <its tcl folder>
O=$(realpath "$1"); L=$(realpath "$2"); T=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
gcc -O2 -I"$T" -I"$T/../fpga" -o bitbang "$T/bitbang.c" "$T/stm32_sim.c" && head -c 6000 /dev/urandom > fw.bin
# port, device id, KB, OpenOCD target, address: the last ones cross a bank or a sector border
check() {
    ./bitbang $1 $2 $3 $2.bin > $2.sim & local b=$!; sleep 0.3
    timeout -k 2 50 "$O" -s "$L" -c "adapter driver remote_bitbang; remote_bitbang host 127.0.0.1; remote_bitbang port $1; transport select jtag; set WORKAREASIZE 0" \
        -f target/$4.cfg -c "foreach t [target names] { foreach e {reset-start reset-init examine-end} { \$t configure -event \$e {} } }" \
        -c "gdb_port disabled; tcl_port disabled; telnet_port disabled; init; reset halt; flash probe 0; flash write_image erase fw.bin $5; dump_image back.$2 $5 6000; shutdown" > $2.log 2>&1
    wait $b
    if grep -q "no violation" $2.sim && cmp -s fw.bin <(tail -c +$(($5 - 0x08000000 + 1)) $2.bin | head -c 6000) && cmp -s fw.bin back.$2; then echo "ok    $2 $4"
    else echo "FAIL  $2 $4: $(cat $2.sim)"; tail -5 $2.log; touch failed; fi
}
check 9401 410 64 stm32f1x 0x08000000 & check 9402 414 512 stm32f1x 0x0800F800 & check 9403 422 256 stm32f3x 0x08010000 &
check 9404 413 1024 stm32f4x 0x0800F800 & wait
check 9405 419 2048 stm32f4x 0x080FF800 & check 9406 435 256 stm32l4x 0x08000000 & check 9407 415 1024 stm32l4x 0x0807F800 &
check 9408 468 128 stm32g4x 0x08000800 & check 9409 469 512 stm32g4x 0x0803F800 & wait
[ -e failed ] && exit 1; echo "ALL OK"
