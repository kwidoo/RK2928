#!/usr/bin/env python3
"""emu.py <name> <zImage-dtb or RAM image> <seconds> <command>... : boots, runs each command in the shell.
env: START=marker before the first command, PRE=line to send after it (r104-shell opens the shell of stages 6 and 7 without a card), RAMIMG=1 for a full RAM image at 0x60000000, R104_NAND*, CARD, QX (more QEMU options), QEMU (path of qemu-system-arm with -M rk2928), OUT (log folder)"""
import subprocess,sys,time,os,threading
n,img,mx,cmds=sys.argv[1],sys.argv[2],float(sys.argv[3]),sys.argv[4:]
H=os.path.join(os.path.dirname(os.path.abspath(__file__)),'../qemu/'); P=os.path.join(os.getenv('OUT','.'),n)
env=dict(os.environ,RK2928_FULL='1',R104_NAND_LOG=P+'.nand')
a=[os.getenv('QEMU','qemu-system-arm'),'-M','rk2928','-m','1024','-display','none','-monitor','none','-no-reboot','-serial','stdio','-d','unimp,guest_errors','-D',P+'.dbg',
 '-device','loader,file=%s,addr=%s,force-raw=on'%(img,'0x60000000' if os.getenv('RAMIMG') else '0x60408000'),
 '-device','loader,file=%sstub.bin,addr=0,force-raw=on'%H]
if not os.getenv('RAMIMG'): a+=['-device','loader,file=%satags.bin,addr=0x60000800,force-raw=on'%H]
if os.getenv('CARD'): a+=['-drive','if=sd,format=raw,file='+os.environ['CARD']]
if os.getenv('QX'): a+=os.environ['QX'].split()
q=subprocess.Popen(a,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,env=env)
buf=bytearray(); lg=open(P+'.log','wb')
def rd():
    while (c:=os.read(q.stdout.fileno(),4096)): buf.extend(c); lg.write(c); lg.flush()
threading.Thread(target=rd,daemon=True).start()
t=time.time()
def wait(s,p=0):
    while time.time()-t<mx and q.poll() is None:
        if buf.find(s,p)>=0: return True
        time.sleep(.1)
    return False
ok=wait(os.getenv('START','self-check finished').encode())
if ok and os.getenv('PRE'): time.sleep(1); q.stdin.write(os.environ['PRE'].encode()+b'\n'); q.stdin.flush()
ok=ok and (not cmds or wait(b'# '))
for i,c in enumerate(cmds):
    if not ok: break
    time.sleep(.3); m=b'E_%d_D'%i; p=len(buf)
    q.stdin.write(c.encode()+b'; echo E_"%d"_D\n'%i); q.stdin.flush(); ok=wait(m,p)
print(n,'ok' if ok else 'NOT FINISHED',round(time.time()-t),'s, exit',q.poll())
if q.poll() is None: q.terminate(); q.wait()
