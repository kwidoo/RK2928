#!/usr/bin/env python3
"""make_card.py <loader.bin> <factory FlashData (DDR init)> <zImage-dtb> <out dir>
Makes the pieces for the card, never opens a device:
  idb.bin     for LBA 1088: ID block, DDR init, loader (second place where the BootROM looks on a card;
              LBA 64 stays empty, the factory loader in NAND reads that one)
  header.bin  for LBA 2047: where the kernel is, its length and sum
  kernel.bin  for LBA 16384 (reserved sectors of partition 1), padded to whole sectors
"""
import sys, struct, os, hashlib
IDB, HDR, KERNEL, KDST, END = 1088, 2047, 16384, 0x60408000, 40960
def rc4(b, k=bytes.fromhex('7c4e0304550509072d2c7b38170d1711')):       # public Rockchip IDB key
    s = list(range(256)); j = 0
    for i in range(256): j = (j + s[i] + k[i % 16]) & 255; s[i], s[j] = s[j], s[i]
    i = j = 0; o = bytearray()
    for c in b:
        i = (i + 1) & 255; j = (j + s[i]) & 255; s[i], s[j] = s[j], s[i]; o.append(c ^ s[(s[i] + s[j]) & 255])
    return bytes(o)
enc = lambda b: b''.join(rc4(b[i:i + 512]) for i in range(0, len(b), 512))
pad = lambda b, n: b + bytes(-len(b) % n)
ld, ddr, z = (open(f, 'rb').read() for f in sys.argv[1:4]); out = sys.argv[4]
assert len(ddr) == 4096 and enc(ddr)[:4] == b'RK30', 'not the DDR init of loader 1.24'
ld = pad(ld, 2048); n = len(ld) // 512
h = bytearray(512); struct.pack_into('<I', h, 0, 0x0ff0aa55)
struct.pack_into('<HH', h, 0x0c, 4, 4); struct.pack_into('<HH', h, 0x1fa, 8, 8 + n)
idb = enc(bytes(h) + bytes(1536)) + ddr + enc(ld)
assert idb[:4] == bytes.fromhex('3b8cdcfc') and IDB + len(idb) // 512 <= HDR
k = pad(z, 512); assert KERNEL + len(k) // 512 <= END and struct.unpack_from('<I', z, 0x24)[0] == 0x016f2818
s = 0
for w in struct.unpack('<%dI' % (len(k) // 4), k): s = (((s << 1) | (s >> 31)) + w) & 0xffffffff
hd = struct.pack('<5I', 0x34303152, KERNEL, len(z), s, KDST).ljust(512, b'\0')
os.makedirs(out, exist_ok=True)
for f, d, l in (('idb.bin', idb, IDB), ('header.bin', hd, HDR), ('kernel.bin', k, KERNEL)):
    open(os.path.join(out, f), 'wb').write(d); print('%-10s LBA %5d..%5d  %s' % (f, l, l + len(d) // 512 - 1, hashlib.sha256(d).hexdigest()))
