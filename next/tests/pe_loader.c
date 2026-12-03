/* Host-only PE loader sanity check: maps the actual EFI binary at a nonpreferred
 * address, invokes Microsoft ABI entry with a mocked text protocol. Not OVMF. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <sys/mman.h>
#include <stddef.h>
#define MS __attribute__((ms_abi))
static uint32_t u32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint16_t u16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
typedef struct outp outp;
struct outp {void *reset;uint64_t (MS *print)(outp *,const uint16_t *);};
static uint64_t MS print(outp *o,const uint16_t *s){(void)o;while(*s)putchar((char)*s++);return 0;}
typedef uint64_t (MS *entry)(void *,void *);
int main(int argc,char **argv){
 assert(argc==2);FILE *f=fopen(argv[1],"rb");assert(f);assert(!fseek(f,0,SEEK_END));long n=ftell(f);assert(n>512&&n<1024*1024);rewind(f);
 unsigned char *b=malloc((size_t)n);assert(b&&fread(b,1,(size_t)n,f)==(size_t)n);fclose(f);
 assert(u16(b)==0x5a4d);unsigned p=u32(b+60);assert(p+24+240<(unsigned)n&&u32(b+p)==0x4550&&u16(b+p+4)==0x8664);
 unsigned ns=u16(b+p+6),opt=u16(b+p+20),o=p+24;assert(u16(b+o)==0x20b&&u16(b+o+68)==10);
 unsigned sz=u32(b+o+56),ep=u32(b+o+16),h=u32(b+o+60);assert(sz<=2*1024*1024&&ep<sz&&h<sz&&h<(unsigned)n&&o+opt+40*ns<(unsigned)n);
 unsigned char *mem=mmap(NULL,sz,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(mem!=MAP_FAILED);
 memcpy(mem,b,h);
 for(unsigned i=0;i<ns;i++){
  unsigned a=o+opt+40*i,v=u32(b+a+12),raw=u32(b+a+16),off=u32(b+a+20);
  assert(v<=sz&&raw<=sz-v&&off<=(unsigned)n&&raw<=(unsigned)n-off);
  if(raw)memcpy(mem+v,b+off,raw);
 }
 unsigned rel=u32(b+o+112+5*8),rs=u32(b+o+116+5*8);assert(rel<sz&&rs==12&&rs<=sz-rel&&u32(mem+rel+4)==12&&u32(mem+rel+8)==0);
 outp c={NULL,print};struct {unsigned char pad[64];outp *conout;} st={{0},&c};
 assert(offsetof(typeof(st),conout)==64);
 printf("PE mapped at nonpreferred address %p\n",(void*)mem);
 uint64_t r=((entry)(void*)(mem+ep))(NULL,&st);
 printf("EFI returned 0x%llx (mock firmware console)\n",(unsigned long long)r);assert(!r);munmap(mem,sz);free(b);return 0;
}
