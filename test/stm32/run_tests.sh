#!/bin/bash
# Tests the STM32 programmer (components/stm32) and the conversion of HEX, ELF
# and BIN files (main/web/loader.js) with a simulated chip.
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$T/../..
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$W"
gcc -g -O2 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Wno-unused-parameter -std=gnu11 \
    -I"$T/host" -I"$T" -I"$T/../fpga/host" -I"$T/../fpga" -I"$R/components/jtag/include" -I"$R/components/stm32/include" -I"$R/components/stm32" \
    -o run "$T/run_host.c" "$T/stm32_sim.c" "$R/components/jtag/jtag.c" "$R/components/stm32/stm32.c" "$R/components/stm32/dap.c"
./run
ok() { echo "ok    $1"; }; bad() { echo "FAIL  $1"; failed=1; }
python3 -I "$T/make_files.py" .
for f in fw.hex mixed.hex fw.elf; do
    node "$T/../player/compile.js" $f $f.out > $f.txt && ./run $f.out flash.txt && ok "$f in the flash" || { bad $f; cat $f.txt; }
done
node "$T/../player/compile.js" fw.bin fw.bin.out 0x08002000 > fw.bin.txt && ./run fw.bin.out <(python3 -I -c "
c = open('fw.bin', 'rb').read(); print(*([256] * 0x2000 + list(c) + [256] * (0xE000 - len(c))))") && ok "fw.bin at an address" || bad fw.bin
reject() { node "$T/../player/compile.js" $1 x.out > x.txt || true; grep -q "ERROR.*$2" x.txt && ok "$1 rejected: $(cat x.txt)" || { bad $1; cat x.txt; }; }
reject checksum.hex "Satır 6.*toplam"; reject short.hex yarım; reject text.hex "Satır 1"; reject empty.hex "veri yok"
reject twice.hex "iki farklı"; reject xtensa.elf ARM; reject cut.elf bozuk; reject notelf.elf "ELF dosyası değil"
[ -z "$failed" ] && echo "FILES OK" || exit 1
