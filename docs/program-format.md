# Program format

`main/web/loader.js` compiles SVF, STAPL, Xilinx BIT, HEX, ELF and BIN files in the browser to this format;
`components/player` and `components/stm32` run it on the board. The board checks everything it reads.

All numbers are little endian. *Number* below means unsigned LEB128 (7 bits per byte,
least significant first, at most 32 bits). Bit strings start with the bit that is shifted first,
in bit 0 of byte 0.

## Header (56 bytes, `player_header_t`)

| Offset | Size | Content |
|---|---|---|
| 0 | 4 | `WJTG` |
| 4 | 1 | version, 1 |
| 5 | 1 | kind: 1 STAPL, 2 SVF, 3 firmware, 4 Xilinx flash |
| 6 | 2 | number of STAPL actions |
| 8 | 4 | size of the whole program; 0 in a stream |
| 12 | 4 | CRC-32 of everything from offset 16; 0 in a stream |
| 16 | 8 | code: offset, length |
| 24 | 8 | constant data: offset, length |
| 32 | 8 | information for the web page (JSON): offset, length |
| 40 | 4 | offset of the action table: one 32-bit code address per action |
| 44 | 4 | STAPL: bits of Boolean variables; Xilinx flash: 1 if the design reads it with four lines |
| 48 | 4 | STAPL: number of integer variables |
| 52 | 4 | SVF: bytes of the longest scan segment |

A stream is a header, with only the last field used, followed directly by the operations.

## Firmware

The code is a table of segments, three 32-bit numbers each: address, length and offset in the constant data.
Addresses and lengths are multiples of 8, the addresses ascend and the segments do not overlap.

## Xilinx flash

The code are SVF operations that load the bridge design, the constant data is what goes into the flash from address 0.

## SVF operations

A BIT file becomes the same operations. Its "lines" are steps: 1 IDCODE, 2 clearing, 3 data, 4 CRC, 5 DONE.

`HIR`, `TIR`, `HDR` and `TDR` are merged into the scans. States are numbered as in `jtag_state_t`.

| Code | Name | Operands |
|---|---|---|
| 0 | END | |
| 1 | SCAN | flags, number: bits, number: lines since the last scan, TDI, expected TDO, mask |
| 2 | END_STATE | 0 DR or 1 IR, state |
| 3 | STATE | state |
| 4 | RUN | state, end state, number: cycles, number: microseconds |
| 5 | FREQUENCY | number: kHz, 0 for no limit |
| 6 | TRST | level |
| 7 | PROGRESS | percent |

SCAN flags: 1 IR, 2 expected TDO follows, 4 compare with the previous expected TDO, 8 mask follows,
16 previous mask (otherwise all ones), 32 first segment, 64 last segment. Only PROGRESS may come between the segments of a scan.

## STAPL byte code

A stack machine with 32-bit integers, see `components/player/vm.c` for the operations. Scalars and integer
arrays are integer variables. Boolean arrays are bits in RAM; arrays that are never written, such as the
bitstream, stay in the constant data, with bit 31 set in their address.

The compiler leaves out all actions and procedures whose name contains `ZEROIZE`. Not supported: recursion,
`VECTOR` and `VMAP`, comparison of arrays longer than 32 bits, and more than 32 actions.
