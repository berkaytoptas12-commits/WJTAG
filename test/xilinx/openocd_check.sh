#!/bin/bash
# Tries host/xilinx.cfg with OpenOCD and a simulated Xilinx FPGA.
# usage: openocd_check.sh <openocd> <its tcl folder> [real .bit file for an XC7A35T]
O=$(realpath "$1"); L=$(realpath "$2"); real=${3:+$(realpath "$3")}; T=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
gcc -O2 -I"$T/../fpga" -o bitbang "$T/bitbang.c" "$T/xilinx_sim.c" || exit 1
a35=$(python3 -I "$T/make_bit.py" a35.bit 7a35tcpg236 0362D093 60); python3 -I "$T/make_bit.py" fake.bit 7a100tcsg324 0362D093 20 > /dev/null
sum=$(python3 -I "$T/make_bit.py" named.bit 7a100tcsg324 03631093 20); head -c 9000 a35.bit > cut.bit; head -c 70000 /dev/urandom > image.bin; echo x > text.txt
# run <port> <IDCODE> <extra settings> <command> <expected exit> <text in the output> <text from the simulator>
run() {
    mkdir $1; cp "$T/../../host/xilinx.cfg" $1; echo "adapter driver remote_bitbang; remote_bitbang host 127.0.0.1; remote_bitbang port $1; transport select jtag" > $1/wireless-jtag.cfg
    ./bitbang $1 $2 $1/flash > $1/sim & local b=$!; sleep 0.3
    timeout -k 2 100 "$O" -s "$L" -c "$3" -f $1/xilinx.cfg -c "$4" > $1/log 2>&1; local x=$?
    (sleep 1; kill $b) 2>/dev/null & wait $b 2>/dev/null
    if [ $x = $5 ] && grep -q "$6" $1/log && { [ -z "$7" ] || grep -q "$7" $1/sim; }; then echo "ok    $4 [$2]: $(grep -E "^(\*\*\*|BAŞ|Bulundu)" $1/log | tail -1)"
    else echo "FAIL  $4 [$2] exit $x"; tail -12 $1/log; cat $1/sim; touch failed; fi
}
run 9601 1362D093 "" "xilinx_identify" 0 "XC7A35T" "" &
run 9602 1362D093 "" "xilinx_program a35.bit" 0 "BAŞARILI" "done 1.*$a35.*problem ''" &
run 9603 03631093 "" "xilinx_program named.bit" 0 "BAŞARILI" "done 1.*$sum" &
run 9604 03631093 "" "xilinx_program a35.bit" 1 "Dosya 7a35tcpg236 için" "" & wait
run 9605 03631093 "" "xilinx_program fake.bit" 1 "reddetti" "id error 1" &
run 9606 0362D093 "" "xilinx_program cut.bit" 1 "" "done 0" &
run 9607 4BA00477 "" "xilinx_program a35.bit" 1 "bulunamadı" "programs 0" &
run 9608 0362D093 "" "xilinx_program text.txt" 1 "bit dosyası gerekir" "" & wait
python3 -I "$T/make_bit.py" ku.bit xcku040-ffva1156-2-e 03822093 20 > /dev/null
run 9612 03822093 "set CHIP XCKU040" "xilinx_program ku.bit" 0 "BAŞARILI" "done 1" &
run 9613 03822093 "set CHIP XCKU040" "xilinx_program a35.bit" 1 "Dosya 7a35tcpg236 için, bağlı olan XCKU040" "" &
run 9609 0362D093 "" "xilinx_flash image.bin" 1 "Köprü" "" &
[ -n "$real" ] && run 9610 1362D093 "" "xilinx_program $real" 0 "BAŞARILI" "done 1.*$(python3 -I -c "
d = open('$real', 'rb').read(); i = 13
for _ in 'abcd': i += 3 + int.from_bytes(d[i + 1:i + 3], 'big')
h = 1469598103934665603
for b in d[i + 5:i + 5 + int.from_bytes(d[i + 1:i + 5], 'big')]: h = (h ^ b) * 1099511628211 & (1 << 64) - 1
print('hash=%016x' % h)").*problem ''" &
run 9611 1362D093 "set PROXY a35.bit" "xilinx_flash image.bin" 0 "BAŞARILI" "problem ''" & wait
cmp -s image.bin <(head -c 70000 9611/flash) && echo "ok    flash equals file: $(cat 9611/sim | grep -o 'erases.*')" || { echo "FAIL  flash differs"; touch failed; }
[ -e failed ] && exit 1; echo "ALL OK"
