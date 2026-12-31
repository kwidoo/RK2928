"""Runs the real RK2928 BootROM (rom.bin in the current folder, read with bootrom/romread) from reset with a silent NAND
and an SD card image. Usage: emurom.py <card.img> [quiet]; FAIL_LBA=n makes that sector unreadable."""
import sys,struct
from unicorn import *
from unicorn.arm_const import *
rom=open('rom.bin','rb').read(); card=open(sys.argv[1],'rb').read(); quiet=len(sys.argv)>2
uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
uc.mem_map(0,0x4000); uc.mem_write(0,rom); uc.mem_map(0x10100000,0x4000); uc.mem_write(0x10100000,rom)
uc.mem_map(0x10080000,0x2000); uc.mem_map(0x60000000,0x40000000); uc.mem_map(0xa0000000,0x40000000)
regs={}; log=[]; reads=[]
sd={'fifo':b'','int':0,'app':False}
def sdcmd(v,base):
    c=v&63; a=regs.get(base+0x28,0); r=0; 
    if base!=0x10214000: sd['int']|=0x100; return
    sd['int']|=4
    if c==8: r=a
    elif c==55: r=0x120
    elif c==41: r=0xc0ff8000
    elif c==3: r=0x12340000
    elif c==13: r=0x900
    elif c in(17,18):
        import os
        if a==int(os.environ.get('FAIL_LBA','-1')): sd['int']|=0x88; sd['fifo']=b''; reads.append((a,'ERR')); regs[base+0x30]=0x900; return
        n=regs.get(base+0x20,512); reads.append((a,n)); sd['fifo']=card[a*512:a*512+n].ljust(n,b'\0'); sd['int']|=8; r=0x900
    elif c==51: sd['fifo']=bytes(8);sd['int']|=8
    else: r=0x900
    regs[base+0x30]=r
def io(base,size):
    def r(u,off,sz,_):
        a=base+off
        if a in (0x20068014,0x20064014): return 0x60
        if a==0x2006807c: return 6
        if 0x10500000<=a<0x10510000:
            if a==0x10500000: return regs.get(a,0)|0x200
            return 0xff if a>=0x10500800 else regs.get(a,0)
        if 0x20000000<=a<0x20000040 and a&0xf==4: return regs.get(a,0)|0x400
        if 0x20000000<=a<0x20001000: return regs.get(a,0)
        if a==0x10214044: return sd['int']
        if a==0x10214048: return (0 if sd['fifo'] else 4)
        if a in(0x1021402c,0x1021c02c): return regs.get(a,0)&0x7fffffff
        if a==0x10214000 or a==0x1021c000: return 0
        if 0x10214200<=a<0x10214300:
            d=sd['fifo'][:4];sd['fifo']=sd['fifo'][4:];return struct.unpack('<I',d.ljust(4,b'\0'))[0]
        if a==0x20004048: return 1
        if 0x2000a000<=a<0x2000b000: return 3
        if a==0x20004008: return {0:0,1:1,2:3,3:5,4:3}[regs.get(0x20004004,0)&7]
        if a==0x20004040: return regs.get(a,0)&0x7fffffff
        if a==0x20044004: 
            regs['t']=regs.get('t',0)+2400; return (0xffffffff-regs['t'])&0xffffffff
        return regs.get(a,0)
    def w(u,off,sz,v,_):
        a=base+off
        if a==0x20068000 and not regs.get(0x2006800c,3)&0x80: sys.stdout.write(chr(v&255)); return
        if a in(0x10214044,): sd['int']&=~v; return
        if a in(0x1021402c,0x1021c02c) and v>>31 and not v&(1<<21): regs[a]=v; sdcmd(v,a&~0xfff); return
        if 0x20000000<=a<0x20001000 and a not in(): 
            m=v>>16; regs[a]=(regs.get(a,0)&~m)|(v&m)
        else: regs[a]=v
        if a>>12 not in(0x20068,0x20044,0x10214,0x1021c,0x10500): log.append((a,v,u.reg_read(UC_ARM_REG_PC)))
    uc.mmio_map(base,size,r,None,w,None)
io(0x10104000,0x4fc000); io(0x20000000,0x100000)
uc.hook_add(UC_HOOK_MEM_UNMAPPED,lambda u,c,a,s,v,_: print('unmapped %x pc %x lr %x'%(a,u.reg_read(UC_ARM_REG_PC),u.reg_read(UC_ARM_REG_LR))) and False)
uc.hook_add(UC_HOOK_CODE,lambda u,a,s,_: u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR)),None,0x274,0x274) # delays
tr=[]
for a,n in ((0x694,'NAND init'),(0x3f0,'SPI NOR init'),(0x438,'SPI NAND init'),(0x12d4,'SD init'),(0x20d0,'UART/USB download')):
    uc.hook_add(UC_HOOK_CODE,lambda u,a,s,n: print('[rom]',n),n,a,a)
def ent(u,a,s,_): print('[rom] jump 0x60000000')
uc.hook_add(UC_HOOK_CODE,ent,None,0x60000000,0x60000000)
ALL=[UC_ARM_REG_R4,UC_ARM_REG_R5,UC_ARM_REG_R6,UC_ARM_REG_R7,UC_ARM_REG_R8,UC_ARM_REG_R9,UC_ARM_REG_R10,UC_ARM_REG_R11,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_CPSR]
snap=[]
def dd(u,a,s,_): print('[rom] DDR init part'); snap[:]=[u.reg_read(r) for r in ALL]
uc.hook_add(UC_HOOK_CODE,dd,None,0x10080804,0x10080804)
def memt(u,a,s,_):
    print('[emu] the memory test needs real DDR and DMA: DDR init ends here, as if it had passed')
    for r,v in zip(ALL,snap): u.reg_write(r,v)
    u.reg_write(UC_ARM_REG_R0,0); u.reg_write(UC_ARM_REG_PC,snap[9])
uc.hook_add(UC_HOOK_CODE,memt,None,0x10080edc,0x10080edc)
def kern(u,a,s,_):
    print('[kernel] r0=%x r1=%d r2=%x'%tuple(u.reg_read(x) for x in(UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2))); print('CRU',{hex(x):hex(v) for x,v in sorted(regs.items(),key=str) if isinstance(x,int) and 0x20000000<=x<0x20000100}); print('GPIO1',hex(regs.get(0x20080000,0)),hex(regs.get(0x20080004,0))); u.emu_stop()
uc.hook_add(UC_HOOK_CODE,kern,None,0x60408000,0x60408000)
uc.reg_write(UC_ARM_REG_CPSR,0xd3)
try: uc.emu_start(0,0xfffffffc,timeout=40000000)
except UcError as e: print(e)
print('pc %x'%uc.reg_read(UC_ARM_REG_PC),'reads',reads[:12],len(reads))
if not quiet:
    for l in log:
        if l[0]<0x20001000 or 0x20008000<=l[0]<0x20009000 : print('W %08x %08x pc %x'%l)
