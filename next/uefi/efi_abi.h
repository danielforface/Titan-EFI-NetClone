#ifndef TN_EFI_ABI_H
#define TN_EFI_ABI_H
#include "../core/titan.h"
#define EFIAPI __attribute__((ms_abi))
typedef uint64_t status;
typedef void *handle;
typedef uint16_t ch16;
typedef struct {uint32_t a;uint16_t b,c;uint8_t d[8];} guid;
#define ERR(x) (0x8000000000000000ull|(x))
#define NOT_FOUND ERR(14)
#define NOT_READY ERR(6)
#define MODE_R 1ull
#define MODE_W 2ull
#define MODE_C 0x8000000000000000ull
#define ATTR_DIR 0x10ull
typedef struct {uint64_t sig;uint32_t rev,size,crc,reserved;} table_header;
typedef struct conin conin;
typedef struct {uint16_t scan,unicode;} key;
struct conin {void *reset;status(EFIAPI *read)(conin *,key *);void *wait;};
typedef struct conout conout;
typedef struct {int32_t maxmode,mode,attribute,column,row;uint8_t cursor_visible;} text_mode;
struct conout {void *reset;status(EFIAPI *print)(conout *,const ch16 *);void *test;
 status(EFIAPI *query)(conout *,size_t,size_t *,size_t *);
 void *setmode,*attribute;status(EFIAPI *clear)(conout *);void *cursor,*enable_cursor;text_mode *mode;};
typedef struct bs bs;
struct bs {
 table_header hdr;
 void *RaiseTPL,*RestoreTPL,*AllocatePages,*FreePages,*GetMemoryMap;
 status(EFIAPI *alloc)(uint32_t,size_t,void **);
 status(EFIAPI *free)(void *);
 status(EFIAPI *create_event)(uint32_t,size_t,void(EFIAPI *)(void *,void *),void *,void **);
 status(EFIAPI *set_timer)(void *,uint32_t,uint64_t);
 status(EFIAPI *wait)(size_t,void **,size_t *);
 status(EFIAPI *signal)(void *);
 status(EFIAPI *close_event)(void *);
 status(EFIAPI *check_event)(void *);
 void *InstallProtocolInterface,*ReinstallProtocolInterface,*UninstallProtocolInterface;
 status(EFIAPI *protocol)(handle,const guid *,void **);
 void *Reserved,*RegisterProtocolNotify,*LocateHandle;
 status(EFIAPI *locate_path)(const guid *,const uint8_t **,handle *);
 void *InstallConfigurationTable,*LoadImage,*StartImage,*Exit,*UnloadImage,*ExitBootServices;
 status(EFIAPI *monotonic)(uint64_t *);
 status(EFIAPI *stall)(size_t);
 status(EFIAPI *watchdog)(size_t,uint64_t,size_t,const ch16 *);
 status(EFIAPI *connect)(handle,handle *,void *,uint8_t);
 void *DisconnectController,*OpenProtocol,*CloseProtocol,*OpenProtocolInformation,*ProtocolsPerHandle;
 status(EFIAPI *locate_handles)(uint32_t,const guid *,void *,size_t *,handle **);
 status(EFIAPI *locate_protocol)(const guid *,void *,void **);
};
typedef struct {
 table_header hdr;void *vendor;uint32_t fw_rev,pad;
 handle in_handle;conin *in;handle out_handle;conout *out;handle err_handle;conout *err;void *runtime;bs *boot;
} systab;
typedef struct {
 uint32_t id;uint8_t removable,present,logical,readonly,cache,pad[3];
 uint32_t block,align;uint64_t last;
} media;
typedef struct bio bio;
struct bio {uint64_t revision;media *m;void *reset;status(EFIAPI *read)(bio *,uint32_t,uint64_t,size_t,void *);status(EFIAPI *write)(bio *,uint32_t,uint64_t,size_t,const void *);status(EFIAPI *flush)(bio *);};
typedef struct file file;
struct file {
 uint64_t revision;
 status(EFIAPI *open)(file *,file **,const ch16 *,uint64_t,uint64_t);
 status(EFIAPI *close)(file *);
 status(EFIAPI *del)(file *);
 status(EFIAPI *read)(file *,size_t *,void *);
 status(EFIAPI *write)(file *,size_t *,const void *);
 void *getpos;
 status(EFIAPI *setpos)(file *,uint64_t);
 status(EFIAPI *getinfo)(file *,const guid *,size_t *,void *);
 status(EFIAPI *setinfo)(file *,const guid *,size_t,const void *);
 status(EFIAPI *flush)(file *);
};
typedef struct fs fs;
struct fs {uint64_t revision;status(EFIAPI *volume)(fs *,file **);};
_Static_assert(offsetof(systab,boot)==96 && offsetof(systab,out)==64,"system ABI");
_Static_assert(offsetof(bs,protocol)==152 && offsetof(bs,locate_handles)==312,"boot services ABI");
_Static_assert(offsetof(media,block)==12 && offsetof(media,last)==24,"block media ABI");
_Static_assert(offsetof(file,flush)==80,"file protocol ABI");
#endif
