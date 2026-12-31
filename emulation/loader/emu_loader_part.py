#!/usr/bin/env python3
"""Runs the board's own loader 1.24 against partition contents given as files (above the FTL).
Replaced: storage init, sector read, sector write, IRQ driven USB. Everything that picks,
checks and starts an image is the real loader code.
emu_loader_part.py fb.sec CASE key=value...  keys: parameter misc kernel boot recovery (files), flag=N (OS_REG4/5 boot flag), bad=lba,lba (read errors)"""
import sys, time, struct, collections, re
from unicorn import *; from unicorn.arm_const import *
kv = dict(a.split('=', 1) for a in sys.argv[2:])
OFF = dict(misc=0x2000, kernel=0x4000, boot=0xc000, recovery=0x14000, backup=0x1c000)
def crc(d):
    c = 0
    for b in d:
        c ^= b << 24
        for _ in range(8): c = ((c << 1) ^ 0x04c10db7 if c & 0x80000000 else c << 1) & 0xffffffff
    return c
disk = {}
def put(lba, d):
    d += bytes(-len(d) % 512)
    for i in range(0, len(d), 512): disk[lba + i // 512] = d[i:i + 512]
p = open(kv['parameter'], 'rb').read(); blob = b'PARM' + struct.pack('<I', len(p)) + p + struct.pack('<I', crc(p))
if kv.get('param', 'ok') == 'ok':
    for o in range(0, 0x2000, 0x400): put(o, blob)
for k, o in OFF.items():
    if kv.get(k): put(o, open(kv[k], 'rb').read())
bad = set(int(x, 0) for x in kv.get('bad', '').split(',') if x)
code = open(sys.argv[1], 'rb').read()
uc = Uc(UC_ARCH_ARM, UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
uc.mem_map(0x60000000, 0x40000000); uc.mem_write(0x60000000, code)
uc.mem_map(0, 0x10000); uc.mem_map(0x10080000, 0x2000)
regs = {}; seen = collections.OrderedDict(); t = [0]
if 'flag' in kv:
    v = 0x5242c300 | int(kv['flag'], 0); regs[0x200081d8] = v & 0xffff; regs[0x200081dc] = v >> 16
def io(base, size):
    def r(u, off, sz, _):
        a = base + off; t[0] += 240
        if a == 0x20044004: return (0xffffffff - t[0]) & 0xffffffff
        if a == 0x20068014: return 0x60
        if a == 0x2006807c: return 0x06
        if 0x20000000 <= a < 0x20000040 and a & 0xf == 4: return 0x1441
        if a == 0x2006c008: return regs.get(a, 0) | 0x40
        if a == 0x2006c000: return int(kv.get('adc', '1023'))
        if a == 0x20088050: return int(kv.get("board", "1"))
        if 0x10138700 <= a < 0x10138800: return 0
        return regs.get(a, 0)
    def w(u, off, sz, v, _):
        a = base + off
        if a == 0x20068000 and not regs.get(0x2006800c, 3) & 0x80: sys.stdout.write(chr(v & 0xff)); return
        if 0x20008000 <= a < 0x20009000 and a in (0x200081d8, 0x200081dc):
            m = v >> 16; v = (regs.get(a, 0) & ~m & 0xffff) | (v & m)
        regs[a] = v; seen[a] = v
    uc.mmio_map(base, size, r, None, w, None)
io(0x10100000, 0x500000); io(0x20000000, 0x100000)
R = lambda u, *n: [u.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
def ret(u, v): u.reg_write(UC_ARM_REG_R0, v & 0xffffffff); u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
sysn = []; rd = []; wrt = []; out = []
def part(l): return max((o, k) for k, o in dict(OFF, parameter=0).items() if o <= l)[1]
def fread(u, *_):
    l, b, n, _x = R(u); n &= 0xffff
    if not rd or rd[-1] != part(l): rd.append(part(l))
    if any(l <= x < l + n for x in bad): return ret(u, -1)
    u.mem_write(b, b''.join(disk.get(l + i, bytes(512)) for i in range(n))); ret(u, 0)
def fwrite(u, *_):
    l, b, n, _x = R(u); n &= 0xffff; d = bytes(u.mem_read(b, n * 512)); wrt.append((part(l), hex(l), n)); put(l, d); ret(u, 0)
def init(u, *_): ret(u, 0)
def sysr(u, *_): u.mem_write(R(u)[1], bytes(512)); ret(u, 0)
def sysw(u, *_): sysn.append(R(u)[0]); ret(u, 0)
def zero(u, *_): ret(u, 0)
def stop(tag):
    def f(u, *_): out.append(tag); u.emu_stop()
    return f
def kern(u, *_): out.append('KERNEL r0=%x r1=%d r2=%x r3=%x' % tuple(R(u)) + ' cpsr=%x' % u.reg_read(UC_ARM_REG_CPSR)); u.emu_stop()
for f, a in ((init, 0x600809bc), (fread, 0x60080b78), (fwrite, 0x60080bc4), (sysr, 0x60080c2c), (sysw, 0x60080c7c), (zero, 0x60080a34), (zero, 0x60080a64),
             (stop('ROCKUSB'), 0x6008185c), (stop('RESET'), 0x600805f0), (kern, 0x60408000)):
    uc.hook_add(UC_HOOK_CODE, f, None, a, a)
uc.hook_add(UC_HOOK_CODE, stop('EXCEPTION'), None, 0x40, 0x58)
uc.hook_add(UC_HOOK_MEM_UNMAPPED, lambda u, c, a, s, v, _: print(f'\n[emu] unmapped {a:#x} pc {u.reg_read(UC_ARM_REG_PC):#x}') and False)
m = struct.unpack_from('<I', code, 0x2f4)[0]; uc.mem_write(m, code[0x208:0x20c])
uc.reg_write(UC_ARM_REG_CPSR, 0xd3); uc.reg_write(UC_ARM_REG_SP, 0x10081ff0)
try: uc.emu_start(0x60000000, 0xfffffffc, timeout=int(float(kv.get('sec', 25)) * 1e6))
except UcError as e: print('[emu]', e, hex(uc.reg_read(UC_ARM_REG_PC)))
res = out[0] if out else 'TIMEOUT pc %x' % uc.reg_read(UC_ARM_REG_PC)
print(f'\n[emu] RESULT {res}'); print('[emu] partitions read:', ' '.join(rd)); print('[emu] sectors written:', wrt or 'none')
print('[emu] boot flag register now %08x' % (regs.get(0x200081dc, 0) << 16 | regs.get(0x200081d8, 0)))
if res.startswith('KERNEL'):
    for k in OFF:
        if not kv.get(k): continue
        d = open(kv[k], 'rb').read()
        if d[:4] == b'KRNL': n = struct.unpack_from('<I', d, 4)[0]; d = d[8:8 + n]
        elif d[:8] == b'ANDROID!': n = struct.unpack_from('<I', d, 8)[0]; d = d[16384:16384 + n]
        else: continue
        if bytes(uc.mem_read(0x60408000, len(d))) == d: print(f'[emu] memory at 0x60408000 equals the kernel of {k}, {len(d)} bytes')
    print('[emu] cmdline:', bytes(uc.mem_read(0x60000800 + 28, 700)).split(b'\0')[0].decode('latin1')[:330])
if kv.get('regs'): open(kv['regs'], 'w').write('\n'.join('%08x %08x' % x for x in sorted(seen.items())))
if kv.get('dump'): open(kv['dump'], 'wb').write(bytes(uc.mem_read(0x60000000, 0x2800000)))
