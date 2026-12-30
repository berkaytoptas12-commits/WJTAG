#!/bin/bash
# Tests .bit files from the web page (main/web/loader.js) with a simulated
# Xilinx FPGA. usage: run_tests.sh [real .bit file for an XC7A35T]
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$T/../..
real=${1:+$(realpath "$1")}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
gcc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -std=gnu11 \
    -I"$T/../fpga/host" -I"$T/../fpga" -I"$T" -I"$R/components/jtag/include" -I"$R/components/player/include" -I"$R/components/player" -I"$R/components/xflash/include" \
    -o play "$T/play.c" "$T/xilinx_sim.c" "$R/components/jtag/jtag.c" "$R"/components/player/{player,svf,vm}.c "$R/components/xflash/xflash.c"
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

# The flash beside the FPGA. The bridges in the firmware are real files; the simulated FPGA takes any design for one.
B=$R/main/web/bridges
node -e "
const l = require('$R/main/web/loader.js'), fs = require('fs'), have = fs.readdirSync('$B').filter(f => /gz\$/.test(f)).map(f => f.replace('.bit.gz', '').toUpperCase()).sort().join();
const c = fs.readFileSync('$R/main/web_ui.c', 'utf8').match(/X\((\w+)\)/g).map(x => x.slice(2, -1).toUpperCase()).filter(x => x !== 'X').sort().join();
console.log(have === [...l.BRIDGES].sort().join() && have === c ? 'same lists' : 'LISTS DIFFER');" | has "bridge lists agree" "same lists"
for f in "$B"/*.gz; do n=$(basename $f .bit.gz); gunzip -c $f > bridge_$n.bit; compile bridge_$n.bit x.out | has "bridge for $n" "\"device\":\"${n^^}\""; done
flash() { compile $1 $2 $3 | has "$1 for the flash" '"kind":"xflash"' "$4"; }
python3 -I "$T/make_bit.py" four.bit 7a35tcpg236 0362D093 150 four > /dev/null; python3 -I "$T/make_bit.py" big.bit 7a35tcpg236 0362D093 1500 > /dev/null
flash a35.bit one.out bridge_xc7a35t.bit '"four":false'; flash four.bit four.out bridge_xc7a35t.bit '"four":true'; flash big.bit big.out bridge_xc7a35t.bit '"device":"XC7A35T"'
good="error=0 "; clean="wrong=0"; boot="done=1 booted=1"
for spi in "" 5000 20000; do [ -n "$spi" ] && export SPI=$spi || unset SPI; ./play one.out 1362D093 | has "written and started spi=$spi" "$good" "percent=99 back=0" "$boot" "erases=1 " "$clean" "sr=00,00" "problem=''"; done
TWICE=1 ./play four.out 1362D093 | has "written, then only compared" "$good" "$boot" "erases=3 pages=603 $clean" "problem=''"
./play big.out 1362D093 | tee big.txt | has "1.5 MB" "$good" "$boot" "erases=24" "$clean" "problem=''"
ID=0xEF4016 ./play four.out 1362D093 | has "four lines, Winbond" "$good" "$boot" "sr=00,02" "problem=''"
ID=0xC84017 OWN31=1 SR1=0x80 ./play four.out 1362D093 | has "four lines, GigaDevice with command 31" "$good" "$boot" "sr=80,02" "problem=''"
ID=0x012018 ./play four.out 1362D093 | has "four lines, Spansion" "$good" "$boot" "sr=00,02" "problem=''"
ID=0xC22016 ./play four.out 1362D093 | has "four lines, Macronix" "$good" "$boot" "sr=40,00" "problem=''"
ID=0x9D6018 ./play four.out 1362D093 | has "four lines, ISSI" "$good" "$boot" "sr=40,00" "problem=''"
ID=0x20BA18 ./play four.out 1362D093 | has "four lines, Micron" "$good" "$boot" "sr=00,00" "problem=''"
ID=0xEF4016 SR2=2 ./play four.out 1362D093 | has "four lines are on already" "$good" "$boot" "sr=00,02" "problem=''"
ID=0x774016 ./play four.out 1362D093 | has "four lines, unknown maker" "error=9 " "Uyarı" "sr=00,00" "$clean" "problem=''"
./play one.out 03631093 | has "wrong FPGA" "error=2 detail=1 " "erases=0 pages=0"
NOFLASH=1 ./play one.out 1362D093 | has "no flash" "error=3 " "Flash bulunamadı"
ID=0xEF4010 ./play big.out 1362D093 | has "flash too small" "error=4 detail=10000 " "erases=0 pages=0"
SR1=0x1C ./play one.out 1362D093 | has "protected flash" "error=5 " "erases=0 pages=0" "sr=1c,00" "problem=''"
BAD=20001 ./play one.out 1362D093 | has "bad cell" "error=7 detail=4e21 " "adres 004E21" "problem=''"
VERIFY=1 ./play one.out 1362D093 | has "compare with another design" "error=7 detail=0 " "erases=0 pages=0" "problem=''"
NOBOOT=1 ./play one.out 1362D093 | has "mode pins do not allow the flash" "error=9 " "booted=0" "$clean" "problem=''"
STOP=30 ./play big.out 1362D093 | has "cancelled" "error=8 " "problem=''"
python3 -I - << 'P'
d = open('four.bit', 'rb').read(); i = 13
for _ in 'abcd': i += 3 + int.from_bytes(d[i + 1:i + 3], 'big')
d = d[i + 5:]; out = []
rec = lambda b: ':' + (b + bytes([-sum(b) & 255])).hex().upper()
for a in range(0, len(d), 16):
    if a % 65536 == 0: out.append(rec(bytes([2, 0, 0, 4]) + (a >> 16).to_bytes(2, 'big')))
    p = d[a:a + 16]; out.append(rec(bytes([len(p)]) + (a & 65535).to_bytes(2, 'big') + b'\0' + p))
open('four.mcs', 'w').write('\n'.join(out + [':00000001FF']) + '\n')
P
compile four.mcs mcs.out bridge_xc7a35t.bit | has "MCS file" '"device":"XC7A35T"' '"format":"MCS"' '"four":true'
./play mcs.out 1362D093 | has "MCS file written" "$good" "$boot" "$clean" "problem=''"
compile ku.bit x.out bridge_xc7a35t.bit | has "no bridge for this FPGA" "ERROR XCKU040 için kalıcı yazma"
grep -o "ms=[0-9]*" big.txt | sed 's/^/      1.5 MB, waiting times of the flash and the start only: /'
[ -e failed ] && exit 1; echo "ALL OK"
