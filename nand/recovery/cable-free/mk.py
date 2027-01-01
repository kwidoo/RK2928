"""mk.py <mode 0|1|2|3, see writer.c> <fb.sec> <backup dir> <rec61.img> : payload.bin"""
import struct,sys,subprocess
w,fbf,U,img=sys.argv[1:5]; X='arm-linux-gnueabihf-'
def crc(d):
    c=0
    for b in d:
        c^=b<<24
        for _ in range(8): c=((c<<1)^0x04c10db7 if c&0x80000000 else c<<1)&0xffffffff
    return c
def S(d):
    s=0
    for (v,) in struct.iter_unpack('<I',d): s=((s<<1|s>>31)+v)&0xffffffff
    return s
pad=lambda d:d+bytes(-len(d)%16384)
p=open(U+'/debian/parameter.debian','rb').read(); p=pad(b'PARM'+struct.pack('<I',len(p))+p+struct.pack('<I',crc(p)))
b=pad(open(U+'/factory_fw/Image/boot.img','rb').read()); r=pad(open(U+'/factory_fw/Image/recovery.img','rb').read()); i=open(img,'rb').read(); assert len(i)%16384==0 and len(i)<=4<<20
open('sums.h','w').write(''.join('#define %s 0x%xu\n'%x for x in (('SUM_PARAM',S(p)),('SUM_BOOT',S(b)),('LEN_BOOT',len(b)),('SUM_REC',S(r)),('LEN_REC',len(r)),('SUM_IMG',S(i)),('LEN_IMG',len(i)))))
C='-marm -mcpu=cortex-a9 -mfloat-abi=soft -ffreestanding -fno-builtin -nostdlib -fno-pic -no-pie -Wl,--build-id=none -static'.split()
open('w.ld','w').write('SECTIONS { . = 0x70000000; .text : { *(.start) *(.text*) *(.rodata*) *(.data*) } .bss : { *(.bss*) } }')
subprocess.check_call([X+'gcc',*C,'-O1','-Wall','-DMODE='+w,'-T','w.ld','-o','writer.elf','writer.S','writer.c']); subprocess.check_call([X+'objcopy','-O','binary','--set-section-flags','.bss=alloc,load,contents','writer.elf','writer.bin'])
sym={l.split()[2]:int(l.split()[0],16) for l in subprocess.check_output([X+'nm','writer.elf'],text=True).splitlines()}
fb=bytearray(open(fbf,'rb').read()); m=struct.unpack_from('<I',fb,0x2f4)[0]-0x60000000; fb+=bytes(max(0,m+4-len(fb))); fb[m:m+4]=fb[0x208:0x20c]
P={0x600812dc:(None,'_start'),0x6008185c:(None,'_start'),	# the USB preparation hung on the tablet: not started at all
0x600880dc:((0xe92d41ff,0xe1a07000),'g_prog'),0x6008b744:((0xe92d41ff,0xe1a07001),'g_prog2'),0x60088234:((0xe92d41ff,0xe1a06000),'g_erase')}
for a,(old,n) in P.items():
    f=a-0x60080000+0x7f8; now=struct.unpack_from('<2I',fb,f); print(hex(a),[hex(x) for x in now],n); assert old is None or now==old
    struct.pack_into('<2I',fb,f,0xe51ff004,sym[n])
f=0x704+0x7f8; struct.pack_into('<2I',fb,f,0xe3a00001,0xe12fff1e)	# board number 1, as the pins of the tablet read (UART2, power hold on GPIO1_A1)
open('loader.bin','wb').write(fb); open('rec61.img','wb').write(i)
open('p.ld','w').write('SECTIONS { . = 0x60408000; .text : { *(.start) *(.text*) } }')
subprocess.check_call([X+'gcc',*C,'-T','p.ld','-o','payload.elf','stage.S']); subprocess.check_call([X+'objcopy','-O','binary','payload.elf','payload.bin']); q=open('payload.bin','rb').read(); q+=bytes(max(0,(4<<20)+4096-len(q)))	# the module always takes two pieces, over 4 MiB
open('payload.bin','wb').write(q); print(len(q))
