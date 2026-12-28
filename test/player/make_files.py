#!/usr/bin/env python3
"""Writes synthetic STAPL and SVF files that program the simulated FPGA.

The structure follows files written by Libero. The data is random, so a real
FPGA rejects it. Prints the number of frames and the hash that the simulator
must report.  usage: make_files.py <folder> [frames]
"""
import random, sys

folder, frames = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 700
rnd = random.Random(7)
# Compressible in places, like a real bitstream.
data = b''.join(rnd.choice((bytes(16), rnd.randbytes(16), bytes(range(16)))) for _ in range(frames))

def frame(i): return data[16 * i:16 * i + 16]
def hexbits(b): return b[::-1].hex().upper()

def aca(raw):
    """Compress as JESD71 describes: literals of 3 bytes, or repetitions."""
    bits = []
    def put(v, n): bits.extend(v >> k & 1 for k in range(n))
    put(len(raw), 32)
    i, seen = 0, {}
    while i < len(raw):
        best = 0
        for at in reversed(seen.get(raw[i:i + 4], [])[-8:]):
            if i - at > 8191: break
            n = 0
            while n < 255 and i + n < len(raw) and raw[at + n] == raw[i + n]: n += 1
            if n > best: best, offset = n, i - at
        step = best if best >= 4 else 3
        if best >= 4:
            put(1, 1); put(offset, min(i, 8191).bit_length()); put(best, 8)
        else:
            put(0, 1)
            for k in range(3):
                if i + k < len(raw): put(raw[i + k], 8)
        for k in range(i, min(i + step, len(raw))): seen.setdefault(raw[k:k + 4], []).append(k)
        i += step
    chars = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_@'
    text = ''.join(chars[sum(b << k for k, b in enumerate(bits[j:j + 6]))] for j in range(0, len(bits), 6))
    return '\n        '.join(text[k:k + 72] for k in range(0, len(text), 72))

def crc(text):
    c = 0xffff
    for b in text.encode():
        c ^= b
        for _ in range(8): c = c >> 1 ^ 0x8408 if c & 1 else c >> 1
    return ~c & 0xffff

STAPL = '''NOTE "CREATOR" "make_files.py";
NOTE "DEVICE" "MPF300T";
NOTE "IDCODE" "0F8131CF";
NOTE "DESIGN" "simulated";
ACTION PROGRAM "Program the array" = VERIFY_IDCODE, INIT RECOMMENDED, NEVER OPTIONAL, DO_PROGRAM, FINISH;
ACTION VERIFY = VERIFY_IDCODE, INIT, SET_VERIFY, DO_PROGRAM, FINISH;
ACTION ZEROIZE_UNRECOVERABLE = DO_ZEROIZE;

DATA GV;
    BOOLEAN PASS = 1;
    BOOLEAN ID[32];
    INTEGER MODE = 1;
    INTEGER POLL;
    BOOLEAN RESULT[128];
    BOOLEAN MODEBITS[8];
ENDDATA;
DATA STREAM;
    INTEGER FRAMES = %(frames)d;   ' the bitstream
    BOOLEAN DATASTREAM[%(bits)d] = %(data)s;
ENDDATA;

PROCEDURE SET_VERIFY USES GV; MODE = 2; ENDPROC;
PROCEDURE NEVER; EXIT 99; ENDPROC;
PROCEDURE DO_ZEROIZE; IRSCAN 8, $e6; ENDPROC;
PROCEDURE VERIFY_IDCODE USES GV;
    FREQUENCY 4000000 HZ;
    WAIT RESET, 5 CYCLES;
    IRSTOP IRPAUSE; DRSTOP DRPAUSE;
    IRSCAN 8, $0f;
    DRSCAN 32, $00000000, CAPTURE ID[], COMPARE $0f8131cf, $0fffffff, PASS;
    EXPORT "IDCODE", ID[];
    IF (!PASS) THEN EXIT 6;
ENDPROC;
PROCEDURE POLL_READY USES GV;
    PASS = 0;
    FOR POLL = 1000 TO 0 STEP -1;
        IF (PASS) THEN GOTO SKIP;
        DRSCAN 128, $0, CAPTURE RESULT[127..0];
        IF (RESULT[127] == 0) THEN PASS = 1;
        IF (PASS) THEN POLL = 0;
        IF (PASS == 0) THEN IRSCAN 8, $ee;
        SKIP: WAIT IRPAUSE, 10 USEC, IRPAUSE;
    NEXT POLL;
    IF (!PASS) THEN EXIT -32;
    IF (RESULT[3]) THEN EXIT 10;
ENDPROC;
PROCEDURE INIT USES GV;
    IRSCAN 8, $0b; DRSCAN 32, $0; WAIT IDLE, 3 CYCLES;
ENDPROC;
PROCEDURE DO_PROGRAM USES GV, STREAM, POLL_READY;
    INTEGER N;
    MODEBITS[7..0] = BOOL(MODE);
    IRSCAN 8, $ae; DRSCAN 8, MODEBITS[]; WAIT IDLE, 3 CYCLES;
    FOR N = 0 TO FRAMES - 1;
        IRSCAN 8, $ee;
        DRSCAN 128, DATASTREAM[(N * 128 + 127)..(N * 128)];
        WAIT IDLE, 3 CYCLES, 10 USEC, DRPAUSE;
        CALL POLL_READY;
        %(percent)s
    NEXT N;
    PRINT "Frames: ", N + 1, CHR$(33);
ENDPROC;
PROCEDURE FINISH USES GV;
    IRSCAN 8, $0c; WAIT IDLE, 3 CYCLES; STATE RESET;
ENDPROC;
'''

