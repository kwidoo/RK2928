#!/usr/bin/env python3
"""Runs the real R104 stage 0 image from the loader's jump on a tiny RK2928 model.

Model: Cortex-A9 core, 1 GiB RAM at 0x60000000, UART2, timer0/1 (DW APB) and
a GIC that accepts writes and never raises interrupts. It checks the first
messages and lists every device register the kernel touches. It proves nothing
about real clocks, pads, DDR or interrupts. Unicorn does not deliver CPU
exceptions to the kernel, so the run ends at the first user page fault, before
any user instruction. Use qemu-rk2928/ to go further.
Usage: emu_rk2928.py <zImage-dtb> <atags.bin> [seconds]
       emu_rk2928.py <ram dump of emu_loader_sd.py> --ram [seconds]
"""
import sys, time, collections
from unicorn import *
from unicorn.arm_const import *
img = open(sys.argv[1], 'rb').read()
limit = float(sys.argv[3]) if len(sys.argv) > 3 else 45
uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
uc.mem_map(0x60000000, 0x40000000)
if sys.argv[2] == '--ram': uc.mem_write(0x60000000, img)     # RAM as left by emu_loader_sd.py
else: uc.mem_write(0x60408000, img); uc.mem_write(0x60000800, open(sys.argv[2], 'rb').read())
out = bytearray(); touched = collections.OrderedDict(); t0 = time.time()
def note(kind, a, v=None):
    touched.setdefault((kind, a), [0, v])[0] += 1
def uart_r(u, off, size, _):
    note('R', 0x20068000 + off)
    if off == 0x08: return 0xc1 if uregs.get(0x08, 0) & 1 else 0x01
    if off == 0x18: return 0x90 if uregs.get(0x10, 0) & 0x10 else 0xb0
    if off == 0x14: return 0x60
    if off == 0x7c: return 0x06
    return uregs.get(off, 0)
def uart_w(u, off, size, v, _):
    note('W', 0x20068000 + off, v)
    if off == 0 and not lcr[0] & 0x80: out.append(v & 0xff); sys.stdout.write(chr(v & 0xff)); sys.stdout.flush()
    if off == 0xc: lcr[0] = v
    if not (off in (0, 4) and lcr[0] & 0x80): uregs[off] = v
lcr = [3]; uregs = {}
def tim(base):
    def r(u, off, size, _):
        note('R', base + off)
        return (0xffffffff - int((time.time() - t0) * 24e6)) & 0xffffffff if off == 4 else 0
    def w(u, off, size, v, _): note('W', base + off, v)
    return r, w
gicregs = {}
def gic_r(u, off, size, _):
    note('R', 0x1013c000 + off)
    if off == 0x1004: return 3                   # 128 lines
    if off == 0x100 + 0xc: return 1023
    if off == 0x100 + 0xfc: return 0x3901243b
    return gicregs.get(off, 0x01010101 if 0x1800 <= off < 0x1820 else 0)
def gic_w(u, off, size, v, _): gicregs[off] = v; note('W', 0x1013c000 + off, v)
uc.mmio_map(0x20068000, 0x1000, uart_r, None, uart_w, None)
for b in (0x20044000, 0x20046000):
    r, w = tim(b); uc.mmio_map(b, 0x1000, r, None, w, None)
uc.mmio_map(0x1013c000, 0x2000, gic_r, None, gic_w, None)
def bad(u, acc, a, size, v, _):
    print(f'\n[emu] unmapped access {a:#x} at pc {u.reg_read(UC_ARM_REG_PC):#x}'); return False
uc.hook_add(UC_HOOK_MEM_UNMAPPED, bad)
uc.reg_write(UC_ARM_REG_CPSR, 0xd3)
uc.reg_write(UC_ARM_REG_R0, 0); uc.reg_write(UC_ARM_REG_R1, 2928); uc.reg_write(UC_ARM_REG_R2, 0x60000800)
try: uc.emu_start(0x60408000, 0, timeout=int(limit * 1e6))
except UcError as e: print('\n[emu]', e, hex(uc.reg_read(UC_ARM_REG_PC)))
print(f'\n[emu] stopped, pc {uc.reg_read(UC_ARM_REG_PC):#x}. Device registers touched:')
for (k, a), (n, v) in sorted(touched.items(), key=lambda x: x[0][1]):
    print(f'  {k} {a:#010x} x{n}' + (f' first={v:#x}' if v is not None else ''))
