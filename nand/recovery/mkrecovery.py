#!/usr/bin/env python3
"""Packs a zImage-dtb into the boot image format that loader RK292x 1.24 accepts.
mkrecovery.py <zImage-dtb> <out.img> [--check <factory.img>]
Fields come from the factory recovery.img: kernel 0x60408000, ramdisk 0x62000000, page 16384.
SHA1 is computed the way the loader does it (0x60096df0): over data, sizes, tags, page, unused, name, cmdline."""
import struct, hashlib, sys
PAGE = 16384
def digest(h, kernel, ramdisk):
    ks, ka, rs, ra, ss, sa, tags, page = struct.unpack_from('<8I', h, 8)
    s = hashlib.sha1()
    s.update(kernel); s.update(struct.pack('<I', ks)); s.update(ramdisk); s.update(struct.pack('<I', rs))
    s.update(struct.pack('<I', ss)); s.update(h[32:40]); s.update(h[40:48]); s.update(h[48:64]); s.update(h[64:576])
    return s.digest() + bytes(12)
pad = lambda d: d + bytes(-len(d) % PAGE)
def pack(kernel, ramdisk=b''):
    h = bytearray(PAGE); h[0:8] = b'ANDROID!'
    struct.pack_into('<8I', h, 8, len(kernel), 0x60408000, len(ramdisk), 0x62000000, 0, 0x60f00000, 0x60088000, PAGE)
    h[576:608] = digest(h, kernel, ramdisk)
    return bytes(h) + pad(kernel) + pad(ramdisk)
def check(img):
    ks, _, rs = struct.unpack_from('<3I', img, 8); o = PAGE + (ks + PAGE - 1) // PAGE * PAGE
    return digest(img[:PAGE], img[PAGE:PAGE + ks], img[o:o + rs]) == img[576:608]
if __name__ == '__main__':
    if sys.argv[1] == '--check': print(sys.argv[2], 'SHA', 'OK' if check(open(sys.argv[2], 'rb').read()) else 'BAD'); sys.exit()
    d = pack(open(sys.argv[1], 'rb').read()); assert check(d); assert len(d) <= 16 << 20
    open(sys.argv[2], 'wb').write(d); print(sys.argv[2], len(d), 'bytes', hashlib.sha256(d).hexdigest())
