# SPDX-License-Identifier: MIT
# usage: make_bit.py <output> <part> <IDCODE> <KB> [four]: a .bit file with the layout of
# Vivado's, random frames and a valid CRC. For the simulator only: a real FPGA
# must not get it. Prints size and hash.
import random, struct, sys
out, part, idcode, kb = sys.argv[1], sys.argv[2], int(sys.argv[3], 16), int(sys.argv[4])
w = lambda *v: b''.join(struct.pack('>I', x) for x in v)
n = kb * 256; frames = random.Random(7).randbytes(n * 4)
def crc(register, words, c=0):
    for d in words:
        v = register << 32 | d
        for _ in range(37):
            if (v ^ c) & 1: c ^= 0x82F63B78 << 1
            v >>= 1; c >>= 1
    return c
four = sys.argv[5:] == ['four']   # Reads its flash with four lines.
c = crc(2, struct.unpack('>%dI' % n, frames), crc(4, [1], crc(12, [idcode], crc(31, [0x6B]) if four else 0)))
data = b'\xff' * 32 + w(0x000000BB, 0x11220044) + b'\xff' * 8 + w(0xAA995566, 0x20000000, 0x30008001, 7, *([0x3003E001, 0x6B] if four else []), 0x30018001, idcode, 0x30008001, 1,
    0x30004000, 0x50000000 | n) + frames + w(0x30000001, c, 0x30008001, 5, 0x20000000, 0x30008001, 13) + w(0x20000000) * 100
field = lambda tag, text: tag + struct.pack('>H', len(text) + 1) + text.encode() + b'\0'
head = bytes.fromhex('00090ff00ff00ff00ff0000001') + field(b'a', 'top;UserID=0XFFFFFFFF;Version=2024.1') + field(b'b', part) + field(b'c', '2026/12/29') + field(b'd', '10:00:00')
open(out, 'wb').write(head + b'e' + struct.pack('>I', len(data)) + data)
h = 1469598103934665603
for b in data: h = (h ^ b) * 1099511628211 & (1 << 64) - 1
print('bytes=%d hash=%016x' % (len(data), h))
