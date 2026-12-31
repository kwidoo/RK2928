#!/usr/bin/env python3
"""mk30.py <Image.bin> <kallsyms> <busybox> <init script> <out> <cmdline add> <file>... : RAM image of the 3.0 kernel
(test copy, functions that need absent hardware return 0) with an initramfs. The files go to /."""
import struct,sys,os
img,ks,bb,script,out,add=sys.argv[1:7]; files=sys.argv[7:]
r=bytearray(0x5000000); k=open(img,'rb').read(); r[0x408000:0x408000+len(k)]=k
sym={l.split()[2]:int(l.split()[0],16) for l in open(ks) if len(l.split())>2}
for n in os.getenv('STUB','adc_test_init').split(): struct.pack_into('<2I',r,sym[n]-0xc0000000,0xe3a00000,0xe12fff1e)
o=bytearray(); ino=[1]
def ent(name,mode,data=b'',rd=(0,0)):
    n=name.encode()+b'\0'
    h=b'070701'+b''.join(b'%08X'%x for x in(ino[0],mode,0,0,1,0,len(data),0,0,rd[0],rd[1],len(n),0)); ino[0]+=1
    o.extend(h+n); o.extend(b'\0'*(-len(o)%4)); o.extend(data); o.extend(b'\0'*(-len(o)%4))
for d in('bin','dev','proc','sys','tmp'): ent(d,0o40755)
ent('dev/console',0o20600,b'',(5,1)); ent('dev/null',0o20666,b'',(1,3))
ent('bin/busybox',0o100755,open(bb,'rb').read()); ent('bin/sh',0o120777,b'busybox'); ent('t',0o100755,open(script,'rb').read())
for f in files: ent(os.path.basename(f),0o100755,open(f,'rb').read())
ent('TRAILER!!!',0)
assert len(o)<0x2000000; r[0x3000000:0x3000000+len(o)]=o
c=('console=ttyFIQ0 rdinit=/t initrd=0x63000000,0x%x ignore_loglevel %s'%(len(o),add)).encode()+b'\0'; c+=b'\0'*(-len(c)%4)
struct.pack_into('<5I',r,0x800,5,0x54410001,0,4096,0); struct.pack_into('<2I',r,0x814,2+len(c)//4,0x54410009); r[0x81c:0x81c+len(c)]=c; struct.pack_into('<2I',r,0x81c+len(c),0,0)
open(out,'wb').write(r)
