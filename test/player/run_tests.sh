#!/bin/bash
# Tests the SVF/STAPL compiler (main/web/loader.js) and the player on the
# board (components/player) with a simulated FPGA.
# usage: run_tests.sh [real STAPL file of an MPF300T]
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$T/../..
real=${1:+$(realpath "$1")}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
CC="gcc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -std=gnu11
    -I$T/../fpga/host -I$T/../fpga -I$R/components/jtag/include -I$R/components/player/include -I$R/components/player"
C="$T/../fpga/tap_sim.c $R/components/jtag/jtag.c $R/components/player/player.c $R/components/player/svf.c $R/components/player/vm.c"
$CC -o play "$T/play.c" $C & $CC -o fuzz "$T/fuzz.c" $C & wait

# A file, because the checks run in subshells of pipelines.
ok() { echo "ok    $1"; }; bad() { echo "FAIL  $1"; touch failed; }
compile() { node "$T/compile.js" "$@"; }
# has <name> <text>... : the output on stdin contains every text
has() { local n=$1 o; shift; o=$(cat); for w in "$@"; do [[ $o == *"$w"* ]] || { bad "$n: no '$w'"; tail -c 600 <<<"$o"; return 0; }; done; ok "$n"; }

want=$(python3 -I "$T/make_files.py" .)
for f in hex.stp aca.stp program.svf; do compile $f $f.bin > $f.info; done
compile program.svf stream.bin stream

