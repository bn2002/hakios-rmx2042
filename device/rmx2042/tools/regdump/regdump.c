/* freestanding aarch64: regdump DEV PHYS_HEX LEN_HEX OUT -- mmap DEV at offset PHYS (read only) and copy LEN bytes, word by word, to OUT */
typedef unsigned long u64; typedef unsigned int u32;
static long sc(long n,long a,long b,long c,long d,long e,long f){register long x8 asm("x8")=n;register long x0 asm("x0")=a;register long x1 asm("x1")=b;register long x2 asm("x2")=c;register long x3 asm("x3")=d;register long x4 asm("x4")=e;register long x5 asm("x5")=f;asm volatile("svc 0":"+r"(x0):"r"(x8),"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5):"memory");return x0;}
static u64 hx(const char*s){u64 v=0;if(s[0]=='0'&&(s[1]=='x'||s[1]=='X'))s+=2;for(;*s;s++){int c=*s;v=v*16+(c<='9'?c-'0':(c|32)-'a'+10);}return v;}
static void say(const char*s){int n=0;while(s[n])n++;sc(64,2,(long)s,n,0,0,0);}
static u32 buf[0x10000/4];
void main2(long*sp){
  long argc=sp[0]; char**argv=(char**)(sp+1);
  if(argc<5){say("usage: regdump DEV PHYS LEN OUT\n");sc(93,2,0,0,0,0,0);}
  u64 phys=hx(argv[2]), len=hx(argv[3]);
  if(len>sizeof buf){say("too long\n");sc(93,2,0,0,0,0,0);}
  int fd=sc(56,-100,(long)argv[1],2,0,0,0); if(fd<0){say("open failed\n");sc(93,3,0,0,0,0,0);}
  long m=sc(222,0,len,1/*PROT_READ*/,1/*MAP_SHARED*/,fd,phys);
  if(m<0&&m>-4096){say("mmap failed\n");sc(93,4,0,0,0,0,0);}
  volatile u32*r=(volatile u32*)m; for(u64 i=0;i<len/4;i++) buf[i]=r[i];
  sc(215,m,len,0,0,0,0); sc(57,fd,0,0,0,0,0);
  int o=sc(56,-100,(long)argv[4],0x241,0644,0,0); if(o<0){say("out failed\n");sc(93,5,0,0,0,0,0);}
  sc(64,o,(long)buf,len,0,0,0); sc(57,o,0,0,0,0,0); sc(93,0,0,0,0,0,0);
}
asm(".global _start\n_start: mov x0, sp\n bl main2\n");
