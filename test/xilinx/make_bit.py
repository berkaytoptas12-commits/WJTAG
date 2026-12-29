# SPDX-License-Identifier: MIT
# usage: make_bit.py <output> <part> <IDCODE> <KB>: a .bit file with the layout of
# Vivado's and random frames. For the simulator only. Prints size and hash.
import random, struct, sys
out, part, idcode, kb = sys.argv[1], sys.argv[2], int(sys.argv[3], 16), int(sys.argv[4])
w = lambda *v: b''.join(struct.pack('>I', x) for x in v)
n = kb * 256; frames = random.Random(7).randbytes(n * 4)
data = b'\xff' * 32 + w(0x000000BB, 0x11220044) + b'\xff' * 8 + w(0xAA995566, 0x20000000, 0x30008001, 7, 0x30018001, idcode, 0x30008001, 1,
    0x30004000, 0x50000000 | n) + frames + w(0x30008001, 5, 0x20000000, 0x30008001, 13) + w(0x20000000) * 100
field = lambda tag, text: tag + struct.pack('>H', len(text) + 1) + text.encode() + b'\0'
head = bytes.fromhex('00090ff00ff00ff00ff0000001') + field(b'a', 'top;UserID=0XFFFFFFFF;Version=2024.1') + field(b'b', part) + field(b'c', '2026/12/29') + field(b'd', '10:00:00')
open(out, 'wb').write(head + b'e' + struct.pack('>I', len(data)) + data)
h = 1469598103934665603
for b in data: h = (h ^ b) * 1099511628211 & (1 << 64) - 1
print('bytes %d, hash %016x' % (len(data), h))
