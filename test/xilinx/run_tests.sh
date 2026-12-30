#!/bin/bash
# Tests .bit files from the web page (main/web/loader.js) with a simulated
# Xilinx FPGA. usage: run_tests.sh [real .bit file for an XC7A35T]
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$T/../..
real=${1:+$(realpath "$1")}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
gcc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -std=gnu11 \
    -I"$T/../fpga/host" -I"$T/../fpga" -I"$T" -I"$R/components/jtag/include" -I"$R/components/player/include" -I"$R/components/player" \
    -o play "$T/play.c" "$T/xilinx_sim.c" "$R/components/jtag/jtag.c" "$R"/components/player/{player,svf,vm}.c
ok() { echo "ok    $1"; }; bad() { echo "FAIL  $1"; touch failed; }
compile() { node "$T/../player/compile.js" "$@" || true; }
# has <name> <text>... : the output on stdin contains every text
has() { local n=$1 o; shift; o=$(cat); for w in "$@"; do [[ $o == *"$w"* ]] || { bad "$n: no '$w'"; tail -c 600 <<<"$o"; return 0; }; done; ok "$n"; }

a35=$(python3 -I "$T/make_bit.py" a35.bit 7a35tcpg236 0362D093 40)
ku=$(python3 -I "$T/make_bit.py" ku.bit xcku040-ffva1156-2-e 03822093 40)
compile a35.bit a35.out | has "a35.bit" '"device":"XC7A35T"' '"idcode":"0362D093"' '"design":"top"' '"date":"2026/12/29 10:00:00"'
compile ku.bit ku.out | has "ku.bit" '"device":"XCKU040"'
for spi in "" 5000 20000; do
    [ -n "$spi" ] && export SPI=$spi || unset SPI
    ./play a35.out 1362D093 | has "XC7A35T loaded spi=$spi" "error=0 " "percent=100 back=0" "done=1" "$a35" "crc=1/0" "problem=''"
    ./play ku.out 13822093 | has "XCKU040 loaded spi=$spi" "error=0 " "done=1" "$ku" "crc=1/0" "problem=''"
done
./play a35.out 03631093 | has "wrong device, not touched" "error=3 detail=1" "programs=0" "bytes=0"
./play a35.out FFFFFFFF | has "nothing connected" "error=3 detail=1" "programs=0"
for n in 5000 20000 40000; do FLIP=$n ./play a35.out 1362D093 | has "damaged data at $n" "error=3 detail=4" "done=0" "crc=0/1"; done
node -e "
const l = require('$R/main/web/loader.js'), fs = require('fs'), d = l.compileBit(fs.readFileSync('a35.bit'), 'a35.bit').data, v = new DataView(d.buffer), at = v.getUint32(16, true);
fs.writeFileSync('stream.out', Buffer.concat([Buffer.from(l.svfHeader()), Buffer.from(d.subarray(at, at + v.getUint32(20, true)))]));"
./play stream.out 1362D093 stream | has "streamed" "error=0 " "done=1" "$a35"
reject() { compile $1 x.out | has "$1 rejected" "ERROR $2"; }
head -c 9000 a35.bit > cut.bit; head -c 3000 /dev/urandom > noise.bit; python3 -I "$T/make_bit.py" zynq.bit 7z020clg400 03727093 4 > /dev/null
LC_ALL=C sed 's/UserID=0XFFFFFFFF/PARTIAL=TRUE;XXXX/' a35.bit > partial.bit
reject cut.bit ".bit dosyası yarım"; reject noise.bit "bu bir Xilinx"; reject zynq.bit "7z020clg400 sayfadan yüklenemiyor"; reject partial.bit "bu kısmi"
if [ -n "$real" ]; then
    compile "$real" real.out | has "real file" '"device":"XC7A35T"'
    sum=$(python3 -I -c "
d = open('$real', 'rb').read(); i = 13
for _ in 'abcd': i += 3 + int.from_bytes(d[i + 1:i + 3], 'big')
n = int.from_bytes(d[i + 1:i + 5], 'big'); h = 1469598103934665603
for b in d[i + 5:i + 5 + n]: h = (h ^ b) * 1099511628211 & (1 << 64) - 1
print('bytes=%d hash=%016x' % (n, h))")
    SPI=5000 ./play real.out 1362D093 | tee real.txt | has "real file loaded" "error=0 " "done=1" "$sum" "/0 problem=''"; grep -o "crc=[0-9]*" real.txt | sed 's/^/      its own checks passed: /'
    FLIP=150000 ./play real.out 1362D093 | has "real file, one bit damaged" "error=3 detail=4" "done=0"
fi
[ -e failed ] && exit 1; echo "ALL OK"
