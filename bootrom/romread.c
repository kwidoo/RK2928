/* romread: copy the RK2928 BootROM (0x10100000, 16 KiB) to stdout from the 3.0 kernel.
 *   romread check  only reads CRU and GRF registers, does not touch the ROM
 *   romread dump   reads the ROM; if its clock (CLKGATE5 bit 6, hclk_rom) is off,
 *                  switches it on for the read and back off afterwards
 * Opens nothing but /dev/mem (or the file in argv[2], for tests). Text goes to stderr. */
#include <asm/unistd.h>
typedef unsigned int u32;
#define ROM 0x10100000
#define CRU 0x20000000
#define GRF 0x20008000
#define SZ 16384
static long sc(long n,long a,long b,long c,long d,long e,long f){
	register long r7 asm("r7")=n,r0 asm("r0")=a,r1 asm("r1")=b,r2 asm("r2")=c,r3 asm("r3")=d,r4 asm("r4")=e,r5 asm("r5")=f;
	asm volatile("svc 0":"+r"(r0):"r"(r7),"r"(r1),"r"(r2),"r"(r3),"r"(r4),"r"(r5):"memory","cc");return r0;}
static void ps(const char*s){int n=0;while(s[n])n++;sc(__NR_write,2,(long)s,n,0,0,0);}
static void px(u32 v){char b[9];int i;for(i=0;i<8;i++){int d=(v>>(28-4*i))&15;b[i]=d<10?'0'+d:'a'+d-10;}b[8]=0;ps(b);}
static volatile u32*cru;static int opened;
static void gate_back(void){if(opened){cru[0xe4/4]=(1u<<22)|(1u<<6);opened=0;}}
static void die(const char*s){gate_back();ps(s);ps("\n");sc(__NR_exit_group,1,0,0,0,0,0);}
__attribute__((used)) static void bus(int s){die(s==7?"SIGBUS: the ROM refused the read":"SIGSEGV");}
static volatile u32*map(long fd,u32 pa,int prot){
	long r=sc(__NR_mmap2,0,SZ,prot,1,fd,pa>>12);
	if((unsigned long)r>0xfffff000ul)die("mmap failed");return(volatile u32*)r;}
static u32 buf[SZ/4];
__attribute__((used)) void go(long*sp){
	int n=sp[0],i,dump;char**a=(char**)(sp+1);long fd;volatile u32*grf,*rom;u32 g;
	static struct{void*h;unsigned long fl;void*rest;u32 mask[2];}sa;
	if(n<2||(a[1][0]!='c'&&a[1][0]!='d'))die("usage: romread check|dump");
	dump=a[1][0]=='d';
	sa.h=(void*)bus;sc(__NR_rt_sigaction,7,(long)&sa,0,8,0,0);sc(__NR_rt_sigaction,11,(long)&sa,0,8,0,0);
	fd=sc(__NR_open,(long)(n>2?a[2]:"/dev/mem"),(dump?2:0)|010000|0400000,0,0,0,0);
	if(fd<0)die("open failed");
	cru=map(fd,CRU,dump?3:1);
	g=cru[0xe4/4];ps("CLKGATE5 ");px(g);ps(g&64?" ROM clock is off\n":" ROM clock is on\n");
	grf=map(fd,GRF,1);
	for(i=0xa8;i<=0xe4;i+=4){ps("GRF ");px(GRF+i);ps(" ");px(grf[i/4]);ps("\n");}
	if(!dump)sc(__NR_exit_group,0,0,0,0,0,0);
	rom=map(fd,ROM,1);
	if(g&64){opened=1;cru[0xe4/4]=1u<<22;asm volatile("dsb":::"memory");if(cru[0xe4/4]&64&&n<3)die("ROM clock did not start");}
	for(i=0;i<SZ/4;i++)buf[i]=rom[i];
	gate_back();ps("CLKGATE5 after ");px(cru[0xe4/4]);ps("\n");
	for(i=0;i<SZ;){long w=sc(__NR_write,1,(long)buf+i,SZ-i,0,0,0);if(w<=0)die("write failed");i+=w;}
	ps("16384 bytes\n");sc(__NR_exit_group,0,0,0,0,0,0);}
__attribute__((naked)) void _start(void){asm("mov r0,sp\n bic sp,sp,#7\n bl go\n");}
