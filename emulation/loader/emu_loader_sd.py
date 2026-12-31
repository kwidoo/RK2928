#!/usr/bin/env python3
"""Runs the board's own loader 1.24 (decrypted FlashBoot) against an SD image file.

Replaced by Python: SD block read/write and SD command calls. Everything else is
the real loader code. NAND registers at 0x10500000 are only watched: any access
is counted. With --no-card the SD init fails, as with an empty slot.
Usage: emu_loader_sd.py <FlashBoot.sec> <card.img | --no-card> [seconds] [dump file]
"""
import sys, time, struct, collections
from unicorn import *
from unicorn.arm_const import *
code = open(sys.argv[1], 'rb').read()
card = None if sys.argv[2] == '--no-card' else open(sys.argv[2], 'rb').read()
limit = float(sys.argv[3]) if len(sys.argv) > 3 else 30
uc = Uc(UC_ARCH_ARM, UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
uc.mem_map(0x60000000, 0x40000000); uc.mem_write(0x60000000, code)
uc.mem_map(0x00000000, 0x10000); uc.mem_map(0x10080000, 0x2000)
t0 = time.time(); regs = {}; nand = collections.Counter(); reads = []; writes = []; cmds = collections.Counter()
def io(base, size):
    def r(u, off, sz, _):
        a = base + off
        if 0x10500000 <= a < 0x10510000: nand['R', a, u.reg_read(UC_ARM_REG_PC)] += 1
        if a == 0x20044004: return (0xffffffff - int((time.time() - t0) * 24e6)) & 0xffffffff
        if a == 0x20068014: return 0x60
        if a == 0x2006807c: return 0x06
        if 0x20000000 <= a < 0x20000040 and a & 0xf == 4: return 0x1441   # PLL locked
        if a == 0x2006c008: return regs.get(a, 0) | 0x40        # ADC ready, key released
        if a == 0x2006c000: return 1023
        if a == 0x20088050: return 0
        if 0x10138700 <= a < 0x10138800: return 0
        return regs.get(a, 0)
    def w(u, off, sz, v, _):
        a = base + off
        if 0x10500000 <= a < 0x10510000: nand['W', a, u.reg_read(UC_ARM_REG_PC)] += 1
        if a == 0x20068000 and not regs.get(0x2006800c, 3) & 0x80: sys.stdout.write(chr(v & 0xff)); sys.stdout.flush()
        regs[a] = v
    uc.mmio_map(base, size, r, None, w, None)
io(0x10100000, 0x500000); io(0x20000000, 0x100000)
def ret(u, v): u.reg_write(UC_ARM_REG_R0, v); u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
def cmd(u, a, s, _):
    c, p = u.reg_read(UC_ARM_REG_R0), u.reg_read(UC_ARM_REG_R1)
    cmds[c] += 1
    if c == 7 and card: u.mem_write(p + 4, struct.pack('<I', len(card) // 512))
    ret(u, 0 if card else 1)
def rd(u, a, s, _):
    i, lba, n, buf = (u.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
    reads.append((i, lba, n))
    d = card[lba * 512:(lba + n) * 512]; u.mem_write(buf, d + bytes(n * 512 - len(d))); ret(u, 0)
def wr(u, a, s, _):
    writes.append(tuple(u.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))); ret(u, 0)
jump = []
def kern(u, a, s, _):
    jump.append([u.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_CPSR)]); u.emu_stop()
usb = []
def usbstart(u, a, s, _): usb.append(1); u.emu_stop()
for f, a in ((cmd, 0x6008d9e8), (rd, 0x6008d848), (wr, 0x6008d910), (kern, 0x60408000)): uc.hook_add(UC_HOOK_CODE, f, None, a, a)
uc.hook_add(UC_HOOK_MEM_UNMAPPED, lambda u, c, a, s, v, _: print(f'\n[emu] unmapped {a:#x} pc {u.reg_read(UC_ARM_REG_PC):#x} lr {u.reg_read(UC_ARM_REG_LR):#x}') and False)
m = struct.unpack_from('<I', code, 0x2f4)[0]  # word the start code expects its own tag in
uc.mem_write(m, code[0x208:0x20c])
uc.reg_write(UC_ARM_REG_CPSR, 0xd3); uc.reg_write(UC_ARM_REG_SP, 0x10081ff0)
try: uc.emu_start(0x60000000, 0xfffffffc, timeout=int(limit * 1e6))
except UcError as e: print('\n[emu]', e)
print(f'\n[emu] pc {uc.reg_read(UC_ARM_REG_PC):#x}; SD reads {len(reads)}: {reads[:14]}{"..." if len(reads) > 14 else ""}')
print('[emu] SD writes:', writes or 'none')
ctl = {k: n for k, n in nand.items() if k[1] < 0x10501000}; buf = {k: n for k, n in nand.items() if k[1] >= 0x10501000}
print('[emu] NAND controller registers (0x10500000-0x10500fff):', sum(ctl.values()), sorted({hex(k[1]) for k in ctl}) or '')
print('[emu] NAND controller SRAM buffer (0x10501000+):', sum(buf.values()), 'accesses,', sorted({k[0] for k in buf}), 'pc', sorted({hex(k[2]) for k in buf}))
if jump:
    r0, r1, r2, ps = jump[0]; print(f'[emu] JUMP to 0x60408000: r0={r0:#x} r1={r1} r2={r2:#x} cpsr={ps:#x}')
    print('[emu] ATAGs:', bytes(uc.mem_read(r2, 600)).split(b'\0\0\0\0\0\0\0\0')[0][:28].hex(), bytes(uc.mem_read(r2 + 28, 500)).split(b'\0')[0].decode('latin1'))
    print('[emu] PL310 control', regs.get(0x10138100), ' GPIO1 data/dir', hex(regs.get(0x20080000, 0)), hex(regs.get(0x20080004, 0)))
    if len(sys.argv) > 4: open(sys.argv[4], 'wb').write(bytes(uc.mem_read(0x60000000, 0x2800000)))
