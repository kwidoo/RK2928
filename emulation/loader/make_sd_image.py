#!/usr/bin/env python3
"""Makes image FILES for a spare SD card. It never opens a device.

  probe : IDB tag and "run on sd0" flag only, no parameter, no kernel.
  boot  : the same plus parameter and boot.img with the given kernel.
Layout (from loader 1.24, see REPORT.md): LBA 64 IDB, storage starts at LBA
0x2000 (FwPartOffset); parameter copies every 0x400 sectors; partition offsets
of mtdparts count from the storage start.
Usage: make_sd_image.py probe OUT.img
       make_sd_image.py boot  OUT.img KERNEL
"""
import sys, struct, hashlib
FW, S = 0x2000, 512
MACHINE, ATAG, KADDR, RADDR = 2928, 0x60000800, 0x60408000, 0x62000000
def crc(b):
    c = 0
    for x in b:
        c ^= x << 24
        for _ in range(8): c = ((c << 1) ^ 0x04c10db7 if c & 0x80000000 else c << 1) & 0xffffffff
    return c
PARAM = f"""FIRMWARE_VER:0.0.1
MACHINE_MODEL:R104-STAGE0
MACHINE_ID:007
MANUFACTURER:rockchip
MAGIC: 0x5041524B
ATAG: {ATAG:#010x}
MACHINE: {MACHINE}
CHECK_MASK: 0x80
KERNEL_IMG: {KADDR:#010x}
CMDLINE: r104.stage0=1 initrd={RADDR:#010x},0x800000 mtdparts=rk29xxnand:0x00002000@0x00002000(misc),0x00004000@0x00004000(kernel),0x00004000@0x00008000(boot),0x00004000@0x0000c000(recovery),0x00004000@0x00010000(backup)
"""
def bootimg(kernel):
    page = 0x4000; rd = b'\0' * 512                      # dummy: the real initramfs is inside zImage
    f = [len(kernel), KADDR, len(rd), RADDR, 0, 0x60f00000, 0x60088000, page]
    tail = b'\0' * 8 + b'r104-stage0'.ljust(16, b'\0') + b'\0' * 512
    h = hashlib.sha1()
    for p in (kernel, struct.pack('<I', len(kernel)), rd, struct.pack('<I', len(rd)), struct.pack('<I', 0),
              struct.pack('<II', f[6], f[7]), tail): h.update(p)
    pad = lambda b: b + b'\0' * (-len(b) % page)
    return pad(b'ANDROID!' + struct.pack('<8I', *f) + tail + h.digest().ljust(32, b'\0')) + pad(kernel) + pad(rd)
mode, out = sys.argv[1], sys.argv[2]
end = FW + (0x14000 if mode == 'boot' else 0x2400)
img = bytearray(end * S)
def put(lba, b): img[lba * S:lba * S + len(b)] = b
def rc4(b, key=bytes.fromhex('7c4e0304550509072d2c7b38170d1711')):   # public Rockchip IDB key
    s = list(range(256)); j = 0
    for i in range(256): j = (j + s[i] + key[i % 16]) & 255; s[i], s[j] = s[j], s[i]
    o = bytearray(); i = j = 0
    for x in b:
        i = (i + 1) & 255; j = (j + s[i]) & 255; s[i], s[j] = s[j], s[i]; o.append(x ^ s[(s[i] + s[j]) & 255])
    return bytes(o)
# Tag 0x0ff0aa55 and nothing else: every size field reads as zero, so there is no code to start.
put(64, rc4(struct.pack('<I', 0x0ff0aa55) + bytes(508)))
assert struct.unpack_from('<I', img, 64 * S)[0] == 0xfcdc8c3b   # value compared at 0x6008c3d4 of the loader
for n in (66, 67): put(n, rc4(bytes(512)))
img[65 * S + 0x68:65 * S + 0x6c] = struct.pack('<I', 1)  # 1 = "run on sd0"
if mode == 'boot':
    p = PARAM.encode(); blob = b'PARM' + struct.pack('<I', len(p)) + p + struct.pack('<I', crc(p))
    for i in range(8): put(FW + i * 0x400, blob)
    bi = bootimg(open(sys.argv[3], 'rb').read())
    if len(bi) > 0x4000 * S: sys.exit('boot.img does not fit its partition')
    put(FW + 0x8000, bi)
open(out, 'wb').write(img)
print(out, len(img), 'bytes', hashlib.md5(img).hexdigest())
