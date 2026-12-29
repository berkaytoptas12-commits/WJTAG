# SPDX-License-Identifier: MIT
# Writes one program as HEX, ELF and BIN, damaged variants, and flash.bin: what
# the first 64 KB of the flash must contain (0x100 + n: not in the file).
import random, struct, sys, os
out = sys.argv[1]; rnd = random.Random(5)
code = bytes(rnd.randrange(256) for _ in range(7001)); consts = bytes(rnd.randrange(256) for _ in range(333))
parts = [(0x08000000, code), (0x08000000 + 7020, b'\x12\x34\x56'), (0x0800C003, consts)]   # A small gap and a large one

def record(kind, address, data=b''):
    r = bytes([len(data)]) + struct.pack('>H', address) + bytes([kind]) + data
    return ':' + (r + bytes([-sum(r) & 255])).hex().upper()

def hexfile(parts):
    lines, base = [], None
    for address, data in parts:
        for i in range(0, len(data), 16):
            a = address + i
            high = a >> 16
            if high != base:
                base = high
                lines.append(record(4, 0, struct.pack('>H', high)))
            piece = data[i:i + 16]
            room = 0x10000 - (a & 0xFFFF)
            lines.append(record(0, a & 0xFFFF, piece[:room]))
            assert len(piece) <= room
    lines += [record(5, 0, struct.pack('>I', 0x08000101)), record(1, 0)]
    return '\r\n'.join(lines) + '\r\n'

def elf(parts, machine=40):
    head = 52 + 32 * (len(parts) + 1); body = b''; table = b''
    for i, (address, data) in enumerate(parts):
        # The last part runs in RAM and is stored in flash, like .data.
        run = 0x20000000 if i == len(parts) - 1 else address
        table += struct.pack('<8I', 1, head + len(body), run, address, len(data), len(data) + 100, 5, 4)
        body += data
    table += struct.pack('<8I', 1, 0, 0x20001000, 0x20001000, 0, 4096, 6, 4)    # .bss: nothing to load
    return b'\x7fELF\x01\x01\x01' + bytes(9) + struct.pack('<HHIIIIIHHHHHH', 2, machine, 1, 0x08000101, 52, 0, 0, 52, 32, len(parts) + 1, 40, 0, 0) + table + body

def write(name, data): open(os.path.join(out, name), 'wb').write(data if isinstance(data, bytes) else data.encode())
good = hexfile(parts); lines = good.split('\r\n')
write('fw.hex', good); write('mixed.hex', hexfile(parts[::-1]).lower().replace('\r\n', '\n')); write('fw.elf', elf(parts)); write('fw.bin', code)
write('checksum.hex', good.replace(lines[5], lines[5][:-1] + ('0' if lines[5][-1] != '0' else '1')))
write('short.hex', '\r\n'.join(lines[:20])); write('text.hex', 'hello\n'); write('empty.hex', record(1, 0) + '\n')
write('twice.hex', hexfile([parts[0], (0x08000010, b'\0' * 16)])); write('xtensa.elf', elf(parts, 94)); write('cut.elf', elf(parts)[:3000]); write('notelf.elf', b'x' * 100)
flash = [0x100] * 65536
for address, data in parts:
    for i, b in enumerate(data): flash[address - 0x08000000 + i] = b
write('flash.txt', ' '.join(map(str, flash)))
