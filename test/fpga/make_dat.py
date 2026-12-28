#!/usr/bin/env python3
"""Writes a synthetic .dat file with the layout that DirectC reads.

For the simulator only. A real FPGA rejects it: the frames are random data.
"""
import argparse, random, struct

def crc16(data):
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0x8408 if c & 1 else c >> 1
        table.append(c)
    crc = 0
    for b in data:
        crc = (crc >> 8) ^ table[(crc ^ b) & 0xFF]
    return crc

def build(frames=(5, 3000, 40), erase=(7,), family=7, idcode=0x0F8131CF, bsr_bits=2100, seed=1):
    rnd = random.Random(seed)
    counts = list(frames) + list(erase)
    packed = sum(n << (22 * i) for i, n in enumerate(counts))
    blocks = {
        1: rnd.randbytes(16),                                          # user info
        3: rnd.randbytes((bsr_bits + 7) // 8),                         # BSR pattern
        4: bytes(rnd.choice((0, 0, 255)) for _ in range((bsr_bits + 7) // 8)),
        5: packed.to_bytes((22 * len(counts) + 7) // 8 + 4, 'little'), # frames per component
        8: rnd.randbytes(16 * sum(frames)),
        9: rnd.randbytes(16 * sum(erase)),
    }
    table = 80
    h = bytearray(table)
    h[0:24] = b'Designer simulated file\0'[:24]
    h[24] = table
    h[36] = family
    struct.pack_into('<II', h, 37, idcode, 0x0FFFFFFF)
    struct.pack_into('<HHHHHH', h, 49, 0, bsr_bits, len(counts), len(frames), len(erase), len(frames))
    h[69] = 13                                                         # MPF300T production
    h[table - 1] = len(blocks)
    addr, records, body = table + 9 * len(blocks), b'', b''
    for i, data in blocks.items():
        records += struct.pack('<BII', i, addr + len(body), len(data))
        body += data
    size = addr + len(body) + 2
    struct.pack_into('<I', h, 25, size)
    out = bytes(h) + records + body
    return out + struct.pack('<H', crc16(out)), blocks

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('output')
    p.add_argument('--frames', type=int, default=3000, help='frames in the fabric component')
    p.add_argument('--family', type=int, default=7)
    p.add_argument('--idcode', type=lambda s: int(s, 0), default=0x0F8131CF)
    p.add_argument('--seed', type=int, default=1)
    a = p.parse_args()
    data, _ = build((5, a.frames, 40), family=a.family, idcode=a.idcode, seed=a.seed)
    open(a.output, 'wb').write(data)
    print(f'{a.output}: {len(data)} bytes')