def write(name, text): open(f'{folder}/{name}', 'w').write(text)
def stapl(name, literal, percent=''):
    t = STAPL % dict(frames=frames, bits=len(data) * 8, data=literal, percent=percent)
    write(name, t + 'CRC %04X;\n' % crc(t))
stapl('hex.stp', '$' + hexbits(data))
stapl('aca.stp', '@' + aca(data), 'EXPORT "PERCENT_DONE", N * 100 / FRAMES;')
t = STAPL % dict(frames=frames, bits=len(data) * 8, data='$' + hexbits(data), percent='')
write('badcrc.stp', t + 'CRC %04X;\n' % (crc(t) ^ 1))

busy = f'TDO ({"0" * 32}) MASK (8{"0" * 31})'
svf = ['! make_files.py', 'TRST OFF;', 'ENDIR IRPAUSE; ENDDR DRPAUSE;', 'FREQUENCY 4E6 HZ;', 'STATE RESET IDLE;',
       'SIR 8 TDI (0F) SMASK (FF);', 'SDR 32 TDI (00000000) TDO (0F8131CF) MASK (0FFFFFFF);',
       'SIR 8 TDI (0B);', 'SDR 32 TDI (0);', 'RUNTEST IDLE 3 TCK 1.0E-05 SEC ENDSTATE IDLE; // enable',
       'SIR 8 TDI (AE);', 'SDR 8 TDI (01);', 'RUNTEST 3 TCK;']
for i in range(frames):
    svf += ['SIR 8 TDI (EE);', f'SDR 128 TDI ({hexbits(frame(i))[:20]}\n\t{hexbits(frame(i))[20:]});', 'RUNTEST IDLE 3 TCK 1E-5 SEC;',
            f'SIR 8 TDI (EE);', f'SDR 128 TDI ({"0" * 32}) {busy};']
svf += ['SIR 8 TDI (0C);', 'RUNTEST IDLE 3 TCK;', 'STATE RESET;', '']
write('program.svf', '\n'.join(svf))
write('mismatch.svf', '\n'.join(svf).replace('TDO (0F8131CF)', 'TDO (0F8121CF)'))

h = 0xcbf29ce484222325
for b in data: h = (h ^ b) * 0x100000001b3 % 2**64
print(f'frames={frames} data={h:016x}')