# Small programs, so that random damage hits the code more often.
mkdir small; python3 -I "$T/make_files.py" small 12 > /dev/null
for f in hex.stp aca.stp program.svf; do compile small/$f small/$f.bin > /dev/null; done
fuzz() { ./fuzz 4000 $1 small/*.bin > fuzz.$1 2>&1 && [[ $(cat fuzz.$1) == rejected=* ]] && ok "fuzzing: $(cat fuzz.$1)" || { bad "fuzzing"; tail -30 fuzz.$1; }; }
for seed in 1 2 3; do fuzz $seed & done

for busy in 0 3; do for spi in "" 10000; do
    export SIM_BUSY=$busy; [ -n "$spi" ] && export SPI=$spi || unset SPI
    for f in hex.stp aca.stp; do ./play $f.bin 0 | has "$f PROGRAM busy=$busy spi=$spi" "IDCODE = 5F8131CF" "Frames: 700!" "error=0 " "$want mode=1 enabled=0 zeroized=0"; done
    ./play hex.stp.bin 1 | has "hex.stp VERIFY busy=$busy spi=$spi" "error=0 " "$want mode=2"
done; done
export SIM_BUSY=0
for spi in "" 10000; do [ -n "$spi" ] && export SPI=$spi || unset SPI
    ./play program.svf.bin 0 | has "SVF stored spi=$spi" "error=0 " "percent=100" "$want mode=1 enabled=0"
    ./play stream.bin stream | has "SVF streamed spi=$spi" "error=0 " "percent=100" "$want mode=1 enabled=0"
done; unset SPI

SIM_FAIL=100 ./play aca.stp.bin 0 | has "STAPL reports bad data" "detail=10 " "Programlama başarısız" "frames=100 "
SIM_ID=0x5F8121CF ./play hex.stp.bin 0 | has "STAPL refuses another device" "detail=6 " "Yanlış FPGA dosyası" "frames=0 "
SIM_CONNECTED=0 ./play hex.stp.bin 0 | has "STAPL without a device" "detail=6 " "frames=0 "
CANCEL=1 SIM_BUSY=100000 ./play hex.stp.bin 0 | has "STAPL cancelled" "İptal edildi"
CANCEL=1 ./play program.svf.bin 0 | has "SVF cancelled" "İptal edildi"
compile mismatch.svf m.bin > /dev/null; ./play m.bin 0 | has "SVF mismatch with line number" "Satır 7: SDR farklı" "beklenen 0F8121CF" "okunan   5F8131CF" "error=3 detail=7 " "frames=0 "
head -c 5000 stream.bin > cut.bin; ./play cut.bin stream | has "SVF stream ends early" "Bağlantı koptu"
CANCEL=late ./play cut.bin stream | has "SVF stream cancelled while waiting" "İptal edildi"
head -c -9 hex.stp.bin > cut.bin; ./play cut.bin 0 | has "program cut" "INVALID" || true
grep -q '"skipped":1' hex.stp.info && ! grep -q ZEROIZE hex.stp.info && ok "ZEROIZE is left out" || bad "ZEROIZE"

refuse() { printf "$2" > "x.$1"; compile "x.$1" x.bin | has "refused: $3" "$3" || true; }
{ compile badcrc.stp x.bin || true; } | has "refused: wrong CRC" "CRC uyuşmuyor"
P='ACTION A = P;\nPROCEDURE P;'
refuse stp "$P VECTOR \$1; ENDPROC;" "VECTOR desteklenmiyor"
refuse stp "$P GOTO X; ENDPROC;" "Satır 2: X etiketi yok"
refuse stp "$P Y = 1; ENDPROC;" "Satır 2: Y tanımlı değil"
refuse stp 'ACTION A = P;\nPROCEDURE P USES P; CALL P; ENDPROC;' "kendini çağırıyor"
refuse stp 'ACTION ZEROIZE = P;\nPROCEDURE P; EXIT 0; ENDPROC;' "çalıştırılabilir işlem"
refuse stp "$P PRINT \"x; ENDPROC;" "tırnak kapanmamış"
refuse svf 'SIR 8 TDI (GG);' "geçersiz onaltılık"
refuse svf 'SIR 8 TDI (0F);\nPIO (HL);' "PIO desteklenmiyor"
refuse svf 'SIR 8 TDI (0F)' "; yok"
refuse svf 'hello world;' "SVF olmayabilir"

# Language rules with known answers
t() { printf "$P $2 ENDPROC;" > r.stp; compile r.stp r.bin > /dev/null && ./play r.bin 0 | head -c 2000 | has "rule: $1" "$3"; }
t "first array value has the highest index" 'INTEGER A[3] = 7, 8, 9; PRINT A[2], A[1], A[0];' "789"
t "slices, also reversed" 'BOOLEAN A[8] = $1E; BOOLEAN B[8]; B[7..0] = A[0..7]; PRINT A[], "/", B[], "/", A[4..1];' "1E/78/F"
t "copy inside one array" 'BOOLEAN A[16] = $1234; A[11..0] = A[15..4]; PRINT A[]; A[] = $1234; A[15..4] = A[11..0]; PRINT A[];' "1123
2344"
t "CEIL, FLOOR, LOG2, SQRT" 'INTEGER A = 7; PRINT CEIL(A/2), A/2, LOG2(A), FLOOR(LOG2(A)), CEIL(SQRT(A)), SQRT(A), ABS(-A), -A/2;' "4332327-3"
t "precedence" 'PRINT 1 + 2 * 3 == 7 && 6 & 3 == 2 || 0, 1 << 2 + 1, 7 - 2 - 1, ~0, !5;' "084-10"
t "INT and BOOL" 'BOOLEAN A[32]; A[] = BOOL(-2); PRINT INT(A[]), INT(A[15..0]), INT(A[0..3]);' "-2655347"
t "FOR runs once, keeps the last value" 'INTEGER I; FOR I = 5 TO 1; PRINT "x", I; NEXT I; FOR I = 0 TO 5 STEP 3; NEXT I; PRINT I;' "x5
6"
t "PUSH and POP" 'INTEGER A[2]; PUSH 1; PUSH 2; POP A[1]; POP A[0]; PRINT A[1], A[0];' "21"
t "division by zero stops" 'INTEGER A; PRINT 1 / A;' "sıfıra bölme"
t "index out of range stops" 'INTEGER A[2]; INTEGER I = 2; PRINT A[I];' "dizi sınırı aşıldı"
t "EXIT code" 'EXIT 1 + 2;' "error=4 detail=3 "
CANCEL=1 t "endless loop can be cancelled" 'L: GOTO L;' "İptal edildi"


if [ -n "$real" ]; then
    compile "$real" real.bin | has "real file: compiles, CRC is right" '"crc":true' '"device":"MPF300T"' '"skipped":1'
    export SIM_BUSY=2
    ./play real.bin 1 | has "real file: READ_IDCODE" "IDCODE = 5F8131CF" "error=0 "
    ./play real.bin 2 | has "real file: DEVICE_INFO" "QUERY_SECURITY = " "Factory Integrity Bits = 4BE48DC078655D41" "error=0 " "zeroized=0"
    SIM_ID=0x2F8131CF ./play real.bin 2 | has "real file: refuses engineering samples" "not compatible with MPF300(XT|T_ES|TS_ES)" "detail=6 "
fi
wait
[ ! -e failed ] && echo "ALL OK" || { echo "FAILED"; exit 1; }
