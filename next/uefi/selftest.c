/* Read-only diagnostic EFI: no protocol open, network send, disk or NVRAM calls.
 * GCC x86-64 SysV internally, Microsoft x64 ABI at every EFI boundary. */
#include "../core/titan.h"
#define EFIAPI __attribute__((ms_abi))
typedef uint64_t EFI_STATUS;
typedef struct out_protocol out_protocol;
struct out_protocol { void *Reset; EFI_STATUS (EFIAPI *OutputString)(out_protocol *,const uint16_t *); };
typedef struct {
 uint64_t signature;uint32_t revision,header_size,crc32,reserved;
 void *firmware_vendor;uint32_t firmware_revision,pad;
 void *conin_handle,*conin,*conout_handle;out_protocol *conout;
} system_table;
_Static_assert(offsetof(system_table,conout)==64,"UEFI x64 system table layout");
static tn_gf gf;
static uint8_t data[64*1400],symbols[80*1400],present[80],scratch[2*16*16+16*1400],wire[1448],out[512];
static void print(out_protocol *c,const char *s){uint16_t b[128];size_t n=0;while(*s){if(n==127){b[n]=0;c->OutputString(c,b);n=0;}b[n++]=(uint8_t)*s++;}b[n]=0;c->OutputString(c,b);}
static unsigned tests(void){
 unsigned i,j;uint32_t prng=0x2cca1234;uint8_t h[32];
 const uint8_t expected[32]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
 tn_packet hdr={1,2,3,0,1,64,16,1400,0},readback;
 tn_sha256("abc",3,h);if(!tn_equal(h,expected,32)||tn_crc32("123456789",9)!=0xcbf43926)return 1;
 tn_gf_init(&gf);
 for(i=0;i<sizeof(data);i++){prng^=prng<<13;prng^=prng>>17;prng^=prng<<5;data[i]=(uint8_t)prng;symbols[i]=data[i];}
 if(tn_fec_encode(&gf,64,16,1400,data,symbols+sizeof(data)))return 2;
 for(i=0;i<80;i++)present[i]=1;
 for(i=0;i<16;i++){unsigned idx=(i*7)%80;present[idx]=0;for(j=0;j<1400;j++)symbols[idx*1400+j]=0;}
 if(tn_fec_recover(&gf,64,16,1400,symbols,present,scratch,sizeof(scratch))<0||!tn_equal(data,symbols,sizeof(data)))return 3;
 if(tn_pack(wire,sizeof(wire),&hdr,data)!=1448||tn_unpack(&readback,wire,sizeof(wire))||readback.chunk!=3)return 4;
 wire[50]^=1;if(!tn_unpack(&readback,wire,sizeof(wire)))return 5;
 if(tn_decode(TN_ZERO,0,0,out,sizeof(out)))return 6;
 for(i=0;i<sizeof(out);i++)if(out[i])return 7;
 return 0;
}
EFI_STATUS EFIAPI efi_main(void *image_handle,system_table *st){
 unsigned r;char n[3];(void)image_handle;
 if(!st||!st->conout||!st->conout->OutputString)return 0x8000000000000002ull;
 print(st->conout,"TITAN NEXT / READ-ONLY CORE DIAGNOSTIC\r\nNo disk or network writes.\r\n");
 r=tests();if(r){n[0]=(char)('0'+r);n[1]='\r';n[2]=0;print(st->conout,"CORE SELFTEST FAIL code ");print(st->conout,n);print(st->conout,"\n");return 0x8000000000000007ull;}
 print(st->conout,"PASS: SHA256, CRC32, RS(80,64), packet bounds, ZERO decode.\r\n");
 print(st->conout,"This is NOT a disk deployment executable.\r\n");return 0;
}
