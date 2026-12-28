#!/bin/bash
# Tests the PolarFire programmer without hardware.
#
# 1. Compiles Microchip's original Linux program and the ESP32 port against the
#    same simulated FPGA, and compares every TMS/TDI/TDO bit.
# 2. Checks that the FPGA receives exactly the data in the file.
# 3. Checks that wrong files, wrong devices and open wires are reported.
#
# usage: run_tests.sh <checkout of github.com/microchip-fpga/directc>
set -e
T=$(cd "$(dirname "$0")" && pwd); D=$T/../../components/directc; V=$(cd "$1" && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"

# The reference is unmodified, except that it does not sleep and always
# believes to run on a Raspberry Pi.
sed 's/usleep(microseconds);/(void)microseconds;/; s/"\/proc\/device-tree\/compatible"/"compatible"/' "$V/dpuser.c" > dpuser_ref.c
printf raspberry > compatible
gcc -w -O2 -std=gnu11 -I"$T/reference" -I"$T" -I"$V" -I"$V/JTAG" -I"$V/G5Algo" -I"$V/SPIFlash" -o ref \
    dpuser_ref.c "$V"/dp{alg,com,util}.c "$V"/JTAG/*.c "$V"/G5Algo/*.c "$V"/SPIFlash/*.c "$T"/reference/gpiod.c "$T"/tap_sim.c
J=$T/../../components/jtag
gcc -w -O2 -std=gnu11 -I"$T/host" -I"$T" -I"$J/include" -I"$D/port" -I"$D/vendor" -I"$D/vendor/JTAG" -I"$D/vendor/G5Algo" -I"$D/vendor/SPIFlash" -o port \
    "$T"/run_host.c "$T"/tap_sim.c "$J"/jtag.c "$D"/port/dpuser.c "$D"/vendor/*.c "$D"/vendor/JTAG/*.c "$D"/vendor/G5Algo/*.c

ok() { echo "ok    $1"; }; fail=0; bad() { echo "FAIL  $1"; fail=1; }
sim() { grep -a '^SIM'; }

python3 -I "$T/make_dat.py" t.dat > /dev/null
python3 -I "$T/make_dat.py" u.dat --seed 2 --frames 777 > /dev/null
ID=0x5F8131CF

# id busy fail_at connected
for s in "$ID 0 -1 1" "$ID 1 -1 1" "$ID 7 -1 1" "$ID 1 1200 1" "0x2F8131CF 0 -1 1" "0x5F8121CF 0 -1 1" "$ID 0 -1 0"; do
    set -- $s
    for a in device_info program verify erase; do
        r=$(SIM_ID=$1 SIM_BUSY=$2 SIM_FAIL=$3 SIM_CONNECTED=$4 ./ref -a$a t.dat | sim)
        p=$(./port t.dat $1 $2 $3 $4 1 $a | sim)
        [ -n "$r" ] && [ "$r" = "$p" ] && ok "same bits: $a, id=$1 busy=$2 fail=$3 wired=$4, $(cut -d' ' -f2 <<<"$p")" || { bad "$a $s"; echo "$r"; echo "$p"; }
        p=$(SPI=10000 ./port t.dat $1 $2 $3 $4 1 $a | sim)
        [ -n "$r" ] && [ "$r" = "$p" ] && ok "same bits with SPI" || { bad "SPI $a $s"; echo "$r"; echo "$p"; }
    done
done

for f in t u; do
    want=$(python3 -I - "$T" $f.dat <<'P'
import sys, struct
d = open(sys.argv[2], 'rb').read(); t = d[24]
for i in range(d[t - 1]):
    k, a, n = struct.unpack_from('<BII', d, t + 9 * i)
    if k == 8: s = d[a:a + n]
h = 0xcbf29ce484222325
for b in s: h = (h ^ b) * 0x100000001b3 % 2**64
print(f'frames={len(s) // 16} data={h:016x}')
P
)
    got=$(./port $f.dat $ID 2 -1 1 1 program | sim)
    [[ $got == *"$want mode=1 enabled=0"* ]] && ok "FPGA got the whole file: $want" || { bad "data $f"; echo "$want / $got"; }
done

# One process, several actions: must equal separate runs.
many=$(./port t.dat $ID 1 -1 1 1 program verify erase device_info program | sim)
one=$(for a in program verify erase device_info program; do ./port t.dat $ID 1 -1 1 1 $a | sim; done)
[ "$many" = "$one" ] && ok "repeated runs do not affect each other" || bad "repeated runs"

expect() { local d=$1 want=$2; shift 2; local r; r=$(./port "$@" | grep -a "RESULT\|INVALID\|ZEROIZED\|BACK"); [[ $r == *"$want"* ]] && ok "$d: $r" || { bad "$d"; echo "$r"; }; }
spi() { local want=$1; shift; local r; r=$(env "$@" ./port t.dat $ID 1 -1 1 1 program | grep -a "SPI used\|RESULT"); [[ $r == *"$want"*"error=0 "* ]] && ok "SPI: $* -> $(head -1 <<<"$r")" || { bad "SPI $*"; echo "$r"; }; }
spi "used=1 khz=10000" SPI=10000
spi "used=1 khz=5000" SPI=10000 SPI_OK=6000
spi "used=0 khz=2000" SPI=10000 SPI_OK=100
expect "success"          "error=0 "                 t.dat $ID 0 -1 1 1 program
expect "identify"         "error=0 detail=0 id=5F8131CF" t.dat $ID 0 -1 1 1 identify
expect "identify, open"   "FPGA bulunamadı"          t.dat $ID 0 -1 0 1 identify
expect "open wires"       "FPGA bulunamadı"          t.dat $ID 0 -1 0 1 program
expect "other device"     "Yanlış FPGA dosyası" t.dat 0x5F8121CF 0 -1 1 1 program
expect "engineering sample" "Yanlış FPGA dosyası" t.dat 0x2F8131CF 0 -1 1 1 program
expect "bad data"         "Programlama başarısız"    t.dat $ID 0 1200 1 1 program
expect "bad verify"       "Doğrulama başarısız"      t.dat $ID 0 1200 1 1 verify

damage() { python3 -I -c "
import sys; d = bytearray(open('t.dat', 'rb').read()); $1; open('x.dat', 'wb').write(d)"; expect "$2" "IMAGE INVALID" x.dat $ID 0 -1 1 1 program; }
damage "d[30000] ^= 1" "one flipped bit"
damage "del d[-100:]" "truncated file"
damage "d[:] = b''" "empty file"
damage "d[:] = b'<html>' * 1000" "not a .dat file"
python3 -I "$T/make_dat.py" x.dat --family 3 > /dev/null; expect "other family" "IMAGE INVALID" x.dat $ID 0 -1 1 1 program

[ $fail = 0 ] && echo "ALL OK" || { echo "FAILED"; exit 1; }
