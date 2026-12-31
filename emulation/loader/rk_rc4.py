import sys
K=bytes.fromhex('7c4e0304550509072d2c7b38170d1711')
def rc4(d):
    S=list(range(256));j=0
    for i in range(256): j=(j+S[i]+K[i%16])&255;S[i],S[j]=S[j],S[i]
    o=bytearray();i=j=0
    for b in d:
        i=(i+1)&255;j=(j+S[i])&255;S[i],S[j]=S[j],S[i];o.append(b^S[(S[i]+S[j])&255])
    return bytes(o)
d=open(sys.argv[1],'rb').read()
m=sys.argv[3]
o=rc4(d) if m=='all' else b''.join(rc4(d[i:i+512]) for i in range(0,len(d),512))
open(sys.argv[2],'wb').write(o)
