/* camreg: GC0308 registers on /dev/i2c-1 of the factory 3.0 kernel (only address 0x21).
 * camreg dump | camreg w <reg> <val> [<reg> <val> ...]   (hex; reg fe selects the page) */
#include <asm/unistd.h>
static long sc(long n,long a,long b,long c){register long r7 asm("r7")=n,r0 asm("r0")=a,r1 asm("r1")=b,r2 asm("r2")=c;asm volatile("svc 0":"+r"(r0):"r"(r7),"r"(r1),"r"(r2):"memory","cc");return r0;}
struct msg{unsigned short addr,flags,len;unsigned char*buf;};struct rdwr{struct msg*m;unsigned n;};
static long f;
/* The kernel driver owns 0x21; I2C_RDWR does not need I2C_SLAVE. The vendor msg struct may have extra fields, so use write/read. */
static int wr(int r,int v){unsigned char b[2]={r,v};return sc(__NR_write,f,(long)b,2)==2?0:-1;}
static int rd(int r){unsigned char b[1]={r};if(sc(__NR_write,f,(long)b,1)!=1)return -1;if(sc(__NR_read,f,(long)b,1)!=1)return -1;return b[0];}
static void hx(int v){char b[3];const char*d="0123456789abcdef";if(v<0){b[0]=b[1]='-';}else{b[0]=d[v>>4];b[1]=d[v&15];}b[2]=' ';sc(__NR_write,1,(long)b,3);}
static int ph(const char*s){int v=0;while(*s){v=v*16+(*s<='9'?*s-'0':(*s|32)-'a'+10);s++;}return v&255;}
__attribute__((used)) void go(long*sp){char**a=(char**)(sp+1);int n=sp[0],i,p,e=0;
f=sc(__NR_open,(long)"/dev/i2c-1",2,0);if(f<0||sc(__NR_ioctl,f,0x0706,0x21)<0)sc(__NR_exit,3,0,0);
if(n>1&&a[1][0]=='d'){for(p=0;p<2;p++){wr(0xfe,p);sc(__NR_write,1,(long)(p?"page 1\n":"page 0\n"),7);for(i=0;i<256;i++){hx(rd(i));if(i%16==15)sc(__NR_write,1,(long)"\n",1);}}wr(0xfe,0);}
else for(i=2;i+1<n;i+=2)e|=wr(ph(a[i]),ph(a[i+1]));
sc(__NR_exit,e?1:0,0,0);}
__attribute__((naked)) void _start(void){asm("mov r0,sp\n bl go\n");}
