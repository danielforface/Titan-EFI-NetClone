// NetClonePkg: UEFI UDP Multicast Disk Cloner (Client)
// Target: x64 UEFI / EDK II
//
// Notes:
// - No C standard library usage.
// - Uses standard UEFI protocols only.
// - Uses UDP4 multicast stream packets: [Seq64BE][Size32BE][Payload...]
// - Writes payload sector-aligned to the selected physical disk.

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/GraphicsOutput.h>
#include "NetCloneServerGui.h"
#include "NetCloneBootAudit.h"
#include "NetCloneBootForensics.h"
#include "NetCloneProvision.h"
#include "NetCloneSparseEofGuard.h"
#include <Protocol/Ip4Config2.h>
#include <Protocol/Dhcp4.h>
#include <Protocol/PxeBaseCode.h>
#include <Protocol/SimpleNetwork.h>
#include <Protocol/ServiceBinding.h>
#include <Protocol/Udp4.h>
#include <Protocol/BlockIo2.h>
#include <Protocol/DiskInfo.h>
#include <Protocol/NvmExpressPassthru.h>
#include <Guid/FileSystemInfo.h>

#include <Protocol/PciIo.h>

#include <Protocol/LoadedImage.h>

#include <Guid/FileInfo.h>
#include <Guid/Gpt.h>

 /* Display control is an application concern: firmware text and GOP both
  * target the SAME screen and cannot render simultaneously without flicker. */
STATIC UINTN EFIAPI NcUiPrint(IN CONST CHAR16 *Format, ...);
STATIC UINTN NcUiRawPrint(IN CONST CHAR16 *Line)
{
  return Print(L"%s",Line); /* original UefiLib Print, before the macro */
}
#define Print NcUiPrint

// =============================================================
//  DIAGNOSTIC ERROR CODES (E####)
//
// Goal: when a real test fails, we want a stable numeric code that identifies
// *where* and *why* without relying on fragile text output.
//
// Format: 0xMMRR (printed as EMMRR)
// - MM: module/subsystem (high byte)
// - RR: reason within module (low byte)
// =============================================================

STATIC volatile UINT32 gNcLastErrorCode = 0;
STATIC volatile EFI_STATUS gNcLastErrorStatus = EFI_SUCCESS;

#define NC_MAKE_CODE(Mod, Reason) ((UINT32)((((UINT32)(Mod) & 0xFFu) << 8) | ((UINT32)(Reason) & 0xFFu)))

// Modules
#define NC_MOD_MAIN 0x01u
#define NC_MOD_DISK 0x02u
#define NC_MOD_NET 0x03u
#define NC_MOD_TANK 0x04u
#define NC_MOD_NVME 0x05u
#define NC_MOD_SERVER 0x06u
#define NC_MOD_CLIENT 0x07u

// Common codes used across the app
#define NC_E_MAIN_INVALID_CHOICE NC_MAKE_CODE(NC_MOD_MAIN, 0x01u)

#define NC_E_DISK_SELECT_FAILED NC_MAKE_CODE(NC_MOD_DISK, 0x01u)
#define NC_E_FS_SELECT_FAILED NC_MAKE_CODE(NC_MOD_DISK, 0x02u)
#define NC_E_ASYNC_DISK_WRITE_FAIL NC_MAKE_CODE(NC_MOD_DISK, 0x03u)

#define NC_E_UDP_CREATE_EVENT_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x01u)
#define NC_E_UDP_TX_SUBMIT_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x02u)
#define NC_E_UDP_TX_WAIT_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x03u)
#define NC_E_UDP_TX_TOKEN_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x04u)
#define NC_E_UDP_TX_TIMEOUT NC_MAKE_CODE(NC_MOD_NET, 0x05u)
#define NC_E_UDP_TX_POLL_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x06u)
#define NC_E_UDP_OPEN_SB_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x10u)
#define NC_E_PUMP_INIT_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x20u)
#define NC_E_UDP_OPEN_FAIL NC_MAKE_CODE(NC_MOD_NET, 0x30u)

#define NC_E_TANK_OVERFLOW_ABORT NC_MAKE_CODE(NC_MOD_TANK, 0x01u)

#define NC_E_RUN_BAD_PARAMS NC_MAKE_CODE(NC_MOD_CLIENT, 0x01u)
#define NC_E_RUN_FAILED NC_MAKE_CODE(NC_MOD_CLIENT, 0x02u)

#define NC_E_NVME_BAD_PARAM NC_MAKE_CODE(NC_MOD_NVME, 0x01u)
#define NC_E_NVME_NOT_FOUND NC_MAKE_CODE(NC_MOD_NVME, 0x02u)
#define NC_E_NVME_INIT_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x03u)
#define NC_E_NVME_CLASS_MISMATCH NC_MAKE_CODE(NC_MOD_NVME, 0x04u)
#define NC_E_NVME_BAR_ATTR_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x05u)
#define NC_E_NVME_BAR0_MISSING NC_MAKE_CODE(NC_MOD_NVME, 0x06u)
#define NC_E_NVME_READY_TIMEOUT NC_MAKE_CODE(NC_MOD_NVME, 0x07u)
#define NC_E_NVME_NS_OUT_OF_RANGE NC_MAKE_CODE(NC_MOD_NVME, 0x08u)
#define NC_E_NVME_ID_CTRL_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x09u)
#define NC_E_NVME_ID_NS_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x0Au)
#define NC_E_NVME_WRITE_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x10u)
#define NC_E_NVME_FLUSH_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x11u)
#define NC_E_NVME_BIND_FAIL NC_MAKE_CODE(NC_MOD_NVME, 0x20u)
#define NC_E_NVME_LBA_MISMATCH NC_MAKE_CODE(NC_MOD_NVME, 0x21u)

#define NC_SET_LAST_ERR(Code, Status)  \
  do                                   \
  {                                    \
    gNcLastErrorCode = (UINT32)(Code); \
    gNcLastErrorStatus = (Status);     \
  } while (0)

// %a prints ASCII strings; we use __func__ for location breadcrumbs.
#define NC_LOG_ERR(Code, Status, Msg)                                                            \
  do                                                                                             \
  {                                                                                              \
    NC_SET_LAST_ERR((Code), (Status));                                                           \
    Print(L"[E%04x] %a:%d Status=%r %s\n", (UINT32)(Code), __func__, __LINE__, (Status), (Msg)); \
  } while (0)

#define NC_LOG_ERRF(Code, Status, Fmt, ...)                                                                  \
  do                                                                                                         \
  {                                                                                                          \
    NC_SET_LAST_ERR((Code), (Status));                                                                       \
    Print(L"[E%04x] %a:%d Status=%r " Fmt L"\n", (UINT32)(Code), __func__, __LINE__, (Status), __VA_ARGS__); \
  } while (0)

// Some MSVC toolchain configurations used with EDK II may emit references to these.
// Provide minimal implementations without inline asm (MSVC x64 doesn't support it).
#if defined(_MSC_VER)
#endif

// Larger buffers reduce per-write overhead and allow the client to absorb bursts.
// We still fall back automatically if firmware memory is tight.
#define NETCLONE_BUF_MB 16u
#define NETCLONE_PACKET_MAX 2048u
#define NETCLONE_HEADER_SIZE 12u

#define NETCLONE_MAX_PAYLOAD (NETCLONE_PACKET_MAX - NETCLONE_HEADER_SIZE)

// UDP is allowed to reorder packets (especially multicast). The old logic assumed strict in-order
// delivery and would “resync” on a single out-of-order packet, causing a flood of false loss logs
// and corrupt disk writes. We keep a small reordering window and only commit data to disk in-order.
// If a packet is truly lost (gap never filled) we abort safely rather than writing a corrupted image.
#define NETCLONE_RX_REORDER_WINDOW 65536u // must be power-of-2
// Timeout policy without TimerLib: measured in received packets / poll loops.
// These are conservative defaults intended to prevent endless hangs on a true loss.
#define NETCLONE_RX_GAP_TIMEOUT_PKTS 5000u
// While a gap exists, resend NACK at this interval (measured in packets processed).
#define NETCLONE_NACK_RESEND_INTERVAL_PKTS 32u
// While stalled with *no incoming packets*, resend NACK at this interval (measured in loop stalls).
// With the default Stall(100) below, 500 ~= 50ms.
#define NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS 50u

// Optional pause before starting the real multicast stream so clients can reset buffers
// without dropping the first real packets.
#define NETCLONE_PRE_STREAM_DELAY_US 500000u
#define NETCLONE_EOF_REPAIR_GRACE_US 120000000ull
#define NC_EOF_MAX_RECOVERY_US 600000000ull
#define NETCLONE_REAL_STREAM_STALL_ABORT_US 120000000ull
/* After stream start: probe the first missing tail seq even if no higher
 * packet has been received (NACK gap detection cannot catch that case). */
#define NC_TAIL_NACK_AFTER_US 1500000ull
#define NC_TAIL_NACK_INTERVAL_US 2000000ull
// Absolute upper bound on how long we wait for a missing packet.
// Increased to tolerate real hardware loss + retransmit delay without aborting.
#define NETCLONE_RX_GAP_ABORT_PKTS 2000000u

// Number of concurrently posted UDP4 Receive tokens. Higher values reduce loss during long disk writes,
// but consume more firmware resources. 32 is a good practical starting point.
#define NETCLONE_RX_RING 64u

// Slice disk writes to avoid long stalls that starve network polling.
// Too small slices (e.g. 64KiB) cause excessive WriteBlocks calls and severely cap throughput.
// Must be a multiple of typical block sizes; we will align down to BlockSize.
#define NETCLONE_DISK_WRITE_SLICE_BYTES (1024u * 1024u)

#define NETCLONE_UDP_PORT 9000u

// Unicast control channel (client -> server) for requesting missing packets.
// Server listens on NETCLONE_CTRL_PORT; clients send NACKs there.
#define NETCLONE_CTRL_PORT 9001u
#define NETCLONE_READY_PORT 9002u
#define NETCLONE_READY_MAGIC 0x4E435244u // NCRD
#define NETCLONE_READY_VERSION 3u /* exact-length grant and v2 ZERO frames */
#define NETCLONE_READY_TTL_MS 15000u
#define NETCLONE_MAX_CLIENTS 128u
STATIC UINT32 gNcVerification = 1u;
STATIC UINT8 gNcClientHostname[NC_PROV_NAME_SIZE];
STATIC BOOLEAN gNcReadingHostname=FALSE;
STATIC BOOLEAN gNcReadingCaptureName=FALSE;
STATIC EFI_GUID gNcProvisionGuid={0xE0FA8D33,0x7B2A,0x4A9F,
  {0x9E,0x63,0xED,0x21,0x3A,0x6A,0x5F,0x16}};
STATIC CONST CHAR16 *gNcProvisionVar=L"TitanNetCloneJob";
STATIC BOOLEAN gNcAsyncRequested = FALSE;
#define NETCLONE_MAX_CONCURRENT_TFTP 64u
#include "NetCloneGovernor.h"
#include "NetCloneFastPath.h"
#include "NetCloneRepairPace.h"
#include "NetClonePerfTelemetry.h"
#include "NetCloneProgress.h"
#include "NetCloneStreamContract.h"
#include "NetCloneImageManifest.h"
#include "NetCloneIndexedReader.h"
#include "NetCloneHardwarePolicy.h"
#include "NetCloneRestoreGuard.h"
#include "NetCloneVerificationPolicy.h"
#include "NetClonePxeBootFilter.h"


// NACK message: [Magic32BE][Seq64BE]
#define NETCLONE_NACK_MAGIC 0x4E434E4Bu // 'NCNK'

// Rolling retransmit cache on server (power-of-2). Stores last N full packets.
// NOTE: actual allocation is adaptive in NetCloneRetxCacheInit(); this is a minimum fallback.
#define NETCLONE_RETX_CACHE_SLOTS 8192u

#define NETCLONE_DEFAULT_IMG_PATH L"\\netclone.img"

// Optional filesystem driver load path (from the boot device).
// If you provide an NTFS filesystem driver EFI here, NetClone will try to load it so NTFS volumes
// may appear via EFI_SIMPLE_FILE_SYSTEM_PROTOCOL.
#define NETCLONE_FS_DRIVER_PATH L"\\EFI\\NETCLONE\\NTFS.EFI"

// Default send chunk.
// MTU safety (typical IPv4 MTU=1500): max UDP payload is 1472 bytes.
// Our app header is 12 bytes (Seq64BE + Size32BE), so data must be <= 1460 to avoid IP fragmentation.
#define NETCLONE_SEND_CHUNK_BYTES (1460u)

// FAT32 has a hard 4GiB-1 max file size. To support imaging large disks on FAT32 volumes,
// we automatically split images into multiple parts.
// Part naming: <base> for part0, then <base>.p001, .p002, ...
#define NETCLONE_MP_MAX_PART_BYTES (0xFFF00000ull) // ~4GiB - 1MiB safety margin

// Special payload size that marks a header-only calibration packet:
// client must ignore it ("test", do not write to disk).
#define NETCLONE_CALIB_MAGIC_SIZE 0xFFFFFFFFu
#define NETCLONE_BENCH_MAGIC_SIZE 0xFFFFFFFEu

// Multicast group used for the image stream (and multicast repair fallback).
STATIC CONST EFI_IPv4_ADDRESS mMulticastIp = {{239, 0, 0, 1}};

// Experimental / legacy helpers retained for future platform compatibility.
// Suppress only their intentional unused-function warning under GCC; keep
// -Werror enabled for the rest of the UEFI source.
#if defined(__GNUC__)
#define NC_MAYBE_UNUSED __attribute__((unused))
#else
#define NC_MAYBE_UNUSED
#endif

// =============================================================
//  STRUCT DEFINITIONS & FORWARD DECLARATIONS (MOVE TO TOP)
// =============================================================

typedef struct
{
  VOID *Base;
  UINTN Pages;
  VOID *Aligned;
  UINTN Size;
} NETCLONE_BUFFER;

typedef struct
{
  volatile BOOLEAN Done;
  EFI_UDP4_COMPLETION_TOKEN *Token;
  UINTN Index;
} NETCLONE_RX_CONTEXT;

typedef struct
{
  volatile BOOLEAN Done;
  EFI_UDP4_COMPLETION_TOKEN *Token;
} NETCLONE_TX_CONTEXT;

typedef struct
{
  volatile BOOLEAN Done;
  EFI_BLOCK_IO2_TOKEN *Token;
} NETCLONE_DISKIO2_CONTEXT;

// Lightweight UDP4 receive socket for the unicast control channel (NACK requests).
// We keep a separate type here because the multicast sender is defined before the
// main server-mode UDP socket helpers.
typedef struct
{
  EFI_HANDLE Child;
  EFI_UDP4_PROTOCOL *Udp4;
  EFI_EVENT RxEvent;
  EFI_UDP4_COMPLETION_TOKEN RxToken;
  volatile BOOLEAN RxDone;
} NETCLONE_CTRL_SOCKET;

typedef struct
{
  UINT32 MagicBe;
  UINT64 SeqBe;
} NETCLONE_NACK_MSG;

typedef struct
{
  BOOLEAN InUse;
  EFI_IPv4_ADDRESS Ip;
  UINT32 LastSeenMs;
  UINT8 Hostname[NC_PROV_NAME_SIZE];
} NETCLONE_READY_CLIENT;

typedef struct
{
  BOOLEAN Active;
  EFI_IPv4_ADDRESS Ip;
  UINT32 LastSeenTickMs;
  UINT64 DhcpSeen;
  UINT64 ProxySeen;
  UINT64 TftpRrqSeen;
  UINT64 NackSeen;
  BOOLEAN ReadySeen;
  UINT32 ReadyLastSeenMs;
  UINT8 Hostname[NC_PROV_NAME_SIZE];
} NETCLONE_SERVER_CLIENT;

typedef struct
{
  BOOLEAN DashboardEnabled;

  // When TRUE, keep verbose Print() output enabled.
  // When FALSE, prefer the dashboard to reduce console spam.
  BOOLEAN Verbose;

  UINT32 LastRenderTickMs;
  UINT32 DashLastClearTickMs;
  UINT32 PaintIntervalMs;  /* measured start-to-start floor during this stream */
  UINT32 DashServerTickMs; /* same time base as READY ClientLastSeen */
  BOOLEAN GuiEditingCount;
  UINT32 GuiEnteredCount;
  CHAR16 UiEvent[92];
  BOOLEAN PreflightActive;
  UINT64 PreflightHashedBytes;

  // Cached dashboard context so we can render even while inside long send loops.
  EFI_IPv4_ADDRESS DashServerIp;
  EFI_IPv4_ADDRESS DashMask;
  EFI_IPv4_ADDRESS DashPoolStart;
  EFI_IPv4_ADDRESS DashPoolEnd;
  CONST CHAR16 *DashImgPath;
  UINTN DashLeaseUsed;
  UINTN DashActiveTftp;
  UINTN DashReadyActive;
  UINTN DashReadyRequired;

  // DHCP / ProxyDHCP
  UINT64 DhcpRx;
  UINT64 DhcpOfferTx;
  UINT64 DhcpAckTx;
  UINT64 ProxyRx;
  UINT64 ProxyOfferTx;
  UINT64 ProxyAckTx;

  // TFTP
  UINT64 TftpRrqRx;
  UINT64 TftpSessionsStarted;
  UINT64 TftpSessionsClosed;
  UINT64 TftpOackTx;
  UINT64 TftpDataTx;
  UINT64 TftpAckRx;
  UINT64 TftpDone;
  UINT64 TftpErrors;
  UINT64 TftpTimeouts;

  // Multicast send
  BOOLEAN McastSending;
  UINT64 McastSends;
  UINT64 McastPacketsSent;
  UINT64 McastBytesSent;
  UINT64 McastZeroBytesElided;
  UINT64 SourceReadCalls;
  UINT64 SourceReadUs;
  UINT64 SourceReadMaxUs;
  UINT64 HotpathEpochUs,HotpathTxCount,HotpathTxWaitUs,HotpathTxPeakUs,HotpathTxNotReady;
  UINT64 HotpathCtrlCount,HotpathCtrlUs,HotpathGuiUs,HotpathPaceUs;
  UINT64 PaceActualUs,PaceStallUs,PaceControlUs,PacePollUs;
  UINT64 PacePrevActualUs,PacePrevStallUs,PacePrevControlUs,PacePrevPollUs;
  UINT64 TxApiSubmitUs,TxApiSubmitCalls,TxApiSubmitPeakUs,TxApiPollUs,TxApiPollCalls;
  UINT64 TxApiPrevSubmitUs,TxApiPrevSubmitCalls,TxApiPrevPollUs,TxApiPrevPollCalls;
  UINT64 HotpathPrevTxCount,HotpathPrevTxUs,HotpathPrevCtrlCount,HotpathPrevCtrlUs;
  UINT64 HotpathPrevGuiUs,HotpathPrevPaceUs,HotpathPrevSourceUs;
  UINT64 HotpathCliUs,HotpathPrevCliUs,HotpathDiagUs;
  UINT64 HotpathCliFrames,HotpathGuiFrames,HotpathDiagSamples;
  UINT32 McastLastDelayUs;
  UINT32 LastNacksPerSec,LastRepairsPerSec,LastCacheMissPerSec;
  UINT32 McastLastBurst;
  EFI_STATUS McastLastStatus;

  // NACK control channel
  UINT64 NackRx;
  UINT64 NackCacheHit;
  UINT64 NackCacheMiss;
  UINT64 NackRetxTx;
  UINT64 JobDataRepairs,JobFirstSendUs,JobLastFlushUs;
  UINT32 JobGoodputKiBps;
  UINT64 NackRetxFail;
  UINT64 NackSuppressed;
  UINT64 FlowFeedbackReports;
  /* Per-transfer forward holds only. Wall time includes control service. */
  UINT64 ReplayHoldCount,ReplayHoldUs,ReplayPeakUs,ReplayNoticeUs;
  UINT64 ReplayGraceEntries,ReplaySeedsQueued;
  NC_REPAIR_PACE RepairPace;
  UINT32 FlowKbps;
  UINT32 MeasuredWireKiBps;
  UINT32 MeasuredLogicalKiBps;
  UINT64 FleetImageBytes;   // exact expanded source image bytes
  UINT32 ProgressRevision;  // increment on whole-percent station change
  UINT32 LastProgressDrawRevision;
  EFI_STATUS NackLastRetxStatus;
  UINT64 NackLastSeq;
  EFI_IPv4_ADDRESS NackLastClient;

  NETCLONE_SERVER_CLIENT Clients[NETCLONE_MAX_CLIENTS];
  NC_GOV_STATE Governor;
  NC_PERF_TRACKER Perf;
  UINT32 AuthorizedClientKeys[NETCLONE_MAX_CLIENTS];
  UINT32 AuthorizedCount;
  UINT32 TransferCohortSize;
  /* Read-only discovered image metadata: built once before PXE sockets
   * start; never used for disk authorization or stream selection. */
  UINT32 GuiImageCount;
  UINT32 GuiImageTruncated;
  NC_GUI_IMAGE GuiImages[NC_GUI_IMAGE_MAX];
} NETCLONE_SERVER_STATS;

STATIC NETCLONE_SERVER_STATS *gServerStats = NULL;
STATIC NC_SERVER_GUI gNcGui;
STATIC volatile UINT32 gServerTickMs = 0;
/* An opt-in guard on PXE boot; never invoke GOP before the keyboard is live
 * on unknown NIC firmware. A GOP fault can hang synchronously inside a
 * firmware callback and cannot be recovered by the application thread. */
STATIC BOOLEAN gNcUiAllowGraphics=FALSE; /* opt-in, never auto-GOP at PXE launch */
STATIC BOOLEAN gNcUiPxeSafeBoot=FALSE;
STATIC BOOLEAN gNcUiCaptureLog=TRUE;
#define NC_UI_LOG_ENTRIES 24u
#define NC_UI_LOG_CHARS 512u
STATIC CHAR16 gNcUiLog[NC_UI_LOG_ENTRIES][NC_UI_LOG_CHARS];
STATIC UINTN gNcUiLogNext=0u,gNcUiLogCount=0u;
STATIC UINTN EFIAPI NcUiPrint(IN CONST CHAR16 *Format, ...)
{
  CHAR16 Line[NC_UI_LOG_CHARS];
  VA_LIST Marker;
  UINTN Len;
  if(Format==NULL) return 0u;
  VA_START(Marker,Format);
  UnicodeVSPrint(Line,sizeof(Line),Format,Marker);
  VA_END(Marker);
  Len=StrLen(Line);
  if(gNcUiCaptureLog)
  {
    CopyMem(gNcUiLog[gNcUiLogNext],Line,(Len+1u)*sizeof(CHAR16));
    gNcUiLogNext=(gNcUiLogNext+1u)%NC_UI_LOG_ENTRIES;
    if(gNcUiLogCount<NC_UI_LOG_ENTRIES) gNcUiLogCount++;
  }
  if(gNcGui.Enabled && gNcUiAllowGraphics)
    return Len; /* diagnostics retained without touching text framebuffer */
  return NcUiRawPrint(Line);
}
STATIC VOID NcUiShowRecentLog(VOID)
{
  UINTN I,Start=(gNcUiLogNext+NC_UI_LOG_ENTRIES-gNcUiLogCount)%NC_UI_LOG_ENTRIES;
  if(gST!=NULL && gST->ConOut!=NULL)
    (VOID)gST->ConOut->ClearScreen(gST->ConOut);
  NcUiRawPrint(L"TITAN / CONSOLE (explicit G fallback)\n");
  /* Do not let replay overwrite the ring buffer. */
  for(I=0u;I<gNcUiLogCount;I++)
    NcUiRawPrint(gNcUiLog[(Start+I)%NC_UI_LOG_ENTRIES]);
  NcUiRawPrint(L"\nChoose an option from the last prompt.\n");
}
STATIC BOOLEAN NcUiLoadedViaPxe(IN EFI_HANDLE ImageHandle)
{
  EFI_LOADED_IMAGE_PROTOCOL *Loaded=NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs=NULL;
  EFI_PXE_BASE_CODE_PROTOCOL *Pxe=NULL;
  EFI_SIMPLE_NETWORK_PROTOCOL *Nic=NULL;
  EFI_STATUS St;
  St=gBS->HandleProtocol(ImageHandle,&gEfiLoadedImageProtocolGuid,(VOID**)&Loaded);
  if(EFI_ERROR(St)||Loaded==NULL||Loaded->DeviceHandle==NULL)
    return TRUE; /* unknown boot provenance -> conservative */
  if(!EFI_ERROR(gBS->HandleProtocol(Loaded->DeviceHandle,
                                  &gEfiPxeBaseCodeProtocolGuid,(VOID**)&Pxe)))
    return TRUE;
  if(!EFI_ERROR(gBS->HandleProtocol(Loaded->DeviceHandle,
                                  &gEfiSimpleNetworkProtocolGuid,(VOID**)&Nic)))
    return TRUE;
  /* Filesystem-backed EFI can use automatic GOP, network boot without a
   * filesystem stays keyboard/text first even on atypical PXE loaders. */
  St=gBS->HandleProtocol(Loaded->DeviceHandle,
                        &gEfiSimpleFileSystemProtocolGuid,(VOID**)&Fs);
  return (BOOLEAN)EFI_ERROR(St);
}


STATIC VOID NetCloneServerStatsTouchClient(
    IN EFI_IPv4_ADDRESS Ip,
    IN UINT32 TickMs,
    IN BOOLEAN SeenDhcp,
    IN BOOLEAN SeenProxy,
    IN BOOLEAN SeenTftpRrq,
    IN BOOLEAN SeenNack)
{
  UINTN i;
  UINTN FreeIdx;
  UINT32 OldestTick;
  UINTN OldestIdx;

  if (gServerStats == NULL)
  {
    return;
  }

  FreeIdx = (UINTN)-1;
  OldestTick = 0;
  OldestIdx = 0;

  for (i = 0; i < (sizeof(gServerStats->Clients) / sizeof(gServerStats->Clients[0])); i++)
  {
    NETCLONE_SERVER_CLIENT *C = &gServerStats->Clients[i];
    if (C->Active)
    {
      if (CompareMem(&C->Ip, &Ip, sizeof(Ip)) == 0)
      {
        C->LastSeenTickMs = TickMs;
        if (SeenDhcp)
          C->DhcpSeen++;
        if (SeenProxy)
          C->ProxySeen++;
        if (SeenTftpRrq)
          C->TftpRrqSeen++;
        if (SeenNack)
          C->NackSeen++;
        return;
      }
      if (i == 0 || C->LastSeenTickMs < OldestTick)
      {
        OldestTick = C->LastSeenTickMs;
        OldestIdx = i;
      }
    }
    else if (FreeIdx == (UINTN)-1)
    {
      FreeIdx = i;
    }
  }

  if (FreeIdx == (UINTN)-1)
  {
    FreeIdx = OldestIdx;
  }

  {
    NETCLONE_SERVER_CLIENT *C = &gServerStats->Clients[FreeIdx];
    ZeroMem(C, sizeof(*C));
    C->Active = TRUE;
    C->Ip = Ip;
    C->LastSeenTickMs = TickMs;
    if (SeenDhcp)
      C->DhcpSeen = 1;
    if (SeenProxy)
      C->ProxySeen = 1;
    if (SeenTftpRrq)
      C->TftpRrqSeen = 1;
    if (SeenNack)
      C->NackSeen = 1;
  }
}

STATIC VOID NetCloneServerDashboardRender(
    IN OUT NETCLONE_SERVER_STATS *S,
    IN UINTN LeaseUsed,
    IN UINTN ActiveTftp,
    IN EFI_IPv4_ADDRESS ServerIp,
    IN EFI_IPv4_ADDRESS Mask,
    IN EFI_IPv4_ADDRESS PoolStart,
    IN EFI_IPv4_ADDRESS PoolEnd,
    IN CONST CHAR16 *ImgPath,
    IN UINT32 TickMs)
{
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out;
  UINTN i;

  if (S == NULL || !S->DashboardEnabled)
  {
    return;
  }

  Out = gST->ConOut;
  if (Out == NULL)
  {
    return;
  }

  // Do not erase status messages repeatedly. Clear only at mode entry/reset.
  if (S->DashLastClearTickMs == 0)
  {
    (VOID) Out->ClearScreen(Out);
    S->DashLastClearTickMs = TickMs;
  }
  (VOID) Out->SetCursorPosition(Out, 0, 0);

  Print(L"NetClone Live Server Management Console\n");
  // Compact, bounded-width status header; the previous verbose header
  // wrapped into >25 rows on 80x25 OVMF consoles and displaced fleet rows.
  Print(L"LAN: %u.%u.%u.%u/%u.%u.%u.%u   DHCP pool: %u-%u   leases=%u\n",
        ServerIp.Addr[0], ServerIp.Addr[1], ServerIp.Addr[2], ServerIp.Addr[3],
        Mask.Addr[0], Mask.Addr[1], Mask.Addr[2], Mask.Addr[3],
        PoolStart.Addr[3], PoolEnd.Addr[3], (UINT32)LeaseUsed);
  Print(L"Services: DHCP67 PXE4011 TFTP69 CTRL9001 READY9002\n");
  Print(L"VERIFY=%s (server source only, not client authentication)\n", NcVerifyEnabled(gNcVerification) ? L"ON" : L"OFF");
  Print(L"RECEIVERS ready=%u/%u required   TFTP active=%u\n",
        (UINT32)S->DashReadyActive, (UINT32)S->DashReadyRequired, (UINT32)ActiveTftp);
  Print(L"DHCP rx=%lu offer=%lu ack=%lu   PXE rx=%lu\n",
        S->DhcpRx, S->DhcpOfferTx, S->DhcpAckTx, S->ProxyRx);
  Print(L"TFTP rrq=%lu done=%lu errors=%lu timeout=%lu\n",
        S->TftpRrqRx, S->TftpDone, S->TftpErrors, S->TftpTimeouts);
  Print(L"STREAM %s  wire=%lu MiB zero-elided=%lu MiB delay=%u us burst=%u\n",
        S->PreflightActive ? L"HASHING" : (S->McastSending ? L"SENDING" : L"IDLE"),
        S->McastBytesSent >> 20, S->McastZeroBytesElided >> 20,
        S->McastLastDelayUs, S->McastLastBurst);
  if(!S->McastSending && !S->PreflightActive && S->JobLastFlushUs && !EFI_ERROR(S->McastLastStatus))
    Print(L"LAST JOB avg=%u KiB/s to flush   data repairs=%lu   requests=%lu\n",
          S->JobGoodputKiBps,S->JobDataRepairs,S->NackRx);
  else Print(L"PACER %u kb/s  feedback=%u/%u  worst RAM=%u%%  stale=%u\n",
        S->FlowKbps, S->Governor.ReportingClients,
        S->Governor.ExpectedClients, S->Governor.PeakBufferPct,
        S->Governor.StaleClients);
  if(S->McastSends!=0ull && !S->McastSending && EFI_ERROR(S->McastLastStatus))
    Print(L"STREAM FAILED status=%r; receiver disk writes UNCONFIRMED\n", S->McastLastStatus);
  Print(L"REPAIR rx=%lu hit=%lu miss=%lu dataTx=%lu dedup=%lu\n",
        S->NackRx, S->NackCacheHit, S->NackCacheMiss,
        S->JobDataRepairs, S->NackSuppressed);
  if (ImgPath != NULL)
  {
    Print(L"Image: %s\n", ImgPath);
  }
  if (S->PreflightActive && S->FleetImageBytes != 0ull)
    Print(L"PREFLIGHT SHA256: %lu/%lu MiB; no data transmitted\n",
          S->PreflightHashedBytes >> 20, S->FleetImageBytes >> 20);
  else
    Print(L"LAST ACTION: %s\n", S->UiEvent[0] ? S->UiEvent : L"Awaiting command");

  // Per-station fleet table. 8 rows/page works on a 25-line UEFI console.
  // Rotate every 5s so even a 128-node cohort remains observable while the
  // synchronous server transfer is in progress (no keyboard polling needed).
  {
    UINT32 VisibleKeys[NETCLONE_MAX_CLIENTS];
    UINTN Count = 0;
    UINT32 Page, Pages, Begin, Stop, Row;
    UINT32 Key;
    CHAR16 Bar[17];

    /* Cohort remains immutable; separately append next-wave READY peers. */
    if (S->AuthorizedCount != 0u)
      for (i = 0; i < S->AuthorizedCount && Count < NETCLONE_MAX_CLIENTS; i++)
        VisibleKeys[Count++] = S->AuthorizedClientKeys[i];
    for (i = 0; i < NETCLONE_MAX_CLIENTS && Count < NETCLONE_MAX_CLIENTS; i++)
    {
      UINTN J;
      BOOLEAN AlreadyInCohort = FALSE;
      if (!S->Clients[i].Active || !S->Clients[i].ReadySeen ||
          !NcProvValidName(S->Clients[i].Hostname) ||
          (UINT32)(TickMs - S->Clients[i].ReadyLastSeenMs) > NETCLONE_READY_TTL_MS)
        continue;
      Key = ((UINT32)S->Clients[i].Ip.Addr[0] << 24) |
            ((UINT32)S->Clients[i].Ip.Addr[1] << 16) |
            ((UINT32)S->Clients[i].Ip.Addr[2] << 8) |
             (UINT32)S->Clients[i].Ip.Addr[3];
      for (J = 0u; J < Count; J++)
        if (VisibleKeys[J] == Key) {AlreadyInCohort=TRUE; break;}
      if (!AlreadyInCohort)
        VisibleKeys[Count++] = Key;
    }
    Pages = (UINT32)((Count + NC_PROGRESS_PAGE_SIZE - 1u) / NC_PROGRESS_PAGE_SIZE);
    Page = NcProgressPage((UINT32)Count, TickMs);
    Begin = Page * NC_PROGRESS_PAGE_SIZE;
    Stop = Begin + NC_PROGRESS_PAGE_SIZE;
    if (Stop > Count)
      Stop = (UINT32)Count;

    Print(L"FLEET WRITE PROGRESS: %u stations incl. WAITING, page %u/%u | expanded image %lu MiB\n",
          (UINT32)Count, (UINT32)(Page + 1u), Pages == 0u ? 1u : Pages,
          S->FleetImageBytes / (1024ull * 1024ull));
    for (Row = Begin; Row < Stop; Row++)
    {
      NC_GOV_PEER *Peer = NULL;
      UINTN p;
      UINT32 Percent = 0u;
      UINT32 Rate = 0u;
      CONST CHAR16 *Stage = L"WAITING";
      Key = VisibleKeys[Row];
      /* A late client is WAITING; stale governor state must not suggest
       * physical writes from this job. */
      if (S->AuthorizedCount == 0u || Row < S->AuthorizedCount)
      for (p = 0; p < NC_GOV_MAX_PEERS; p++)
      {
        if (S->Governor.Peers[p].InUse && S->Governor.Peers[p].Key == Key)
        {
          Peer = &S->Governor.Peers[p];
          break;
        }
      }
      if (Peer != NULL && Peer->HasWriteProgress)
      {
        Percent = NcProgressPercent(Peer->CommittedBytes, S->FleetImageBytes);
        Rate = Peer->WriteRateKiBps;
        if (NcProgressIsFlushed(Peer->CommittedBytes, S->FleetImageBytes,
                                Peer->ProgressFlags))
          Stage = L"FLUSHED*";
        else if(S->McastSends!=0ull && !S->McastSending && EFI_ERROR(S->McastLastStatus))
          Stage = L"UNCONFIRMED";
        else if ((UINT32)(TickMs - Peer->LastWriteMs) > 5000u)
          Stage = L"STALE";
        else
          Stage = L"WRITING";
      }
      for (p = 0; p < 16u; p++)
        Bar[p] = p < Percent / 6u ? L'#' : L'.';
      Bar[16] = 0;
      {
        CONST CHAR8 *Name="UNNAMED";
        for(p=0u;p<NETCLONE_MAX_CLIENTS;p++)
        {
          CONST EFI_IPv4_ADDRESS *Ip=&S->Clients[p].Ip;
          UINT32 K=((UINT32)Ip->Addr[0]<<24)|((UINT32)Ip->Addr[1]<<16)|
                 ((UINT32)Ip->Addr[2]<<8)|(UINT32)Ip->Addr[3];
          if(S->Clients[p].Active && K==Key &&
             NcProvValidName(S->Clients[p].Hostname))
          { Name=(CONST CHAR8 *)S->Clients[p].Hostname;break; }
        }
        Print(L"%u.%u.%u.%u %-15a [%.8s] %3u%% %-8s %u KiB/s\n",
            (Key >> 24)&255u,(Key>>16)&255u,(Key>>8)&255u,Key&255u,
            Name,Bar,Percent,Stage,Rate);
      }
    }
    Print(L"FLUSHED* means disk flush; NOT SHA-verified by read-back.\n");
  }

  Print(L"Keys: G=graphics  N=cohort  R=ready  S=send  C=calibrate  D=logs  Q=quit\n");
}

// Used for server-side dashboard timing.
STATIC UINT64 NetCloneGetTimeUs(VOID);

STATIC VOID NcGuiAscii(CHAR8 *Dst, UINTN Cap, CONST CHAR16 *Src)
{
  UINTN I;
  if (Dst == NULL || Cap == 0u) return;
  Dst[0]=0; if(Src==NULL) return;
  for(I=0;I+1u<Cap && Src[I]!=0;I++)
    Dst[I]=(CHAR8)(Src[I]>=32u && Src[I]<=126u ? Src[I] : '?');
  Dst[I]=0;
}
STATIC UINT32 NcGuiIp(EFI_IPv4_ADDRESS Ip)
{
  return ((UINT32)Ip.Addr[0]<<24)|((UINT32)Ip.Addr[1]<<16)|
         ((UINT32)Ip.Addr[2]<<8)|(UINT32)Ip.Addr[3];
}
/* UI consumes a transient snapshot; it never owns disk or network buffers. */

/* Keyboard-only role-aware GUI. Existing read/authorize functions retain
 * exclusive control of disk writes, source choice and multicast transmission.
 * This stage painter only displays the options that those functions accept. */
STATIC BOOLEAN gNcGuiClientRole=FALSE;
STATIC BOOLEAN gNcGuiUnsupported=FALSE;
STATIC UINT64 gNcGuiClientLastDrawUs=0ull;
STATIC NC_GUI_FLOW_SCREEN gNcUiLastScreen;
STATIC CHAR8 gNcUiLastTitle[64];
STATIC CHAR8 gNcUiLastSubtitle[96];
STATIC CHAR8 gNcUiLastDetails[128];
STATIC BOOLEAN gNcUiHaveLastScreen=FALSE;
STATIC VOID NcGuiPresentOperator(NC_GUI_SCOPE Scope, CONST CHAR8 *Heading,
                                 CONST CHAR8 *Subtitle, CONST CHAR8 *Details,
                                 IN CONST NC_GUI_FLOW_ITEM *Rows, UINTN Count,
                                 UINT64 Done, UINT64 Total, BOOLEAN Warning)
{
  NC_GUI_FLOW_SCREEN Screen;
  EFI_STATUS S;
  ZeroMem(&Screen,sizeof(Screen));
  Screen.Scope=Scope;
  Screen.IsServer=(BOOLEAN)(Scope!=NcGuiScopeLauncher && !gNcGuiClientRole);
  Screen.Title=Heading;
  Screen.Subtitle=Subtitle;
  Screen.Description=Details;
  Screen.Warning=Warning;
  Screen.ItemCount=(UINT32)(Count>10u?10u:Count);
  if(Screen.ItemCount!=0u && Rows!=NULL)
    CopyMem(Screen.Items,Rows,Screen.ItemCount*sizeof(Screen.Items[0]));
  Screen.CommittedBytes=Done;
  Screen.TotalBytes=Total;
  /* Snapshot the semantic state even with graphics disabled. Copy strings:
   * row arrays are temporary and often live on caller's stack. */
  if(Heading!=gNcUiLastTitle)
    AsciiSPrint(gNcUiLastTitle,sizeof(gNcUiLastTitle),"%a",Heading?Heading:"");
  if(Subtitle!=gNcUiLastSubtitle)
    AsciiSPrint(gNcUiLastSubtitle,sizeof(gNcUiLastSubtitle),"%a",Subtitle?Subtitle:"");
  if(Details!=gNcUiLastDetails)
    AsciiSPrint(gNcUiLastDetails,sizeof(gNcUiLastDetails),"%a",Details?Details:"");
  CopyMem(&gNcUiLastScreen,&Screen,sizeof(Screen));
  gNcUiLastScreen.Title=gNcUiLastTitle;
  gNcUiLastScreen.Subtitle=gNcUiLastSubtitle;
  gNcUiLastScreen.Description=gNcUiLastDetails;
  gNcUiHaveLastScreen=TRUE;
  if(!gNcUiAllowGraphics || gNcGuiUnsupported) return;
  if(!gNcGui.Enabled)
  {
    S=NcServerGuiOpen(&gNcGui);
    if(EFI_ERROR(S))
    {
      gNcGuiUnsupported=TRUE;
      gNcUiAllowGraphics=FALSE;
      Print(L"GOP_UNAVAILABLE=%r; text console is safe\n",S);
      return;
    }
  }
  {
    UINT64 StartPaintUs=NetCloneGetTimeUs();
    S=NcGuiRenderOperator(&gNcGui,&Screen);
    if(NetCloneGetTimeUs()-StartPaintUs>50000ull)
    {
      gNcGui.ReducedMotion=TRUE;
      gNcGui.NavAnimating=FALSE;
    }
  }
  if(EFI_ERROR(S))
  {
    NcServerGuiClose(&gNcGui);
    gNcUiAllowGraphics=FALSE; /* don't retrigger a failing GOP every prompt */
    Print(L"CLIENT_GUI_FAILED=%r; console remains available\n",S);
  }
}
/* Receiver UI telemetry is read-only and never authorizes a disk write.
 * Separate received datagrams, ordered sequences, repaired gaps, committed
 * disk bytes, RAM pressure and durable flush status. */
typedef struct {
  UINT64 DatagramCount;
  UINT64 OrderedSeq;
  UINT64 ZeroRuns;
  UINT64 DiskCommitted;
  UINT64 LastRateBytes;
  UINT64 LastRateSampleUs;
  UINT32 NacksSent;
  UINT32 NackTxErrors;
  UINT32 RamUsedPct;
  UINT32 DiskWriteKiBps;
} NC_CLIENT_LIVE_METRICS;
STATIC NC_CLIENT_LIVE_METRICS gNcClientLiveMetrics;

STATIC VOID NcGuiClientProgress(CONST CHAR8 *Step,UINT64 Committed,
                               UINT64 Total,BOOLEAN Network,BOOLEAN Warning)
{
  UINT64 Now=NetCloneGetTimeUs();
  if(!gNcGuiClientRole || gNcGuiUnsupported) return;
  if(gNcGui.Enabled &&
     Now-gNcGuiClientLastDrawUs <
         (gNcGui.ReducedMotion ? 4000000ull : 1000000ull) &&
     Committed!=Total) return;
  gNcGuiClientLastDrawUs=Now;
  {
    CHAR8 Subtitle[96],Details[128];
    if(Network)
    {
      AsciiSPrint(Subtitle,sizeof(Subtitle),
          "RX %lu PKTS  |  SEQ %lu  |  RAM %u%%",
          gNcClientLiveMetrics.DatagramCount,gNcClientLiveMetrics.OrderedSeq,
          gNcClientLiveMetrics.RamUsedPct);
      AsciiSPrint(Details,sizeof(Details),
          "DISK %lu MiB  |  %u KiB/s  |  NACK %u (+%u TX FAIL)  |  ZERO %lu MiB",
          gNcClientLiveMetrics.DiskCommitted>>20,
          gNcClientLiveMetrics.DiskWriteKiBps,
          gNcClientLiveMetrics.NacksSent,gNcClientLiveMetrics.NackTxErrors,
          gNcClientLiveMetrics.ZeroRuns);
    }
    NcGuiPresentOperator(Network?NcGuiScopeClientReceive:NcGuiScopeClientCopy,
                         Step,Network?Subtitle:"OFFLINE IMAGE / LOCAL DISK I/O",
                         Network?Details:
                             "WRITE PROGRESS IS NOT FINAL FLUSH OR SHA VERIFICATION",
                         NULL,0u,Committed,Total,Warning);
  }
}

STATIC EFI_STATUS NcGuiRenderServer(CONST NETCLONE_SERVER_STATS *S)
{
  NC_GUI_SNAPSHOT V;
  UINTN I,J,Count=0u;
  UINT32 Tick=(UINT32)(NetCloneGetTimeUs()/1000ull);
  if(S==NULL || !gNcGui.Enabled) return EFI_NOT_READY;
  ZeroMem(&V,sizeof(V));
  V.ServerIp=NcGuiIp(S->DashServerIp);
  V.Ready=(UINT32)S->DashReadyActive;
  V.WaitingCount=0u;
  V.Required=(UINT32)S->DashReadyRequired;
  V.EditingCount=S->GuiEditingCount;
  V.ProposedCount=S->GuiEnteredCount;
  V.TftpActive=(UINT32)S->DashActiveTftp;
  V.FlowKbps=S->FlowKbps;
  V.RealWireKiBps=S->MeasuredWireKiBps;
  V.PeakBufferPct=S->Governor.PeakBufferPct;
  V.StaleClients=S->Governor.StaleClients;
  V.GovReporting=S->Governor.ReportingClients;
  V.GovExpected=S->Governor.ExpectedClients;
  V.GovDelayUs=S->McastLastDelayUs;
  V.GovBurst=S->McastLastBurst;
  V.WorstLossPm=S->Governor.WorstLossPermille;
  V.RepeatedNacks=S->Governor.RepeatedNacks;
  V.NacksPerSec=S->LastNacksPerSec;
  V.RepairsPerSec=S->LastRepairsPerSec;
  V.CacheMissPerSec=S->LastCacheMissPerSec;
  V.ImageBytes=S->FleetImageBytes;
  V.WireBytes=S->McastBytesSent;
  V.ZeroSavedBytes=S->McastZeroBytesElided;
  V.NackRequests=S->NackRx;
  V.NackCacheMiss=S->NackCacheMiss;
  V.RetxPackets=S->JobDataRepairs;
  V.DhcpOffers=S->DhcpOfferTx;
  V.DhcpRequests=S->DhcpRx;
  V.ProxyRequests=S->ProxyRx;
  V.TftpRequests=S->TftpRrqRx;
  V.TftpDone=S->TftpDone;
  V.TftpErrors=S->TftpErrors;
  V.NackCacheHits=S->NackCacheHit;
  V.MulticastPackets=S->McastPacketsSent;
  V.ImageCount=S->GuiImageCount;
  V.CatalogTruncated=S->GuiImageTruncated;
  CopyMem(V.Images,S->GuiImages,sizeof(V.Images));
  V.Preflight=S->PreflightActive;
  V.Sending=S->McastSending;
  V.TransferFailed=(BOOLEAN)(S->McastSends!=0ull && !S->McastSending && EFI_ERROR(S->McastLastStatus));
  V.VerifySource=(BOOLEAN)NcVerifyEnabled(gNcVerification);
  NcGuiAscii(V.ImageName,sizeof(V.ImageName),S->DashImgPath);
  NcGuiAscii(V.EventText,sizeof(V.EventText),S->UiEvent);
  if(S->AuthorizedCount!=0u)
  {
    for(I=0u;I<S->AuthorizedCount && Count<NC_GUI_MAX_STATIONS;I++)
      V.Fleet[Count++].Ipv4=S->AuthorizedClientKeys[I];
  }
  else
  {
    for(I=0u;I<NETCLONE_MAX_CLIENTS && Count<NC_GUI_MAX_STATIONS;I++)
    {
      CONST NETCLONE_SERVER_CLIENT *C=&S->Clients[I];
      if(C->Active && C->ReadySeen && NcProvValidName(C->Hostname) &&
         (UINT32)(S->DashServerTickMs-C->ReadyLastSeenMs)<=NETCLONE_READY_TTL_MS)
        V.Fleet[Count++].Ipv4=NcGuiIp(C->Ip);
    }
  }
  /* Frozen cohort and later READY stations are separate populations. */
  if(S->AuthorizedCount!=0u)
  {
    for(I=0u;I<NETCLONE_MAX_CLIENTS && Count<NC_GUI_MAX_STATIONS;I++)
    {
      CONST NETCLONE_SERVER_CLIENT *C=&S->Clients[I];
      UINT32 IpKey;
      BOOLEAN AlreadyAdmitted=FALSE;
      if(!C->Active || !C->ReadySeen || !NcProvValidName(C->Hostname) ||
         (UINT32)(Tick-C->ReadyLastSeenMs)>NETCLONE_READY_TTL_MS)
        continue;
      IpKey=NcGuiIp(C->Ip);
      for(J=0u;J<S->AuthorizedCount;J++)
        if(S->AuthorizedClientKeys[J]==IpKey) {AlreadyAdmitted=TRUE;break;}
      if(!AlreadyAdmitted)
      {
        V.Fleet[Count].Ipv4=IpKey;
        V.Fleet[Count].Stage=NC_GUI_STAGE_WAITING;
        V.WaitingCount++;
        Count++;
      }
    }
  }
  V.FleetCount=(UINT32)Count;
  for(I=0u;I<Count;I++)
  {
    NC_GUI_STATION *D=&V.Fleet[I];
    for(J=0u;J<NETCLONE_MAX_CLIENTS;J++)
      if(S->Clients[J].Active && NcGuiIp(S->Clients[J].Ip)==D->Ipv4 &&
         NcProvValidName(S->Clients[J].Hostname))
      { CopyMem(D->Name,S->Clients[J].Hostname,NC_PROV_NAME_SIZE);break; }
    if(S->AuthorizedCount!=0u && I>=S->AuthorizedCount) continue;
    for(J=0u;J<NC_GOV_MAX_PEERS;J++)
    {
      CONST NC_GOV_PEER *P=&S->Governor.Peers[J];
      if(P->InUse && P->Key==D->Ipv4 && P->HasWriteProgress)
      {
        D->CommittedBytes=P->CommittedBytes;
        D->WriteKiBps=P->WriteRateKiBps;
        D->Percent=NcGuiPercent(P->CommittedBytes,V.ImageBytes);
        D->Stage=(UINT8)(NcProgressIsFlushed(
          P->CommittedBytes,V.ImageBytes,P->ProgressFlags) ?
          NC_GUI_STAGE_FLUSHED :
          (V.TransferFailed?NC_GUI_STAGE_UNCONFIRMED:
           ((UINT32)(Tick-P->LastWriteMs)>5000u ?
            NC_GUI_STAGE_STALE:NC_GUI_STAGE_WRITING)));
        break;
      }
    }
  }
  return NcServerGuiRender(&gNcGui,&V);
}


/* Soft target of 1/40 of stream wall time for periodic paints. A 4.5ms
 * frame fits the existing 180ms revision cadence. A 25ms frame needs 1s.
 * Cap at the existing 4s slow-GOP cadence (below the 5s fleet page period).
 * Never sleep, and never postpone an operator-forced redraw. */
STATIC UINT32 NcPaintIntervalMs(UINT64 PaintUs)
{
  return PaintUs>=100000ull ? 4000u : (UINT32)((PaintUs+24ull)/25ull);
}

STATIC VOID NetCloneServerMaybeRenderDashboard(IN OUT NETCLONE_SERVER_STATS *Stats)
{
  UINT32 NowMs;

  if (Stats == NULL || !Stats->DashboardEnabled)
  {
    return;
  }

  NowMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
  gServerTickMs = NowMs;

  /* Expensive firmware GOP may block for tens of milliseconds. During
   * multicast do not steal transport time from READY/NACK/disk feedback:
   * a measured slow GUI paints at most every four seconds and ignores
   * extra ProgressRevision repaint requests. */
  {
    BOOLEAN SlowTransferUi=(BOOLEAN)(gNcGui.Enabled &&
                       gNcGui.ReducedMotion && Stats->McastSending);
    UINT32 Delta=(UINT32)(NowMs-Stats->LastRenderTickMs);
    if(Stats->LastRenderTickMs!=0u &&
       ((Stats->McastSending && Delta<Stats->PaintIntervalMs) ||
        (SlowTransferUi ? (Delta<4000u) :
         (Delta<1000u && !(Delta>=180u &&
           Stats->ProgressRevision!=Stats->LastProgressDrawRevision)))))
      return;
  }
  {
    Stats->LastRenderTickMs = NowMs;
    Stats->LastProgressDrawRevision = Stats->ProgressRevision;
    if(gNcGui.Enabled)
    {
      UINT64 PaintStart=NetCloneGetTimeUs();
      EFI_STATUS P=NcGuiRenderServer(Stats);
      UINT64 PaintUs=NetCloneGetTimeUs()-PaintStart;
      if(Stats->McastSending)
      {
        Stats->HotpathGuiUs+=PaintUs;
        Stats->HotpathGuiFrames++;
        Stats->PaintIntervalMs=NcPaintIntervalMs(PaintUs);
      }
      if(PaintUs>50000ull)
      {
        gNcGui.ReducedMotion=TRUE;
        gNcGui.NavAnimating=FALSE;
      }
      if(EFI_ERROR(P))
      {
        NcServerGuiClose(&gNcGui);
        Stats->DashLastClearTickMs=0u;
        Print(L"GOP_RENDER_FAILED=%r; CLI fallback\n",P);
      }
    }
    else
    {
      /* Text output may block on firmware drawing or serial redirection. */
      UINT64 PaintStart=NetCloneGetTimeUs();
      NetCloneServerDashboardRender(Stats,Stats->DashLeaseUsed,
          Stats->DashActiveTftp,Stats->DashServerIp,Stats->DashMask,
          Stats->DashPoolStart,Stats->DashPoolEnd,Stats->DashImgPath,NowMs);
      if(Stats->McastSending)
      {
        UINT64 PaintUs=NetCloneGetTimeUs()-PaintStart;
        Stats->HotpathCliUs+=PaintUs;
        Stats->HotpathCliFrames++;
        Stats->PaintIntervalMs=NcPaintIntervalMs(PaintUs);
      }
    }
  }
}

/* Explicit, debounced single-press GOP transition; no PXE startup GOP. */
STATIC UINT64 gNcUiLastGSwitchUs=0ull;
STATIC VOID NcUiToggleGraphics(VOID)
{
  UINT64 NowUs=NetCloneGetTimeUs();
  BOOLEAN WasGraphic=(BOOLEAN)(gNcUiAllowGraphics && gNcGui.Enabled);
  EFI_STATUS S=EFI_SUCCESS;
  if(gNcUiLastGSwitchUs!=0ull &&
     NowUs-gNcUiLastGSwitchUs<350000ull) return;
  gNcUiLastGSwitchUs=NowUs;
  if(WasGraphic)
  {
    gNcUiAllowGraphics=FALSE;
    NcServerGuiClose(&gNcGui);
    if(gServerStats!=NULL)gServerStats->PaintIntervalMs=0u;
    NcUiShowRecentLog();
    Print(L"UI_MODE=CONSOLE (explicit G)\n");
    Print(L"GUI_EXIT_CONSOLE\n");
    return;
  }
  if(gNcGui.Enabled) NcServerGuiClose(&gNcGui);
  if(gNcGuiUnsupported)
  {
    Print(L"GOP_UNAVAILABLE: safe CLI retained\n");
    return;
  }
  gNcUiAllowGraphics=TRUE;
  if(gServerStats!=NULL)
  {
    S=NcServerGuiOpen(&gNcGui);
    if(!EFI_ERROR(S))
    {
      gServerStats->DashboardEnabled=TRUE;
      gServerStats->LastRenderTickMs=0u;
      gServerStats->ProgressRevision++;
      NetCloneServerMaybeRenderDashboard(gServerStats);
      if(!gNcGui.Enabled) S=EFI_DEVICE_ERROR;
    }
  }
  else if(gNcUiHaveLastScreen)
  {
    NcGuiPresentOperator(gNcUiLastScreen.Scope,
        gNcUiLastTitle,gNcUiLastSubtitle,gNcUiLastDetails,
        gNcUiLastScreen.Items,gNcUiLastScreen.ItemCount,
        gNcUiLastScreen.CommittedBytes,gNcUiLastScreen.TotalBytes,
        gNcUiLastScreen.Warning);
    if(!gNcGui.Enabled) S=EFI_DEVICE_ERROR;
  }
  else S=EFI_NOT_READY;
  if(EFI_ERROR(S))
  {
    if(gNcGui.Enabled) NcServerGuiClose(&gNcGui);
    gNcUiAllowGraphics=FALSE;
    Print(L"GRAPHIC_FIRST_G_FAILED=%r; console retained\n",S);
  }
  else
  {
    Print(L"UI_MODE=GRAPHIC_FIRST_G\n");
    Print(L"GOP_GUI_ACTIVE: text logs stay off the framebuffer\n");
  }
}

// הצהרות על פונקציות (כדי שהמהדר יכיר אותן גם אם הן כתובות למטה)
#include "NetCloneCaptureName.h"
#include "NetCloneCapturePlan.h"
#include "NetCloneRepairSchedule.h"
#include "NetCloneReplayWindow.h"
#include "NetCloneGroupRepair.h"
#include "NetCloneBatchRepair.h"
#include "NetCloneRepairRoute.h"
#include "NetCloneFeedbackClock.h"
STATIC EFI_INPUT_KEY NetCloneReadKey(VOID);
STATIC VOID EFIAPI NetCloneOnTxComplete(IN EFI_EVENT Event, IN VOID *Context);
STATIC VOID EFIAPI NetCloneOnRxComplete(IN EFI_EVENT Event, IN VOID *Context);
STATIC BOOLEAN NetCloneTryReadKey(OUT EFI_INPUT_KEY *OutKey);

STATIC EFI_STATUS NetCloneUdp4SendPacket(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN EFI_EVENT TxEvent,
    IN OUT NETCLONE_TX_CONTEXT *TxCtx,
    IN OUT UINT64 *InOutSeq,
    IN CONST VOID *Payload,
    IN UINT32 PayloadSize);

STATIC EFI_STATUS NetCloneAllocAlignedPages(IN UINTN Size, IN UINTN Align, OUT NETCLONE_BUFFER *Out);
STATIC VOID NetCloneFreeBuffer(IN OUT NETCLONE_BUFFER *Buf);
STATIC EFI_STATUS NetCloneWriteBlocks(IN EFI_BLOCK_IO_PROTOCOL *BlockIo, IN UINT64 *InOutBytesWritten, IN VOID *Buffer, IN UINTN BufferSize);

// =============================================================

typedef struct
{
  EFI_FILE_PROTOCOL *Root;
  CHAR16 *BasePath;
  EFI_FILE_PROTOCOL *File;
  UINTN PartIndex;
  UINT64 Offset;
  UINT64 MaxPartBytes;
} NETCLONE_MP_WRITER;

typedef struct
{
  EFI_FILE_PROTOCOL *Root;
  CHAR16 *BasePath;
  EFI_FILE_PROTOCOL *File;
  UINTN PartIndex;
  UINT64 LogicalReadOffset;
  NC_IX_READER *Indexed;
} NETCLONE_MP_READER;

// Forward declarations (MSVC C mode does not allow implicit function declarations with /WX).
STATIC VOID NetCloneConnectAllNics(VOID);
STATIC VOID NetCloneCloseUdp4ChildOnController(IN EFI_HANDLE Controller, IN OUT EFI_HANDLE *InOutChild, IN OUT EFI_UDP4_PROTOCOL **InOutUdp4);
STATIC VOID NetCloneCtrlSockCloseOnController(IN EFI_HANDLE Controller, IN OUT NETCLONE_CTRL_SOCKET *S);
STATIC EFI_STATUS NetCloneOpenUdp4(OUT EFI_HANDLE *OutChildHandle, OUT EFI_UDP4_PROTOCOL **OutUdp4);
STATIC VOID NetCloneServerPumpBootDuringSend(VOID);
STATIC EFI_STATUS NetCloneSendImageFileMulticast(IN EFI_UDP4_PROTOCOL *Udp4, IN OUT NETCLONE_CTRL_SOCKET *CtrlSock, IN EFI_FILE_PROTOCOL *Root, IN CONST CHAR16 *ImgPath, IN UINTN StallMicros, IN UINTN BurstSize, IN OUT NETCLONE_SERVER_STATS *Stats);
STATIC EFI_STATUS NetCloneFileClearReadOnlyAndTruncate(IN EFI_FILE_PROTOCOL *File);

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneUdp4SendBlocking(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN EFI_IPv4_ADDRESS DstIp,
    IN UINT16 DstPort,
    IN VOID *Buf,
    IN UINTN Len);

STATIC EFI_STATUS NetCloneUdp4SendBlockingFrom(
  IN EFI_UDP4_PROTOCOL *Udp4,
  IN UINT16 SrcPort,
  IN EFI_IPv4_ADDRESS DstIp,
  IN UINT16 DstPort,
  IN VOID *Buf,
  IN UINTN Len);
STATIC EFI_STATUS NetCloneServerAutoNegotiate(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN OUT NETCLONE_SERVER_STATS *Stats,
    OUT UINTN *OutSuggestedDelayUs,
    OUT UINTN *OutSuggestedBurst);

STATIC EFI_STATUS NetCloneServerRunNackCalibration(
  IN EFI_UDP4_PROTOCOL *Udp4,
  IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
  IN OUT NETCLONE_SERVER_STATS *Stats,
  IN OUT UINTN *InOutDelayUs,
  IN OUT UINTN *InOutBurst,
  OUT BOOLEAN *OutStartRealSend);

STATIC VOID EFIAPI NetCloneOnCtrlRxComplete(IN EFI_EVENT Event, IN VOID *Context);
STATIC EFI_STATUS NetCloneCtrlArmReceive(IN OUT NETCLONE_CTRL_SOCKET *S);

STATIC EFI_STATUS NetCloneMpBuildPartPath(IN CONST CHAR16 *BasePath, IN UINTN PartIndex, OUT CHAR16 **OutPath)
{
  CHAR16 *Path;
  UINTN BaseLen;

  if ((BasePath == NULL) || (OutPath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  *OutPath = NULL;

  BaseLen = StrLen(BasePath);
  if (PartIndex == 0)
  {
    Path = AllocateZeroPool((BaseLen + 1) * sizeof(CHAR16));
    if (Path == NULL)
    {
      return EFI_OUT_OF_RESOURCES;
    }
    CopyMem(Path, BasePath, (BaseLen + 1) * sizeof(CHAR16));
    *OutPath = Path;
    return EFI_SUCCESS;
  }

  // Base + ".p" + 3 digits + NUL
  Path = AllocateZeroPool((BaseLen + 1 + 2 + 3 + 1) * sizeof(CHAR16));
  if (Path == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }
  CopyMem(Path, BasePath, BaseLen * sizeof(CHAR16));
  UnicodeSPrint(Path + BaseLen, (1 + 2 + 3 + 1) * sizeof(CHAR16), L".p%03u", (UINT32)PartIndex);
  *OutPath = Path;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneMpWriterOpenPart(IN OUT NETCLONE_MP_WRITER *W)
{
  EFI_STATUS Status;
  CHAR16 *Path;

  if ((W == NULL) || (W->Root == NULL) || (W->BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (W->File != NULL)
  {
    Status=W->File->Flush(W->File);
    if(EFI_ERROR(Status))return Status;
    Status=W->File->Close(W->File);
    W->File=NULL;
    if(EFI_ERROR(Status))return Status;
  }

  if(W->PartIndex>=1000u)return EFI_VOLUME_FULL;
  Path = NULL;
  Status = NetCloneMpBuildPartPath(W->BasePath, W->PartIndex, &Path);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  /* UEFI CREATE truncates an existing file: inspect every multipart path
   * before opening for writes. Existing images are NEVER replaced. */
  {
    EFI_FILE_PROTOCOL *Existing=NULL;
    EFI_STATUS Probe=W->Root->Open(W->Root,&Existing,Path,EFI_FILE_MODE_READ,0);
    if(!EFI_ERROR(Probe))
    {
      (VOID)Existing->Close(Existing);
      Print(L"CAPTURE_NAME_COLLISION: existing part %s; preserved\n",Path);
      FreePool(Path);
      return EFI_ALREADY_STARTED;
    }
    if(Probe!=EFI_NOT_FOUND)
    {
      FreePool(Path);
      return Probe;
    }
  }
  Status = W->Root->Open(
      W->Root,
      &W->File,
      Path,
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
      0);
  if (EFI_ERROR(Status))
  {
    FreePool(Path);
    return Status;
  }

  // Ensure the destination image part is writable and truncated.
  // This handles cases where the volume itself is writable but an existing image file is read-only.
  {
    EFI_STATUS Prep;
    Prep = NetCloneFileClearReadOnlyAndTruncate(W->File);
    if (EFI_ERROR(Prep))
    {
      (VOID) W->File->Close(W->File);
      W->File = NULL;
      FreePool(Path);
      return Prep;
    }
  }

  if (W->PartIndex == 0)
  {
    Print(L"Writing image: %s\n", Path);
  }
  else
  {
    Print(L"Continuing in part: %s\n", Path);
  }
  FreePool(Path);
  W->Offset = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneFileClearReadOnlyAndTruncate(IN EFI_FILE_PROTOCOL *File)
{
  EFI_STATUS Status;
  EFI_FILE_INFO *Info;
  UINTN InfoSize;

  if (File == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Info = NULL;
  InfoSize = 0;
  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL || InfoSize == 0)
  {
    return Status;
  }

  Info = AllocateZeroPool(InfoSize);
  if (Info == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR(Status))
  {
    FreePool(Info);
    return Status;
  }

  if ((Info->Attribute & EFI_FILE_DIRECTORY) != 0)
  {
    FreePool(Info);
    return EFI_INVALID_PARAMETER;
  }

  // Clear read-only, then truncate.
  Info->Attribute &= (UINT64)~EFI_FILE_READ_ONLY;
  Info->FileSize = 0;
  Status = File->SetInfo(File, &gEfiFileInfoGuid, InfoSize, Info);
  FreePool(Info);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  return File->SetPosition(File, 0);
}

STATIC EFI_STATUS NetCloneMpWriterInit(
    OUT NETCLONE_MP_WRITER *W,
    IN EFI_FILE_PROTOCOL *Root,
    IN CONST CHAR16 *BasePath)
{
  EFI_STATUS Status;
  UINTN BaseLen;

  if ((W == NULL) || (Root == NULL) || (BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(W, sizeof(*W));
  W->Root = Root;
  W->MaxPartBytes = NETCLONE_MP_MAX_PART_BYTES;
  W->PartIndex = 0;
  W->Offset = 0;
  W->File = NULL;

  BaseLen = StrLen(BasePath);
  W->BasePath = AllocateZeroPool((BaseLen + 1) * sizeof(CHAR16));
  if (W->BasePath == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }
  CopyMem(W->BasePath, BasePath, (BaseLen + 1) * sizeof(CHAR16));

  Status = NetCloneMpWriterOpenPart(W);
  if (EFI_ERROR(Status))
  {
    FreePool(W->BasePath);
    ZeroMem(W, sizeof(*W));
  }
  return Status;
}

STATIC VOID EFIAPI NetCloneOnCtrlRxComplete(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_CTRL_SOCKET *S = (NETCLONE_CTRL_SOCKET *)Context;
  (VOID) Event;
  if (S != NULL)
  {
    S->RxDone = TRUE;
  }
}

STATIC UINTN NetCloneReadyActiveCount(IN CONST NETCLONE_READY_CLIENT *Clients, IN UINTN Count, IN UINT32 NowMs)
{
  UINTN i, Active = 0;
  for (i = 0; i < Count; i++)
    if (Clients[i].InUse && NcProvValidName(Clients[i].Hostname) &&
        (UINT32)(NowMs - Clients[i].LastSeenMs) <= NETCLONE_READY_TTL_MS)
      Active++;
  return Active;
}

STATIC BOOLEAN NetCloneReadyTouch(IN OUT NETCLONE_READY_CLIENT *Clients, IN UINTN Count,
                                   IN EFI_IPv4_ADDRESS Ip, IN UINT32 NowMs)
{
  UINTN i, FreeSlot = Count;
  for (i = 0; i < Count; i++)
  {
    if (Clients[i].InUse && CompareMem(&Clients[i].Ip, &Ip, sizeof(Ip)) == 0)
    {
      /* DHCP may recycle an address for a newly booted PC. Never inherit
       * a previous station's hostname after its READY lease expired. */
      if((UINT32)(NowMs-Clients[i].LastSeenMs)>NETCLONE_READY_TTL_MS)
      {
        ZeroMem(&Clients[i],sizeof(Clients[i]));
        Clients[i].InUse=TRUE;Clients[i].Ip=Ip;
        Clients[i].LastSeenMs=NowMs;
        return TRUE;
      }
      Clients[i].LastSeenMs = NowMs;
      return FALSE;
    }
    if (!Clients[i].InUse || (UINT32)(NowMs - Clients[i].LastSeenMs) > NETCLONE_READY_TTL_MS)
      FreeSlot = i;
  }
  if (FreeSlot == Count)
    return FALSE;
  ZeroMem(&Clients[FreeSlot],sizeof(Clients[FreeSlot]));
  Clients[FreeSlot].Ip = Ip;
  Clients[FreeSlot].InUse = TRUE;
  Clients[FreeSlot].LastSeenMs = NowMs;
  return TRUE;
}

STATIC UINT32 NetCloneClientIpv4Key(IN EFI_IPv4_ADDRESS Ip)
{
  return ((UINT32)Ip.Addr[0] << 24) | ((UINT32)Ip.Addr[1] << 16) |
         ((UINT32)Ip.Addr[2] << 8) | (UINT32)Ip.Addr[3];
}

STATIC VOID NetCloneFreezeCohort(IN OUT NETCLONE_SERVER_STATS *Stats,
    IN CONST NETCLONE_READY_CLIENT *Clients, IN UINTN Count, IN UINT32 NowMs)
{
  UINTN Index;
  if (Stats == NULL || Clients == NULL)
    return;
  Stats->AuthorizedCount = 0u;
  ZeroMem(Stats->AuthorizedClientKeys, sizeof(Stats->AuthorizedClientKeys));
  for (Index = 0; Index < Count && Stats->AuthorizedCount < NETCLONE_MAX_CLIENTS; Index++)
  {
    if (Clients[Index].InUse && NcProvValidName(Clients[Index].Hostname) &&
        (UINT32)(NowMs - Clients[Index].LastSeenMs) <= NETCLONE_READY_TTL_MS)
      Stats->AuthorizedClientKeys[Stats->AuthorizedCount++] =
          NetCloneClientIpv4Key(Clients[Index].Ip);
  }
  Stats->TransferCohortSize = Stats->AuthorizedCount;
}

STATIC BOOLEAN NetCloneCohortContains(IN CONST NETCLONE_SERVER_STATS *Stats,
    IN EFI_IPv4_ADDRESS Ip)
{
  UINTN Index;
  UINT32 Key;
  if (Stats == NULL || Stats->AuthorizedCount == 0u)
    return FALSE;
  Key = NetCloneClientIpv4Key(Ip);
  for (Index = 0; Index < Stats->AuthorizedCount; Index++)
    if (Stats->AuthorizedClientKeys[Index] == Key)
      return TRUE;
  return FALSE;
}

/* Single frozen READY receiver gets reliable unicast rather than multicast.
 * New PXE arrivals may register but never change this active destination. */
STATIC EFI_IPv4_ADDRESS NetCloneStreamDestination(VOID)
{
  EFI_IPv4_ADDRESS Target = mMulticastIp;
  if (gServerStats != NULL && gServerStats->McastSending &&
      gServerStats->AuthorizedCount == 1u &&
      gServerStats->AuthorizedClientKeys[0] != 0u)
  {
    UINT32 Ip = gServerStats->AuthorizedClientKeys[0];
    Target.Addr[0] = (UINT8)(Ip >> 24);
    Target.Addr[1] = (UINT8)(Ip >> 16);
    Target.Addr[2] = (UINT8)(Ip >> 8);
    Target.Addr[3] = (UINT8)Ip;
  }
  return Target;
}

STATIC EFI_STATUS NetCloneCtrlArmReceive(IN OUT NETCLONE_CTRL_SOCKET *S)
{
  if ((S == NULL) || (S->Udp4 == NULL) || (S->RxEvent == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  S->RxDone = FALSE;
  ZeroMem(&S->RxToken, sizeof(S->RxToken));
  S->RxToken.Event = S->RxEvent;
  S->RxToken.Packet.RxData = NULL;
  return S->Udp4->Receive(S->Udp4, &S->RxToken);
}

typedef struct
{
  UINT8 *Packets; // NETCLONE_PACKET_MAX bytes per slot (full packet)
  UINT32 *Lens;   // actual packet length per slot
  UINT64 *Seq;    // sequence number per slot
  BOOLEAN *Valid;
  UINTN Slots;
} NETCLONE_RETX_CACHE;

STATIC EFI_STATUS NetCloneRetxCacheInit(OUT NETCLONE_RETX_CACHE *C)
{
  STATIC CONST UINTN Candidates[] = {65536u, 32768u, 16384u, 8192u};
  UINTN i;

  if (C == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem(C, sizeof(*C));

  for (i = 0; i < (sizeof(Candidates) / sizeof(Candidates[0])); i++)
  {
    UINTN Slots = Candidates[i];
    if (Slots < (UINTN)NETCLONE_RETX_CACHE_SLOTS)
    {
      continue;
    }

    C->Slots = Slots;
    C->Packets = AllocateZeroPool(C->Slots * (UINTN)NETCLONE_PACKET_MAX);
    C->Lens = AllocateZeroPool(C->Slots * sizeof(UINT32));
    C->Seq = AllocateZeroPool(C->Slots * sizeof(UINT64));
    C->Valid = AllocateZeroPool(C->Slots * sizeof(BOOLEAN));
    if ((C->Packets != NULL) && (C->Lens != NULL) && (C->Seq != NULL) && (C->Valid != NULL))
    {
      Print(L"RETX_CACHE_CAPACITY slots=%u payloadMiB=%u\n",
            (UINT32)C->Slots, (UINT32)((C->Slots * NETCLONE_PACKET_MAX) >> 20));
      return EFI_SUCCESS;
    }

    if (C->Packets != NULL)
      FreePool(C->Packets);
    if (C->Lens != NULL)
      FreePool(C->Lens);
    if (C->Seq != NULL)
      FreePool(C->Seq);
    if (C->Valid != NULL)
      FreePool(C->Valid);
    ZeroMem(C, sizeof(*C));
  }

  return EFI_OUT_OF_RESOURCES;
}

STATIC VOID NetCloneRetxCacheFree(IN OUT NETCLONE_RETX_CACHE *C)
{
  if (C == NULL)
  {
    return;
  }
  if (C->Packets != NULL)
    FreePool(C->Packets);
  if (C->Lens != NULL)
    FreePool(C->Lens);
  if (C->Seq != NULL)
    FreePool(C->Seq);
  if (C->Valid != NULL)
    FreePool(C->Valid);
  ZeroMem(C, sizeof(*C));
}

STATIC VOID NetCloneRetxCacheStore(
    IN OUT NETCLONE_RETX_CACHE *C,
    IN UINT64 Seq,
    IN CONST VOID *Payload,
    IN UINT32 PayloadSize)
{
  UINTN Mask;
  UINTN Slot;
  UINT8 *Dst;
  UINT64 SeqBe;
  UINT32 SizeBe;
  UINT32 Total;
  BOOLEAN IsMagic;

  if ((C == NULL) || (C->Packets == NULL) || (C->Lens == NULL) || (C->Seq == NULL) || (C->Valid == NULL))
  {
    return;
  }

  IsMagic = (PayloadSize == NETCLONE_CALIB_MAGIC_SIZE) ||
            (PayloadSize == NETCLONE_BENCH_MAGIC_SIZE) ||
            (PayloadSize == NC_STREAM_ZERO_1M_MARKER);
  if (!IsMagic && (PayloadSize > (UINT32)NETCLONE_MAX_PAYLOAD))
  {
    return;
  }

  Mask = C->Slots - 1u;
  Slot = (UINTN)Seq & Mask;
  Dst = C->Packets + (Slot * (UINTN)NETCLONE_PACKET_MAX);

  SeqBe = SwapBytes64(Seq);
  SizeBe = SwapBytes32(PayloadSize);
  CopyMem(Dst, &SeqBe, sizeof(SeqBe));
  CopyMem(Dst + sizeof(SeqBe), &SizeBe, sizeof(SizeBe));
  if (!IsMagic && (PayloadSize != 0) && (Payload != NULL))
  {
    CopyMem(Dst + NETCLONE_HEADER_SIZE, Payload, PayloadSize);
  }
  Total = IsMagic ? (UINT32)NETCLONE_HEADER_SIZE : ((UINT32)NETCLONE_HEADER_SIZE + PayloadSize);

  C->Lens[Slot] = Total;
  C->Seq[Slot] = Seq;
  C->Valid[Slot] = TRUE;
}

STATIC NC_GROUP_REPAIR_STATE gNcGroupRepair;
STATIC NC_BATCH_QUEUE *gNcBatchRepair=NULL;
STATIC BOOLEAN NcRepairPipeAvailable(EFI_UDP4_PROTOCOL *Udp4);
STATIC EFI_STATUS NcRepairPipeTry(EFI_UDP4_PROTOCOL *Udp4,UINT64 Seq,CONST UINT8 *Packet,UINT32 Len,EFI_IPv4_ADDRESS Dst);
STATIC EFI_STATUS NcRepairPipeReap(VOID);
/* NcGovInit clears all slots at START. Only controls passing the frozen
 * cohort check can create reports during a transfer. Iterate those slots
 * once per nonempty service batch, never once per requested sequence. */
STATIC VOID NcRepairRouteSnapshot(NC_REPAIR_ROUTE *Route,
    CONST NETCLONE_SERVER_STATS *Stats,UINT32 NowMs)
{
  UINTN I;
  NcRepairRouteInit(Route,(UINT32)Stats->AuthorizedCount,Stats->Governor.StreamHead);
  if(!Route->Valid)return;
  for(I=0u;I<NC_GOV_MAX_PEERS;I++)
  {
    CONST NC_GOV_PEER *P=&Stats->Governor.Peers[I];
    if(!P->InUse || !P->HasReport)continue;
    NcRepairRouteObserve(Route,P->Key,P->ExpectedSeq,
         (UINT32)(NowMs-P->LastReportMs)<=NC_GOV_FEEDBACK_VALID_MS);
  }
}
STATIC VOID NcServerServiceBatch(EFI_UDP4_PROTOCOL *TxUdp4,
    NETCLONE_CTRL_SOCKET *CtrlSock,CONST NETCLONE_RETX_CACHE *Cache,
    NETCLONE_SERVER_STATS *Stats)
{
  UINT64 Begin=NetCloneGetTimeUs(),Seq;
  UINT32 Key,I;
  NC_REPAIR_ROUTE Route;
  UINT32 Allowance,Accepted=0u;
  if(gNcBatchRepair==NULL || Stats==NULL)return;
  Allowance=NcRepairPaceAllowance(&Stats->RepairPace,Begin,
      Stats->McastLastDelayUs,Stats->McastLastBurst,gNcBatchRepair->RecoveryActive);
  if(!Allowance)return;
  NcRepairRouteSnapshot(&Route,Stats,(UINT32)(Begin/1000ull));
  for(I=0u;I<64u && Accepted<Allowance &&
      (I==0u || NetCloneGetTimeUs()-Begin<2000ull) &&
      NcBatchPeek(gNcBatchRepair,&Seq,&Key);I++)
  {
    UINTN Slot=(UINTN)Seq&(Cache->Slots-1u);
    EFI_STATUS S;
    EFI_IPv4_ADDRESS Dst;
    BOOLEAN Targeted;
    if(!NcBatchRecoveryAllows(gNcBatchRepair,Seq))
    {
      /* The receiver either ACKed this sequence or it is beyond the
       * current recovery credit. Preserve cache, do not fake TX success. */
      (VOID)NcBatchPop(gNcBatchRepair,&Seq,&Key);
      gNcBatchRepair->RecoveryPruned++;
      continue;
    }
    if(!Cache->Valid[Slot] || Cache->Seq[Slot]!=Seq ||
       Cache->Lens[Slot]<NETCLONE_HEADER_SIZE || Cache->Lens[Slot]>NETCLONE_PACKET_MAX)
    {
      (VOID)NcBatchPop(gNcBatchRepair,&Seq,&Key);
      gNcBatchRepair->Stale++;
      NcBatchDone(gNcBatchRepair,Seq,gServerTickMs,0);
      continue;
    }
    Targeted=(BOOLEAN)NcRepairRouteTarget(&Route,Seq,Key,NcBatchForceStream(gNcBatchRepair,Seq));
    Dst=NetCloneStreamDestination();
    if(Targeted)
    {
      Dst.Addr[0]=(UINT8)(Key>>24);Dst.Addr[1]=(UINT8)(Key>>16);
      Dst.Addr[2]=(UINT8)(Key>>8);Dst.Addr[3]=(UINT8)Key;
    }
    if(NcRepairPipeAvailable(TxUdp4))
    {
      S=NcRepairPipeTry(TxUdp4,Seq,Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX,Cache->Lens[Slot],Dst);
      if(S==EFI_NOT_READY)break;
      NcBatchRouteAttempt(gNcBatchRepair,Seq,Targeted);
      (VOID)NcBatchPop(gNcBatchRepair,&Seq,&Key);
      if(!EFI_ERROR(S))
      {
        NcBatchFlight(gNcBatchRepair,Seq);
        Accepted++;
        NcRepairPaceAccepted(&Stats->RepairPace,Accepted,gNcBatchRepair->RecoveryActive);
        continue;
      }
      NcBatchDone(gNcBatchRepair,Seq,(UINT32)(NetCloneGetTimeUs()/1000ull),0);
      Stats->NackRetxFail++;
      continue;
    }
    NcBatchRouteAttempt(gNcBatchRepair,Seq,Targeted);
    (VOID)NcBatchPop(gNcBatchRepair,&Seq,&Key);
    S=NetCloneUdp4SendBlockingFrom(TxUdp4,NETCLONE_UDP_PORT,Dst,NETCLONE_UDP_PORT,
          Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX,Cache->Lens[Slot]);
    if(EFI_ERROR(S) && Targeted)
    {
      S=NetCloneUdp4SendBlockingFrom(TxUdp4,NETCLONE_UDP_PORT,NetCloneStreamDestination(),NETCLONE_UDP_PORT,
          Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX,Cache->Lens[Slot]);
    }
    else if(EFI_ERROR(S))
    {
      Dst.Addr[0]=(UINT8)(Key>>24);Dst.Addr[1]=(UINT8)(Key>>16);
      Dst.Addr[2]=(UINT8)(Key>>8);Dst.Addr[3]=(UINT8)Key;
      S=NetCloneUdp4SendBlockingFrom(CtrlSock->Udp4,NETCLONE_CTRL_PORT,Dst,NETCLONE_UDP_PORT,
          Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX,Cache->Lens[Slot]);
    }
    NcBatchDone(gNcBatchRepair,Seq,(UINT32)(NetCloneGetTimeUs()/1000ull),!EFI_ERROR(S));
    if(EFI_ERROR(S))Stats->NackRetxFail++;
    else
    {
      Stats->NackRetxTx++;
      if(NcBatchDataRecord(Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX))
        Stats->JobDataRepairs++;
      Accepted++;
      NcRepairPaceAccepted(&Stats->RepairPace,Accepted,gNcBatchRepair->RecoveryActive);
    }
  }
}
STATIC VOID NetCloneServerServeNacks(
    IN EFI_UDP4_PROTOCOL *TxUdp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN NETCLONE_RETX_CACHE *Cache,
    IN OUT NETCLONE_SERVER_STATS *Stats)
{
  EFI_UDP4_RECEIVE_DATA *Rx;
  UINT8 MsgBuf[64];
  UINTN CopyLen;
  UINT32 Frag;
  UINTN Processed;
  STATIC UINT32 LastDbgSummaryTickMs = 0;
  STATIC UINT32 LastDbgRetxTickMs = 0;
  STATIC UINT64 LastDbgNackRx = 0;
  STATIC UINT64 LastDbgHit = 0;
  STATIC UINT64 LastDbgMiss = 0;
  STATIC UINT64 LastDbgRetxTx = 0;
  STATIC UINT64 LastDbgRetxFail = 0;
  UINT64 ProfileEnterUs=0ull;
  UINT64 ControlBudgetStartUs=0ull;

  if ((TxUdp4 == NULL) || (CtrlSock == NULL) || (CtrlSock->Udp4 == NULL) || (Cache == NULL))
  {
    return;
  }

  // Keep a real-time-ish tick even while inside long send loops.
  ProfileEnterUs=NetCloneGetTimeUs();
  gServerTickMs = (UINT32)(ProfileEnterUs / 1000ull);
  /* The main menu does not run during a multi-hour copy. Keep G
   * non-blocking and read-only here so physical operators can switch
   * between GOP and the causal console WITHOUT pausing or aborting data. */
  if(Stats!=NULL && Stats->McastSending)
  {
    STATIC UINT64 LastUiKeyPollUs=0ull;
    if(LastUiKeyPollUs==0ull ||
       ProfileEnterUs-LastUiKeyPollUs>=250000ull)
    {
      EFI_INPUT_KEY K;
      LastUiKeyPollUs=ProfileEnterUs;
      if(NetCloneTryReadKey(&K) && (K.UnicodeChar==L'g'||K.UnicodeChar==L'G'))
        NcUiToggleGraphics();
    }
  }
  NetCloneServerPumpBootDuringSend();
  if (Stats != NULL && Stats->McastSending)
  {
    NC_PERF_DELTA Perf;
    if (NcPerfCollect(&Stats->Perf, &Perf, gServerTickMs,
                      Stats->McastBytesSent, Stats->McastZeroBytesElided,
                      Stats->NackRx, Stats->NackRetxTx, Stats->NackCacheMiss))
    {
      /* Includes periodic formatting, peer scan and firmware console output.
       * Nested inside control service, not an additive phase. */
      UINT64 DiagStartUs=NetCloneGetTimeUs();
      UINTN PeerSlot;
      UINT32 MinDiskKiBps = 0xFFFFFFFFu;
      UINT32 DiskReports = 0u;
      Stats->LastNacksPerSec=Perf.NacksPerSec;
      Stats->LastRepairsPerSec=Perf.RepairsPerSec;
      Stats->LastCacheMissPerSec=Perf.MissesPerSec;
      Print(L"NET_REPAIR_5S uniqueLossEvents=%u repeatNacks=%lu groupedRepairs=%lu groupSuppressed=%lu groupFallbacks=%lu repairRate=%u cacheMissRate=%u\n",
            Stats->Governor.RecentNacks,Stats->Governor.RepeatedNacks,
            gNcGroupRepair.Grouped,gNcGroupRepair.Suppressed,gNcGroupRepair.Fallback,
            Perf.RepairsPerSec,Perf.MissesPerSec);
      if(gNcBatchRepair!=NULL)Print(L"BATCH_REPAIR_5S frames=%lu queued=%lu pending=%u coalesced=%lu sent=%lu failed=%lu full=%lu stale=%lu\n",
            gNcBatchRepair->Frames,gNcBatchRepair->Queued,gNcBatchRepair->Count,
            gNcBatchRepair->Coalesced,gNcBatchRepair->Sent,gNcBatchRepair->Failed,
            gNcBatchRepair->Full,gNcBatchRepair->Stale);
      if(gNcBatchRepair!=NULL)Print(L"BATCH_ASYNC_5S inflight=%u asyncSent=%lu asyncFailed=%lu ackedRequests=%lu\n",
            gNcBatchRepair->InFlight,gNcBatchRepair->AsyncSent,gNcBatchRepair->AsyncFailed,gNcBatchRepair->AckedRequests);
      Stats->MeasuredWireKiBps=Perf.NewDataKiBps;
      Stats->MeasuredLogicalKiBps=Perf.LogicalKiBps;
      for (PeerSlot = 0u; PeerSlot < NC_GOV_MAX_PEERS; PeerSlot++)
      {
        NC_GOV_PEER *Peer = &Stats->Governor.Peers[PeerSlot];
        if (Peer->InUse && Peer->HasWriteProgress && Peer->HasReport &&
            (UINT32)(gServerTickMs - Peer->LastReportMs) <= NC_GOV_FEEDBACK_VALID_MS)
        {
          if (Peer->WriteRateKiBps < MinDiskKiBps)
            MinDiskKiBps = Peer->WriteRateKiBps;
          DiskReports++;
        }
      }
      if (DiskReports == 0u) MinDiskKiBps = 0u;
      Print(L"NET_PERF_5S dataKiBs=%u logicalKiBs=%u nackPerSec=%u repairsPerSec=%u cacheMissPerSec=%u nackPer1000=%u clients=%u reports=%u stale=%u peakRAM=%u%% worstLossPm=%u delayUs=%u burst=%u diskMinKiBs=%u diskReports=%u sourceReads=%lu sourceWorstUs=%lu\n",
            Perf.NewDataKiBps, Perf.LogicalKiBps, Perf.NacksPerSec,
            Perf.RepairsPerSec, Perf.MissesPerSec, Perf.NacksPer1000Packets,
            Stats->AuthorizedCount, Stats->Governor.ReportingClients,
            Stats->Governor.StaleClients, Stats->Governor.PeakBufferPct,
            Stats->Governor.WorstLossPermille, Stats->McastLastDelayUs,
            Stats->McastLastBurst, MinDiskKiBps, DiskReports,
            Stats->SourceReadCalls, Stats->SourceReadMaxUs);

      /* Timers measure independent phases; nested calls may overlap.
       * Measured NIC link speed is not exposed by standard UEFI SNP. */
      if(Stats->HotpathEpochUs!=0ull)
      {
        UINT64 Elapsed=NetCloneGetTimeUs()-Stats->HotpathEpochUs;
        UINT64 Ntx=Stats->HotpathTxCount-Stats->HotpathPrevTxCount;
        UINT64 TxUs=Stats->HotpathTxWaitUs-Stats->HotpathPrevTxUs;
        UINT64 Nc=Stats->HotpathCtrlCount-Stats->HotpathPrevCtrlCount;
        UINT64 CUs=Stats->HotpathCtrlUs-Stats->HotpathPrevCtrlUs;
        UINT64 GUs=Stats->HotpathGuiUs-Stats->HotpathPrevGuiUs;
        UINT64 CliUs=Stats->HotpathCliUs-Stats->HotpathPrevCliUs;
        UINT64 PUs=Stats->HotpathPaceUs-Stats->HotpathPrevPaceUs;
        UINT64 RUs=Stats->SourceReadUs-Stats->HotpathPrevSourceUs;
        UINT64 PaceWall=Stats->PaceActualUs-Stats->PacePrevActualUs;
        UINT64 PaceSleep=Stats->PaceStallUs-Stats->PacePrevStallUs;
        UINT64 PaceCtrl=Stats->PaceControlUs-Stats->PacePrevControlUs;
        UINT64 PacePoll=Stats->PacePollUs-Stats->PacePrevPollUs;
        UINT64 SubmitUs=Stats->TxApiSubmitUs-Stats->TxApiPrevSubmitUs;
        UINT64 SubmitCalls=Stats->TxApiSubmitCalls-Stats->TxApiPrevSubmitCalls;
        UINT64 QueuePollUs=Stats->TxApiPollUs-Stats->TxApiPrevPollUs;
        UINT64 QueuePollCalls=Stats->TxApiPollCalls-Stats->TxApiPrevPollCalls;
        Print(L"NET_PATH_5S wallMs=%lu wireKiBs=%u nominalPacerKiBs=%u "
              L"txPackets=%lu txAvgUs=%lu txPeakUs=%lu txBusyMs=%lu "
              L"ctrlCalls=%lu ctrlAvgUs=%lu ctrlMs=%lu "
              L"paceBudgetMs=%lu sourceReadMs=%lu guiPaintMs=%lu "
              L"txNotReady=%lu phySpeed=UNKNOWN_IN_UEFI_SNP\n",
              Elapsed/1000ull,Perf.NewDataKiBps,
              NcFastpathNominalKiBps(NETCLONE_SEND_CHUNK_BYTES,
                   Stats->McastLastBurst,Stats->McastLastDelayUs),
              Ntx,Ntx?TxUs/Ntx:0ull,Stats->HotpathTxPeakUs,TxUs/1000ull,
              Nc,Nc?CUs/Nc:0ull,CUs/1000ull,PUs/1000ull,RUs/1000ull,
              GUs/1000ull,Stats->HotpathTxNotReady);
        Stats->HotpathEpochUs=NetCloneGetTimeUs();
        Stats->HotpathPrevTxCount=Stats->HotpathTxCount;
        Stats->HotpathPrevTxUs=Stats->HotpathTxWaitUs;
        Stats->HotpathPrevCtrlCount=Stats->HotpathCtrlCount;
        Stats->HotpathPrevCtrlUs=Stats->HotpathCtrlUs;
        Stats->HotpathPrevGuiUs=Stats->HotpathGuiUs;
        Stats->HotpathPrevCliUs=Stats->HotpathCliUs;
        Stats->HotpathPrevPaceUs=Stats->HotpathPaceUs;
        Stats->HotpathPrevSourceUs=Stats->SourceReadUs;
        /* Keep each forensic line short. GOP refresh can interleave raw
         * console output; a single 400-byte Print was cut mid-token. */
        Print(L"NET_CAUSAL_5S windowMs=%u wireKiBs=%u policyKiBs=%u "
              L"paceWallMs=%lu paceStallMs=%lu paceControlMs=%lu pacePollMs=%lu "
              L"freshPeers=%u cohort=%u stalledPeers=%u\n",
              Perf.WindowMs,Perf.NewDataKiBps,
              NcFastpathNominalKiBps(NETCLONE_SEND_CHUNK_BYTES,Stats->McastLastBurst,Stats->McastLastDelayUs),
              PaceWall/1000ull,PaceSleep/1000ull,PaceCtrl/1000ull,PacePoll/1000ull,
              Stats->Governor.ReportingClients,Stats->Governor.ExpectedClients,
              Stats->Governor.StaleClients);
        Print(L"NET_CAUSAL_DETAIL_5S delayUs=%u burst=%u worstLossPm=%u "
              L"sourceReadMs=%lu guiMs=%lu ctrlMs=%lu txCompletionSumMs=%lu "
              L"txSubmitMs=%lu txSubmitCalls=%lu txSubmitPeakUs=%lu "
              L"txQueuePollMs=%lu txQueuePollCalls=%lu cliMs=%lu\n",
              Stats->McastLastDelayUs,Stats->McastLastBurst,Stats->Governor.WorstLossPermille,
              RUs/1000ull,GUs/1000ull,CUs/1000ull,TxUs/1000ull,
              SubmitUs/1000ull,SubmitCalls,Stats->TxApiSubmitPeakUs,
              QueuePollUs/1000ull,QueuePollCalls,CliUs/1000ull);
        Print(L"GOV_DECISION_5S reason=%u progressPktsPerSec=%lu reportLag=%lu replayBudget=%u probe=%u baseDelay=%u\n",
            Stats->Governor.DecisionReason,Stats->Governor.MinEpochProgress,
            Stats->Governor.MaxReportLag,Stats->Governor.ReplayBudget,
            (UINT32)Stats->Governor.ProbeActive,Stats->Governor.ProbeBaseDelay);
        if(Stats->ReplayHoldCount!=0ull)
          Print(L"REPLAY_GUARD_5S holds=%lu closedHoldUs=%lu peakUs=%lu graceEntries=%lu seedsQueued=%lu\n",
                Stats->ReplayHoldCount,Stats->ReplayHoldUs,Stats->ReplayPeakUs,
                Stats->ReplayGraceEntries,Stats->ReplaySeedsQueued);
        Stats->PacePrevActualUs=Stats->PaceActualUs;
        Stats->PacePrevStallUs=Stats->PaceStallUs;
        Stats->PacePrevControlUs=Stats->PaceControlUs;
        Stats->PacePrevPollUs=Stats->PacePollUs;
        Stats->TxApiPrevSubmitUs=Stats->TxApiSubmitUs;
        Stats->TxApiPrevSubmitCalls=Stats->TxApiSubmitCalls;
        Stats->TxApiPrevPollUs=Stats->TxApiPollUs;
        Stats->TxApiPrevPollCalls=Stats->TxApiPollCalls;
      }
      Stats->HotpathDiagUs+=NetCloneGetTimeUs()-DiagStartUs;
      Stats->HotpathDiagSamples++;
    }
  }

  (VOID) CtrlSock->Udp4->Poll(CtrlSock->Udp4);

  // Budget BOTH the RX count and elapsed real firmware time. A single
  // synchronous repair can be costly; subsequent packets resume next call.
  // The first pending item always gets a chance; no NACK is discarded.
  ControlBudgetStartUs=NetCloneGetTimeUs();
  for (Processed = 0; CtrlSock->RxDone &&
       NcRepairCanContinue((UINT32)Processed,
            NetCloneGetTimeUs()-ControlBudgetStartUs); Processed++)
  {
    EFI_IPv4_ADDRESS ClientIp;
    CtrlSock->RxDone = FALSE;
    Rx = CtrlSock->RxToken.Packet.RxData;
    CopyLen = 0;
    ZeroMem(&ClientIp, sizeof(ClientIp));
    ZeroMem(MsgBuf, sizeof(MsgBuf));

    if (Rx != NULL)
    {
      // Keep source address BEFORE signalling RecycleSignal: the UDP4
      // implementation owns Rx and may immediately overwrite/reuse it.
      ClientIp = Rx->UdpSession.SourceAddress;
      for (Frag = 0; Frag < Rx->FragmentCount && CopyLen < sizeof(MsgBuf); Frag++)
      {
        UINT32 ThisLen = Rx->FragmentTable[Frag].FragmentLength;
        VOID *ThisBuf = Rx->FragmentTable[Frag].FragmentBuffer;
        if ((ThisBuf == NULL) || (ThisLen == 0))
        {
          continue;
        }
        if (CopyLen + ThisLen > sizeof(MsgBuf))
        {
          ThisLen = (UINT32)(sizeof(MsgBuf) - CopyLen);
        }
        CopyMem(MsgBuf + CopyLen, ThisBuf, ThisLen);
        CopyLen += ThisLen;
      }

      // recycle the receive buffer back to UDP
      (VOID) gBS->SignalEvent(Rx->RecycleSignal);

      // Only the cohort present at START can request retransmissions or
      // throttle this transfer. Later/unknown hosts must start a new job.
      if (CopyLen >= sizeof(UINT32) &&
          (Stats == NULL || !Stats->McastSending ||
           NetCloneCohortContains(Stats, ClientIp)))
      {
        UINT32 MagicBe;
        UINT32 Magic;
        CopyMem(&MagicBe, MsgBuf, sizeof(MagicBe));
        Magic = SwapBytes32(MagicBe);

        if ((Magic == NC_GOV_FEEDBACK_MAGIC) &&
            (CopyLen == NC_GOV_FEEDBACK_BYTES || CopyLen == NC_PROGRESS_V2_BYTES || CopyLen == NC_PROGRESS_V3_BYTES) &&
            (Stats != NULL) && Stats->McastSending)
        {
          UINT32 VerBe, UsedBe, NacksBe;
          UINT64 SeqBe;
          UINT32 IpKey = ((UINT32)ClientIp.Addr[0] << 24) |
                         ((UINT32)ClientIp.Addr[1] << 16) |
                         ((UINT32)ClientIp.Addr[2] << 8) |
                          (UINT32)ClientIp.Addr[3];
          CopyMem(&VerBe, MsgBuf + 4, 4);
          CopyMem(&SeqBe, MsgBuf + 8, 8);
          CopyMem(&UsedBe, MsgBuf + 16, 4);
          CopyMem(&NacksBe, MsgBuf + 20, 4);
          if (((CopyLen == NC_GOV_FEEDBACK_BYTES &&
                SwapBytes32(VerBe) == NC_GOV_FEEDBACK_VERSION) ||
               (CopyLen == NC_PROGRESS_V2_BYTES &&
                SwapBytes32(VerBe) == NC_PROGRESS_V2_VERSION) ||
               (CopyLen == NC_PROGRESS_V3_BYTES && SwapBytes32(VerBe) == NC_PROGRESS_V3_VERSION)) &&
              NcGovReport(&Stats->Governor, IpKey, gServerTickMs,
                          SwapBytes64(SeqBe), SwapBytes32(UsedBe),
                          SwapBytes32(NacksBe)))
          {
            Stats->FlowFeedbackReports++;
            if(CopyLen==NC_PROGRESS_V3_BYTES)
            {
              UINT32 SlotsBe;
              CopyMem(&SlotsBe,MsgBuf+36,4);
              NcGovReportWindow(&Stats->Governor,IpKey,gServerTickMs,SwapBytes32(SlotsBe));
            }
            if ((CopyLen == NC_PROGRESS_V2_BYTES || CopyLen==NC_PROGRESS_V3_BYTES) && Stats->FleetImageBytes != 0ull)
            {
              UINT64 WrittenBe;
              UINT32 FlagsBe;
              UINT64 Written;
              UINT32 Flags;
              UINT32 BeforePercent = 0u;
              UINT32 BeforeFlags = 0u;
              NC_GOV_PEER *Peer = NcGovGetPeer(&Stats->Governor, IpKey, gServerTickMs);
              CopyMem(&WrittenBe, MsgBuf + 24, 8);
              CopyMem(&FlagsBe, MsgBuf + 32, 4);
              Written = SwapBytes64(WrittenBe);
              Flags = SwapBytes32(FlagsBe);
              if (Peer != NULL)
              {
                BeforePercent = NcProgressPercent(Peer->CommittedBytes, Stats->FleetImageBytes);
                BeforeFlags = Peer->ProgressFlags;
              }
              // Refuse impossible byte counts or false flush attestation.
              if (Written <= Stats->FleetImageBytes &&
                  ((Flags & NC_PROGRESS_FLUSHED) == 0u ||
                   Written == Stats->FleetImageBytes) &&
                  NcGovWriteProgress(&Stats->Governor, IpKey,
                                     gServerTickMs, Written, Flags))
              {
                if (NcProgressPercent(Written, Stats->FleetImageBytes) != BeforePercent ||
                    Flags != BeforeFlags)
                  Stats->ProgressRevision++;
              }
            }
          }
        }
        else if (Magic==NC_BATCH_MAGIC && CopyLen==NC_BATCH_BYTES && gNcBatchRepair!=NULL &&
                 Stats!=NULL && Stats->McastSending)
        {
          UINT64 Base=NcBatchBase(MsgBuf);
          UINT32 Bit,Key=((UINT32)ClientIp.Addr[0]<<24) |
                         ((UINT32)ClientIp.Addr[1]<<16) |
                         ((UINT32)ClientIp.Addr[2]<<8) | ClientIp.Addr[3];
          UINT32 RequestNow=(UINT32)(NetCloneGetTimeUs()/1000ull);
          NC_GOV_PEER *RequestPeer=NcGovGetPeer(&Stats->Governor,Key,RequestNow);
          gNcBatchRepair->Frames++;
          NetCloneServerStatsTouchClient(ClientIp,gServerTickMs,FALSE,FALSE,FALSE,TRUE);
          for(Bit=0u;Bit<NC_BATCH_BITS;Bit++)
          {
            UINT64 Want;
            UINTN Slot;
            /* Sliding-window retries are usually sparse. Skip empty octets
             * while retaining all set bits and the absolute overflow guard. */
            if((Bit&7u)==0u && MsgBuf[12u+(Bit>>3)]==0u){Bit+=7u;continue;}
            if(!NcBatchWanted(MsgBuf,Bit) || Base>~0ull-(UINT64)Bit)continue;
            Want=Base+Bit;
            Slot=(UINTN)Want&(Cache->Slots-1u);
            Stats->NackRx++;
            if(RequestPeer!=NULL && RequestPeer->HasReport && Want<RequestPeer->ExpectedSeq)
            {gNcBatchRepair->AckedRequests++;continue;}
            if(Cache->Valid[Slot] && Cache->Seq[Slot]==Want)
            {
              Stats->NackCacheHit++;
              {
                int Offered=NcBatchOffer(gNcBatchRepair,Want,Key,RequestNow);
                if(Offered==0)Stats->NackSuppressed++;
                if(Offered==1 && Stats->RepairPace.Forward && !gNcBatchRepair->RecoveryActive &&
                   NcBatchSampleGap(gNcBatchRepair,Want))
                  Stats->RepairPace.NewGaps++;
              }
            }
            else Stats->NackCacheMiss++;
          }
        }
        else if ((Magic == NETCLONE_NACK_MAGIC) && (CopyLen >= sizeof(NETCLONE_NACK_MSG)))
        {
          NETCLONE_NACK_MSG *M = (NETCLONE_NACK_MSG *)MsgBuf;
          UINT64 Want = SwapBytes64(M->SeqBe);
          UINTN Mask = (UINTN)Cache->Slots - 1u;
          UINTN Slot = (UINTN)Want & Mask;
          BOOLEAN AllowPrint;
          UINT32 NowMs;

          NowMs = gServerTickMs;
          AllowPrint = (BOOLEAN)(Stats == NULL || Stats->Verbose || (Stats != NULL && !Stats->DashboardEnabled));

          if (Stats != NULL)
          {
            Stats->NackRx++;
            Stats->NackLastSeq = Want;
            Stats->NackLastClient = ClientIp;
          }

          NetCloneServerStatsTouchClient(ClientIp, gServerTickMs, FALSE, FALSE, FALSE, TRUE);

          // Suppress repeated repairs to the same receiver/sequence for
          // 250ms. For 50+ receivers this prevents a NACK implosion without
          // delaying genuinely new losses or masking retransmit failures.
          if (Stats != NULL && Stats->McastSending &&
              !NcGovShouldRepair(&Stats->Governor,
                                 ((UINT32)ClientIp.Addr[0] << 24) |
                                 ((UINT32)ClientIp.Addr[1] << 16) |
                                 ((UINT32)ClientIp.Addr[2] << 8) |
                                  (UINT32)ClientIp.Addr[3],
                                 Want, NowMs))
          {
            Stats->NackSuppressed++;
          }
          else if (Cache->Valid[Slot] && (Cache->Seq[Slot] == Want) && (Cache->Lens[Slot] >= NETCLONE_HEADER_SIZE) && (Cache->Lens[Slot] <= NETCLONE_PACKET_MAX))
          {
            EFI_STATUS RetxStatus=EFI_NOT_READY;
            EFI_UDP4_PROTOCOL *RetxUdp4;
            BOOLEAN RetxOk=FALSE;
            BOOLEAN GroupSuppressed=FALSE;
            UINT32 Key=((UINT32)ClientIp.Addr[0]<<24) |
                       ((UINT32)ClientIp.Addr[1]<<16) |
                       ((UINT32)ClientIp.Addr[2]<<8) |
                        (UINT32)ClientIp.Addr[3];
            UINT32 Action=Stats!=NULL && Stats->McastSending?
                NcGroupRepairObserve(&gNcGroupRepair,Want,Key,NowMs):
                NC_GROUP_REPAIR_UNICAST;

            if (Stats != NULL)Stats->NackCacheHit++;
            /* First two distinct receivers are repaired by the established
             * unicast path. A third matching gap inside 125ms upgrades
             * exactly one CACHED datagram to multicast. Every receiver
             * already has duplicate/out-of-order sequence suppression.
             * The original per-client unicast remains the fallback. */
            if(Action==NC_GROUP_REPAIR_WAIT)
            {
              GroupSuppressed=TRUE;
              if(Stats!=NULL)Stats->NackSuppressed++;
            }
            else
            {
              if(Action==NC_GROUP_REPAIR_MULTICAST && TxUdp4!=NULL)
              {
                EFI_IPv4_ADDRESS Group=NetCloneStreamDestination();
                RetxStatus=NetCloneUdp4SendBlockingFrom(
                    TxUdp4,(UINT16)NETCLONE_UDP_PORT,
                    Group,(UINT16)NETCLONE_UDP_PORT,
                    Cache->Packets+(Slot*(UINTN)NETCLONE_PACKET_MAX),
                    Cache->Lens[Slot]);
                NcGroupRepairCommit(&gNcGroupRepair,Want,NowMs,
                                    (int)!EFI_ERROR(RetxStatus));
                if(!EFI_ERROR(RetxStatus))RetxOk=TRUE;
              }
              if(!RetxOk)
              {
                /* Multicast repair may fail on some NIC firmware; ordinary
                 * unicast is always available and preserves correctness. */
                RetxUdp4=(CtrlSock->Udp4!=NULL)?CtrlSock->Udp4:TxUdp4;
                RetxStatus=NetCloneUdp4SendBlockingFrom(
                    RetxUdp4,(UINT16)NETCLONE_CTRL_PORT,
                    ClientIp,(UINT16)NETCLONE_UDP_PORT,
                    Cache->Packets+(Slot*(UINTN)NETCLONE_PACKET_MAX),
                    Cache->Lens[Slot]);
                RetxOk=(BOOLEAN)!EFI_ERROR(RetxStatus);
              }
            }

            if (Stats != NULL && !GroupSuppressed)
            {
              Stats->NackLastRetxStatus = RetxStatus;
              if (RetxOk)
              {
                Stats->NackRetxTx++;
                if(Stats->McastSending && NcBatchDataRecord(Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX))
                  Stats->JobDataRepairs++;
              }
              else
              {
                Stats->NackRetxFail++;
              }
            }

            if (GroupSuppressed)
            {
              /* Grouped repair already sent; retry is permitted after the
               * short multicast suppression window expires. */
            }
            else if (RetxOk)
            {

              // Throttled "proof" line: confirms we actually retransmitted a specific sequence.
              if (AllowPrint && (NowMs - LastDbgRetxTickMs) >= 250u)
              {
                LastDbgRetxTickMs = NowMs;
                Print(L"NACK RETX OK: seq=%lu -> %u.%u.%u.%u\n",
                      Want,
                      (UINT32)ClientIp.Addr[0], (UINT32)ClientIp.Addr[1], (UINT32)ClientIp.Addr[2], (UINT32)ClientIp.Addr[3]);
              }
            }
            else
            {
              if (AllowPrint && (NowMs - LastDbgRetxTickMs) >= 250u)
              {
                LastDbgRetxTickMs = NowMs;
                Print(L"NACK RETX FAIL: seq=%lu st=%r\n", Want, RetxStatus);
              }
            }
          }
          else
          {
            if (Stats != NULL)
            {
              Stats->NackCacheMiss++;
            }
          }

          // Throttled summary: prints only when something changed.
          if (AllowPrint && Stats != NULL && (NowMs - LastDbgSummaryTickMs) >= 1000u)
          {
            if (Stats->NackRx != LastDbgNackRx || Stats->NackCacheHit != LastDbgHit || Stats->NackCacheMiss != LastDbgMiss || Stats->NackRetxTx != LastDbgRetxTx || Stats->NackRetxFail != LastDbgRetxFail)
            {
              LastDbgSummaryTickMs = NowMs;
              LastDbgNackRx = Stats->NackRx;
              LastDbgHit = Stats->NackCacheHit;
              LastDbgMiss = Stats->NackCacheMiss;
              LastDbgRetxTx = Stats->NackRetxTx;
              LastDbgRetxFail = Stats->NackRetxFail;

              Print(L"NACK summary: rx=%lu hit=%lu miss=%lu retxTx=%lu retxFail=%lu lastRetx=%r lastSeq=%lu lastClient=%u.%u.%u.%u\n",
                    Stats->NackRx,
                    Stats->NackCacheHit,
                    Stats->NackCacheMiss,
                    Stats->NackRetxTx,
                    Stats->NackRetxFail,
                    Stats->NackLastRetxStatus,
                    Stats->NackLastSeq,
                    (UINT32)Stats->NackLastClient.Addr[0], (UINT32)Stats->NackLastClient.Addr[1], (UINT32)Stats->NackLastClient.Addr[2], (UINT32)Stats->NackLastClient.Addr[3]);
            }
          }
        }
      }
    }

    (VOID) NetCloneCtrlArmReceive(CtrlSock);
    (VOID) CtrlSock->Udp4->Poll(CtrlSock->Udp4);
  }
  if(Stats!=NULL && Stats->McastSending)
  {
    if(gNcBatchRepair!=NULL && gNcBatchRepair->Count!=0u)NcServerServiceBatch(TxUdp4,CtrlSock,Cache,Stats);
    Stats->HotpathCtrlCount++;
    Stats->HotpathCtrlUs+=NetCloneGetTimeUs()-ProfileEnterUs;
  }
}

STATIC EFI_STATUS NetCloneMpWriterWrite(IN OUT NETCLONE_MP_WRITER *W, IN CONST VOID *Buffer, IN UINTN Size)
{
  EFI_STATUS Status;
  CONST UINT8 *Ptr;
  UINTN Remaining;

  if ((W == NULL) || (W->File == NULL) || (W->Root == NULL) || (W->BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  if ((Buffer == NULL) && (Size != 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  Ptr = (CONST UINT8 *)Buffer;
  Remaining = Size;
  while (Remaining != 0)
  {
    UINT64 Space;
    UINTN This;
    UINTN WriteSize;

    if (W->Offset >= W->MaxPartBytes)
    {
      W->PartIndex++;
      Status = NetCloneMpWriterOpenPart(W);
      if (EFI_ERROR(Status))
      {
        return Status;
      }
    }

    Space = W->MaxPartBytes - W->Offset;
    This = (Remaining > (UINTN)Space) ? (UINTN)Space : Remaining;

    WriteSize = This;
    Status = W->File->Write(W->File, &WriteSize, (VOID *)Ptr);
    if (EFI_ERROR(Status) || (WriteSize != This))
    {
      if (!EFI_ERROR(Status))
      {
        Status = EFI_DEVICE_ERROR;
      }
      return Status;
    }

    W->Offset += This;
    Ptr += This;
    Remaining -= This;
  }
  return EFI_SUCCESS;
}

STATIC VOID NetCloneMpWriterClose(IN OUT NETCLONE_MP_WRITER *W)
{
  if (W == NULL)
  {
    return;
  }
  if (W->File != NULL)
  {
    (VOID) W->File->Close(W->File);
    W->File = NULL;
  }
  if (W->BasePath != NULL)
  {
    FreePool(W->BasePath);
    W->BasePath = NULL;
  }
  ZeroMem(W, sizeof(*W));
}

STATIC EFI_STATUS NetCloneMpReaderOpenPart(IN OUT NETCLONE_MP_READER *R)
{
  EFI_STATUS Status;
  CHAR16 *Path;

  if ((R == NULL) || (R->Root == NULL) || (R->BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (R->File != NULL)
  {
    (VOID) R->File->Close(R->File);
    R->File = NULL;
  }

  Path = NULL;
  Status = NetCloneMpBuildPartPath(R->BasePath, R->PartIndex, &Path);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Status = R->Root->Open(R->Root, &R->File, Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(Status))
  {
    FreePool(Path);
    return Status;
  }

  FreePool(Path);
  return EFI_SUCCESS;
}

/* New captures are invisible to all normal readers until committed.
 * Never overwrite an existing marker; interrupted jobs remain quarantined. */
STATIC EFI_STATUS NcCaptureMarkerPath(CONST CHAR16 *Base,CHAR16 **Out)
{
  UINTN N=StrLen(Base)+sizeof(L".pending")/sizeof(CHAR16);
  *Out=AllocateZeroPool(N*sizeof(CHAR16));
  if(*Out==NULL)return EFI_OUT_OF_RESOURCES;
  UnicodeSPrint(*Out,N*sizeof(CHAR16),L"%s.pending",Base);
  return EFI_SUCCESS;
}
STATIC EFI_STATUS NcCapturePending(EFI_FILE_PROTOCOL *Root,CONST CHAR16 *Base)
{
  CHAR16 *Path=NULL;
  EFI_FILE_PROTOCOL *F=NULL;
  EFI_STATUS S=NcCaptureMarkerPath(Base,&Path);
  if(EFI_ERROR(S))return S;
  S=Root->Open(Root,&F,Path,EFI_FILE_MODE_READ,0);
  FreePool(Path);
  if(S==EFI_NOT_FOUND)return EFI_SUCCESS;
  if(!EFI_ERROR(S)){
    (VOID)F->Close(F);
    Print(L"CAPTURE_PENDING: %s is incomplete or uncommitted\n",Base);
    return EFI_NOT_READY;
  }
  return S;
}
STATIC EFI_STATUS NcCaptureBegin(EFI_FILE_PROTOCOL *Root,CONST CHAR16 *Base,
                                EFI_FILE_PROTOCOL **Marker)
{
  CHAR16 *Path=NULL;
  UINT8 Byte=1u;
  UINTN N=1u;
  EFI_STATUS S=NcCapturePending(Root,Base);
  *Marker=NULL;
  if(EFI_ERROR(S))return S;
  S=NcCaptureMarkerPath(Base,&Path);
  if(EFI_ERROR(S))return S;
  S=Root->Open(Root,Marker,Path,EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE,0);
  FreePool(Path);
  if(EFI_ERROR(S))return S;
  S=(*Marker)->Write(*Marker,&N,&Byte);
  if(!EFI_ERROR(S) && N!=1u)S=EFI_DEVICE_ERROR;
  if(!EFI_ERROR(S))S=(*Marker)->Flush(*Marker);
  if(EFI_ERROR(S)){(VOID)(*Marker)->Close(*Marker);*Marker=NULL;}
  return S;
}
STATIC EFI_STATUS NetCloneMpReaderInitInternal(
    OUT NETCLONE_MP_READER *R,
    IN EFI_FILE_PROTOCOL *Root,
    IN CONST CHAR16 *BasePath,
    IN BOOLEAN CaptureVerification)
{
  EFI_STATUS Status;
  UINTN BaseLen;

  if ((R == NULL) || (Root == NULL) || (BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if(!CaptureVerification)
  {
    if(!NcIxManifestPath(BasePath)){
      Status=NcCapturePending(Root,BasePath);
      if(EFI_ERROR(Status))return Status;
    }
  }
  ZeroMem(R, sizeof(*R));
  R->Root = Root;
  R->PartIndex = 0;
  R->File = NULL;

  BaseLen = StrLen(BasePath);
  R->BasePath = AllocateZeroPool((BaseLen + 1) * sizeof(CHAR16));
  if (R->BasePath == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }
  CopyMem(R->BasePath, BasePath, (BaseLen + 1) * sizeof(CHAR16));

  if(NcIxManifestPath(BasePath))
  {
    Status=NcIxOpen(Root,BasePath,&R->Indexed);
    if(!EFI_ERROR(Status))Print(L"INDEXED_IMAGE_OPEN logical=%lu bytes chunks=%lu (native TITANIX1 reader)\n",R->Indexed->Manifest.bytes,R->Indexed->Manifest.count);
  }
  else Status = NetCloneMpReaderOpenPart(R);
  if (EFI_ERROR(Status))
  {
    FreePool(R->BasePath);
    ZeroMem(R, sizeof(*R));
  }
  return Status;
}

STATIC EFI_STATUS NetCloneMpReaderInit(OUT NETCLONE_MP_READER *R,
     IN EFI_FILE_PROTOCOL *Root,IN CONST CHAR16 *BasePath)
{
  return NetCloneMpReaderInitInternal(R,Root,BasePath,FALSE);
}

STATIC EFI_STATUS NetCloneMpReaderReset(IN OUT NETCLONE_MP_READER *R)
{
  if ((R == NULL) || (R->Root == NULL) || (R->BasePath == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  R->PartIndex = 0;
  R->LogicalReadOffset = 0ull;
  if(R->Indexed)return NcIxReset(R->Indexed);
  return NetCloneMpReaderOpenPart(R);
}

STATIC EFI_STATUS NetCloneMpReaderRead(IN OUT NETCLONE_MP_READER *R, IN OUT UINTN *InOutSize, OUT VOID *Buffer)
{
  EFI_STATUS Status;
  UINTN Want;
  UINT8 *Out;
  UINTN GotTotal;

  if ((R == NULL) || (InOutSize == NULL))return EFI_INVALID_PARAMETER;
  if(R->Indexed){
    Status=NcIxRead(R->Indexed,InOutSize,Buffer);
    if(!EFI_ERROR(Status)){
      if(*InOutSize>~(UINT64)0-R->LogicalReadOffset){*InOutSize=0;return EFI_COMPROMISED_DATA;}
      R->LogicalReadOffset+=*InOutSize;
    }
    return Status;
  }
  if(R->File==NULL)return EFI_INVALID_PARAMETER;

  Want = *InOutSize;
  if (Want == 0)
  {
    return EFI_SUCCESS;
  }
  if (Buffer == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Out = (UINT8 *)Buffer;
  GotTotal = 0;

  while (GotTotal < Want)
  {
    UINTN This = Want - GotTotal;
    UINTN ReadSize = This;

    Status = R->File->Read(R->File, &ReadSize, Out + GotTotal);
    if (EFI_ERROR(Status))
    {
      *InOutSize = GotTotal;
      return Status;
    }

    if (ReadSize == 0)
    {
      // A missing successor is EOF; an I/O error is NOT EOF.
      if (R->PartIndex >= 999u)
      {
        *InOutSize = GotTotal;
        return EFI_COMPROMISED_DATA;
      }
      R->PartIndex++;
      Status = NetCloneMpReaderOpenPart(R);
      if (Status == EFI_NOT_FOUND)
      {
        *InOutSize = GotTotal;
        return EFI_SUCCESS;
      }
      if (EFI_ERROR(Status))
      {
        *InOutSize = GotTotal;
        return Status;
      }
      continue;
    }

    if(R->LogicalReadOffset > ~(UINT64)0 - (UINT64)ReadSize)
    {
      *InOutSize=GotTotal;
      return EFI_COMPROMISED_DATA;
    }
    R->LogicalReadOffset += (UINT64)ReadSize;
    GotTotal += ReadSize;
  }

  *InOutSize = GotTotal;
  return EFI_SUCCESS;
}

/* Timed source I/O: each bounded foreground Read is cooperative with PXE.
 * Interleaving source reads and transmit progress is NOT firmware FileIo2.
 * A slow synchronous Read can still block for its individual duration. */
STATIC EFI_STATUS NetCloneStreamReadSource(
    IN OUT NETCLONE_MP_READER *R, IN OUT UINTN *Size,
    OUT VOID *Buffer, IN OUT NETCLONE_SERVER_STATS *Stats)
{
  UINT64 Begin=NetCloneGetTimeUs();
  EFI_STATUS Result=NetCloneMpReaderRead(R,Size,Buffer);
  UINT64 Elapsed=NetCloneGetTimeUs()-Begin;
  if(Stats!=NULL && Stats->McastSending)
  {
    Stats->SourceReadCalls++;
    Stats->SourceReadUs+=Elapsed;
    if(Elapsed>Stats->SourceReadMaxUs)
      Stats->SourceReadMaxUs=Elapsed;
  }
  NetCloneServerPumpBootDuringSend();
  return Result;
}

STATIC VOID NetCloneMpReaderClose(IN OUT NETCLONE_MP_READER *R)
{
  if (R == NULL)
  {
    return;
  }
  if(R->Indexed){NcIxClose(R->Indexed);R->Indexed=NULL;}
  if (R->File != NULL)
  {
    (VOID) R->File->Close(R->File);
    R->File = NULL;
  }
  if (R->BasePath != NULL)
  {
    FreePool(R->BasePath);
    R->BasePath = NULL;
  }
  ZeroMem(R, sizeof(*R));
}

// Sparse image format (NetClone Sparse v1)
// Goal: shrink disk-to-file images by not storing all-zero ranges.
// NOTE: This is NOT filesystem-aware (it does not parse allocation bitmaps).
// It is most effective when free space has been zeroed (e.g. TRIM/zero-fill).
#define NETCLONE_SPARSE_MAGIC0 'N'
#define NETCLONE_SPARSE_MAGIC1 'C'
#define NETCLONE_SPARSE_MAGIC2 'L'
#define NETCLONE_SPARSE_MAGIC3 'S'
#define NETCLONE_SPARSE_MAGIC4 'P'
#define NETCLONE_SPARSE_MAGIC5 'R'
#define NETCLONE_SPARSE_MAGIC6 'S'
#define NETCLONE_SPARSE_MAGIC7 '1'

#define NETCLONE_SPARSE_VERSION 1u

#define NETCLONE_REC_ZERO 0u
#define NETCLONE_REC_DATA 1u
#define NETCLONE_REC_EOF 2u

#pragma pack(push, 1)
typedef struct
{
  UINT8 Magic[8];
  UINT32 Version;
  UINT32 BlockSize;
  UINT64 DiskBytes;
} NETCLONE_SPARSE_HEADER;

typedef struct
{
  UINT32 Kind;
  UINT32 Length;
} NETCLONE_SPARSE_REC;
#pragma pack(pop)

/* A corrupted sparse footer must not be accepted in FAST or VERIFY.
 * If UEFI File->Read transiently misread the final eight bytes, recover
 * only at a known single-part position after TWO independent matching
 * re-reads. A persistent or multipart fault always refuses completion. */
STATIC EFI_STATUS NetCloneReadSparseEof(IN OUT NETCLONE_MP_READER *R,
    IN UINT64 Done, IN UINT64 Declared, OUT NETCLONE_SPARSE_REC *Eof)
{
  EFI_STATUS St;
  UINT64 Before,At;
  UINTN ReadSize,Attempt;
  BOOLEAN PositionSafe=FALSE;
  if(R==NULL || Eof==NULL || Declared==0ull || Done!=Declared)
    return EFI_COMPROMISED_DATA;
  if(R->Indexed){
    ReadSize=sizeof(*Eof);St=NetCloneMpReaderRead(R,&ReadSize,Eof);
    return !EFI_ERROR(St)&&ReadSize==sizeof(*Eof)&&NcSparseEofAccept(Eof->Kind,Eof->Length,Done,Declared)?EFI_SUCCESS:EFI_COMPROMISED_DATA;
  }
  if(R->File==NULL)return EFI_COMPROMISED_DATA;
  Before=R->LogicalReadOffset;
  if(R->PartIndex==0u && R->File->GetPosition!=NULL)
  {
    St=R->File->GetPosition(R->File,&At);
    if(!EFI_ERROR(St))
    {
      if(At!=Before)
      {
        Print(L"SPARSE_EOF_POSITION_MISMATCH actual=%lu expected=%lu\n",
              At,Before);
        return EFI_COMPROMISED_DATA;
      }
      PositionSafe=TRUE;
    }
  }
  ZeroMem(Eof,sizeof(*Eof));
  ReadSize=sizeof(*Eof);
  St=NetCloneMpReaderRead(R,&ReadSize,Eof);
  if(!EFI_ERROR(St) && ReadSize==sizeof(*Eof) &&
     NcSparseEofAccept(Eof->Kind,Eof->Length,Done,Declared))
    return EFI_SUCCESS;
  Print(L"SPARSE_EOF_INVALID part=%u before=%lu got=%u kind=%u len=%u status=%r\n",
        (UINT32)R->PartIndex,Before,(UINT32)ReadSize,
        Eof->Kind,Eof->Length,St);
  if(!PositionSafe || EFI_ERROR(St) || ReadSize!=sizeof(*Eof) ||
     R->PartIndex!=0u || R->File->SetPosition==NULL)
    return EFI_COMPROMISED_DATA;
  for(Attempt=0u;Attempt<NC_SPARSE_EOF_REREADS;Attempt++)
  {
    St=R->File->SetPosition(R->File,Before);
    if(EFI_ERROR(St)) return EFI_COMPROMISED_DATA;
    R->LogicalReadOffset=Before;
    ZeroMem(Eof,sizeof(*Eof));
    ReadSize=sizeof(*Eof);
    St=NetCloneMpReaderRead(R,&ReadSize,Eof);
    if(EFI_ERROR(St) || ReadSize!=sizeof(*Eof) ||
       !NcSparseEofAccept(Eof->Kind,Eof->Length,Done,Declared))
      return EFI_COMPROMISED_DATA;
  }
  Print(L"SPARSE_EOF_RECOVERED_RECHECKS=%u position=%lu\n",
        (UINT32)NC_SPARSE_EOF_REREADS,Before);
  return EFI_SUCCESS;
}

typedef enum
{
  NetCloneFsUnknown = 0,
  NetCloneFsNtfs = 1,
} NETCLONE_FS_KIND;

typedef struct
{
  UINT64 StartLba;
  UINT64 EndLba;
  NETCLONE_FS_KIND Fs;
  // NTFS-specific (valid when Fs==Ntfs)
  UINTN BytesPerSector;
  UINTN SectorsPerCluster;
  UINTN ClusterBytes;
  UINT64 TotalSectors;
  UINT64 TotalClusters;
  UINT8 *ClusterBitmap; // bit=1 -> in use
  UINTN ClusterBitmapBytes;
} NETCLONE_PARTITION;

typedef struct
{
  NETCLONE_PARTITION Parts[32];
  UINTN PartCount;
} NETCLONE_PARTITION_MAP;

#pragma pack(push, 1)
typedef struct
{
  UINT8 BootIndicator;
  UINT8 StartChs[3];
  UINT8 OsType;
  UINT8 EndChs[3];
  UINT32 StartingLba;
  UINT32 SizeInLba;
} NETCLONE_MBR_PART;

typedef struct
{
  UINT8 BootCode[440];
  UINT32 DiskSignature;
  UINT16 Reserved;
  NETCLONE_MBR_PART Part[4];
  UINT16 Signature; // 0xAA55
} NETCLONE_MBR;

typedef struct
{
  UINT64 Signature; // 'EFI PART'
  UINT32 Revision;
  UINT32 HeaderSize;
  UINT32 HeaderCrc32;
  UINT32 Reserved;
  UINT64 MyLba;
  UINT64 AlternateLba;
  UINT64 FirstUsableLba;
  UINT64 LastUsableLba;
  EFI_GUID DiskGuid;
  UINT64 PartitionEntryLba;
  UINT32 NumberOfPartitionEntries;
  UINT32 SizeOfPartitionEntry;
  UINT32 PartitionEntryArrayCrc32;
} NETCLONE_GPT_HEADER;

typedef struct
{
  EFI_GUID PartitionTypeGuid;
  EFI_GUID UniquePartitionGuid;
  UINT64 StartingLba;
  UINT64 EndingLba;
  UINT64 Attributes;
  CHAR16 PartitionName[36];
} NETCLONE_GPT_ENTRY;

// NTFS boot sector (subset)
typedef struct
{
  UINT8 Jump[3];
  UINT8 OemId[8]; // "NTFS    "
  UINT16 BytesPerSector;
  UINT8 SectorsPerCluster;
  UINT16 ReservedSectors;
  UINT8 Zeros1[3];
  UINT16 Unused1;
  UINT8 Media;
  UINT16 Zeros2;
  UINT16 SectorsPerTrack;
  UINT16 NumberOfHeads;
  UINT32 HiddenSectors;
  UINT32 Unused2;
  UINT32 Unused3;
  UINT64 TotalSectors;
  UINT64 MftLcn;
  UINT64 MftMirrLcn;
  INT8 ClustersPerFileRecord; // negative means 2^abs bytes
  UINT8 Unused4[3];
  INT8 ClustersPerIndexBuffer;
  UINT8 Unused5[3];
  UINT64 VolumeSerial;
  UINT32 Checksum;
  UINT8 Bootstrap[426];
  UINT16 Signature; // 0xAA55
} NETCLONE_NTFS_BPB;

// NTFS FILE record header (subset)
typedef struct
{
  UINT32 Magic; // 'FILE'
  UINT16 UsaOffset;
  UINT16 UsaCount;
  UINT64 Lsn;
  UINT16 SequenceNumber;
  UINT16 HardLinkCount;
  UINT16 FirstAttrOffset;
  UINT16 Flags;
  UINT32 BytesInUse;
  UINT32 BytesAllocated;
  UINT64 BaseFileRecord;
  UINT16 NextAttrId;
  UINT16 Align;
  UINT32 RecordNumber;
} NETCLONE_NTFS_FILE_RECORD;

typedef struct
{
  UINT32 Type;
  UINT32 Length;
  UINT8 NonResident;
  UINT8 NameLength;
  UINT16 NameOffset;
  UINT16 Flags;
  UINT16 AttributeId;
} NETCLONE_NTFS_ATTR_HDR;

typedef struct
{
  UINT64 LowestVcn;
  UINT64 HighestVcn;
  UINT16 RunListOffset;
  UINT16 CompressionUnit;
  UINT32 Padding;
  UINT64 AllocatedSize;
  UINT64 DataSize;
  UINT64 InitializedSize;
  UINT64 CompressedSize;
} NETCLONE_NTFS_ATTR_NONRES;
#pragma pack(pop)

STATIC NC_MAYBE_UNUSED UINT16 NetCloneReadU16Le(IN CONST VOID *p)
{
  CONST UINT8 *b = (CONST UINT8 *)p;
  return (UINT16)(b[0] | ((UINT16)b[1] << 8));
}

STATIC NC_MAYBE_UNUSED UINT32 NetCloneReadU32Le(IN CONST VOID *p)
{
  CONST UINT8 *b = (CONST UINT8 *)p;
  return (UINT32)(b[0] | ((UINT32)b[1] << 8) | ((UINT32)b[2] << 16) | ((UINT32)b[3] << 24));
}

STATIC NC_MAYBE_UNUSED UINT64 NetCloneReadU64Le(IN CONST VOID *p)
{
  CONST UINT8 *b = (CONST UINT8 *)p;
  return (UINT64)b[0] |
         ((UINT64)b[1] << 8) |
         ((UINT64)b[2] << 16) |
         ((UINT64)b[3] << 24) |
         ((UINT64)b[4] << 32) |
         ((UINT64)b[5] << 40) |
         ((UINT64)b[6] << 48) |
         ((UINT64)b[7] << 56);
}

STATIC EFI_STATUS NetCloneDiskRead(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN UINT64 Lba,
    IN UINTN Bytes,
    OUT VOID *Buffer)
{
  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (Buffer == NULL) || (Bytes == 0))
  {
    return EFI_INVALID_PARAMETER;
  }
  if ((Bytes % BlockIo->Media->BlockSize) != 0)
  {
    return EFI_BAD_BUFFER_SIZE;
  }
  return BlockIo->ReadBlocks(BlockIo, BlockIo->Media->MediaId, Lba, Bytes, Buffer);
}

STATIC EFI_STATUS NetCloneApplyNtfsFixup(IN OUT UINT8 *Record, IN UINTN RecordSize, IN UINTN BytesPerSector)
{
  NETCLONE_NTFS_FILE_RECORD *Fr;
  UINT16 UsaOffset;
  UINT16 UsaCount;
  UINT16 *Usa;
  UINT16 UsaValue;
  UINTN Sector;

  if ((Record == NULL) || (RecordSize < sizeof(NETCLONE_NTFS_FILE_RECORD)) || (BytesPerSector == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  Fr = (NETCLONE_NTFS_FILE_RECORD *)Record;
  UsaOffset = Fr->UsaOffset;
  UsaCount = Fr->UsaCount;

  if ((UsaOffset + (UINTN)UsaCount * sizeof(UINT16)) > RecordSize)
  {
    return EFI_VOLUME_CORRUPTED;
  }

  Usa = (UINT16 *)(Record + UsaOffset);
  UsaValue = Usa[0];
  if (UsaCount < 2)
  {
    return EFI_VOLUME_CORRUPTED;
  }

  for (Sector = 1; Sector < UsaCount; Sector++)
  {
    UINTN EndOff = (Sector * BytesPerSector) - sizeof(UINT16);
    if ((EndOff + sizeof(UINT16)) > RecordSize)
    {
      return EFI_VOLUME_CORRUPTED;
    }
    if (*(UINT16 *)(Record + EndOff) != UsaValue)
    {
      return EFI_VOLUME_CORRUPTED;
    }
    *(UINT16 *)(Record + EndOff) = Usa[Sector];
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneNtfsDecodeRunList(
    IN CONST UINT8 *RunList,
    IN UINTN RunListSize,
    IN UINT64 TargetVcn,
    OUT UINT64 *OutLcn,
    OUT UINT64 *OutRunClusters,
    OUT UINT64 *OutRunVcnStart)
{
  UINTN Off;
  INT64 CurrentLcn;
  UINT64 CurrentVcn;

  if ((RunList == NULL) || (OutLcn == NULL) || (OutRunClusters == NULL) || (OutRunVcnStart == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Off = 0;
  CurrentLcn = 0;
  CurrentVcn = 0;

  while (Off < RunListSize)
  {
    UINT8 Head = RunList[Off++];
    UINTN LenBytes;
    UINTN OffBytes;
    UINT64 RunLen;
    INT64 RunOff;
    UINTN i;

    if (Head == 0)
    {
      break;
    }

    LenBytes = (Head & 0x0F);
    OffBytes = (Head >> 4);
    if ((LenBytes == 0) || (LenBytes > 8) || (OffBytes > 8))
    {
      return EFI_VOLUME_CORRUPTED;
    }
    if ((Off + LenBytes + OffBytes) > RunListSize)
    {
      return EFI_VOLUME_CORRUPTED;
    }

    RunLen = 0;
    for (i = 0; i < LenBytes; i++)
    {
      RunLen |= ((UINT64)RunList[Off + i]) << (8 * i);
    }
    Off += LenBytes;

    RunOff = 0;
    if (OffBytes > 0)
    {
      UINT64 u = 0;
      for (i = 0; i < OffBytes; i++)
      {
        u |= ((UINT64)RunList[Off + i]) << (8 * i);
      }
      // sign-extend
      if ((RunList[Off + OffBytes - 1] & 0x80) != 0)
      {
        u |= (~0ull) << (OffBytes * 8);
      }
      RunOff = (INT64)u;
    }
    Off += OffBytes;

    CurrentLcn += RunOff;

    if (TargetVcn >= CurrentVcn && TargetVcn < (CurrentVcn + RunLen))
    {
      *OutLcn = (UINT64)CurrentLcn;
      *OutRunClusters = RunLen;
      *OutRunVcnStart = CurrentVcn;
      return EFI_SUCCESS;
    }

    CurrentVcn += RunLen;
  }

  return EFI_NOT_FOUND;
}

STATIC EFI_STATUS NetCloneNtfsReadMftRecord(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN CONST NETCLONE_PARTITION *Part,
    IN CONST NETCLONE_NTFS_BPB *Bpb,
    IN UINT64 RecordIndex,
    IN UINTN RecordSize,
    OUT UINT8 *OutRecord)
{
  EFI_STATUS Status;
  UINT64 OffsetBytes;
  UINT64 Cluster;
  UINT64 ClusterOffset;
  UINT64 Lba;
  UINTN ReadSize;

  if ((BlockIo == NULL) || (Part == NULL) || (Bpb == NULL) || (OutRecord == NULL) || (RecordSize == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  // RecordIndex is in $MFT file; for first records, assume $MFT is contiguous starting at MftLcn.
  // We still validate and apply fixup after read.
  OffsetBytes = RecordIndex * (UINT64)RecordSize;
  Cluster = Bpb->MftLcn + (OffsetBytes / Part->ClusterBytes);
  ClusterOffset = OffsetBytes % Part->ClusterBytes;
  Lba = Part->StartLba + (Cluster * Part->SectorsPerCluster) + (ClusterOffset / BlockIo->Media->BlockSize);
  ReadSize = RecordSize;
  Status = NetCloneDiskRead(BlockIo, Lba, ReadSize, OutRecord);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Status = NetCloneApplyNtfsFixup(OutRecord, RecordSize, Part->BytesPerSector);
  return Status;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneNtfsLoadClusterBitmap(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN OUT NETCLONE_PARTITION *Part)
{
  EFI_STATUS Status;
  NETCLONE_NTFS_BPB Bpb;
  UINT8 *Rec0;
  UINT8 *Rec6;
  UINTN RecordSize;
  NETCLONE_NTFS_FILE_RECORD *Fr;
  UINT16 AttrOff;
  UINTN Max;
  UINT8 *AttrPtr;
  UINT8 *RunList;
  UINTN RunListSize;
  UINT64 BitmapDataSize;
  UINTN BitmapBytes;
  UINTN AllocBytes;

  if ((BlockIo == NULL) || (Part == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (Part->Fs != NetCloneFsNtfs)
  {
    return EFI_UNSUPPORTED;
  }

  ZeroMem(&Bpb, sizeof(Bpb));
  Status = NetCloneDiskRead(BlockIo, Part->StartLba, BlockIo->Media->BlockSize, &Bpb);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  if (CompareMem(Bpb.OemId, "NTFS    ", 8) != 0)
  {
    return EFI_UNSUPPORTED;
  }

  Part->BytesPerSector = Bpb.BytesPerSector;
  Part->SectorsPerCluster = Bpb.SectorsPerCluster;
  Part->ClusterBytes = Part->BytesPerSector * Part->SectorsPerCluster;
  Part->TotalSectors = Bpb.TotalSectors;
  Part->TotalClusters = (Part->ClusterBytes != 0) ? (Part->TotalSectors / Part->SectorsPerCluster) : 0;

  if ((Part->BytesPerSector != BlockIo->Media->BlockSize) || (Part->BytesPerSector == 0) || (Part->SectorsPerCluster == 0))
  {
    return EFI_UNSUPPORTED;
  }

  // Determine MFT record size.
  if (Bpb.ClustersPerFileRecord < 0)
  {
    RecordSize = ((UINTN)1) << (UINTN)(-Bpb.ClustersPerFileRecord);
  }
  else
  {
    RecordSize = (UINTN)Bpb.ClustersPerFileRecord * Part->ClusterBytes;
  }
  if ((RecordSize < 512) || (RecordSize > (256u * 1024u)))
  {
    return EFI_UNSUPPORTED;
  }

  Rec0 = AllocateZeroPool(RecordSize);
  Rec6 = AllocateZeroPool(RecordSize);
  if ((Rec0 == NULL) || (Rec6 == NULL))
  {
    if (Rec0 != NULL)
      FreePool(Rec0);
    if (Rec6 != NULL)
      FreePool(Rec6);
    return EFI_OUT_OF_RESOURCES;
  }

  // Read record 0 ($MFT) and record 6 ($Bitmap) by assuming initial contiguity.
  Status = NetCloneNtfsReadMftRecord(BlockIo, Part, &Bpb, 0, RecordSize, Rec0);
  if (EFI_ERROR(Status))
  {
    goto Done;
  }
  Status = NetCloneNtfsReadMftRecord(BlockIo, Part, &Bpb, 6, RecordSize, Rec6);
  if (EFI_ERROR(Status))
  {
    goto Done;
  }

  Fr = (NETCLONE_NTFS_FILE_RECORD *)Rec6;
  if (Fr->Magic != SIGNATURE_32('F', 'I', 'L', 'E'))
  {
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }

  AttrOff = Fr->FirstAttrOffset;
  if (AttrOff >= RecordSize)
  {
    Status = EFI_VOLUME_CORRUPTED;
    goto Done;
  }
  AttrPtr = Rec6 + AttrOff;
  Max = RecordSize;

  RunList = NULL;
  RunListSize = 0;
  BitmapDataSize = 0;

  // Find first unnamed nonresident $DATA attribute in $Bitmap.
  while ((UINTN)(AttrPtr - Rec6) + sizeof(NETCLONE_NTFS_ATTR_HDR) <= Max)
  {
    NETCLONE_NTFS_ATTR_HDR *Ah = (NETCLONE_NTFS_ATTR_HDR *)AttrPtr;
    if (Ah->Type == 0xFFFFFFFF || Ah->Length == 0)
    {
      break;
    }
    if ((UINTN)(AttrPtr - Rec6) + Ah->Length > Max)
    {
      Status = EFI_VOLUME_CORRUPTED;
      goto Done;
    }

    if (Ah->Type == 0x80 && Ah->NonResident != 0 && Ah->NameLength == 0)
    {
      NETCLONE_NTFS_ATTR_NONRES *Nr = (NETCLONE_NTFS_ATTR_NONRES *)(AttrPtr + sizeof(NETCLONE_NTFS_ATTR_HDR));
      UINTN ROff = Nr->RunListOffset;
      if (ROff >= Ah->Length)
      {
        Status = EFI_VOLUME_CORRUPTED;
        goto Done;
      }
      RunList = AttrPtr + ROff;
      RunListSize = Ah->Length - ROff;
      BitmapDataSize = Nr->DataSize;
      break;
    }

    AttrPtr += Ah->Length;
  }

  if ((RunList == NULL) || (BitmapDataSize == 0))
  {
    Status = EFI_NOT_FOUND;
    goto Done;
  }

  // BitmapDataSize is in bytes, one bit per cluster.
  BitmapBytes = (UINTN)BitmapDataSize;

  // Cap to avoid huge allocations in UEFI.
  if (BitmapBytes > (128u * 1024u * 1024u))
  {
    Status = EFI_OUT_OF_RESOURCES;
    goto Done;
  }

  AllocBytes = BitmapBytes;
  Part->ClusterBitmap = AllocateZeroPool(AllocBytes);
  if (Part->ClusterBitmap == NULL)
  {
    Status = EFI_OUT_OF_RESOURCES;
    goto Done;
  }
  Part->ClusterBitmapBytes = AllocBytes;

  // Read bitmap file data runs.
  {
    UINT64 FileOffset = 0;
    while (FileOffset < BitmapDataSize)
    {
      UINT64 TargetVcn = FileOffset / Part->ClusterBytes;
      UINT64 Lcn;
      UINT64 RunClusters;
      UINT64 RunVcnStart;
      UINT64 ClustersIntoRun;
      UINT64 ClusterToRead;
      UINT64 Lba;
      UINTN BytesThis;
      UINTN ReadSize;

      Status = NetCloneNtfsDecodeRunList(RunList, RunListSize, TargetVcn, &Lcn, &RunClusters, &RunVcnStart);
      if (EFI_ERROR(Status))
      {
        goto Done;
      }

      ClustersIntoRun = TargetVcn - RunVcnStart;
      ClusterToRead = Lcn + ClustersIntoRun;
      Lba = Part->StartLba + (ClusterToRead * Part->SectorsPerCluster);

      BytesThis = Part->ClusterBytes;
      if ((FileOffset + BytesThis) > BitmapDataSize)
      {
        BytesThis = (UINTN)(BitmapDataSize - FileOffset);
      }

      ReadSize = (BytesThis + BlockIo->Media->BlockSize - 1) / BlockIo->Media->BlockSize;
      ReadSize = ReadSize * BlockIo->Media->BlockSize;

      // Read full cluster into a temp buffer then copy partial.
      {
        VOID *Tmp = AllocateZeroPool(Part->ClusterBytes);
        if (Tmp == NULL)
        {
          Status = EFI_OUT_OF_RESOURCES;
          goto Done;
        }
        Status = NetCloneDiskRead(BlockIo, Lba, Part->ClusterBytes, Tmp);
        if (!EFI_ERROR(Status))
        {
          CopyMem(Part->ClusterBitmap + (UINTN)FileOffset, Tmp, BytesThis);
        }
        FreePool(Tmp);
        if (EFI_ERROR(Status))
        {
          goto Done;
        }
      }

      FileOffset += BytesThis;
    }
  }

  Status = EFI_SUCCESS;

Done:
  if (EFI_ERROR(Status))
  {
    if (Part->ClusterBitmap != NULL)
    {
      FreePool(Part->ClusterBitmap);
      Part->ClusterBitmap = NULL;
      Part->ClusterBitmapBytes = 0;
    }
  }
  FreePool(Rec0);
  FreePool(Rec6);
  return Status;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneBuildPartitionMap(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    OUT NETCLONE_PARTITION_MAP *OutMap)
{
  EFI_STATUS Status;
  UINTN BlockSize;
  UINT8 *Sector;
  NETCLONE_GPT_HEADER *Hdr;
  UINT64 EntryLba;
  UINT32 EntryCount;
  UINT32 EntrySize;
  UINTN EntriesPerBlock;
  UINTN i;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (OutMap == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(OutMap, sizeof(*OutMap));
  BlockSize = BlockIo->Media->BlockSize;
  Sector = AllocateZeroPool(BlockSize);
  if (Sector == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  // Read GPT header at LBA 1.
  Status = NetCloneDiskRead(BlockIo, 1, BlockSize, Sector);
  if (EFI_ERROR(Status))
  {
    FreePool(Sector);
    return Status;
  }

  Hdr = (NETCLONE_GPT_HEADER *)Sector;
  if (Hdr->Signature != SIGNATURE_64('E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'))
  {
    FreePool(Sector);
    return EFI_NOT_FOUND;
  }

  EntryLba = Hdr->PartitionEntryLba;
  EntryCount = Hdr->NumberOfPartitionEntries;
  EntrySize = Hdr->SizeOfPartitionEntry;
  if ((EntrySize < sizeof(NETCLONE_GPT_ENTRY)) || (EntrySize > 512) || (EntryCount == 0))
  {
    FreePool(Sector);
    return EFI_VOLUME_CORRUPTED;
  }

  EntriesPerBlock = BlockSize / EntrySize;
  if (EntriesPerBlock == 0)
  {
    FreePool(Sector);
    return EFI_VOLUME_CORRUPTED;
  }

  // Walk partition entry array.
  for (i = 0; i < EntryCount && OutMap->PartCount < 32;)
  {
    UINTN e;
    Status = NetCloneDiskRead(BlockIo, EntryLba, BlockSize, Sector);
    if (EFI_ERROR(Status))
    {
      break;
    }

    for (e = 0; e < EntriesPerBlock && i < EntryCount && OutMap->PartCount < 32; e++, i++)
    {
      NETCLONE_GPT_ENTRY *Ent = (NETCLONE_GPT_ENTRY *)(Sector + (e * EntrySize));
      if (CompareGuid(&Ent->PartitionTypeGuid, &gEfiPartTypeUnusedGuid))
      {
        continue;
      }
      if ((Ent->StartingLba == 0) || (Ent->EndingLba < Ent->StartingLba))
      {
        continue;
      }
      OutMap->Parts[OutMap->PartCount].StartLba = Ent->StartingLba;
      OutMap->Parts[OutMap->PartCount].EndLba = Ent->EndingLba;
      OutMap->Parts[OutMap->PartCount].Fs = NetCloneFsUnknown;
      OutMap->PartCount++;
    }
    EntryLba++;
  }

  // Detect FS types (NTFS only for now).
  for (i = 0; i < OutMap->PartCount; i++)
  {
    UINT8 *Boot = AllocateZeroPool(BlockSize);
    if (Boot == NULL)
    {
      continue;
    }
    Status = NetCloneDiskRead(BlockIo, OutMap->Parts[i].StartLba, BlockSize, Boot);
    if (!EFI_ERROR(Status))
    {
      if (CompareMem(Boot + 3, "NTFS    ", 8) == 0)
      {
        OutMap->Parts[i].Fs = NetCloneFsNtfs;
      }
    }
    FreePool(Boot);
  }

  FreePool(Sector);
  return (OutMap->PartCount == 0) ? EFI_NOT_FOUND : EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneWriteBlocks(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN UINT64 *InOutBytesWritten,
    IN VOID *Buffer,
    IN UINTN BufferSize);

STATIC EFI_STATUS NetCloneAllocAlignedPages(IN UINTN Size, IN UINTN Align, OUT NETCLONE_BUFFER *Out);
STATIC VOID NetCloneFreeBuffer(IN OUT NETCLONE_BUFFER *Buf);
STATIC VOID NetCloneInitSparseMagic(OUT UINT8 Magic[8]);
STATIC BOOLEAN NetCloneIsSparseMagic(IN CONST UINT8 Magic[8]);

/* A wake hint only. Cancellation can outlive the worker, so the callback
 * must never retain a pointer to the worker's stack or its receive tank. */
STATIC volatile BOOLEAN gNcRxWake=FALSE;
STATIC volatile UINTN gNcRxSingle=NETCLONE_RX_RING;
STATIC VOID EFIAPI NetCloneOnRxComplete(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_RX_CONTEXT *Rx = (NETCLONE_RX_CONTEXT *)Context;
  (void)Event;
  if (Rx != NULL)
  {
    Rx->Done = TRUE;
    gNcRxSingle=gNcRxWake?NETCLONE_RX_RING:Rx->Index;
    gNcRxWake=TRUE;
  }
}

STATIC VOID EFIAPI NetCloneOnTxComplete(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_TX_CONTEXT *Tx = (NETCLONE_TX_CONTEXT *)Context;
  (void)Event;
  if (Tx != NULL)
  {
    Tx->Done = TRUE;
  }
}

STATIC VOID EFIAPI NetCloneOnDiskIo2Complete(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_DISKIO2_CONTEXT *C = (NETCLONE_DISKIO2_CONTEXT *)Context;
  (void)Event;
  if (C != NULL)
  {
    C->Done = TRUE;
  }
}

// =============================================================
// High-performance client RX architecture: interrupt-driven Pump + RAM Tank
// =============================================================

typedef struct
{
  UINT8 *Base;
  EFI_PHYSICAL_ADDRESS AllocBase;
  UINTN AllocPages;
  UINT64 Capacity;
  volatile UINT64 Head;
  volatile UINT64 Tail;
  volatile UINT64 CriticalOverflow;
} NETCLONE_TANK;

typedef struct
{
  UINT64 Seq;
  UINT32 Size;
  UINT32 Type; // 0=data, 1=wrap
} NETCLONE_TANK_REC_HDR;

#define NETCLONE_TANK_REC_TYPE_DATA 0u
#define NETCLONE_TANK_REC_TYPE_WRAP 1u

typedef struct
{
  EFI_UDP4_PROTOCOL *Udp4;
  VOID *RxRing;
  UINTN RxRingCount;
  NETCLONE_TANK *Tank;

  // Lightweight gap hinting (best-effort only; real gap handling is done in worker).
  volatile BOOLEAN GapHint;
  volatile UINT64 HighestSeqSeen;

  // Receive-path telemetry. Poll() is performed only from application TPL.
  volatile UINT64 CompletedTokens;
  volatile UINT64 ValidDatagrams;
  volatile UINT64 ReceiveRearmErrors;
  volatile UINT64 AppDrains;
  UINT64 WakeDrains,SingleDrains,CatchupPolls,IdleWakeups,LastFullDrainUs;
  BOOLEAN WakeHarvest;
  volatile UINT64 MaxCompletedPerDrain;
  volatile BOOLEAN FatalRearmError;
  UINT64 LastAppDrainUs;
  UINT64 DrainGapUs,ActiveDrains;
  volatile UINT64 ActiveTokens,ActivePeak,ActiveTankPeak;
  UINT64 *IngressTags;
  UINT32 IngressSlots;
  BOOLEAN IngressActive;
  UINT64 IngressFloor,IngressOld,IngressDuplicates;
} NETCLONE_PUMP_CONTEXT;
STATIC NETCLONE_PUMP_CONTEXT *gNcActiveRxPump=NULL;
STATIC VOID NcRxPublishFloor(NETCLONE_PUMP_CONTEXT *P,UINT64 Floor)
{
  EFI_TPL OldTpl=gBS->RaiseTPL(TPL_CALLBACK);
  P->IngressFloor=Floor;
  P->IngressActive=TRUE;
  gBS->RestoreTPL(OldTpl);
}

STATIC UINT64 NetCloneAlignUp64(IN UINT64 Value, IN UINT64 Align)
{
  if (Align == 0)
  {
    return Value;
  }
  return (Value + (Align - 1ull)) & ~(Align - 1ull);
}

STATIC NC_MAYBE_UNUSED UINT64 NetCloneTankUsedBytes(IN CONST NETCLONE_TANK *T)
{
  UINT64 Head = T->Head;
  UINT64 Tail = T->Tail;
  if (Head >= Tail)
  {
    return Head - Tail;
  }
  return T->Capacity - (Tail - Head);
}

STATIC BOOLEAN NetCloneTankTryPush(
    IN OUT NETCLONE_TANK *T,
    IN UINT64 Seq,
    IN UINT32 Size,
    IN CONST EFI_UDP4_RECEIVE_DATA *RxData,
    IN UINTN PayloadOffset,
    IN UINTN PayloadLen)
{
  NETCLONE_TANK_REC_HDR H;
  UINT64 RecBytes;
  UINT64 RecBytesAligned;
  UINT64 Suffix;
  EFI_TPL OldTpl;
  UINT64 Head;
  UINT64 Tail;
  UINT64 Used;
  UINT64 Free;

  if ((T == NULL) || (T->Base == NULL) || (T->Capacity < 4096ull))
  {
    return FALSE;
  }

  // ConsumeCurrent derives the record length from Size. ZERO, EOF and
  // control markers carry no payload even when Size encodes a large value.
  if (PayloadLen != (Size > NETCLONE_MAX_PAYLOAD ? 0u : (UINTN)Size) ||
      (PayloadLen != 0 && RxData == NULL))
  {
    return FALSE;
  }

  H.Seq = Seq;
  H.Size = Size;
  H.Type = NETCLONE_TANK_REC_TYPE_DATA;

  RecBytes = (UINT64)sizeof(H) + (UINT64)PayloadLen;
  RecBytesAligned = NetCloneAlignUp64(RecBytes, 8ull);

  OldTpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  Head = T->Head;
  Tail = T->Tail;
  Used = (Head >= Tail) ? (Head - Tail) : (T->Capacity - (Tail - Head));
  // Keep one byte reserved to avoid Head==Tail meaning both empty and full.
  Free = (T->Capacity - 1ull) - Used;

  // A wrap consumes the entire unused suffix, including its padding.
  // Reserve both spans before touching either, even when the ring is full
  // and the apparent suffix would overlap records the worker still owns.
  Suffix = T->Capacity - Head;
  if (RecBytesAligned > Free ||
      (RecBytesAligned > Suffix && Suffix > Free - RecBytesAligned))
  {
    T->CriticalOverflow++;
    gBS->RestoreTPL(OldTpl);
    return FALSE;
  }

  if (RecBytesAligned > Suffix)
  {
    if (Suffix >= sizeof(H))
    {
      NETCLONE_TANK_REC_HDR W;
      W.Seq = 0;
      W.Size = 0;
      W.Type = NETCLONE_TANK_REC_TYPE_WRAP;
      CopyMem(T->Base + Head, &W, sizeof(W));
    }
    // A short suffix is an implicit wrap. Publish neither span until
    // the fragment chain has supplied the complete datagram.
    Head = 0;
  }

  // Write header.
  CopyMem(T->Base + Head, &H, sizeof(H));

  // Write payload directly from Rx fragments.
  if (PayloadLen != 0)
  {
    UINTN Remaining = PayloadLen;
    UINTN DestOff = (UINTN)(Head + (UINT64)sizeof(H));
    UINTN Skip = PayloadOffset;
    UINT32 Frag;

    for (Frag = 0; Frag < RxData->FragmentCount && Remaining != 0; Frag++)
    {
      CONST UINT8 *Src;
      UINTN SrcLen;

      if (RxData->FragmentTable[Frag].FragmentLength == 0)
      {
        continue;
      }
      if (RxData->FragmentTable[Frag].FragmentBuffer == NULL)
      {
        break;
      }
      Src = (CONST UINT8 *)RxData->FragmentTable[Frag].FragmentBuffer;
      SrcLen = (UINTN)RxData->FragmentTable[Frag].FragmentLength;

      if (Skip >= SrcLen)
      {
        Skip -= SrcLen;
        continue;
      }

      Src += Skip;
      SrcLen -= Skip;
      Skip = 0;

      if (SrcLen > Remaining)
      {
        SrcLen = Remaining;
      }

      CopyMem(T->Base + DestOff, Src, SrcLen);
      DestOff += SrcLen;
      Remaining -= SrcLen;
    }
    if (Remaining != 0)
    {
      gBS->RestoreTPL(OldTpl);
      return FALSE;
    }
  }

  // Commit head (single store under TPL_HIGH_LEVEL).
  Head += RecBytesAligned;
  T->Head = (Head == T->Capacity) ? 0ull : Head;

  gBS->RestoreTPL(OldTpl);
  return TRUE;
}

STATIC BOOLEAN NetCloneTankTryPop(
    IN OUT NETCLONE_TANK *T,
    OUT NETCLONE_TANK_REC_HDR *OutHdr,
    OUT UINT8 **OutPayload)
{
  EFI_TPL OldTpl;
  UINT64 Tail;
  UINT64 Head;

  if ((T == NULL) || (OutHdr == NULL) || (OutPayload == NULL) || (T->Base == NULL))
  {
    return FALSE;
  }

  *OutPayload = NULL;

  OldTpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  Tail = T->Tail;
  Head = T->Head;
  if (Tail == Head)
  {
    gBS->RestoreTPL(OldTpl);
    return FALSE;
  }

  // An aligned record can leave only eight bytes at the end, too
  // little to store or read a WRAP header. A committed wrap always
  // includes a complete record at offset zero.
  if (T->Capacity - Tail < sizeof(*OutHdr))
  {
    Tail = 0;
    T->Tail = 0;
  }
  CopyMem(OutHdr, T->Base + Tail, sizeof(*OutHdr));
  if (OutHdr->Type == NETCLONE_TANK_REC_TYPE_WRAP)
  {
    Tail = 0;
    T->Tail = 0;
    CopyMem(OutHdr, T->Base, sizeof(*OutHdr));
  }

  *OutPayload = (UINT8 *)(T->Base + Tail + (UINT64)sizeof(*OutHdr));

  gBS->RestoreTPL(OldTpl);
  return TRUE;
}

STATIC VOID NetCloneTankConsumeCurrent(IN OUT NETCLONE_TANK *T, IN CONST NETCLONE_TANK_REC_HDR *Hdr)
{
  EFI_TPL OldTpl;
  UINT64 Tail;
  UINT64 RecBytes;
  UINT64 RecBytesAligned;

  if ((T == NULL) || (Hdr == NULL))
  {
    return;
  }

  // Header-only marker packets encode an out-of-range payload size; treat them as 12 bytes.
  RecBytes = (UINT64)sizeof(*Hdr) + (UINT64)((Hdr->Size > NETCLONE_MAX_PAYLOAD) ? 0u : Hdr->Size);
  RecBytesAligned = NetCloneAlignUp64(RecBytes, 8ull);

  OldTpl = gBS->RaiseTPL(TPL_HIGH_LEVEL);
  Tail = T->Tail;
  Tail += RecBytesAligned;
  if (Tail >= T->Capacity)
  {
    Tail %= T->Capacity;
  }
  T->Tail = Tail;
  gBS->RestoreTPL(OldTpl);
}

typedef struct
{
  EFI_EVENT Event;
  EFI_UDP4_COMPLETION_TOKEN Token;
  NETCLONE_RX_CONTEXT Ctx;
  BOOLEAN NeedsRearm;
} NETCLONE_RX_SLOT;

/* At TPL_CALLBACK, after terminal callback or explicit refusal of ownership. */
STATIC VOID NcRxRearm(NETCLONE_PUMP_CONTEXT *P,NETCLONE_RX_SLOT *Slot)
{
  EFI_STATUS S;
  ZeroMem(&Slot->Token,sizeof(Slot->Token));
  Slot->Token.Event=Slot->Event;
  Slot->Ctx.Token=&Slot->Token;
  S=P->Udp4->Receive(P->Udp4,&Slot->Token);
  Slot->NeedsRearm=FALSE;
  if(EFI_ERROR(S))
  {
    P->ReceiveRearmErrors++;
    if(S==EFI_NOT_READY || S==EFI_OUT_OF_RESOURCES)
      Slot->NeedsRearm=TRUE;
    else
      P->FatalRearmError=TRUE;
  }
}

/* Called with completion dispatch serialized. The timer and every normal
 * 100 us sweep still examine every slot, including pending re-arms. */
STATIC UINTN NcRxWakeRange(NETCLONE_PUMP_CONTEXT *P,UINTN *Limit)
{
  UINTN Index=gNcRxSingle;
  *Limit=P->RxRingCount;
  if(!P->WakeHarvest || !gNcRxWake || Index>=*Limit)return 0u;
  *Limit=Index+1u;
  P->SingleDrains++;
  return Index;
}

STATIC VOID EFIAPI NetClonePumpTimerHandler(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_PUMP_CONTEXT *P;

  (VOID) Event;
  P = (NETCLONE_PUMP_CONTEXT *)Context;
  if ((P == NULL) || (P->Udp4 == NULL) || (P->Tank == NULL) || (P->RxRing == NULL) || (P->RxRingCount == 0))
  {
    return;
  }

  // IMPORTANT: no Udp4->Poll() here. This notification is already
  // dispatched at TPL_CALLBACK; polling MNP from a higher TPL violates
  // CoreRaiseTpl(TPL_CALLBACK). The application worker polls at TPL_APPLICATION.

  // RxRing element type is local in NetCloneRun; treat as opaque and only access common layout.
  // We rely on the exact layout used by NetCloneRun's NETCLONE_RX_SLOT.
  {
    UINTN i,First,Limit;
    UINT64 Before=P->CompletedTokens;
    if(P->FatalRearmError)return;
    /* Same TPL as the callbacks. A later callback sets the hint again.
     * Every pass still checks Done and attempts any pending re-arms. */
    First=NcRxWakeRange(P,&Limit);
    gNcRxWake=FALSE;
    for (i = First; i < Limit; i++)
    {
      NETCLONE_RX_SLOT *Slot = &((NETCLONE_RX_SLOT *)P->RxRing)[i];
      EFI_UDP4_RECEIVE_DATA *RxData;
      UINT8 Header[NETCLONE_HEADER_SIZE];
      UINTN HeaderFilled;
      UINT32 DataSizeBe;
      UINT64 SeqBe;
      UINT32 DataSize;
      UINT64 Seq;
      UINTN TotalLen;
      UINTN PayloadLen;
      BOOLEAN PushOk;

      if(Slot->NeedsRearm && !Slot->Ctx.Done)
      {
        NcRxRearm(P,Slot);
        if(P->FatalRearmError)break;
        continue;
      }
      if(P->FatalRearmError)break;
      if (!Slot->Ctx.Done)
      {
        continue;
      }
      Slot->Ctx.Done = FALSE;
      P->CompletedTokens++;

      if (EFI_ERROR(Slot->Token.Status))
      {
        // Repost receive and move on.
        NcRxRearm(P,Slot);
        continue;
      }

      RxData = Slot->Token.Packet.RxData;
      if (RxData == NULL)
      {
        NcRxRearm(P,Slot);
        continue;
      }

      TotalLen = (UINTN)RxData->DataLength;
      if (TotalLen < NETCLONE_HEADER_SIZE)
      {
        gBS->SignalEvent(RxData->RecycleSignal);
        NcRxRearm(P,Slot);
        continue;
      }

      // Extract the 12-byte NetClone header without allocating or blocking.
      HeaderFilled = 0;
      {
        UINT32 Frag;
        for (Frag = 0; Frag < RxData->FragmentCount && HeaderFilled < NETCLONE_HEADER_SIZE; Frag++)
        {
          CONST UINT8 *Src;
          UINTN SrcLen;
          if (RxData->FragmentTable[Frag].FragmentBuffer == NULL || RxData->FragmentTable[Frag].FragmentLength == 0)
          {
            continue;
          }
          Src = (CONST UINT8 *)RxData->FragmentTable[Frag].FragmentBuffer;
          SrcLen = (UINTN)RxData->FragmentTable[Frag].FragmentLength;
          if (SrcLen > (NETCLONE_HEADER_SIZE - HeaderFilled))
          {
            SrcLen = NETCLONE_HEADER_SIZE - HeaderFilled;
          }
          CopyMem(Header + HeaderFilled, Src, SrcLen);
          HeaderFilled += SrcLen;
        }
      }
      if (HeaderFilled < NETCLONE_HEADER_SIZE)
      {
        gBS->SignalEvent(RxData->RecycleSignal);
        NcRxRearm(P,Slot);
        continue;
      }

      CopyMem(&SeqBe, Header, sizeof(SeqBe));
      CopyMem(&DataSizeBe, Header + sizeof(SeqBe), sizeof(DataSizeBe));
      Seq = SwapBytes64(SeqBe);
      DataSize = SwapBytes32(DataSizeBe);

      // Header-only markers encode an out-of-range payload size.
      PayloadLen = (DataSize > NETCLONE_MAX_PAYLOAD) ? 0u : (UINTN)DataSize;

      if (PayloadLen > (UINTN)NETCLONE_MAX_PAYLOAD)
      {
        gBS->SignalEvent(RxData->RecycleSignal);
        NcRxRearm(P,Slot);
        continue;
      }

      if ((UINTN)NETCLONE_HEADER_SIZE + PayloadLen > TotalLen)
      {
        gBS->SignalEvent(RxData->RecycleSignal);
        NcRxRearm(P,Slot);
        continue;
      }

      // Best-effort gap hinting (arrival-order only).
      if (Seq > P->HighestSeqSeen)
      {
        if (Seq > (P->HighestSeqSeen + 1u))
        {
          P->GapHint = TRUE;
        }
        P->HighestSeqSeen = Seq;
      }

      P->ValidDatagrams++;
      /* Filter only admitted real data records. Control and EOF are
       * deliberately excluded. Never tag an unretained packet. */
      if(P->IngressActive && (DataSize==NC_STREAM_ZERO_1M_MARKER ||
           (DataSize>0u && DataSize<=NETCLONE_MAX_PAYLOAD)))
      {
        UINT32 Decision=NcRxIngressDecision(P->IngressTags,P->IngressSlots,
                                            P->IngressFloor,Seq);
        if(Decision!=NC_RX_ADMIT)
        {
          if(Decision==NC_RX_OLD)P->IngressOld++;else P->IngressDuplicates++;
          gBS->SignalEvent(RxData->RecycleSignal);
          NcRxRearm(P,Slot);
          continue;
        }
        PushOk=NetCloneTankTryPush(P->Tank,Seq,DataSize,RxData,NETCLONE_HEADER_SIZE,PayloadLen);
        if(PushOk)NcRxIngressRetained(P->IngressTags,P->IngressSlots,P->IngressFloor,Seq);
      }
      else
        PushOk = NetCloneTankTryPush(P->Tank, Seq, DataSize, RxData, NETCLONE_HEADER_SIZE, PayloadLen);

      // Always recycle immediately to keep the NIC drained.
      gBS->SignalEvent(RxData->RecycleSignal);
      NcRxRearm(P,Slot);

      (VOID) PushOk;
    }
    /* Keep coverage specific to the real stream. READY and calibration
     * polling can run for minutes before the first admitted record. */
    if(P->IngressActive && P->CompletedTokens!=Before)
    {
      UINT64 Count=P->CompletedTokens-Before;
      UINT64 Used=NetCloneTankUsedBytes(P->Tank);
      P->ActiveTokens+=Count;
      if(Count>P->ActivePeak)P->ActivePeak=Count;
      if(Used>P->ActiveTankPeak)P->ActiveTankPeak=Used;
    }
    if(P->CompletedTokens-Before>P->MaxCompletedPerDrain)
      P->MaxCompletedPerDrain=P->CompletedTokens-Before;
  }
}

/* Firmware timer delivery can be coarser than requested. Harvest after
 * application-TPL Poll at the same TPL as the timer, serializing both
 * drain paths. Never invoke Poll while raised. Timer remains a fallback. */
STATIC VOID NcClientRxDrainAfterPoll(EFI_UDP4_PROTOCOL *Udp4)
{
  NETCLONE_PUMP_CONTEXT *P=gNcActiveRxPump;
  EFI_TPL OldTpl;
  BOOLEAN Early=FALSE;
  UINT64 Now;
  if(P==NULL || P->Udp4!=Udp4)return;
  Now=NetCloneGetTimeUs();
  if(P->LastFullDrainUs!=0ull && Now-P->LastFullDrainUs<100ull)
  {
    /* A full sweep on each packet costs CPU while the tank has work.
     * Conversely an empty consumer should never sleep through a completed
     * receive merely because the previous sweep was recent. */
    if(!P->IngressActive || !gNcRxWake || NetCloneTankUsedBytes(P->Tank)!=0ull)return;
    Early=TRUE;
    P->WakeDrains++;
  }
  else P->LastFullDrainUs=Now;
  if(P->IngressActive)
  {
    if(P->ActiveDrains && Now>=P->LastAppDrainUs &&
       Now-P->LastAppDrainUs>P->DrainGapUs)
      P->DrainGapUs=Now-P->LastAppDrainUs;
    P->ActiveDrains++;
  }
  P->LastAppDrainUs=Now;
  OldTpl=gBS->RaiseTPL(TPL_CALLBACK);
  P->AppDrains++;
  P->WakeHarvest=Early;
  NetClonePumpTimerHandler(NULL,P);
  P->WakeHarvest=FALSE;
  gBS->RestoreTPL(OldTpl);
}

/* Closing a hole can release thousands of consecutive reordered data
 * records in a single worker iteration. Keep the NIC serviced at the
 * ordinary drain cadence while staging and verifying that backlog.
 * Poll at application TPL only, between records and outside the pump. */
STATIC VOID NcRxPollCatchup(NETCLONE_PUMP_CONTEXT *P,UINT64 Next,UINT64 Now)
{
  if(P->IngressFloor==Next || Now<P->LastAppDrainUs || Now-P->LastAppDrainUs<100ull)
    return;
  NcRxPublishFloor(P,Next);
  P->CatchupPolls++;
  (VOID)P->Udp4->Poll(P->Udp4);
  NcClientRxDrainAfterPoll(P->Udp4);
}

/* A posted UDP4 Receive owns its token and completion context until
 * Cancel has completed and the callback has been dispatched. Closing the
 * event or FreePool(RxRing) first is a firmware use-after-free.
 * The timer pump MUST be stopped before entering this function: canceled
 * receive tokens must not be automatically reposted by the pump.
 */
STATIC EFI_STATUS NetCloneRxRingQuiesce(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_RX_SLOT *RxRing,
    IN UINTN RxRingCount)
{
  BOOLEAN AwaitSignal[NETCLONE_RX_RING];
  UINTN I,Attempt;
  EFI_STATUS FirstFailure=EFI_SUCCESS;
  BOOLEAN AllSignaled=FALSE;
  if(Udp4==NULL || RxRing==NULL || RxRingCount>NETCLONE_RX_RING)
    return EFI_INVALID_PARAMETER;
  ZeroMem(AwaitSignal,sizeof(AwaitSignal));
  for(I=0u;I<RxRingCount;I++)
  {
    EFI_STATUS S;
    if(RxRing[I].Event==NULL) continue;
    S=Udp4->Cancel(Udp4,&RxRing[I].Token);
    if(S==EFI_SUCCESS) AwaitSignal[I]=TRUE;
    else if(S!=EFI_NOT_FOUND && !EFI_ERROR(FirstFailure))
      FirstFailure=S;
  }
  /* Cancellation signals EVT_NOTIFY_SIGNAL callbacks. Wait a bounded
   * interval at application TPL while keeping all token memory intact.
   * EFI_NOT_FOUND means the token is not queued; its completion must
   * have occurred or Receive() must have failed before submission.
   */
  for(Attempt=0u;Attempt<120u;Attempt++)
  {
    AllSignaled=TRUE;
    for(I=0u;I<RxRingCount;I++)
    {
      if(AwaitSignal[I] && !RxRing[I].Ctx.Done)
      { AllSignaled=FALSE; break; }
    }
    if(AllSignaled) break;
    (VOID)Udp4->Poll(Udp4);
    gBS->Stall(1000u);
  }
  if(!AllSignaled && !EFI_ERROR(FirstFailure))
    FirstFailure=EFI_TIMEOUT;
  if(EFI_ERROR(FirstFailure))
  {
    Print(L"RX_TEARDOWN_UNCONFIRMED status=%r; keeping RX token storage alive\n",
          FirstFailure);
    return FirstFailure;
  }
  /* A completed packet not yet consumed by the pump still holds one
   * UEFI receive-data allocation. Return its RecycleSignal just once. */
  for(I=0u;I<RxRingCount;I++)
  {
    EFI_UDP4_RECEIVE_DATA *Data=RxRing[I].Token.Packet.RxData;
    if(RxRing[I].Ctx.Done &&
       RxRing[I].Token.Status==EFI_SUCCESS &&
       Data!=NULL && Data->RecycleSignal!=NULL)
    {
      gBS->SignalEvent(Data->RecycleSignal);
      RxRing[I].Token.Packet.RxData=NULL;
    }
  }
  Print(L"RX_TEARDOWN_OK slots=%u cancelAndSignal=1\n",(UINT32)RxRingCount);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneInitPump(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN VOID *RxRing,
    IN UINTN RxRingCount,
    IN OUT NETCLONE_TANK *Tank,
    OUT NETCLONE_PUMP_CONTEXT *OutCtx,
    OUT EFI_EVENT *OutTimerEvent)
{
  EFI_STATUS Status;
  EFI_EVENT TimerEvent;
  EFI_PHYSICAL_ADDRESS Base;
  UINTN Pages;
  UINTN TryMiB;

  if ((Udp4 == NULL) || (RxRing == NULL) || (RxRingCount == 0) || (Tank == NULL) || (OutCtx == NULL) || (OutTimerEvent == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(Tank, sizeof(*Tank));

  // Greedy allocation: try large RAM tanks, fall back on failure.
  Base = 0;
  Pages = 0;
  for (TryMiB = 1024u; TryMiB >= 128u; TryMiB -= 128u)
  {
    UINT64 Bytes = (UINT64)TryMiB * 1024ull * 1024ull;
    Pages = (UINTN)(Bytes / 4096ull);
    Status = gBS->AllocatePages(AllocateAnyPages, EfiBootServicesData, Pages, &Base);
    if (!EFI_ERROR(Status))
    {
      break;
    }
    Base = 0;
    Pages = 0;
  }
  if (Base == 0 || Pages == 0)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  Tank->Base = (UINT8 *)(UINTN)Base;
  Tank->AllocBase = Base;
  Tank->AllocPages = Pages;
  Tank->Capacity = (UINT64)Pages * 4096ull;
  Tank->Head = 0;
  Tank->Tail = 0;
  Tank->CriticalOverflow = 0;

  // Defer RX-token processing at TPL_CALLBACK. Receive() uses firmware
  // RaiseTPL(TPL_CALLBACK), so it must never be called at TPL_NOTIFY.
  TimerEvent = NULL;
  Status = gBS->CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetClonePumpTimerHandler, (VOID *)OutCtx, &TimerEvent);
  if (EFI_ERROR(Status))
  {
    (VOID) gBS->FreePages(Base, Pages);
    ZeroMem(Tank, sizeof(*Tank));
    return Status;
  }

  ZeroMem(OutCtx, sizeof(*OutCtx));
  OutCtx->Udp4 = Udp4;
  OutCtx->RxRing = RxRing;
  OutCtx->RxRingCount = RxRingCount;
  OutCtx->Tank = Tank;
  OutCtx->GapHint = FALSE;
  OutCtx->HighestSeqSeen = 0;

  // Now that context is ready, re-bind the event notify context.
  // (CreateEvent stores the NotifyContext pointer; we pass OutCtx address which is stable).
  // One millisecond: avoids a high-frequency event storm on OVMF.
  Status = gBS->SetTimer(TimerEvent, TimerPeriodic, 10000ull);
  if (EFI_ERROR(Status))
  {
    gBS->CloseEvent(TimerEvent);
    (VOID) gBS->FreePages(Tank->AllocBase, Tank->AllocPages);
    ZeroMem(Tank, sizeof(*Tank));
    ZeroMem(OutCtx, sizeof(*OutCtx));
    return Status;
  }

  *OutTimerEvent = TimerEvent;
  return EFI_SUCCESS;
}

typedef struct
{
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  EFI_BLOCK_IO2_PROTOCOL *BlockIo2;
  EFI_EVENT Event;
  NETCLONE_DISKIO2_CONTEXT Ctx;
  EFI_BLOCK_IO2_TOKEN Token;
  BOOLEAN InFlight;
  UINT64 InFlightBytes;
  UINT64 InFlightStartBytes;
  UINT64 SubmittedWrites;
  UINT64 CompletedWrites;
} NETCLONE_ASYNC_DISK;

STATIC EFI_STATUS NetCloneAsyncDiskInit(
    OUT NETCLONE_ASYNC_DISK *D,
    IN EFI_HANDLE DiskHandle,
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo)
{
  EFI_STATUS Status;

  if ((D == NULL) || (DiskHandle == NULL) || (BlockIo == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(D, sizeof(*D));
  D->BlockIo = BlockIo;
  D->BlockIo2 = NULL;
  D->Event = NULL;

  /* Compile-time and operator opt-in. No direct NVMe MMIO or controller
   * reset; use the firmware-owned BlockIo2 protocol only. */
  if (NETCLONE_ALLOW_BLOCKIO2_PIPELINE == 0u || !gNcAsyncRequested)
    return EFI_SUCCESS;

  Status = gBS->HandleProtocol(DiskHandle, &gEfiBlockIo2ProtocolGuid, (VOID **)&D->BlockIo2);
  if (EFI_ERROR(Status) || (D->BlockIo2 == NULL))
  {
    D->BlockIo2 = NULL;
    return EFI_SUCCESS;
  }

  D->Ctx.Done = FALSE;
  D->Ctx.Token = &D->Token;

  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnDiskIo2Complete, (VOID *)&D->Ctx, &D->Event);
  if (EFI_ERROR(Status))
  {
    D->BlockIo2 = NULL;
    D->Event = NULL;
    return EFI_SUCCESS;
  }

  ZeroMem(&D->Token, sizeof(D->Token));
  D->Token.Event = D->Event;
  D->Token.TransactionStatus = EFI_NOT_READY;
  return EFI_SUCCESS;
}

STATIC VOID NetCloneAsyncDiskClose(IN OUT NETCLONE_ASYNC_DISK *D)
{
  if (D == NULL)
  {
    return;
  }
  if (D->InFlight)
  {
    Print(L"FATAL_BLOCKIO2_LIFETIME: cannot close event while DMA is outstanding.\n");
    for (;;) gBS->Stall(1000000u);
  }
  if (D->Event != NULL)
  {
    gBS->CloseEvent(D->Event);
    D->Event = NULL;
  }
  D->BlockIo2 = NULL;
  D->InFlight = FALSE;
  D->InFlightBytes = 0;
  D->InFlightStartBytes = 0;
}

STATIC EFI_STATUS NetCloneAsyncDiskPollComplete(
    IN OUT NETCLONE_ASYNC_DISK *D,
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT UINT64 *InOutCommittedBytes)
{
  EFI_STATUS Status;

  if ((D == NULL) || (InOutCommittedBytes == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (!D->InFlight)
  {
    return EFI_SUCCESS;
  }

  if (Udp4 != NULL)
  {
    (VOID) Udp4->Poll(Udp4);
    NcClientRxDrainAfterPoll(Udp4);
  }

  if (!D->Ctx.Done)
  {
    return EFI_NOT_READY;
  }

  Status = D->Token.TransactionStatus;
  if (Status == EFI_NOT_READY)
    return EFI_NOT_READY;
  if (!EFI_ERROR(Status))
  {
    if (*InOutCommittedBytes != D->InFlightStartBytes)
      Status = EFI_COMPROMISED_DATA;
    else
      *InOutCommittedBytes += D->InFlightBytes;
    if (!EFI_ERROR(Status))
    {
      D->CompletedWrites++;
      if (D->CompletedWrites == 1u)
        Print(L"ASYNC_WRITE_COMMITTED first_bytes=%lu\n", *InOutCommittedBytes);
    }
  }

  D->InFlight = FALSE;
  D->InFlightBytes = 0;
  D->InFlightStartBytes = 0;
  D->Ctx.Done = FALSE;
  D->Token.TransactionStatus = EFI_NOT_READY;

  return Status;
}

STATIC EFI_STATUS NetCloneAsyncDiskSubmit(
    IN OUT NETCLONE_ASYNC_DISK *D,
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN UINT64 StartBytes,
    IN VOID *Buffer,
    IN UINTN BufferSize)
{
  EFI_STATUS Status;
  UINTN BlockSize;
  UINT64 Lba;

  if ((D == NULL) || (D->BlockIo == NULL) || (Buffer == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = D->BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || ((BufferSize % BlockSize) != 0) ||
      (StartBytes % (UINT64)BlockSize) != 0ull || BufferSize == 0u ||
      D->BlockIo->Media->LastBlock == ~(UINT64)0 ||
      D->BlockIo->Media->LastBlock + 1ull > (~(UINT64)0)/(UINT64)BlockSize ||
      StartBytes > (D->BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize ||
      BufferSize > (D->BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize - StartBytes)
  {
    return EFI_BAD_BUFFER_SIZE;
  }

  if (D->BlockIo2 == NULL)
  {
    return EFI_UNSUPPORTED;
  }
  if (D->InFlight)
  {
    return EFI_NOT_READY;
  }

  Lba = StartBytes / (UINT64)BlockSize;
  D->Ctx.Done = FALSE;
  D->Token.TransactionStatus = EFI_NOT_READY;

  Status = D->BlockIo2->WriteBlocksEx(D->BlockIo2, D->BlockIo->Media->MediaId, Lba, &D->Token, BufferSize, Buffer);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  D->InFlight = TRUE;
  D->InFlightBytes = (UINT64)BufferSize;
  D->InFlightStartBytes = StartBytes;
  D->SubmittedWrites++;
  if (D->SubmittedWrites == 1u)
    Print(L"ASYNC_WRITE_SUBMITTED first_bytes=%u\n", (UINT32)BufferSize);
  if (Udp4 != NULL)
  {
    (VOID) Udp4->Poll(Udp4);
  }
  return EFI_SUCCESS;
}

STATIC VOID NetCloneStoreU32Be(OUT UINT8 *Dst, IN UINT32 V)
{
  Dst[0] = (UINT8)((V >> 24) & 0xFF);
  Dst[1] = (UINT8)((V >> 16) & 0xFF);
  Dst[2] = (UINT8)((V >> 8) & 0xFF);
  Dst[3] = (UINT8)(V & 0xFF);
}

STATIC VOID NetCloneStoreU64Be(OUT UINT8 *Dst, IN UINT64 V)
{
  Dst[0] = (UINT8)((V >> 56) & 0xFF);
  Dst[1] = (UINT8)((V >> 48) & 0xFF);
  Dst[2] = (UINT8)((V >> 40) & 0xFF);
  Dst[3] = (UINT8)((V >> 32) & 0xFF);
  Dst[4] = (UINT8)((V >> 24) & 0xFF);
  Dst[5] = (UINT8)((V >> 16) & 0xFF);
  Dst[6] = (UINT8)((V >> 8) & 0xFF);
  Dst[7] = (UINT8)(V & 0xFF);
}

STATIC UINT64 NetCloneGetTimeUs(VOID)
{
  // High-resolution monotonic timer.
  // We avoid TimerLib (not always available for UEFI_APPLICATION) and avoid RuntimeServices GetTime()
  // (often 1-second granularity) by calibrating TSC ticks/us using Stall().
  STATIC UINT64 TscTicksPerUs = 0;

  if (TscTicksPerUs == 0)
  {
    UINT64 T0;
    UINT64 T1;
    UINT64 Delta;

    // Calibrate over 100ms.
    T0 = AsmReadTsc();
    gBS->Stall(100000);
    T1 = AsmReadTsc();
    Delta = (T1 >= T0) ? (T1 - T0) : 0;

    TscTicksPerUs = Delta / 100000ull;
    if (TscTicksPerUs == 0)
    {
      TscTicksPerUs = 1;
    }
  }

  return AsmReadTsc() / TscTicksPerUs;
}

STATIC VOID NetCloneConnectAllBlockIo(VOID)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;

  Handles = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status) || Handles == NULL)
  {
    return;
  }
  for (Index = 0; Index < HandleCount; Index++)
  {
    (VOID) gBS->ConnectController(Handles[Index], NULL, NULL, TRUE);
  }
  FreePool(Handles);
}

STATIC VOID NetCloneTryLoadFileSystemDriver(IN EFI_HANDLE ImageHandle)
{
  EFI_STATUS Status;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_DEVICE_PATH_PROTOCOL *Dp;
  EFI_HANDLE DriverImage;
  UINTN ExitDataSize;
  CHAR16 *ExitData;

  Loaded = NULL;
  Status = gBS->HandleProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR(Status) || Loaded == NULL)
  {
    return;
  }

  Dp = FileDevicePath(Loaded->DeviceHandle, NETCLONE_FS_DRIVER_PATH);
  if (Dp == NULL)
  {
    return;
  }

  DriverImage = NULL;
  ExitDataSize = 0;
  ExitData = NULL;

  Status = gBS->LoadImage(FALSE, ImageHandle, Dp, NULL, 0, &DriverImage);
  FreePool(Dp);
  if (EFI_ERROR(Status))
  {
    // Not present is common; remain silent.
    return;
  }

  Status = gBS->StartImage(DriverImage, &ExitDataSize, &ExitData);
  if (EFI_ERROR(Status))
  {
    Print(L"FS driver start failed: %r\n", Status);
  }
  else
  {
    Print(L"FS driver loaded: %s\n", NETCLONE_FS_DRIVER_PATH);
    // After loading a filesystem driver, reconnect block devices so it can bind.
    NetCloneConnectAllBlockIo();
  }

  if (ExitData != NULL)
  {
    FreePool(ExitData);
  }
}

// STATIC EFI_STATUS NetCloneUdp4SendPacket(
//     IN EFI_UDP4_PROTOCOL *Udp4,
//     IN EFI_EVENT TxEvent,
//     IN OUT NETCLONE_TX_CONTEXT *TxCtx,
//     IN OUT UINT64 *InOutSeq,
//     IN CONST VOID *Payload,
//     IN UINT32 PayloadSize)
// {
//   EFI_STATUS Status;
//   EFI_UDP4_COMPLETION_TOKEN TxToken;
//   EFI_UDP4_TRANSMIT_DATA *TxData;
//   UINT8 Header[NETCLONE_HEADER_SIZE];
//   UINTN PacketSize;
//   EFI_UDP4_SESSION_DATA SessionData;

//   // Header-only markers encode an out-of-range payload size in the header.
//   BOOLEAN IsMagic = (PayloadSize > NETCLONE_MAX_PAYLOAD);

//   if ((Udp4 == NULL) || (TxEvent == NULL) || (TxCtx == NULL) || (InOutSeq == NULL))
//   {
//     return EFI_INVALID_PARAMETER;
//   }

//   // Compute actual transmit size.
//   // If this is a marker packet, we transmit header-only (12 bytes) and encode the marker value in the header size field.
//   if (IsMagic)
//   {
//     PacketSize = NETCLONE_HEADER_SIZE;
//   }
//   else
//   {
//     PacketSize = NETCLONE_HEADER_SIZE + (UINTN)PayloadSize;
//   }

//   // Build header on stack.
//   NetCloneStoreU64Be(Header, *InOutSeq);
//   NetCloneStoreU32Be(Header + 8, PayloadSize);

//   // Use a stack TX data buffer sized for up to 2 fragments.
//   // NOTE: EFI_UDP4_TRANSMIT_DATA is defined with FragmentTable[1] (variable length),
//   // so we must reserve extra bytes if we want FragmentCount=2.
//   UINT8 TxDataRaw[sizeof(EFI_UDP4_TRANSMIT_DATA) + sizeof(EFI_UDP4_FRAGMENT_DATA)];
//   ZeroMem(TxDataRaw, sizeof(TxDataRaw));
//   TxData = (EFI_UDP4_TRANSMIT_DATA *)TxDataRaw;

//   ZeroMem(&SessionData, sizeof(SessionData));
//   SessionData.SourcePort = 0;
//   SessionData.DestinationPort = NETCLONE_UDP_PORT;
//   CopyMem(&SessionData.DestinationAddress, &mMulticastIp, sizeof(EFI_IPv4_ADDRESS));

//   TxData->UdpSessionData = &SessionData;
//   TxData->DataLength = (UINT32)PacketSize;
//   TxData->FragmentCount = 1;
//   TxData->FragmentTable[0].FragmentBuffer = Header;
//   TxData->FragmentTable[0].FragmentLength = NETCLONE_HEADER_SIZE;
//   if (!IsMagic && (PayloadSize != 0) && (Payload != NULL))
//   {
//     TxData->FragmentCount = 2;
//     TxData->FragmentTable[1].FragmentBuffer = (VOID *)Payload;
//     TxData->FragmentTable[1].FragmentLength = PayloadSize;
//   }

//   ZeroMem(&TxToken, sizeof(TxToken));
//   ZeroMem(TxCtx, sizeof(*TxCtx));
//   TxToken.Event = TxEvent;
//   TxToken.Packet.TxData = TxData;
//   TxCtx->Done = FALSE;
//   TxCtx->Token = &TxToken;

//   TxToken.Status = EFI_NOT_READY;

//   Status = Udp4->Transmit(Udp4, &TxToken);
//   if (EFI_ERROR(Status))
//   {
//     return Status;
//   }

//   // Many UEFI UDP4 implementations require Poll() to make forward progress, but a fixed 1ms stall
//   // here artificially limits throughput. Use a short stall to reduce latency while still yielding.
//   while (!TxCtx->Done)
//   {
//     (VOID) Udp4->Poll(Udp4);
//     // gBS->Stall(10);
//     CpuPause();
//     if (TxToken.Status != EFI_NOT_READY)
//     {
//       break;
//     }
//   }

//   Status = TxToken.Status;
//   if (!EFI_ERROR(Status))
//   {
//     if (gServerStats != NULL && gServerStats->McastSending && !IsMagic)
//     {
//       gServerStats->McastPacketsSent++;
//       gServerStats->McastBytesSent += (UINT64)PayloadSize;
//     }
//     (*InOutSeq)++;
//   }
//   return Status;
// }

// החלף את הפונקציה הקיימת בקוד הזה:

/* Prevent unbounded firmware UDP4 transmit waits. Tokens must be retired
 * before any memory or event referenced by the TX operation goes away. */
#define NC_STREAM_TX_TIMEOUT_US 3000000ull
#define NC_STREAM_TX_ATTEMPTS 3u
#define NC_TX_DRAIN_TIMEOUT_US 500000ull

STATIC EFI_STATUS NetCloneUdp4CancelAndDrain(
    IN EFI_UDP4_PROTOCOL *Udp4, IN OUT EFI_UDP4_COMPLETION_TOKEN *Token)
{
  UINT64 Start;
  if (Udp4 == NULL || Token == NULL) return EFI_INVALID_PARAMETER;
  if (Token->Status != EFI_NOT_READY) return Token->Status;
  (VOID) Udp4->Cancel(Udp4, Token);
  Start = NetCloneGetTimeUs();
  while (Token->Status == EFI_NOT_READY &&
         NetCloneGetTimeUs() - Start < NC_TX_DRAIN_TIMEOUT_US)
  {
    (VOID) Udp4->Poll(Udp4);
    gBS->Stall(25u);
  }
  if (Token->Status != EFI_NOT_READY) return Token->Status;
  Print(L"UDP_TX_DRAIN: Cancel unacknowledged; resetting UDP child.\n");
  (VOID) Udp4->Configure(Udp4, NULL);
  Start = NetCloneGetTimeUs();
  while (Token->Status == EFI_NOT_READY &&
         NetCloneGetTimeUs() - Start < NC_TX_DRAIN_TIMEOUT_US)
  {
    (VOID) Udp4->Poll(Udp4);
    gBS->Stall(25u);
  }
  if (Token->Status == EFI_NOT_READY)
  {
    /* Firmware still owns the stack-based token/packet buffers. Returning
     * would be a use-after-return/DMA-lifetime violation. Fail stopped. */
    Print(L"FATAL_UDP_FIRMWARE: pending TX token survives cancel and reset.\n");
    Print(L"Power-cycle this station. No completion or reboot authorization.\n");
    for (;;) gBS->Stall(1000000u);
  }
  return Token->Status;
}

#include "NetCloneUdpTxPipeline.h"

STATIC BOOLEAN NcRepairPipeAvailable(EFI_UDP4_PROTOCOL *Udp4)
{
  return (BOOLEAN)(gNcActiveTxPipe!=NULL && gNcActiveTxPipe->Udp4==Udp4);
}
STATIC EFI_STATUS NcRepairPipeTry(EFI_UDP4_PROTOCOL *Udp4,UINT64 Seq,CONST UINT8 *Packet,UINT32 Len,EFI_IPv4_ADDRESS Dst)
{
  if(!NcRepairPipeAvailable(Udp4))return EFI_NOT_READY;
  return NcTxPipeTryRepair(gNcActiveTxPipe,Seq,Packet,Len,Dst);
}
STATIC EFI_STATUS NcRepairPipeReap(VOID)
{
  return gNcActiveTxPipe!=NULL?NcTxPipePump(gNcActiveTxPipe):EFI_SUCCESS;
}

/* Bounded control/boot-plane servicing even when data TX queue is full.
 * The backing stack context lives until the pipeline is fully drained. */
typedef struct {
  EFI_UDP4_PROTOCOL *Udp4;
  NETCLONE_CTRL_SOCKET *Ctrl;
  NETCLONE_RETX_CACHE *Cache;
  NETCLONE_SERVER_STATS *Stats;
} NC_TX_PIPE_SERVICE_CONTEXT;
STATIC VOID NcTxPipeServeControl(VOID *Opaque)
{
  NC_TX_PIPE_SERVICE_CONTEXT *C=(NC_TX_PIPE_SERVICE_CONTEXT *)Opaque;
  if(C==NULL)return;
  NetCloneServerPumpBootDuringSend();
  NetCloneServerServeNacks(C->Udp4,C->Ctrl,C->Cache,C->Stats);
}
/* Independently drive catchup even when every receiver has lost the
 * complete suffix. The head marker only announces already-issued records.
 * A bounded seed supplies real cached data if the marker/bitmap is lost.
 * Nothing here advances a forward sequence or a disk commit counter. */
typedef struct {
  UINT64 LastHeadUs,LastSeedUs,LastUnicastUs,LastGrantUs;
  UINT64 Heads,Seeds,Unicasts;
} NC_RECOVERY_STATE;
STATIC VOID NcRecoveryOldest(NETCLONE_SERVER_STATS *S,UINT64 Head,
    BOOLEAN Final,UINT64 *Expected,UINT64 *Bytes,UINT32 *Key,UINT32 *Unfinished,
    BOOLEAN *HasReport,UINT32 *ForwardMs)
{
  UINTN I,J;
  if(ForwardMs!=NULL)*ForwardMs=0u;
  *Expected=Head;*Bytes=~0ull;*Key=0u;*Unfinished=0u;*HasReport=FALSE;
  for(I=0u;I<S->AuthorizedCount;I++)
  {
    UINT32 K=S->AuthorizedClientKeys[I];
    UINT64 E=0ull,B=0ull;
    UINT32 LastForwardMs=0u;
    BOOLEAN Found=FALSE,Done=FALSE;
    for(J=0u;J<NC_GOV_MAX_PEERS;J++)
    {
      NC_GOV_PEER *P=&S->Governor.Peers[J];
      if(P->InUse && P->Key==K && P->HasReport)
      {
        Found=TRUE;E=P->ExpectedSeq;
        LastForwardMs=P->LastForwardMs;
        if(P->HasWriteProgress)B=P->CommittedBytes;
        Done=(BOOLEAN)(Final && P->HasWriteProgress &&
             NcProgressIsFlushed(B,S->FleetImageBytes,P->ProgressFlags));
        break;
      }
    }
    if(Done)continue;
    (*Unfinished)++;
    if(B<*Bytes)*Bytes=B;
    if(*Key==0u || E<*Expected)
    {
      *Expected=E;*Key=K;*HasReport=Found;
      if(ForwardMs!=NULL)*ForwardMs=LastForwardMs;
    }
  }
  if(*Bytes==~0ull)*Bytes=0ull;
}
STATIC VOID NcRecoveryDrive(NC_TX_PIPE_SERVICE_CONTEXT *C,NC_RECOVERY_STATE *R,
     UINT64 Head,UINT64 Expected,UINT32 Key,BOOLEAN HasReport,
     BOOLEAN DeferSpeculation)
{
  UINT64 Now=NetCloneGetTimeUs();
  UINT32 I,Count;
  UINT8 Marker[NETCLONE_HEADER_SIZE];
  EFI_IPv4_ADDRESS Ip;
  if(Key==0u || Expected>=Head || gNcBatchRepair==NULL)return;
  Ip.Addr[0]=(UINT8)(Key>>24);Ip.Addr[1]=(UINT8)(Key>>16);
  Ip.Addr[2]=(UINT8)(Key>>8);Ip.Addr[3]=(UINT8)Key;
  /* If the first grant/length was lost, repeat only to the frozen member
   * which has never reported real-stream progress. No late admission. */
  if(!HasReport && (R->LastGrantUs==0ull || Now-R->LastGrantUs>=1000000ull))
  {
    R->LastGrantUs=Now;
    NetCloneStoreU64Be(Marker,C->Stats->FleetImageBytes);
    NetCloneStoreU32Be(Marker+8,NC_STREAM_GRANT_MARKER);
    (VOID)NetCloneUdp4SendBlockingFrom(C->Udp4,NETCLONE_UDP_PORT,Ip,
                         NETCLONE_UDP_PORT,Marker,sizeof(Marker));
    NetCloneStoreU32Be(Marker+8,NC_STREAM_LENGTH_MARKER);
    (VOID)NetCloneUdp4SendBlockingFrom(C->Udp4,NETCLONE_UDP_PORT,Ip,
                         NETCLONE_UDP_PORT,Marker,sizeof(Marker));
  }
  if(R->LastHeadUs==0ull || Now-R->LastHeadUs>=NC_RECOVERY_HEAD_INTERVAL_US)
  {
    R->LastHeadUs=Now;
    NetCloneStoreU64Be(Marker,Head);
    NetCloneStoreU32Be(Marker+8,NC_STREAM_HEAD_MARKER);
    if(!EFI_ERROR(NetCloneUdp4SendBlockingFrom(C->Udp4,NETCLONE_UDP_PORT,
        NetCloneStreamDestination(),NETCLONE_UDP_PORT,Marker,sizeof(Marker))))R->Heads++;
  }
  /* Only speculative payload is delayed. The caller still pumps explicit
   * repairs, completions and feedback on every iteration of the hold. */
  if(DeferSpeculation)return;
  if(gNcBatchRepair->Count==0u && gNcBatchRepair->InFlight==0u &&
     (R->LastSeedUs==0ull || Now-R->LastSeedUs>=NC_RECOVERY_SEED_INTERVAL_US))
  {
    R->LastSeedUs=Now;
    Count=NcRecoverySpan(Expected,Head);
    for(I=0u;I<Count;I++)
    {
      UINT64 Want=Expected+(UINT64)I;
      UINTN Slot=(UINTN)Want&(C->Cache->Slots-1u);
      if(C->Cache->Valid[Slot] && C->Cache->Seq[Slot]==Want &&
         NcBatchOffer(gNcBatchRepair,Want,Key,(UINT32)(Now/1000ull))==1)
        R->Seeds++;
    }
  }
  /* A periodic unicast of the oldest record also repairs a receiver
   * that cannot currently hear multicast. It never assumes success. */
  if(R->LastUnicastUs==0ull || Now-R->LastUnicastUs>=1000000ull)
  {
    UINTN Slot=(UINTN)Expected&(C->Cache->Slots-1u);
    R->LastUnicastUs=Now;
    if(C->Cache->Valid[Slot] && C->Cache->Seq[Slot]==Expected &&
       C->Cache->Lens[Slot]>=NETCLONE_HEADER_SIZE &&
       C->Cache->Lens[Slot]<=NETCLONE_PACKET_MAX &&
       !EFI_ERROR(NetCloneUdp4SendBlockingFrom(C->Udp4,NETCLONE_UDP_PORT,Ip,
             NETCLONE_UDP_PORT,C->Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX,
             C->Cache->Lens[Slot])))
    {
      R->Unicasts++;
      if(NcBatchDataRecord(C->Cache->Packets+Slot*(UINTN)NETCLONE_PACKET_MAX))
        C->Stats->JobDataRepairs++;
    }
  }
}
STATIC VOID NcReplayAccountHold(NETCLONE_SERVER_STATS *Stats,
    UINT64 StartUs,UINT64 Seeds)
{
  UINT64 Elapsed;
  if(StartUs==0ull)return;
  Elapsed=NetCloneGetTimeUs()-StartUs;
  Stats->ReplayHoldUs+=Elapsed;
  if(Elapsed>Stats->ReplayPeakUs)Stats->ReplayPeakUs=Elapsed;
  Stats->ReplaySeedsQueued+=Seeds;
}
/* Do not evict a receiver's oldest needed sequence from the rolling
 * retransmission cache. The server keeps servicing feedback + NACKs while
 * forward data is held. This guards the 27-client multicast fleet.
 * 120 seconds without recovery fails closed rather than looping 20 hours. */
STATIC EFI_STATUS NcTxPipeGuardReplay(
    NC_TX_PIPE_SERVICE_CONTEXT *C,UINT64 NextSeq)
{
  UINT64 LastProgressUs=0ull,LastWorstExpected=0ull,LastWorstBytes=0ull,HoldStartUs=0ull;
  NC_RECOVERY_STATE Recovery;
  BOOLEAN EarlyHold=FALSE;
  if(C==NULL || C->Cache==NULL || C->Stats==NULL ||
     !C->Stats->McastSending ||
     (NextSeq % NC_REPLAY_CHECK_INTERVAL)!=0ull)
    return EFI_SUCCESS;
  ZeroMem(&Recovery,sizeof(Recovery));
  if(C->Cache->Slots<=NC_REPLAY_RESERVE_SLOTS)
    return EFI_OUT_OF_RESOURCES;
  for(;;)
  {
    UINTN I,J;
    UINT32 Lagging=0u,RecoveryKey,Unfinished,ForwardMs;
    BOOLEAN DeferSpeculation;
    BOOLEAN EarlyLagging=FALSE;
    UINT64 WorstExpected=NextSeq,RecoveryExpected,WorstBytes;
    BOOLEAN HasReport;
    for(I=0u;I<C->Stats->AuthorizedCount;I++)
    {
      UINT32 Key=C->Stats->AuthorizedClientKeys[I];
      UINT64 Expected=0ull;
      UINT32 ReceiverSlots=8192u;
      for(J=0u;J<NC_GOV_MAX_PEERS;J++)
      {
        NC_GOV_PEER *P=&C->Stats->Governor.Peers[J];
        if(P->InUse && P->Key==Key && P->HasReport)
        {
          Expected=P->ExpectedSeq;
          if(P->RxWindowSlots!=0u)ReceiverSlots=P->RxWindowSlots;
          {
            UINT32 NowMs=(UINT32)(NetCloneGetTimeUs()/1000ull);
            if((UINT32)(NowMs-P->LastReportMs)<2500u &&
               NcReplayEarlyHold(NextSeq,Expected,
                                (UINT32)(NowMs-P->LastForwardMs),EarlyHold))
              EarlyLagging=TRUE;
          }
          break;
        }
      }
      if(Expected<WorstExpected)WorstExpected=Expected;
      if(NcReplayUnsafe(NextSeq,Expected,
                        NcReplayEffectiveSlots((UINT32)C->Cache->Slots,ReceiverSlots),
                        NC_REPLAY_RESERVE_SLOTS) ||
         NcReplayNeedsCatchup(NextSeq,Expected,
                        NcReplayEffectiveSlots((UINT32)C->Cache->Slots,ReceiverSlots),
                        NC_REPLAY_RESERVE_SLOTS,LastProgressUs!=0ull))
        Lagging++;
    }
    if(EarlyLagging && !EarlyHold)
      Print(L"REPLAY_EARLY_STALL_HOLD next=%lu slowest=%lu\n",NextSeq,WorstExpected);
    EarlyHold=EarlyLagging;
    if(Lagging==0u && !EarlyHold)
    {
      if(gNcBatchRepair!=NULL)NcBatchRecoveryClear(gNcBatchRepair);
      if(HoldStartUs!=0ull)NcReplayAccountHold(C->Stats,HoldStartUs,Recovery.Seeds);
      return EFI_SUCCESS;
    }
    NcRecoveryOldest(C->Stats,NextSeq,FALSE,&RecoveryExpected,&WorstBytes,
                     &RecoveryKey,&Unfinished,&HasReport,&ForwardMs);
    DeferSpeculation=(BOOLEAN)NcReplaySeedGrace(HasReport,RecoveryExpected,
        (UINT32)(NetCloneGetTimeUs()/1000ull),ForwardMs);
    if(HoldStartUs==0ull)
    {
      HoldStartUs=NetCloneGetTimeUs();
      C->Stats->ReplayHoldCount++;
      if(DeferSpeculation)C->Stats->ReplayGraceEntries++;
    }
    if(gNcBatchRepair!=NULL)NcBatchRecoverySet(gNcBatchRepair,RecoveryExpected);
    /* Watchdog measures NO PROGRESS, not total time in protective hold:
     * a fleet recovering slowly must never be aborted while its oldest
     * missing sequence is still advancing toward safety. */
    if(LastProgressUs==0ull || NcRecoveryMeaningful(WorstExpected,LastWorstExpected,WorstBytes,LastWorstBytes))
    {
      LastWorstExpected=WorstExpected;
      LastWorstBytes=WorstBytes;
      LastProgressUs=NetCloneGetTimeUs();
    }
    if(NetCloneGetTimeUs()-LastProgressUs>=NC_REPLAY_WATCHDOG_US)
    {
      NcReplayAccountHold(C->Stats,HoldStartUs,Recovery.Seeds);
      Print(L"REPLAY_WINDOW_ABORT next=%lu slowest=%lu lagging=%u cacheSlots=%u\n",
            NextSeq,WorstExpected,Lagging,(UINT32)C->Cache->Slots);
      return EFI_TIMEOUT;
    }
    /* Bound text output across consecutive short holds. Always record
     * the first entry and continue the original cadence on long holds. */
    if(C->Stats->ReplayNoticeUs==0ull ||
       NetCloneGetTimeUs()-C->Stats->ReplayNoticeUs>=5000000ull)
    {
      C->Stats->ReplayNoticeUs=NetCloneGetTimeUs();
      Print(L"REPLAY_WINDOW_HOLD next=%lu slowest=%lu lagging=%u cacheSlots=%u\n",
            NextSeq,WorstExpected,Lagging,(UINT32)C->Cache->Slots);
      Print(L"REPLAY_ACTIVE_RECOVERY heads=%lu seeded=%lu unicast=%lu pending=%u\n",
            Recovery.Heads,Recovery.Seeds,Recovery.Unicasts,
            gNcBatchRepair!=NULL?gNcBatchRepair->Count:0u);
      if(gNcBatchRepair!=NULL)
        Print(L"REPLAY_REPAIR_CREDIT floor=%lu credit=%u deferred=%lu pruned=%lu\n",
              gNcBatchRepair->RecoveryFloor,NC_BATCH_RECOVERY_CREDIT,
              gNcBatchRepair->RecoveryDeferred,gNcBatchRepair->RecoveryPruned);
    }
    NcRecoveryDrive(C,&Recovery,NextSeq,RecoveryExpected,RecoveryKey,HasReport,DeferSpeculation);
    NetCloneServerServeNacks(C->Udp4,C->Ctrl,C->Cache,C->Stats);
    (VOID)C->Udp4->Poll(C->Udp4);
    {
      EFI_STATUS Reap=NcRepairPipeReap();
      if(EFI_ERROR(Reap))
      {
        NcReplayAccountHold(C->Stats,HoldStartUs,Recovery.Seeds);
        return Reap;
      }
    }
    if(gNcBatchRepair==NULL || (gNcBatchRepair->Count==0u && gNcBatchRepair->InFlight==0u))gBS->Stall(100u);
  }
}

STATIC EFI_STATUS NetCloneUdp4SendPacket(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN EFI_EVENT TxEvent,
    IN OUT NETCLONE_TX_CONTEXT *TxCtx,
    IN OUT UINT64 *InOutSeq,
    IN CONST VOID *Payload,
    IN UINT32 PayloadSize)
{
  EFI_STATUS Status;
  EFI_UDP4_COMPLETION_TOKEN Token;
  EFI_UDP4_TRANSMIT_DATA *TxData;
  UINT8 Header[NETCLONE_HEADER_SIZE];
  UINT8 Raw[sizeof(EFI_UDP4_TRANSMIT_DATA) + sizeof(EFI_UDP4_FRAGMENT_DATA)];
  EFI_UDP4_SESSION_DATA Session;
  UINTN Attempt;
  UINTN PacketSize;
  BOOLEAN Magic = (BOOLEAN)(PayloadSize == NETCLONE_CALIB_MAGIC_SIZE ||
                             PayloadSize == NETCLONE_BENCH_MAGIC_SIZE ||
                             PayloadSize == NC_STREAM_ZERO_1M_MARKER);
  if (Udp4 == NULL || TxEvent == NULL || TxCtx == NULL || InOutSeq == NULL)
    return EFI_INVALID_PARAMETER;
  if(*InOutSeq==0ull && gServerStats!=NULL && gServerStats->McastSending &&
     !gServerStats->JobFirstSendUs && PayloadSize!=0u)
    gServerStats->JobFirstSendUs=NetCloneGetTimeUs();
  if(gNcActiveTxPipe!=NULL)
  {
    return NcTxPipeSubmit(gNcActiveTxPipe,InOutSeq,Payload,PayloadSize);
  }
  if (!Magic && (PayloadSize > NETCLONE_MAX_PAYLOAD ||
                 (PayloadSize != 0u && Payload == NULL)))
    return EFI_INVALID_PARAMETER;
  PacketSize = NETCLONE_HEADER_SIZE + (Magic ? 0u : (UINTN)PayloadSize);
  NetCloneStoreU64Be(Header, *InOutSeq);
  NetCloneStoreU32Be(Header + 8u, PayloadSize);
  ZeroMem(&Session, sizeof(Session));
  Session.SourcePort = NETCLONE_UDP_PORT;
  Session.DestinationPort = NETCLONE_UDP_PORT;
  Session.DestinationAddress = NetCloneStreamDestination();
  ZeroMem(Raw, sizeof(Raw));
  TxData = (EFI_UDP4_TRANSMIT_DATA *)Raw;
  TxData->UdpSessionData = &Session;
  TxData->DataLength = (UINT32)PacketSize;
  TxData->FragmentCount = 1u;
  TxData->FragmentTable[0].FragmentBuffer = Header;
  TxData->FragmentTable[0].FragmentLength = NETCLONE_HEADER_SIZE;
  if (!Magic && PayloadSize != 0u)
  {
    TxData->FragmentCount = 2u;
    TxData->FragmentTable[1].FragmentBuffer = (VOID *)Payload;
    TxData->FragmentTable[1].FragmentLength = PayloadSize;
  }
  for (Attempt = 0u; Attempt < NC_STREAM_TX_ATTEMPTS; Attempt++)
  {
    UINT64 BeginUs,SubmitStartUs;
    UINTN Spin = 0u;
    EFI_STATUS PollStatus = EFI_NOT_READY;
    ZeroMem(&Token, sizeof(Token));
    ZeroMem(TxCtx, sizeof(*TxCtx));
    Token.Event = TxEvent;
    Token.Packet.TxData = TxData;
    Token.Status = EFI_NOT_READY;
    TxCtx->Token = &Token;
    SubmitStartUs=NetCloneGetTimeUs();
    Status = Udp4->Transmit(Udp4, &Token);
    if (Status == EFI_NOT_READY)
    {
      if(gServerStats!=NULL && gServerStats->McastSending)
        gServerStats->HotpathTxNotReady++;
      gBS->Stall(500u); /* token never queued, safe to retry same sequence */
      continue;
    }
    if (EFI_ERROR(Status))
      return Status;
    BeginUs = NetCloneGetTimeUs();
    while (!TxCtx->Done && Token.Status == EFI_NOT_READY)
    {
      PollStatus = Udp4->Poll(Udp4);
      if (EFI_ERROR(PollStatus) && PollStatus != EFI_NOT_READY) break;
      if (NetCloneGetTimeUs() - BeginUs >= NC_STREAM_TX_TIMEOUT_US) break;
      if ((++Spin & 255u) == 0u)
      {
        NetCloneServerPumpBootDuringSend();
        gBS->Stall(1u);
      }
    }
    if (Token.Status == EFI_SUCCESS)
    {
      if(gServerStats!=NULL && gServerStats->McastSending && !Magic)
      {
        UINT64 Us=NetCloneGetTimeUs()-SubmitStartUs;
        gServerStats->HotpathTxCount++;
        gServerStats->HotpathTxWaitUs+=Us;
        if(Us>gServerStats->HotpathTxPeakUs) gServerStats->HotpathTxPeakUs=Us;
      }
      if (gServerStats != NULL && gServerStats->McastSending && !Magic)
      {
        gServerStats->McastPacketsSent++;
        gServerStats->McastBytesSent += (UINT64)PayloadSize;
      }
      (*InOutSeq)++;
      return EFI_SUCCESS;
    }
    if (Token.Status == EFI_NOT_READY)
    {
      Print(L"SERVER_TX_WATCHDOG seq=%lu try=%u poll=%r; cancel + replay\n",
            *InOutSeq, (UINT32)(Attempt + 1u), PollStatus);
      (VOID) NetCloneUdp4CancelAndDrain(Udp4, &Token);
      /* Reset on failed drain leaves the socket unconfigured. Fail closed. */
      if (PollStatus != EFI_NOT_READY && EFI_ERROR(PollStatus))
        return PollStatus;
      gBS->Stall(500u);
      continue;
    }
    Print(L"SERVER_TX_ERROR seq=%lu try=%u status=%r\n",
          *InOutSeq, (UINT32)(Attempt + 1u), Token.Status);
    if (Token.Status != EFI_ABORTED && Token.Status != EFI_TIMEOUT)
      return Token.Status;
    gBS->Stall(500u);
  }
  Print(L"SERVER_TX_RETRIES_EXHAUSTED seq=%lu; no EOF/success\n", *InOutSeq);
  return EFI_TIMEOUT;
}

// All parts of a raw image are counted without loading them into RAM.
// An unknown or incomplete multipart image is not assigned a fabricated
// percent; it is rejected before destructive multicast begins.
STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneGetFileSize(IN EFI_FILE_PROTOCOL *File, OUT UINT64 *OutSize);
STATIC EFI_STATUS NetCloneRawImageSize(IN EFI_FILE_PROTOCOL *Root,
                                      IN CONST CHAR16 *Path, OUT UINT64 *Total)
{
  UINTN Part;
  UINT64 Sum = 0;
  if (Root == NULL || Path == NULL || Total == NULL)
    return EFI_INVALID_PARAMETER;
  for (Part = 0; Part < 1000u; Part++)
  {
    EFI_FILE_PROTOCOL *File = NULL;
    CHAR16 *PartPath = NULL;
    EFI_STATUS Status = NetCloneMpBuildPartPath(Path, Part, &PartPath);
    if (EFI_ERROR(Status))
      return Status;
    Status = Root->Open(Root, &File, PartPath, EFI_FILE_MODE_READ, 0);
    FreePool(PartPath);
    if (Status == EFI_NOT_FOUND && Part != 0)
      break;
    if (EFI_ERROR(Status))
      return Status;
    {
      UINT64 Size = 0;
      Status = NetCloneGetFileSize(File, &Size);
      (VOID) File->Close(File);
      if (EFI_ERROR(Status))
        return Status;
      if (Size > (~(UINT64)0) - Sum)
        return EFI_BAD_BUFFER_SIZE;
      Sum += Size;
    }
  }
  if (Sum == 0 || Part >= 1000u)
    return EFI_COMPROMISED_DATA;
  *Total = Sum;
  return EFI_SUCCESS;
}



/* Fast metadata discovery; never claims full image verification. */
STATIC EFI_STATUS NetCloneProbeLogicalImage(IN EFI_FILE_PROTOCOL *Root,
     IN CONST CHAR16 *Path, OUT UINT64 *Bytes)
{
  NETCLONE_MP_READER Mp;
  NETCLONE_SPARSE_HEADER H;
  UINTN ReadSize = sizeof(H);
  EFI_STATUS Status;
  if (Root == NULL || Path == NULL || Bytes == NULL) return EFI_INVALID_PARAMETER;
  *Bytes = 0ull;
  ZeroMem(&Mp, sizeof(Mp));
  Status = NetCloneMpReaderInit(&Mp, Root, Path);
  if (EFI_ERROR(Status)) return Status;
  ZeroMem(&H, sizeof(H));
  Status = NetCloneMpReaderRead(&Mp, &ReadSize, &H);
  NetCloneMpReaderClose(&Mp);
  if (EFI_ERROR(Status)) return Status;
  if (ReadSize == sizeof(H) && NetCloneIsSparseMagic(H.Magic))
  {
    if (H.Version != NETCLONE_SPARSE_VERSION || H.DiskBytes == 0ull ||
        H.BlockSize == 0u || H.DiskBytes % (UINT64)H.BlockSize != 0ull)
      return EFI_COMPROMISED_DATA;
    *Bytes = H.DiskBytes;
    return EFI_SUCCESS;
  }
  return NetCloneRawImageSize(Root, Path, Bytes);
}

/* Show that a huge expanded sparse disk has not yet begun streaming.
 * The 64-MiB cadence avoids excessive console I/O. */
STATIC VOID NetCloneHashProgress(IN OUT NETCLONE_SERVER_STATS *Stats,
             IN UINT64 Hashed, IN OUT UINT64 *LastShown)
{
  UINT64 Cadence = (Stats == NULL) ? (1024ull * 1024ull * 1024ull) :
                                (64ull * 1024ull * 1024ull);
  if (LastShown == NULL || Hashed - *LastShown < Cadence)
    return;
  *LastShown = Hashed;
  if (Stats == NULL)
  {
    Print(L"IMAGE_PREFLIGHT_PROGRESS=%lu MiB (read-only)\n", Hashed >> 20);
    return;
  }
  Stats->PreflightHashedBytes = Hashed;
  Stats->ProgressRevision++;
  NetCloneServerMaybeRenderDashboard(Stats);
}

/* Hash the exact expanded disk bytes, never the compressed sparse container.
 * The preflight consumes a separate sequential pass before any data is sent.
 * A second SHA-256 is computed during send; a source modified between the
 * passes results in no EOF and therefore no success for any receiver. */
STATIC EFI_STATUS NetCloneHashExpandedImage(
    IN OUT NETCLONE_MP_READER *Mp, IN BOOLEAN Sparse,
    IN UINT64 ExpandedBytes, IN UINT32 SparseBlockBytes,
    OUT UINT8 Digest[NC_SHA256_BYTES], IN OUT NETCLONE_SERVER_STATS *Stats)
{
  EFI_STATUS Result;
  UINT8 *Scratch;
  UINT64 Done = 0ull;
  UINT64 Hashed = 0ull;
  UINT64 LastShown = 0ull;
  NC_SHA256_CONTEXT Ctx;
  if (Mp == NULL || Digest == NULL || ExpandedBytes == 0ull ||
      ExpandedBytes > NC_SHA256_MAX_INPUT_BYTES)
    return EFI_INVALID_PARAMETER;
  Scratch = AllocatePool(1024u * 1024u);
  if (Scratch == NULL)
    return EFI_OUT_OF_RESOURCES;
  NcSha256Init(&Ctx);
  Result = NetCloneMpReaderReset(Mp);
  if (EFI_ERROR(Result))
    goto HashExit;
  if (Sparse)
  {
    NETCLONE_SPARSE_HEADER H;
    UINTN Size = sizeof(H);
    Result = NetCloneMpReaderRead(Mp, &Size, &H);
    if (EFI_ERROR(Result) || Size != sizeof(H) || !NetCloneIsSparseMagic(H.Magic) ||
        H.Version != NETCLONE_SPARSE_VERSION || H.DiskBytes != ExpandedBytes ||
        H.BlockSize == 0u || H.BlockSize != SparseBlockBytes)
    {
      Print(L"SPARSE_SHA_DIAG header status=%r got=%u expected=%u "
             L"version=%u block=%u expanded=%lu target=%lu\n",
            Result,(UINT32)Size,(UINT32)sizeof(H),H.Version,H.BlockSize,
            H.DiskBytes,ExpandedBytes);
      Result = EFI_COMPROMISED_DATA;
      goto HashExit;
    }
    while (Done < ExpandedBytes)
    {
      NETCLONE_SPARSE_REC Rec;
      UINT64 Remaining;
      Size = sizeof(Rec);
      Result = NetCloneMpReaderRead(Mp, &Size, &Rec);
      if (EFI_ERROR(Result) || Size != sizeof(Rec) || Rec.Kind == NETCLONE_REC_EOF ||
          Rec.Length == 0u || Rec.Length > ExpandedBytes - Done ||
          Rec.Length % SparseBlockBytes != 0u)
      {
        Print(L"SPARSE_SHA_DIAG record done=%lu total=%lu size=%u "
               L"kind=%u len=%u status=%r\n",
              Done,ExpandedBytes,(UINT32)Size,Rec.Kind,Rec.Length,Result);
        Result = EFI_COMPROMISED_DATA;
        goto HashExit;
      }
      Remaining = Rec.Length;
      if (Rec.Kind == NETCLONE_REC_ZERO)
      {
        ZeroMem(Scratch, 1024u * 1024u);
        while (Remaining != 0ull)
        {
          UINTN Take = (Remaining > (1024u * 1024u)) ? (1024u * 1024u) : (UINTN)Remaining;
          NcSha256Update(&Ctx, Scratch, Take);
          NetCloneServerPumpBootDuringSend();
          Hashed += Take;
          NetCloneHashProgress(Stats, Hashed, &LastShown);
          Remaining -= Take;
        }
      }
      else if (Rec.Kind == NETCLONE_REC_DATA)
      {
        while (Remaining != 0ull)
        {
          UINTN Take = (Remaining > 1024u * 1024u) ? 1024u * 1024u : (UINTN)Remaining;
          UINTN Got = Take;
          Result = NetCloneMpReaderRead(Mp, &Got, Scratch);
          if (EFI_ERROR(Result) || Got != Take)
          {
            Print(L"SPARSE_SHA_DIAG payload done=%lu left=%lu got=%u "
                   L"expected=%u status=%r\n",
                  Done,Remaining,(UINT32)Got,(UINT32)Take,Result);
            Result = EFI_COMPROMISED_DATA;
            goto HashExit;
          }
          NcSha256Update(&Ctx, Scratch, Take);
          NetCloneServerPumpBootDuringSend();
          Hashed += Take;
          NetCloneHashProgress(Stats, Hashed, &LastShown);
          Remaining -= Take;
        }
      }
      else
      {
        Result = EFI_COMPROMISED_DATA;
        goto HashExit;
      }
      Done += Rec.Length;
    }
    {
      NETCLONE_SPARSE_REC Eof;
      Result=NetCloneReadSparseEof(Mp,Done,ExpandedBytes,&Eof);
      if(EFI_ERROR(Result))
      {
        Print(L"SPARSE_SHA_DIAG EOF verification rejected\n");
        goto HashExit;
      }
    }
  }
  else
  {
    while (Done < ExpandedBytes)
    {
      UINTN Take = (ExpandedBytes - Done > 1024u * 1024u) ?
                   1024u * 1024u : (UINTN)(ExpandedBytes - Done);
      UINTN Got = Take;
      Result = NetCloneMpReaderRead(Mp, &Got, Scratch);
      if (EFI_ERROR(Result) || Got != Take)
      {
        Result = EFI_COMPROMISED_DATA;
        goto HashExit;
      }
      NcSha256Update(&Ctx, Scratch, Take);
          NetCloneServerPumpBootDuringSend();
      Hashed += Take;
      NetCloneHashProgress(Stats, Hashed, &LastShown);
      Done += Take;
    }
  }
  NcSha256Final(&Ctx, Digest);
  Result = EFI_SUCCESS;
HashExit:
  FreePool(Scratch);
  return Result;
}

STATIC VOID NetClonePrintDigest(IN CONST UINT8 Digest[NC_SHA256_BYTES])
{
  STATIC CONST CHAR16 Hex[] = L"0123456789abcdef";
  CHAR16 Value[65];
  UINTN I;
  for (I = 0; I < 32u; I++)
  {
    Value[I * 2u] = Hex[Digest[I] >> 4u];
    Value[I * 2u + 1u] = Hex[Digest[I] & 15u];
  }
  Value[64] = 0;
  Print(L"IMAGE_EXPANDED_SHA256=%s\n", Value);
}


/* Transfer must remain repairable until every frozen READY receiver has
 * acknowledged an exact-length disk Flush, or until the hard repair limit.
 * No lease and no DHCP-only client may satisfy this completion predicate. */
STATIC BOOLEAN NetCloneCohortFullyFlushed(IN CONST NETCLONE_SERVER_STATS *S)
{
  UINTN I, J;
  if (S == NULL || S->AuthorizedCount == 0u || S->FleetImageBytes == 0ull)
    return FALSE;
  for (I = 0u; I < S->AuthorizedCount; I++)
  {
    BOOLEAN Done = FALSE;
    UINT32 Key = S->AuthorizedClientKeys[I];
    for (J = 0u; J < NC_GOV_MAX_PEERS; J++)
    {
      CONST NC_GOV_PEER *Peer = &S->Governor.Peers[J];
      if (Peer->InUse && Peer->Key == Key && Peer->HasWriteProgress &&
          NcProgressIsFlushed(Peer->CommittedBytes, S->FleetImageBytes,
                              Peer->ProgressFlags))
      {
        Done = TRUE;
        break;
      }
    }
    if (!Done) return FALSE;
  }
  return TRUE;
}

/* Exact wall-time attribution for voluntary pacing. Keep service
 * frequency and order identical to the certified 28-client implementation:
 * one NACK service, one UDP Poll, one Stall per 200us pacing quantum.
 * This is diagnostic only; it does not raise the transmission rate. */
STATIC VOID NcStreamMeasuredPace(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN NETCLONE_RETX_CACHE *Cache,
    IN OUT NETCLONE_SERVER_STATS *Stats,
    IN UINTN DelayUs,IN UINT64 GroupBeginUs)
{
  UINT64 WholeBegin=NetCloneGetTimeUs();
  UINT32 Remaining;
  if(Stats!=NULL)
    DelayUs=NcRepairJointBudget(&Stats->RepairPace,(UINT32)DelayUs,
                               Stats->McastLastDelayUs,Stats->McastLastBurst);
  Remaining=NcFastpathPaceRemainingUs((UINT32)DelayUs,WholeBegin-GroupBeginUs);
  if(Stats!=NULL) Stats->HotpathPaceUs+=(UINT64)DelayUs;
  while(Remaining!=0u)
  {
    UINTN Step;
    UINT64 Beg=NetCloneGetTimeUs();
    NetCloneServerServeNacks(Udp4,CtrlSock,Cache,Stats);
    if(Stats!=NULL) Stats->PaceControlUs+=NetCloneGetTimeUs()-Beg;
    Beg=NetCloneGetTimeUs();
    (VOID)Udp4->Poll(Udp4);
    if(Stats!=NULL) Stats->PacePollUs+=NetCloneGetTimeUs()-Beg;
    /* Control/firmware time is already elapsed time in this pacing
     * interval. Never stall a full DelayUs PLUS those calls. */
    Remaining=NcFastpathPaceRemainingUs((UINT32)DelayUs,
                                       NetCloneGetTimeUs()-GroupBeginUs);
    if(Remaining==0u)break;
    Step=Remaining>200u?200u:Remaining;
    Beg=NetCloneGetTimeUs();
    gBS->Stall(Step);
    if(Stats!=NULL) Stats->PaceStallUs+=NetCloneGetTimeUs()-Beg;
    Remaining=NcFastpathPaceRemainingUs((UINT32)DelayUs,
                                       NetCloneGetTimeUs()-GroupBeginUs);
  }
  if(Stats!=NULL) Stats->PaceActualUs+=NetCloneGetTimeUs()-WholeBegin;
}

/* Send-path body is intentionally unchanged; all RAW and sparse
 * pacing sites now share identical causal instrumentation. */
STATIC EFI_STATUS NetCloneSendImageFileMulticast(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN EFI_FILE_PROTOCOL *Root,
    IN CONST CHAR16 *Path,
    IN UINTN StallMicros,
    IN UINTN BurstSize,
    IN OUT NETCLONE_SERVER_STATS *Stats)
{
  EFI_STATUS Status;
  NETCLONE_MP_READER Mp;
  NETCLONE_SPARSE_HEADER Hdr;
  BOOLEAN IsSparse;
  EFI_EVENT TxEvent;
  NETCLONE_TX_CONTEXT TxCtx;
  UINT64 Seq;
  NC_TX_PIPE *TxPipe=NULL;
  NC_TX_PIPE_SERVICE_CONTEXT TxService;
  UINT64 PaceGroupBeginUs=NetCloneGetTimeUs();

  // --- שינוי: באפר ענק לקריאה (1MB) ---
  NETCLONE_BUFFER MegaBuf;
  NETCLONE_BUFFER ReadAheadBuf;
  NETCLONE_BUFFER ZeroBuf; // לפאקטים ריקים

  UINT64 SentBytes;
  UINT64 ReportAt;
  NETCLONE_RETX_CACHE Retx;
  BOOLEAN MarkedSending;
  UINT64 ExpandedImageBytes;
  UINT8 ExpandedDigest[NC_SHA256_BYTES];
  UINT8 TransmittedDigest[NC_SHA256_BYTES];
  NC_SHA256_CONTEXT TransmittedSha;

  // Adaptive pacing (prevents NACK storms when delay/burst are too aggressive).
  UINTN BaseDelayUs;
  UINTN BaseBurst;
  UINTN EffDelayUs;
  UINTN EffBurst;
  UINT64 LastNackRx;
  UINT64 LastNackMiss;
  UINT64 LastNackRetxFail;
  UINTN StableWindows;
  UINT64 PktCounter;

  if ((Udp4 == NULL) || (Root == NULL) || (Path == NULL))
    return EFI_INVALID_PARAMETER;

  ZeroMem(&Retx, sizeof(Retx));
  Status = NetCloneRetxCacheInit(&Retx);
  // Without a repair cache even one lost packet would make the transfer unsafe.
  if (EFI_ERROR(Status))
    return Status;

  ZeroMem(&Mp, sizeof(Mp));
  Status = NetCloneMpReaderInit(&Mp, Root, Path);
  if (EFI_ERROR(Status))
  {
    Print(L"Open failed: %r\n", Status);
    return Status;
  }

  // בדיקת Sparse Header (כמו בקוד המקורי)...
  ZeroMem(&Hdr, sizeof(Hdr));
  {
    UINTN ReadSize = sizeof(Hdr);
    Status = NetCloneMpReaderRead(&Mp, &ReadSize, &Hdr);
    if (EFI_ERROR(Status))
    {
      NetCloneMpReaderClose(&Mp);
      return Status;
    }
    IsSparse = (BOOLEAN)((ReadSize == sizeof(Hdr)) && NetCloneIsSparseMagic(Hdr.Magic));
  }
  // Preflight the expanded length independently of dashboard availability.
  // Never send an unauthenticated EOF-only stream without declaring its
  // exact logical byte count to receivers first.
  ExpandedImageBytes = 0ull;
  if (IsSparse)
  {
    if (Hdr.DiskBytes == 0ull || Hdr.BlockSize == 0u ||
        (Hdr.DiskBytes % (UINT64)Hdr.BlockSize) != 0ull)
      Status = EFI_COMPROMISED_DATA;
    else
      ExpandedImageBytes = Hdr.DiskBytes;
  }
  else
    Status = NetCloneRawImageSize(Root, Path, &ExpandedImageBytes);

  if (EFI_ERROR(Status) || ExpandedImageBytes == 0ull)
  {
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return EFI_ERROR(Status) ? Status : EFI_COMPROMISED_DATA;
  }
  if (Stats != NULL)
  {
    Stats->FleetImageBytes = ExpandedImageBytes;
    Stats->ProgressRevision++;
  }
  // Preflight both raw and sparse sources *before* announcing a length.
  // This is a content-integrity prerequisite, not sender authentication.
  if (Stats != NULL) { Stats->PreflightHashedBytes = 0ull; Stats->PreflightActive = (BOOLEAN)NcVerifyEnabled(gNcVerification); Stats->ProgressRevision++; }
  if (NcVerifyEnabled(gNcVerification))
  {
    /* QEMU VVFAT and some firmware FAT drivers can return a transient,
     * internally inconsistent sparse EOF during long sequential reads.
     * Retry the WHOLE source preflight from a freshly reopened reader,
     * never just the footer and never by accepting an invalid record.
     * Streaming performs an independent second SHA pass before EOF. */
    UINTN PreflightAttempt;
    for(PreflightAttempt=0u;PreflightAttempt<(IsSparse?2u:1u);PreflightAttempt++)
    {
      Status=NetCloneHashExpandedImage(&Mp,IsSparse,ExpandedImageBytes,
                                      IsSparse?Hdr.BlockSize:0u,ExpandedDigest,Stats);
      if(!EFI_ERROR(Status))break;
      if(!IsSparse || Status!=EFI_COMPROMISED_DATA || PreflightAttempt!=0u)
        break;
      Print(L"SPARSE_PREFLIGHT_REOPEN_RETRY: first full pass invalid; no data sent\\n");
      NetCloneServerPumpBootDuringSend();
      gBS->Stall(100000u);
    }
    if(!EFI_ERROR(Status) && PreflightAttempt>0u)
      Print(L"SPARSE_PREFLIGHT_RECHECK_SUCCESS: clean full pass; send-time SHA remains mandatory\\n");
  }
  else
  {
    Status = EFI_SUCCESS;
    Print(L"SERVER_FAST_NO_SHA: source preflight skipped\n");
  }
  if (Stats != NULL) { Stats->PreflightActive = FALSE; Stats->ProgressRevision++; }
  if (EFI_ERROR(Status))
  {
    if (Stats != NULL) UnicodeSPrint(Stats->UiEvent, sizeof(Stats->UiEvent), L"S source preflight FAILED %r", Status);
    Print(L"IMAGE_EXPANDED_SHA256_PREFLIGHT_FAILED: %r\n", Status);
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }
  if (NcVerifyEnabled(gNcVerification))
  {
    NetClonePrintDigest(ExpandedDigest);
    NcSha256Init(&TransmittedSha);
  }
  if (Stats != NULL)
    UnicodeSPrint(Stats->UiEvent, sizeof(Stats->UiEvent),
                   NcVerifyEnabled(gNcVerification) ? L"Source SHA256 OK; transmitting" :
                   L"FAST / SHA disabled; transmitting");
  Status = NetCloneMpReaderReset(&Mp);
  if (!EFI_ERROR(Status) && IsSparse)
  {
    NETCLONE_SPARSE_HEADER Again;
    UINTN HSize = sizeof(Again);
    Status = NetCloneMpReaderRead(&Mp, &HSize, &Again);
    if (!EFI_ERROR(Status) &&
        (HSize != sizeof(Again) || !NetCloneIsSparseMagic(Again.Magic) ||
         Again.DiskBytes != ExpandedImageBytes ||
         Again.BlockSize != Hdr.BlockSize ||
         Again.Version != NETCLONE_SPARSE_VERSION))
      Status = EFI_COMPROMISED_DATA;
  }
  if (EFI_ERROR(Status))
  {
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }

  TxEvent = NULL;
  ZeroMem(&TxCtx, sizeof(TxCtx));
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnTxComplete, (VOID *)&TxCtx, &TxEvent);
  if (EFI_ERROR(Status))
  {
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }

  ZeroMem(&MegaBuf, sizeof(MegaBuf));
  ZeroMem(&ReadAheadBuf, sizeof(ReadAheadBuf));
  ZeroMem(&ZeroBuf, sizeof(ZeroBuf));
  /* 8MiB is a source staging slab, not the 128MiB replay cache.
   * EFI memory pressure falls back to 4MiB then the proven 1MiB. */
  {
    STATIC CONST UINTN SlabSizes[] = {
      8u*1024u*1024u,4u*1024u*1024u,1024u*1024u
    };
    UINTN I;
    Status=EFI_OUT_OF_RESOURCES;
    for(I=0u;I<sizeof(SlabSizes)/sizeof(SlabSizes[0]);I++)
    {
      Status=NetCloneAllocAlignedPages(SlabSizes[I],1,&MegaBuf);
      if(!EFI_ERROR(Status)) break;
    }
  }
  if (EFI_ERROR(Status))
  {
    gBS->CloseEvent(TxEvent);
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }
  if(!IsSparse)
  {
    /* Optional second source buffer; inability to allocate it MUST NOT
     * disable the safe one-buffer stream or invent an uninitialized read. */
    Status=NetCloneAllocAlignedPages(MegaBuf.Size,1,&ReadAheadBuf);
    if(EFI_ERROR(Status))
      ZeroMem(&ReadAheadBuf,sizeof(ReadAheadBuf));
  }
  Print(L"SOURCE_RAM_STAGING slabMiB=%u dualBuffer=%u\n",
        (UINT32)(MegaBuf.Size>>20),(UINT32)(ReadAheadBuf.Aligned!=NULL));

  Status = NetCloneAllocAlignedPages(NETCLONE_SEND_CHUNK_BYTES, 1, &ZeroBuf);
  if (EFI_ERROR(Status))
  {
    NetCloneFreeBuffer(&MegaBuf);
    NetCloneFreeBuffer(&ReadAheadBuf);
    gBS->CloseEvent(TxEvent);
    NetCloneMpReaderClose(&Mp);
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }
  ZeroMem(ZeroBuf.Aligned, ZeroBuf.Size);

  Seq = 0;
  SentBytes = 0;
  ReportAt = 256ull * 1024ull * 1024ull;

  MarkedSending = FALSE;

  // Start at 1ms/4 packets; adjust toward the receiver's demonstrated
  // capacity. Never interpret absence of NACKs as proof of low congestion.
  BaseDelayUs = (StallMicros < 5u) ? 5u : StallMicros;
  BaseBurst = (BurstSize < 4u) ? 4u : BurstSize;
  EffDelayUs = BaseDelayUs;
  EffBurst = BaseBurst;
  // Hard safety clamps.
  if (EffBurst < 4u)
  {
    EffBurst = 4u;
  }
  // Keep burst small; larger bursts quickly become "too aggressive" on real firmware.
  if (EffBurst > 16u)
  {
    EffBurst = 16u;
  }
  if (EffDelayUs > 20000u)
  {
    EffDelayUs = 20000u;
  }
  LastNackRx = (Stats != NULL) ? Stats->NackRx : 0;
  LastNackMiss = (Stats != NULL) ? Stats->NackCacheMiss : 0;
  LastNackRetxFail = (Stats != NULL) ? Stats->NackRetxFail : 0;
  StableWindows = 0;
  PktCounter = 0;
  PaceGroupBeginUs=NetCloneGetTimeUs();

  if (Stats != NULL)
  {
    // Show the effective (clamped) values immediately; otherwise the dashboard may show the raw args.
    Stats->McastLastDelayUs = (UINT32)EffDelayUs;
    Stats->McastLastBurst = (UINT32)EffBurst;
    if(gNcGui.Enabled) NetCloneServerMaybeRenderDashboard(Stats);
  }

  if (Stats != NULL)
  {
    NcGovInit(&Stats->Governor, (UINT32)(NetCloneGetTimeUs() / 1000ull),
              NcGovMax(Stats->TransferCohortSize, 1u), (UINT32)EffDelayUs);
    NcGovObserveStream(&Stats->Governor,0ull,NcReplayEffectiveSlots((UINT32)Retx.Slots,Stats->Governor.ReceiveWindowSlots)-NC_REPLAY_RESERVE_SLOTS);
    Print(L"GOV_OBSERVED_V1 replayBudget=%u lossRatio=diagnostic_only\n",Stats->Governor.ReplayBudget);
    Stats->FlowKbps = NcGovRateKbps((UINT32)EffDelayUs, (UINT32)EffBurst, NETCLONE_SEND_CHUNK_BYTES);
    /* Large queue belongs only to the active server. Keeping it in the
     * UEFI image's static data inflated every PXE download by ~2 MiB. */
    gNcBatchRepair=AllocateZeroPool(sizeof(*gNcBatchRepair));
    if(gNcBatchRepair==NULL)
    {
      Status=EFI_OUT_OF_RESOURCES;
      Print(L"BATCH_REPAIR_ALLOC_FAILED: transfer not granted\n");
      goto EndStreamSend;
    }
    Stats->McastSends++;
    /* Job meters must not inherit calibration or a preceding deployment. */
    Stats->JobDataRepairs=Stats->JobFirstSendUs=Stats->JobLastFlushUs=0ull;
    Stats->JobGoodputKiBps=0u;
    Stats->NackRx=Stats->NackCacheHit=Stats->NackCacheMiss=0ull;
    Stats->NackRetxTx=Stats->NackRetxFail=Stats->NackSuppressed=0ull;
    Stats->McastPacketsSent=Stats->McastBytesSent=Stats->McastZeroBytesElided=0ull;
    Stats->LastNacksPerSec=Stats->LastRepairsPerSec=Stats->LastCacheMissPerSec=0u;
    Stats->McastSending = TRUE;
    NcGroupRepairInit(&gNcGroupRepair);
    NcPerfReset(&Stats->Perf);
    Stats->MeasuredWireKiBps=0u;
    Stats->MeasuredLogicalKiBps=0u;
    Stats->ReplayHoldCount=Stats->ReplayHoldUs=Stats->ReplayPeakUs=0ull;
    Stats->ReplayNoticeUs=Stats->ReplayGraceEntries=Stats->ReplaySeedsQueued=0ull;
    ZeroMem(&Stats->RepairPace,sizeof(Stats->RepairPace));
    Stats->RepairPace.Forward=TRUE;
    Stats->SourceReadCalls=0ull;
    Stats->SourceReadUs=0ull;
    Stats->SourceReadMaxUs=0ull;
    Stats->HotpathEpochUs=NetCloneGetTimeUs();
    Stats->HotpathTxCount=Stats->HotpathTxWaitUs=Stats->HotpathTxPeakUs=0ull;
    Stats->HotpathTxNotReady=0ull;
    Stats->HotpathCtrlCount=Stats->HotpathCtrlUs=0ull;
    Stats->HotpathGuiUs=Stats->HotpathPaceUs=0ull;
    Stats->HotpathCliUs=Stats->HotpathPrevCliUs=Stats->HotpathDiagUs=0ull;
    Stats->HotpathCliFrames=Stats->HotpathGuiFrames=Stats->HotpathDiagSamples=0ull;
    Stats->PaintIntervalMs=0u;
    Stats->PaceActualUs=Stats->PaceStallUs=Stats->PaceControlUs=Stats->PacePollUs=0ull;
    Stats->PacePrevActualUs=Stats->PacePrevStallUs=Stats->PacePrevControlUs=Stats->PacePrevPollUs=0ull;
    Stats->TxApiSubmitUs=Stats->TxApiSubmitCalls=Stats->TxApiSubmitPeakUs=0ull;
    Stats->TxApiPollUs=Stats->TxApiPollCalls=0ull;
    Stats->TxApiPrevSubmitUs=Stats->TxApiPrevSubmitCalls=0ull;
    Stats->TxApiPrevPollUs=Stats->TxApiPrevPollCalls=0ull;
    Stats->HotpathPrevTxCount=Stats->HotpathPrevTxUs=0ull;
    Stats->HotpathPrevCtrlCount=Stats->HotpathPrevCtrlUs=0ull;
    Stats->HotpathPrevGuiUs=Stats->HotpathPrevPaceUs=Stats->HotpathPrevSourceUs=0ull;
    MarkedSending = TRUE;
    Print(L"STREAM_TRANSPORT=%s ready_cohort=%u\n",
          Stats->AuthorizedCount == 1u ? L"UNICAST_SINGLE" : L"MULTICAST_FLEET",
          (UINT32)Stats->AuthorizedCount);
    UnicodeSPrint(Stats->UiEvent, sizeof(Stats->UiEvent),
                 L"SENDING v2 seq=0 zero-run enabled (not client-verified)");
    Stats->ProgressRevision++;
    NetCloneServerMaybeRenderDashboard(Stats);
  }

  /* Freeze local write authorization: only recipients who joined BEFORE S
   * get a versioned transfer grant. Late arrivals stay in the next wave. */
  if (Stats == NULL || Stats->AuthorizedCount == 0u)
  {
    Status = EFI_ACCESS_DENIED;
    Print(L"TRANSFER_GRANT_REFUSED: no frozen cohort\n");
    goto EndStreamSend;
  }
  {
    UINT8 Grant[NETCLONE_HEADER_SIZE];
    UINTN Rep, I;
    NetCloneStoreU64Be(Grant, ExpandedImageBytes);
    NetCloneStoreU32Be(Grant + 8u, NC_STREAM_GRANT_MARKER);
    for (Rep = 0u; Rep < NC_STREAM_GRANT_REPEATS; Rep++)
    {
      for (I = 0u; I < Stats->AuthorizedCount; I++)
      {
        UINT32 Key = Stats->AuthorizedClientKeys[I];
        EFI_IPv4_ADDRESS Ip;
        if (Key == 0u) { Status = EFI_ACCESS_DENIED; goto EndStreamSend; }
        Ip.Addr[0] = (UINT8)(Key >> 24);
        Ip.Addr[1] = (UINT8)(Key >> 16);
        Ip.Addr[2] = (UINT8)(Key >> 8);
        Ip.Addr[3] = (UINT8)Key;
        Status = NetCloneUdp4SendBlockingFrom(Udp4, NETCLONE_UDP_PORT,
                            Ip, NETCLONE_UDP_PORT, Grant, sizeof(Grant));
        if (EFI_ERROR(Status))
        {
          Print(L"TRANSFER_GRANT_TX_FAILED client=%u status=%r\n", (UINT32)I, Status);
          goto EndStreamSend;
        }
      }
      gBS->Stall(15000u);
      NetCloneServerPumpBootDuringSend();
    }
    Print(L"TRANSFER_GRANTS_SENT clients=%u repeats=%u\n",
          (UINT32)Stats->AuthorizedCount, (UINT32)NC_STREAM_GRANT_REPEATS);
  }

  // Out-of-band length declaration uses [BE uint64 expanded length]
  // [BE uint32 size-marker]. It consumes NO data sequence number and never
  // contributes bytes to the target disk. Repeat before data sequence 0 to
  // tolerate packet loss. Without it, the client must fail closed at EOF.
  {
    UINTN Repeat;
    UINT8 Marker[NETCLONE_HEADER_SIZE];
    NetCloneStoreU64Be(Marker, ExpandedImageBytes);
    NetCloneStoreU32Be(Marker + 8, NC_STREAM_LENGTH_MARKER);
    for (Repeat = 0; Repeat < NC_STREAM_LENGTH_ANNOUNCEMENTS; Repeat++)
    {
      Status = NetCloneUdp4SendBlockingFrom(
          Udp4, (UINT16)NETCLONE_UDP_PORT, NetCloneStreamDestination(),
          (UINT16)NETCLONE_UDP_PORT, Marker, sizeof(Marker));
      if (EFI_ERROR(Status))
      {
        Print(L"STREAM_LENGTH_ANNOUNCE_FAILED: %r\n", Status);
        goto EndStreamSend;
      }
      gBS->Stall(NC_STREAM_LENGTH_GAP_US);
    }
  }

  /* Optional pipeline (RAW + sparse). Retain the serial transmitter only
   * if queue/event initialization fails before submitting any packet. */
  TxService.Udp4=Udp4;
  TxService.Ctrl=CtrlSock;
  TxService.Cache=&Retx;
  TxService.Stats=Stats;
  Status=NcTxPipeOpen(Udp4,&TxPipe);
  if(EFI_ERROR(Status))
  {
    Print(L"TX_PIPE_UNAVAILABLE: serial fallback status=%r\\n",Status);
    Status=EFI_SUCCESS;
  }
  else
  {
    TxPipe->Service=NcTxPipeServeControl;
    TxPipe->ServiceContext=&TxService;
    gNcActiveTxPipe=TxPipe;
    Print(L"TX_PIPE_ACTIVE depth=%u\n",TxPipe->Ledger.Capacity);
  }

  if (!IsSparse)
  {
    /* RAW: while buffer A is in the packet sender, incrementally refill B
     * from a multi-part image. Each disk read is at most 256KiB so PXE,
     * READY and NACK processing can continue between I/O operations. */
    UINTN LoadSize=MegaBuf.Size;
    UINTN ReadAheadFilled=0u;
    BOOLEAN ReadAheadEof=FALSE;
    Status=NetCloneStreamReadSource(&Mp,&LoadSize,MegaBuf.Aligned,Stats);
    for(;!EFI_ERROR(Status) && LoadSize!=0u;)
    {
      UINT8 *Ptr=(UINT8 *)MegaBuf.Aligned;
      UINTN Offset=0u;

      while (Offset < LoadSize)
      {
        UINTN Rem = LoadSize - Offset;
        UINTN This = (Rem > NETCLONE_SEND_CHUNK_BYTES) ? NETCLONE_SEND_CHUNK_BYTES : Rem;

        // שליחה ישירה מהבאפר הענק (Zero Copy)
        Status=NcTxPipeGuardReplay(&TxService,Seq);
        if(EFI_ERROR(Status))break;
        Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, Ptr + Offset, (UINT32)This);
        if (EFI_ERROR(Status))
          break;

        if (NcVerifyEnabled(gNcVerification)) NcSha256Update(&TransmittedSha, Ptr + Offset, This);
        NetCloneRetxCacheStore(&Retx, Seq - 1u, Ptr + Offset, (UINT32)This);
        if(Stats!=NULL)NcGovObserveStream(&Stats->Governor,Seq,NcReplayEffectiveSlots((UINT32)Retx.Slots,Stats->Governor.ReceiveWindowSlots)-NC_REPLAY_RESERVE_SLOTS);
        PktCounter++;
        if(NcFastpathControlDue(PktCounter,CtrlSock->RxDone,
              Stats!=NULL?Stats->Governor.PeakBufferPct:0u))
          NetCloneServerServeNacks(Udp4,CtrlSock,&Retx,Stats);

        // Adaptive pacing window: adjust early (before a storm grows) based on NACK pressure.
        if (Stats != NULL && (PktCounter % 32ull) == 0)
        {
          UINT32 NowMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
          /* Receiver feedback is the SINGLE congestion authority. Raw duplicate
           * NACK counts no longer independently back off every 256 packets. */
          EffDelayUs = (UINTN)NcGovTune(&Stats->Governor, NowMs);
          EffBurst = (UINTN)NcGovTuneBurst(&Stats->Governor, NowMs, (UINT32)EffBurst);
          NcRepairSample(&Stats->RepairPace,NetCloneGetTimeUs(),Seq);
          EffDelayUs=NcRepairDelay(&Stats->RepairPace,(UINT32)EffDelayUs,(UINT32)EffBurst);
          EffDelayUs=NcGovMax((UINT32)EffDelayUs,Stats->Governor.CreditIntervalUs*(UINT32)EffBurst);
          Stats->FlowKbps = NcGovRateKbps((UINT32)EffDelayUs, (UINT32)EffBurst, NETCLONE_SEND_CHUNK_BYTES);
          Stats->McastLastDelayUs = (UINT32)EffDelayUs;
          Stats->McastLastBurst = (UINT32)EffBurst;
          NetCloneServerMaybeRenderDashboard(Stats);
        }

        // Periodic pause (but keep servicing NACKs during the pause).
        { 
          UINT32 PaceUs=NcFastpathSpreadBudgetUs((UINT32)EffDelayUs,(UINT32)EffBurst,PktCounter);
          if(PaceUs!=0u){NcStreamMeasuredPace(Udp4,CtrlSock,&Retx,Stats,PaceUs,PaceGroupBeginUs);PaceGroupBeginUs=NetCloneGetTimeUs();}
        }

        /* Cooperative read-ahead: do a small amount of source I/O every
         * 128 transmitted packets; never mutate current TX buffer. */
        if(ReadAheadBuf.Aligned!=NULL && !ReadAheadEof &&
           ReadAheadFilled<ReadAheadBuf.Size &&
           (PktCounter % 128ull)==0ull)
        {
          UINTN Want=ReadAheadBuf.Size-ReadAheadFilled;
          UINTN Requested;
          if(Want>256u*1024u) Want=256u*1024u;
          Requested=Want;
          Status=NetCloneStreamReadSource(&Mp,&Want,
              (UINT8 *)ReadAheadBuf.Aligned+ReadAheadFilled,Stats);
          if(EFI_ERROR(Status)) break;
          ReadAheadFilled+=Want;
          if(Want<Requested) ReadAheadEof=TRUE;
        }
        SentBytes += This;
        Offset += This;
      }
      if (EFI_ERROR(Status))
        break;

      if (SentBytes >= ReportAt)
      {
        if ((Stats == NULL) || Stats->Verbose)
          Print(L"Sent %lu MiB\n", SentBytes >> 20);
        ReportAt += 256ull << 20;
      }
      if(ReadAheadBuf.Aligned!=NULL)
      {
        /* If disk is slower than the network, finish only the remaining
         * bounded slices rather than claiming zero read wait. */
        while(!ReadAheadEof && ReadAheadFilled<ReadAheadBuf.Size)
        {
          UINTN Want=ReadAheadBuf.Size-ReadAheadFilled;
          UINTN Requested;
          if(Want>256u*1024u) Want=256u*1024u;
          Requested=Want;
          Status=NetCloneStreamReadSource(&Mp,&Want,
              (UINT8 *)ReadAheadBuf.Aligned+ReadAheadFilled,Stats);
          if(EFI_ERROR(Status)) break;
          ReadAheadFilled+=Want;
          if(Want<Requested) ReadAheadEof=TRUE;
        }
        if(EFI_ERROR(Status) || ReadAheadFilled==0u) break;
        {
          NETCLONE_BUFFER Old=MegaBuf;
          MegaBuf=ReadAheadBuf;
          ReadAheadBuf=Old;
        }
        LoadSize=ReadAheadFilled;
        ReadAheadFilled=0u;
      }
      else
      {
        LoadSize=MegaBuf.Size;
        Status=NetCloneStreamReadSource(&Mp,&LoadSize,MegaBuf.Aligned,Stats);
      }
    }
  }
  else
  {
    // --- SPARSE MODE (BUFFERED) ---
    for (;;)
    {
      NETCLONE_SPARSE_REC Rec;
      UINTN ReadSize = sizeof(Rec);
      /* Structural EOF remains mandatory in FAST even without SHA. */
      if(SentBytes==Hdr.DiskBytes)
      {
        Status=NetCloneReadSparseEof(&Mp,SentBytes,Hdr.DiskBytes,&Rec);
        break;
      }
      Status=NetCloneMpReaderRead(&Mp,&ReadSize,&Rec);
      if(EFI_ERROR(Status)) break;
      if(ReadSize!=sizeof(Rec) || Rec.Kind==NETCLONE_REC_EOF)
      {
        Status=EFI_COMPROMISED_DATA;
        Print(L"SPARSE_EARLY_EOF_OR_TRUNCATED_RECORD\n");
        break;
      }
      if ((Rec.Length == 0) || ((Hdr.BlockSize != 0) && ((Rec.Length % Hdr.BlockSize) != 0)) ||
          (SentBytes + (UINT64)Rec.Length > Hdr.DiskBytes))
      {
        Status = EFI_COMPROMISED_DATA;
        break;
      }

      if (Rec.Kind == 0 /*ZERO*/)
      {
        /* No longer multicast every zero byte! A 12-byte sequenced marker
         * reconstructs a full 1MiB on each ready v2 receiver; residual bytes
         * below 1MiB use normal data frames. */
        UINT64 Rem = Rec.Length;
        if (NcVerifyEnabled(gNcVerification))
          ZeroMem(MegaBuf.Aligned, NC_STREAM_ZERO_1M_BYTES);
        while (Rem > 0)
        {
          BOOLEAN ZeroExtent = (BOOLEAN)(Rem >= NC_STREAM_ZERO_1M_BYTES);
          UINT32 This = ZeroExtent ? NC_STREAM_ZERO_1M_BYTES :
                        ((Rem > ZeroBuf.Size) ? (UINT32)ZeroBuf.Size : (UINT32)Rem);
          Status=NcTxPipeGuardReplay(&TxService,Seq);
          if(EFI_ERROR(Status))break;
          Status = NetCloneUdp4SendPacket(
              Udp4, TxEvent, &TxCtx, &Seq,
              ZeroExtent ? NULL : ZeroBuf.Aligned,
              ZeroExtent ? NC_STREAM_ZERO_1M_MARKER : This);
          if (EFI_ERROR(Status))
            break;
          if (NcVerifyEnabled(gNcVerification))
            NcSha256Update(&TransmittedSha,
                ZeroExtent ? MegaBuf.Aligned : ZeroBuf.Aligned, This);
          NetCloneRetxCacheStore(&Retx, Seq - 1u,
                ZeroExtent ? NULL : ZeroBuf.Aligned,
                ZeroExtent ? NC_STREAM_ZERO_1M_MARKER : This);
          if (ZeroExtent && Stats != NULL)
          {
            Stats->McastZeroBytesElided += This;
            if (Stats->McastZeroBytesElided == This)
              Print(L"SERVER_ZERO_RUN_V2 first sequenced 1MiB zero extent\n");
            if ((Stats->McastZeroBytesElided % (16ull * 1024ull * 1024ull)) == 0ull)
            {
              Stats->ProgressRevision++;
              if(((PktCounter+1ull) % 32ull)!=0ull)
                NetCloneServerMaybeRenderDashboard(Stats);
            }
          }
          if(Stats!=NULL)NcGovObserveStream(&Stats->Governor,Seq,NcReplayEffectiveSlots((UINT32)Retx.Slots,Stats->Governor.ReceiveWindowSlots)-NC_REPLAY_RESERVE_SLOTS);
          PktCounter++;
          if(NcFastpathControlDue(PktCounter,CtrlSock->RxDone,
                Stats!=NULL?Stats->Governor.PeakBufferPct:0u))
            NetCloneServerServeNacks(Udp4,CtrlSock,&Retx,Stats);
          if (Stats != NULL && (PktCounter % 32ull) == 0)
          {
            UINT32 NowMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
            /* Receiver feedback is the SINGLE congestion authority. Raw duplicate
             * NACK counts no longer independently back off every 256 packets. */
            EffDelayUs = (UINTN)NcGovTune(&Stats->Governor, NowMs);
            EffBurst = (UINTN)NcGovTuneBurst(&Stats->Governor, NowMs, (UINT32)EffBurst);
            NcRepairSample(&Stats->RepairPace,NetCloneGetTimeUs(),Seq);
            EffDelayUs=NcRepairDelay(&Stats->RepairPace,(UINT32)EffDelayUs,(UINT32)EffBurst);
            EffDelayUs=NcGovMax((UINT32)EffDelayUs,Stats->Governor.CreditIntervalUs*(UINT32)EffBurst);
            Stats->FlowKbps = NcGovRateKbps((UINT32)EffDelayUs, (UINT32)EffBurst, NETCLONE_SEND_CHUNK_BYTES);
            Stats->McastLastDelayUs = (UINT32)EffDelayUs;
            Stats->McastLastBurst = (UINT32)EffBurst;
            NetCloneServerMaybeRenderDashboard(Stats);
          }

          { 
          UINT32 PaceUs=NcFastpathSpreadBudgetUs((UINT32)EffDelayUs,(UINT32)EffBurst,PktCounter);
          if(PaceUs!=0u){NcStreamMeasuredPace(Udp4,CtrlSock,&Retx,Stats,PaceUs,PaceGroupBeginUs);PaceGroupBeginUs=NetCloneGetTimeUs();}
        }

          SentBytes += This;
          Rem -= This;
        }
        if (EFI_ERROR(Status))
          break;
      }
      else if (Rec.Kind == 1 /*DATA*/)
      {
        // שיפור דרמטי: קריאת מידע בבלוקים של 1MB במקום 1460 בייט
        UINT64 RecRem = Rec.Length;
        while (RecRem > 0)
        {
          UINTN LoadRequest = MegaBuf.Size;
          if (RecRem < (UINT64)LoadRequest)
            LoadRequest = (UINTN)RecRem;

          // קריאה מהדיסק לזיכרון (יעיל!)
          Status = NetCloneStreamReadSource(&Mp, &LoadRequest, MegaBuf.Aligned,Stats);
          if (EFI_ERROR(Status) || LoadRequest == 0)
            break;

          // שידור מהזיכרון
          UINT8 *Ptr = (UINT8 *)MegaBuf.Aligned;
          UINTN Offset = 0;
          while (Offset < LoadRequest)
          {
            UINTN Rem = LoadRequest - Offset;
            UINTN This = (Rem > NETCLONE_SEND_CHUNK_BYTES) ? NETCLONE_SEND_CHUNK_BYTES : Rem;

            Status=NcTxPipeGuardReplay(&TxService,Seq);
            if(EFI_ERROR(Status))break;
            Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, Ptr + Offset, (UINT32)This);
            if (EFI_ERROR(Status))
              break;

            if (NcVerifyEnabled(gNcVerification)) NcSha256Update(&TransmittedSha, Ptr + Offset, This);
            NetCloneRetxCacheStore(&Retx, Seq - 1u, Ptr + Offset, (UINT32)This);
            if(Stats!=NULL)NcGovObserveStream(&Stats->Governor,Seq,NcReplayEffectiveSlots((UINT32)Retx.Slots,Stats->Governor.ReceiveWindowSlots)-NC_REPLAY_RESERVE_SLOTS);
            PktCounter++;
            if(NcFastpathControlDue(PktCounter,CtrlSock->RxDone,
                  Stats!=NULL?Stats->Governor.PeakBufferPct:0u))
              NetCloneServerServeNacks(Udp4,CtrlSock,&Retx,Stats);
            if (Stats != NULL && (PktCounter % 32ull) == 0)
            {
              UINT32 NowMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
              /* Receiver feedback is the SINGLE congestion authority. Raw duplicate
               * NACK counts no longer independently back off every 256 packets. */
              EffDelayUs = (UINTN)NcGovTune(&Stats->Governor, NowMs);
              EffBurst = (UINTN)NcGovTuneBurst(&Stats->Governor, NowMs, (UINT32)EffBurst);
              NcRepairSample(&Stats->RepairPace,NetCloneGetTimeUs(),Seq);
              EffDelayUs=NcRepairDelay(&Stats->RepairPace,(UINT32)EffDelayUs,(UINT32)EffBurst);
              EffDelayUs=NcGovMax((UINT32)EffDelayUs,Stats->Governor.CreditIntervalUs*(UINT32)EffBurst);
              Stats->FlowKbps = NcGovRateKbps((UINT32)EffDelayUs, (UINT32)EffBurst, NETCLONE_SEND_CHUNK_BYTES);
              Stats->McastLastDelayUs = (UINT32)EffDelayUs;
              Stats->McastLastBurst = (UINT32)EffBurst;
              NetCloneServerMaybeRenderDashboard(Stats);
            }

            { 
          UINT32 PaceUs=NcFastpathSpreadBudgetUs((UINT32)EffDelayUs,(UINT32)EffBurst,PktCounter);
          if(PaceUs!=0u){NcStreamMeasuredPace(Udp4,CtrlSock,&Retx,Stats,PaceUs,PaceGroupBeginUs);PaceGroupBeginUs=NetCloneGetTimeUs();}
        }

            SentBytes += This;
            Offset += This;
          }
          if (EFI_ERROR(Status))
            break;
          RecRem -= LoadRequest;
        }
        if (EFI_ERROR(Status))
          break;
      }
      else
      {
        Status = EFI_COMPROMISED_DATA;
        break;
      }
    }
  }

  /* Terminal catch-up has no concurrent forward traffic. */
  if(Stats!=NULL)Stats->RepairPace.Forward=FALSE;
  /* Drain ALL async TX before evaluating source integrity or emitting EOF.
   * Keep the bounded pipeline alive for the terminal phase: closing it
   * here forced a burst of synchronous recovery TX on a busy NIC. */
  if(TxPipe!=NULL)
  {
    EFI_STATUS DrainStatus;
    TxPipe->Service=NULL; /* drain only, no new repair submissions */
    gNcActiveTxPipe=NULL;
    DrainStatus=NcTxPipeDrain(TxPipe,(BOOLEAN)EFI_ERROR(Status));
    if(EFI_ERROR(DrainStatus) && !EFI_ERROR(Status))Status=DrainStatus;
    if(!EFI_ERROR(Status))gNcActiveTxPipe=TxPipe;
  }

  // Before emitting EOF, prove the whole expanded source image was read.
  if (!EFI_ERROR(Status) && SentBytes != ExpandedImageBytes)
  {
    Print(L"STREAM_SOURCE_LENGTH_MISMATCH sent=%lu expected=%lu\n",
          SentBytes, ExpandedImageBytes);
    Status = EFI_COMPROMISED_DATA;
  }

  // Only FULL mode compares the source preflight with the actual transmitted bytes.
  if (!EFI_ERROR(Status) && NcVerifyEnabled(gNcVerification))
  {
    NcSha256Final(&TransmittedSha, TransmittedDigest);
    if (!NcSha256Equal(ExpandedDigest, TransmittedDigest))
    {
      Print(L"IMAGE_SOURCE_CHANGED_AFTER_PREFLIGHT: refusing EOF.\n");
      Status = EFI_COMPROMISED_DATA;
    }
  }

  // Do not claim success or send EOF for failed/truncated input.
  if (!EFI_ERROR(Status))
  {
    UINT64 EofSeq = Seq;
    UINT64 DeadlineUs,HardDeadlineUs,LastFinalSeq=0ull,LastFinalBytes=0ull;
    UINT32 LastUnfinished=0xFFFFFFFFu;
    NC_RECOVERY_STATE FinalRecovery;
    UINT64 NextRepeatUs,LastFeedbackAdvanceUs,ObservedSeq=0ull,ObservedBytes=0ull;
    UINT32 ObservedUnfinished=0xFFFFFFFFu;
    EFI_STATUS EofStatus;

    EofStatus = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, NULL, 0);
    if (EFI_ERROR(EofStatus))
    {
      Status = EofStatus;
    }
    else
    {
      // A lost final EOF cannot trigger a NACK if no higher packet follows.
      // Repeat the SAME EOF sequence while servicing late repair requests.
      NETCLONE_NACK_MSG Eof; // only the sequence header is transmitted below
      UINT8 EofPacket[NETCLONE_HEADER_SIZE];
      (VOID) Eof;
      NetCloneStoreU64Be(EofPacket, EofSeq);
      NetCloneStoreU32Be(EofPacket + 8, 0);
      NetCloneRetxCacheStore(&Retx, EofSeq, NULL, 0);
      ZeroMem(&FinalRecovery,sizeof(FinalRecovery));
      DeadlineUs = NetCloneGetTimeUs() + NETCLONE_EOF_REPAIR_GRACE_US;
      HardDeadlineUs = NetCloneGetTimeUs() + NC_EOF_MAX_RECOVERY_US;
      LastFeedbackAdvanceUs=NetCloneGetTimeUs();
      NextRepeatUs = LastFeedbackAdvanceUs + NC_FINAL_QUIET_US;
      while (NetCloneGetTimeUs() < DeadlineUs && NetCloneGetTimeUs()<HardDeadlineUs)
      {
        UINT64 NowUs,Oldest,Committed;
        UINT32 Key,Unfinished;
        BOOLEAN HasReport;
        /* First consume feedback and requested repairs. The old order
         * seeded up to 256 redundant packets before reading final receipts. */
        NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
        (VOID) Udp4->Poll(Udp4);
        EofStatus=NcRepairPipeReap();
        if(EFI_ERROR(EofStatus)){Status=EofStatus;break;}
        if (NetCloneCohortFullyFlushed(Stats))
        {
          Stats->JobLastFlushUs=NetCloneGetTimeUs();
          Print(L"COHORT_FLUSHED: all %u receivers committed and flushed\n",
                Stats->AuthorizedCount);
          break;
        }
        NowUs=NetCloneGetTimeUs();
        NcRecoveryOldest(Stats,Seq,TRUE,&Oldest,&Committed,&Key,&Unfinished,&HasReport,NULL);
        if(Oldest>ObservedSeq || Committed>ObservedBytes ||
           Unfinished<ObservedUnfinished)
        {
          LastFeedbackAdvanceUs=NowUs;
          ObservedSeq=Oldest;ObservedBytes=Committed;ObservedUnfinished=Unfinished;
        }
        if(Unfinished<LastUnfinished ||
           NcRecoveryMeaningful(Oldest,LastFinalSeq,Committed,LastFinalBytes))
        {
          LastUnfinished=Unfinished;LastFinalSeq=Oldest;LastFinalBytes=Committed;
          DeadlineUs=NowUs+NETCLONE_EOF_REPAIR_GRACE_US;
        }
        if(NcFinalRecoveryDue(NowUs,LastFeedbackAdvanceUs,Oldest,EofSeq))
          NcRecoveryDrive(&TxService,&FinalRecovery,Seq,Oldest,Key,HasReport,FALSE);
        if (NowUs >= NextRepeatUs)
        {
          /* EOF retry is the SAME cached sequence. Never allocate another
           * forward sequence or block the NIC with speculative replay. */
          if(TxPipe!=NULL && gNcBatchRepair!=NULL)
            (VOID)NcBatchOffer(gNcBatchRepair,EofSeq,Key,(UINT32)(NowUs/1000ull));
          else
          {
            EofStatus = NetCloneUdp4SendBlockingFrom(Udp4, (UINT16)NETCLONE_UDP_PORT,
                                                     NetCloneStreamDestination(), (UINT16)NETCLONE_UDP_PORT,
                                                     EofPacket, sizeof(EofPacket));
            if (EFI_ERROR(EofStatus))
              Print(L"EOF_REPEAT_RETRY status=%r\n",EofStatus);
          }
          NextRepeatUs = NowUs + 250000ull;
        }
        gBS->Stall(1000);
      }
      if (!EFI_ERROR(Status) && Stats != NULL &&
          Stats->AuthorizedCount != 0u &&
          !NetCloneCohortFullyFlushed(Stats))
      {
        Status = EFI_TIMEOUT;
        UnicodeSPrint(Stats->UiEvent, sizeof(Stats->UiEvent),
                     L"REPAIR_GRACE_EXPIRED: not all receivers flushed");
        Stats->ProgressRevision++;
        Print(L"REPAIR_GRACE_EXPIRED: no fleet completion\n");
      }
    }
  }

EndStreamSend:
  if(TxPipe!=NULL)
  {
    EFI_STATUS DrainStatus;
    gNcActiveTxPipe=NULL;
    DrainStatus=NcTxPipeClose(&TxPipe,(BOOLEAN)EFI_ERROR(Status));
    if(EFI_ERROR(DrainStatus) && !EFI_ERROR(Status))Status=DrainStatus;
  }
  if (!EFI_ERROR(Status) && ((Stats == NULL) || Stats->Verbose))
    Print(L"Done. Total: %lu MiB\n", SentBytes >> 20);

  NetCloneFreeBuffer(&MegaBuf);
  NetCloneFreeBuffer(&ReadAheadBuf);
  NetCloneFreeBuffer(&ZeroBuf);
  gBS->CloseEvent(TxEvent);
  NetCloneMpReaderClose(&Mp);
  NetCloneRetxCacheFree(&Retx);
  if(gNcBatchRepair!=NULL)
  {
    Print(L"BATCH_ROUTE_RESULT targetedAttempts=%lu streamAttempts=%lu fallbackAttempts=%lu frames=%lu coalesced=%lu completed=%lu failed=%lu\n",
          gNcBatchRepair->TargetedAttempts,gNcBatchRepair->StreamAttempts,
          gNcBatchRepair->TargetedFallbacks,gNcBatchRepair->Frames,
          gNcBatchRepair->Coalesced,gNcBatchRepair->Sent,gNcBatchRepair->Failed);
    FreePool(gNcBatchRepair);
    gNcBatchRepair=NULL;
  }

  if (MarkedSending)
  {
    Print(L"REPAIR_PACE_RESULT forwardIssued=%lu repairsAccepted=%lu peakBatch=%u deferredCalls=%lu\n",
          Stats->Governor.StreamHead,Stats->RepairPace.Accepted,
          Stats->RepairPace.PeakBatch,Stats->RepairPace.DeferredCalls);
    Print(L"REPLAY_CREDIT_RESULT activeEpochs=%u peakIntervalUs=%u finalIntervalUs=%u\n",
          Stats->Governor.CreditEpochs,Stats->Governor.CreditPeakUs,Stats->Governor.CreditIntervalUs);
    Print(L"REPAIR_WINDOW_RESULT newGaps=%lu cuts=%lu probes=%lu peakIntervalUs=%u finalIntervalUs=%u\n",
          Stats->RepairPace.NewGaps,Stats->RepairPace.Cuts,Stats->RepairPace.Probes,
          Stats->RepairPace.PeakIntervalUs,Stats->RepairPace.MinIntervalUs);
    Print(L"REPLAY_GUARD_RESULT holds=%lu heldUs=%lu peakUs=%lu graceEntries=%lu seedsQueued=%lu\n",
          Stats->ReplayHoldCount,Stats->ReplayHoldUs,Stats->ReplayPeakUs,
          Stats->ReplayGraceEntries,Stats->ReplaySeedsQueued);
    if(EFI_ERROR(Status))
    {
      EFI_UDP4_CONFIG_DATA LinkCfg;
      EFI_STATUS LinkStatus;
      ZeroMem(&LinkCfg,sizeof(LinkCfg));
      LinkStatus=Udp4!=NULL?
          Udp4->GetModeData(Udp4,&LinkCfg,NULL,NULL,NULL):EFI_NOT_READY;
      Print(L"STREAM_ABORT_FORENSICS status=%r seq=%lu logicalSent=%lu expected=%lu wire=%lu zeros=%lu nack=%lu miss=%lu linkQuery=%r ip=%u.%u.%u.%u mask=%u.%u.%u.%u\n",
            Status,Seq,SentBytes,ExpandedImageBytes,Stats->McastBytesSent,
            Stats->McastZeroBytesElided,Stats->NackRx,Stats->NackCacheMiss,
            LinkStatus,LinkCfg.StationAddress.Addr[0],LinkCfg.StationAddress.Addr[1],
            LinkCfg.StationAddress.Addr[2],LinkCfg.StationAddress.Addr[3],
            LinkCfg.SubnetMask.Addr[0],LinkCfg.SubnetMask.Addr[1],
            LinkCfg.SubnetMask.Addr[2],LinkCfg.SubnetMask.Addr[3]);
      Print(L"STREAM_INCOMPLETE: no fleet success / no readback attestation\n");
    }
    Stats->McastSending = FALSE;
    Stats->McastLastStatus = Status;
    if(!EFI_ERROR(Status) && Stats->JobFirstSendUs &&
       Stats->JobLastFlushUs>Stats->JobFirstSendUs)
    {
      UINT64 Elapsed=Stats->JobLastFlushUs-Stats->JobFirstSendUs;
      Stats->JobGoodputKiBps=NcFastpathMeasuredKiBps(ExpandedImageBytes,Elapsed);
      Print(L"JOB_FLUSH_RESULT peers=%u imageBytes=%lu sendToFlushUs=%lu imageKiBs=%u dataRepairTx=%lu nackRequests=%lu\n",
            Stats->AuthorizedCount,ExpandedImageBytes,Elapsed,Stats->JobGoodputKiBps,
            Stats->JobDataRepairs,Stats->NackRx);
    }
    Print(L"SERVER_UI_RESULT cliFrames=%lu cliUs=%lu gopFrames=%lu gopUs=%lu diagSamples=%lu diagUs=%lu\n",
          Stats->HotpathCliFrames,Stats->HotpathCliUs,
          Stats->HotpathGuiFrames,Stats->HotpathGuiUs,
          Stats->HotpathDiagSamples,Stats->HotpathDiagUs);
  }
  return Status;
}
// STATIC EFI_STATUS NetCloneSendImageFileMulticast(
//   IN EFI_UDP4_PROTOCOL   *Udp4,
//   IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
//   IN EFI_FILE_PROTOCOL   *Root,
//   IN CONST CHAR16        *Path,
//   IN UINTN               StallMicros,
//   IN UINTN               BurstSize,
//   IN OUT NETCLONE_SERVER_STATS *Stats
//   )
// {
//   EFI_STATUS Status;
//   NETCLONE_MP_READER Mp;
//   NETCLONE_SPARSE_HEADER Hdr;
//   BOOLEAN IsSparse;
//   EFI_EVENT TxEvent;
//   NETCLONE_TX_CONTEXT TxCtx;
//   UINT64 Seq;
//   NETCLONE_BUFFER Buf;
//   NETCLONE_BUFFER ZeroBuf;
//   UINT64 SentBytes;
//   UINT64 ReportAt;
//   UINT32 ImgBlockSize;
//   NETCLONE_RETX_CACHE Retx;
//   BOOLEAN MarkedSending;

//   // Adaptive pacing (keeps stability at very low delays like 25us/15us)
//   UINTN BaseDelayUs;
//   UINTN BaseBurst;
//   UINTN BaseWritePauseUs;
//   UINT64 BaseSyncThreshold;

//   UINTN EffDelayUs;
//   UINTN EffBurst;
//   UINTN EffWritePauseUs;
//   UINT64 EffSyncThreshold;

//   UINT64 LastNackRx;
//   UINT64 LastNackMiss;
//   UINT64 LastNackHit;
//   UINTN StableWindows;
//   UINT64 AdaptivePktCounter;

//   // משתנים למנגנון הסנכרון (Sync Pause)
//   // UINT64 PacketsSinceLastSync = 0;
//   // // אנו עוצרים קצת לפני שהבאפר של הקליינט (4MB) מתמלא.
//   // // מחשבים לפי גודל הפאקט הנוכחי כדי להימנע מעצירות מיותרות כאשר משנים NETCLONE_SEND_CHUNK_BYTES.
//   UINT64 ApproxPacketsInClientBuf = (4ull * 1024ull * 1024ull) / (UINT64)NETCLONE_SEND_CHUNK_BYTES;
//   UINT64 SyncThreshold = (ApproxPacketsInClientBuf * 40ull) / 100ull;

//   MarkedSending = FALSE;
//   UINTN  WritePauseMicros = 150000; // 50ms עצירה לכתיבה

//   BaseDelayUs = StallMicros;
//   BaseBurst = (BurstSize == 0) ? 1u : BurstSize;
//   BaseWritePauseUs = WritePauseMicros;
//   BaseSyncThreshold = SyncThreshold;

//   EffDelayUs = BaseDelayUs;
//   EffBurst = BaseBurst;
//   EffWritePauseUs = BaseWritePauseUs;
//   EffSyncThreshold = BaseSyncThreshold;

//   LastNackRx = (Stats != NULL) ? Stats->NackRx : 0;
//   LastNackMiss = (Stats != NULL) ? Stats->NackCacheMiss : 0;
//   LastNackHit = (Stats != NULL) ? Stats->NackCacheHit : 0;
//   StableWindows = 0;
//   AdaptivePktCounter = 0;

//   if ((Udp4 == NULL) || (Root == NULL) || (Path == NULL)) {
//     return EFI_INVALID_PARAMETER;
//   }

//   ZeroMem(&Retx, sizeof(Retx));
//   Status = NetCloneRetxCacheInit(&Retx);
//   if (EFI_ERROR(Status))
//   {
//     // Best-effort: continue without retransmit cache.
//     ZeroMem(&Retx, sizeof(Retx));
//     Status = EFI_SUCCESS;
//   }

//   ZeroMem(&Mp, sizeof(Mp));
//   Status = NetCloneMpReaderInit(&Mp, Root, Path);
//   if (EFI_ERROR(Status)) {
//     Print(L"Open image (multipart) failed: %r\n", Status);
//     return Status;
//   }

//   ZeroMem(&Hdr, sizeof(Hdr));
//   {
//     UINTN ReadSize = sizeof(Hdr);
//     Status = NetCloneMpReaderRead(&Mp, &ReadSize, &Hdr);
//     if (EFI_ERROR(Status)) {
//       NetCloneMpReaderClose(&Mp);
//       return Status;
//     }
//     IsSparse = (BOOLEAN)((ReadSize == sizeof(Hdr)) && NetCloneIsSparseMagic(Hdr.Magic) && (Hdr.Version == NETCLONE_SPARSE_VERSION));
//   }
//   if (!IsSparse) {
//     Status = NetCloneMpReaderReset(&Mp);
//     if (EFI_ERROR(Status)) {
//       NetCloneMpReaderClose(&Mp);
//       return Status;
//     }
//   }

//   ImgBlockSize = IsSparse ? Hdr.BlockSize : 512u;

//   TxEvent = NULL;
//   ZeroMem(&TxCtx, sizeof(TxCtx));
//   Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnTxComplete, (VOID *)&TxCtx, &TxEvent);
//   if (EFI_ERROR(Status)) {
//     NetCloneMpReaderClose(&Mp);
//     return Status;
//   }

//   Seq = 0;
//   SentBytes = 0;
//   ReportAt = 256ull * 1024ull * 1024ull;

//   Status = NetCloneAllocAlignedPages(NETCLONE_SEND_CHUNK_BYTES, 1, &Buf);
//   if (EFI_ERROR(Status)) {
//     gBS->CloseEvent(TxEvent);
//     NetCloneMpReaderClose(&Mp);
//     return Status;
//   }
//   Status = NetCloneAllocAlignedPages(NETCLONE_SEND_CHUNK_BYTES, 1, &ZeroBuf);
//   if (EFI_ERROR(Status)) {
//     NetCloneFreeBuffer(&Buf);
//     gBS->CloseEvent(TxEvent);
//     NetCloneMpReaderClose(&Mp);
//     return Status;
//   }
//   ZeroMem(ZeroBuf.Aligned, ZeroBuf.Size);

//   if (Stats != NULL)
//   {
//     Stats->McastSends++;
//     Stats->McastSending = TRUE;
//     Stats->McastLastDelayUs = (UINT32)StallMicros;
//     Stats->McastLastBurst = (UINT32)BurstSize;
//     Stats->McastLastStatus = EFI_NOT_READY;
//     MarkedSending = TRUE;
//   }

//   if ((Stats == NULL) || Stats->Verbose)
//   {
//     Print(L"\nSending image via multicast %d.%d.%d.%d:%u\n", mMulticastIp.Addr[0], mMulticastIp.Addr[1], mMulticastIp.Addr[2], mMulticastIp.Addr[3], (UINT32)NETCLONE_UDP_PORT);
//     Print(L"Source: %s\n", Path);
//     Print(L"Format: %s\n", IsSparse ? L"sparse" : L"raw");
//   }

//   if (!IsSparse) {
//     // --- RAW MODE SEND LOOP ---
//     for (;;) {
//       UINTN ReadSize = NETCLONE_SEND_CHUNK_BYTES;
//       Status = NetCloneMpReaderRead(&Mp, &ReadSize, Buf.Aligned);
//       if (EFI_ERROR(Status) || ReadSize == 0) break;

//       Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, Buf.Aligned, (UINT32)ReadSize);
//       if (EFI_ERROR(Status)) break;

//       NetCloneRetxCacheStore(&Retx, Seq - 1u, Buf.Aligned, (UINT32)ReadSize);
//       NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//       NetCloneServerMaybeRenderDashboard(Stats);

//       // Adaptive pacing: adjust based on recent NACK activity.
//       AdaptivePktCounter++;
//       if ((Stats != NULL) && ((AdaptivePktCounter & 0x1FFu) == 0)) // every 512 packets
//       {
//         UINT64 CurRx = Stats->NackRx;
//         UINT64 CurMiss = Stats->NackCacheMiss;
//         UINT64 CurHit = Stats->NackCacheHit;
//         UINT64 dRx = CurRx - LastNackRx;
//         UINT64 dMiss = CurMiss - LastNackMiss;
//         UINT64 dHit = CurHit - LastNackHit;

//         LastNackRx = CurRx;
//         LastNackMiss = CurMiss;
//         LastNackHit = CurHit;

//         if ((dMiss != 0) || (dRx > 32) || (dHit > 64))
//         {
//           // Too much repair activity -> slow down a bit.
//           if (EffDelayUs < 500u) EffDelayUs += 5u;
//           if (EffWritePauseUs < 200000u) EffWritePauseUs += 5000u;
//           if (EffSyncThreshold > 800u) EffSyncThreshold -= 100u;
//           EffBurst = 1u;
//           StableWindows = 0;
//         }
//         else
//         {
//           // Stable window -> return to baseline (fast). When far from baseline, step down quickly.
//           StableWindows++;
//           if (StableWindows >= 2)
//           {
//             if (EffDelayUs > BaseDelayUs)
//             {
//               UINTN Diff = EffDelayUs - BaseDelayUs;
//               UINTN Step = (Diff > 100u) ? 20u : (Diff > 40u) ? 10u : (Diff > 10u) ? 5u : 2u;
//               if (EffDelayUs > (BaseDelayUs + Step)) EffDelayUs -= Step;
//               else EffDelayUs = BaseDelayUs;
//             }
//             if (EffWritePauseUs > BaseWritePauseUs)
//             {
//               UINTN Step = (EffWritePauseUs - BaseWritePauseUs > 60000u) ? 5000u : 2000u;
//               if (EffWritePauseUs > (BaseWritePauseUs + Step)) EffWritePauseUs -= Step;
//               else EffWritePauseUs = BaseWritePauseUs;
//             }
//             if (EffSyncThreshold < BaseSyncThreshold)
//             {
//               UINT64 Step = 200u;
//               if ((BaseSyncThreshold - EffSyncThreshold) < Step) EffSyncThreshold = BaseSyncThreshold;
//               else EffSyncThreshold += Step;
//             }
//             if (EffBurst < BaseBurst) EffBurst++;
//             StableWindows = 0;
//           }
//         }

//         if (Stats != NULL)
//         {
//           Stats->McastLastDelayUs = (UINT32)EffDelayUs;
//           Stats->McastLastBurst = (UINT32)EffBurst;
//         }
//       }

//       // 1. השהיה רגילה (לפי הכיול)
//         if ((Seq % EffBurst) == 0) {
//           gBS->Stall(EffDelayUs);
//       }

//         NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//         NetCloneServerMaybeRenderDashboard(Stats);

//       // 2. הפסקת נשימה לכתיבה (Sync Pause)
//       // PacketsSinceLastSync++;
//       //   if (PacketsSinceLastSync >= EffSyncThreshold) {
//       //     gBS->Stall(EffWritePauseUs); // תן לקליינט לכתוב לדיסק
//       //     PacketsSinceLastSync = 0;
//       // }

//         NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//         NetCloneServerMaybeRenderDashboard(Stats);

//       SentBytes += ReadSize;
//       if (SentBytes >= ReportAt) {
//         if ((Stats == NULL) || Stats->Verbose)
//         {
//           Print(L"Sent %lu MiB\n", SentBytes / (1024ull * 1024ull));
//         }
//         ReportAt += 256ull * 1024ull * 1024ull;
//       }
//     }
//   } else {
//     // --- SPARSE MODE SEND LOOP ---
//     for (;;) {
//       NETCLONE_SPARSE_REC Rec;
//       UINTN ReadSize = sizeof(Rec);
//       Status = NetCloneMpReaderRead(&Mp, &ReadSize, &Rec);
//       if (EFI_ERROR(Status) || ReadSize == 0 || Rec.Kind == NETCLONE_REC_EOF) break;

//       if (Rec.Kind == NETCLONE_REC_ZERO) {
//         UINT64 Remaining = Rec.Length;
//         while (Remaining != 0) {
//           UINT32 This = (Remaining > (UINT64)ZeroBuf.Size) ? (UINT32)ZeroBuf.Size : (UINT32)Remaining;
//           Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, ZeroBuf.Aligned, This);
//           if (EFI_ERROR(Status)) break;

//           NetCloneRetxCacheStore(&Retx, Seq - 1u, ZeroBuf.Aligned, This);
//           NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//           NetCloneServerMaybeRenderDashboard(Stats);

//           // AdaptivePktCounter++;
//           // if ((Stats != NULL) && ((AdaptivePktCounter & 0x1FFu) == 0))
//           // {
//           //   UINT64 CurRx = Stats->NackRx;
//           //   UINT64 CurMiss = Stats->NackCacheMiss;
//           //   UINT64 CurHit = Stats->NackCacheHit;
//           //   UINT64 dRx = CurRx - LastNackRx;
//           //   UINT64 dMiss = CurMiss - LastNackMiss;
//           //   UINT64 dHit = CurHit - LastNackHit;

//           //   LastNackRx = CurRx;
//           //   LastNackMiss = CurMiss;
//           //   LastNackHit = CurHit;

//           //   if ((dMiss != 0) || (dRx > 32) || (dHit > 64))
//           //   {
//           //     if (EffDelayUs < 500u) EffDelayUs += 5u;
//           //     if (EffWritePauseUs < 200000u) EffWritePauseUs += 5000u;
//           //     if (EffSyncThreshold > 800u) EffSyncThreshold -= 100u;
//           //     EffBurst = 1u;
//           //     StableWindows = 0;
//           //   }
//           //   else
//           //   {
//           //     StableWindows++;
//           //     if (StableWindows >= 2)
//           //     {
//           //       if (EffDelayUs > BaseDelayUs)
//           //       {
//           //         UINTN Diff = EffDelayUs - BaseDelayUs;
//           //         UINTN Step = (Diff > 100u) ? 20u : (Diff > 40u) ? 10u : (Diff > 10u) ? 5u : 2u;
//           //         if (EffDelayUs > (BaseDelayUs + Step)) EffDelayUs -= Step;
//           //         else EffDelayUs = BaseDelayUs;
//           //       }
//           //       if (EffWritePauseUs > BaseWritePauseUs)
//           //       {
//           //         UINTN Step = (EffWritePauseUs - BaseWritePauseUs > 60000u) ? 5000u : 2000u;
//           //         if (EffWritePauseUs > (BaseWritePauseUs + Step)) EffWritePauseUs -= Step;
//           //         else EffWritePauseUs = BaseWritePauseUs;
//           //       }
//           //       if (EffSyncThreshold < BaseSyncThreshold)
//           //       {
//           //         UINT64 Step = 200u;
//           //         if ((BaseSyncThreshold - EffSyncThreshold) < Step) EffSyncThreshold = BaseSyncThreshold;
//           //         else EffSyncThreshold += Step;
//           //       }
//           //       if (EffBurst < BaseBurst) EffBurst++;
//           //       StableWindows = 0;
//           //     }
//           //   }

//           //   if (Stats != NULL)
//           //   {
//           //     Stats->McastLastDelayUs = (UINT32)EffDelayUs;
//           //     Stats->McastLastBurst = (UINT32)EffBurst;
//           //   }
//           // }

//           // if ((Seq % EffBurst) == 0) gBS->Stall(EffDelayUs);
//           if (EffDelayUs > 0 && EffBurst > 0) {
//               if ((Seq % EffBurst) == 0) gBS->Stall(EffDelayUs);
//           }

//           NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//           NetCloneServerMaybeRenderDashboard(Stats);

//           // Sync Pause
//           // PacketsSinceLastSync++;
//           //   if (PacketsSinceLastSync >= EffSyncThreshold) {
//           //     gBS->Stall(EffWritePauseUs);
//           //     PacketsSinceLastSync = 0;
//           // }

//             NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//             NetCloneServerMaybeRenderDashboard(Stats);

//           SentBytes += This;
//           Remaining -= This;
//           if (SentBytes >= ReportAt) {
//              if ((Stats == NULL) || Stats->Verbose)
//              {
//                Print(L"Sent %lu MiB\n", SentBytes / (1024ull * 1024ull));
//              }
//              ReportAt += 256ull * 1024ull * 1024ull;
//           }
//         }
//       } else if (Rec.Kind == NETCLONE_REC_DATA) {
//         UINT64 Remaining = Rec.Length;
//         while (Remaining != 0) {
//           UINTN This = (Remaining > (UINT64)Buf.Size) ? Buf.Size : (UINTN)Remaining;
//           UINTN Rs = This;
//           NetCloneMpReaderRead(&Mp, &Rs, Buf.Aligned);

//           Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, Buf.Aligned, (UINT32)This);
//           if (EFI_ERROR(Status)) break;

//           NetCloneRetxCacheStore(&Retx, Seq - 1u, Buf.Aligned, (UINT32)This);
//           NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);

//           // AdaptivePktCounter++;
//           // if ((Stats != NULL) && ((AdaptivePktCounter & 0x1FFu) == 0))
//           // {
//           //   UINT64 CurRx = Stats->NackRx;
//           //   UINT64 CurMiss = Stats->NackCacheMiss;
//           //   UINT64 CurHit = Stats->NackCacheHit;
//           //   UINT64 dRx = CurRx - LastNackRx;
//           //   UINT64 dMiss = CurMiss - LastNackMiss;
//           //   UINT64 dHit = CurHit - LastNackHit;

//           //   LastNackRx = CurRx;
//           //   LastNackMiss = CurMiss;
//           //   LastNackHit = CurHit;

//           //   if ((dMiss != 0) || (dRx > 32) || (dHit > 64))
//           //   {
//           //     if (EffDelayUs < 500u) EffDelayUs += 5u;
//           //     if (EffWritePauseUs < 200000u) EffWritePauseUs += 5000u;
//           //     if (EffSyncThreshold > 800u) EffSyncThreshold -= 100u;
//           //     EffBurst = 1u;
//           //     StableWindows = 0;
//           //   }
//           //   else
//           //   {
//           //     StableWindows++;
//           //     if (StableWindows >= 2)
//           //     {
//           //       if (EffDelayUs > BaseDelayUs)
//           //       {
//           //         UINTN Diff = EffDelayUs - BaseDelayUs;
//           //         UINTN Step = (Diff > 100u) ? 20u : (Diff > 40u) ? 10u : (Diff > 10u) ? 5u : 2u;
//           //         if (EffDelayUs > (BaseDelayUs + Step)) EffDelayUs -= Step;
//           //         else EffDelayUs = BaseDelayUs;
//           //       }
//           //       if (EffWritePauseUs > BaseWritePauseUs)
//           //       {
//           //         UINTN Step = (EffWritePauseUs - BaseWritePauseUs > 60000u) ? 5000u : 2000u;
//           //         if (EffWritePauseUs > (BaseWritePauseUs + Step)) EffWritePauseUs -= Step;
//           //         else EffWritePauseUs = BaseWritePauseUs;
//           //       }
//           //       if (EffSyncThreshold < BaseSyncThreshold)
//           //       {
//           //         UINT64 Step = 200u;
//           //         if ((BaseSyncThreshold - EffSyncThreshold) < Step) EffSyncThreshold = BaseSyncThreshold;
//           //         else EffSyncThreshold += Step;
//           //       }
//           //       if (EffBurst < BaseBurst) EffBurst++;
//           //       StableWindows = 0;
//           //     }
//           //   }

//           //   if (Stats != NULL)
//           //   {
//           //     Stats->McastLastDelayUs = (UINT32)EffDelayUs;
//           //     Stats->McastLastBurst = (UINT32)EffBurst;
//           //   }
//           // }

//           if ((Seq % EffBurst) == 0) gBS->Stall(EffDelayUs);

//           NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);

//           // Sync Pause
//           // PacketsSinceLastSync++;
//           //   if (PacketsSinceLastSync >= EffSyncThreshold) {
//           //     gBS->Stall(EffWritePauseUs);
//           //     PacketsSinceLastSync = 0;
//           // }

//             NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);

//           SentBytes += This;
//           Remaining -= This;
//           if (SentBytes >= ReportAt) {
//              if ((Stats == NULL) || Stats->Verbose)
//              {
//                Print(L"Sent %lu MiB\n", SentBytes / (1024ull * 1024ull));
//              }
//              ReportAt += 256ull * 1024ull * 1024ull;
//           }
//         }
//       }
//       if (EFI_ERROR(Status)) break;
//     }
//   }

//   (VOID) NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, NULL, 0);

//   NetCloneRetxCacheStore(&Retx, Seq - 1u, NULL, 0);
//   NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
//   if ((Stats == NULL) || Stats->Verbose)
//   {
//     Print(L"Send complete. Total sent: %lu MiB\n", SentBytes / (1024ull * 1024ull));
//   }
//   NetCloneFreeBuffer(&ZeroBuf);
//   NetCloneFreeBuffer(&Buf);
//   gBS->CloseEvent(TxEvent);
//   NetCloneMpReaderClose(&Mp);
//   NetCloneRetxCacheFree(&Retx);

//   if (MarkedSending && Stats != NULL)
//   {
//     Stats->McastSending = FALSE;
//     Stats->McastLastStatus = Status;
//   }

//   return Status;
// }

STATIC EFI_STATUS NetCloneServerAutoNegotiate(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN OUT NETCLONE_SERVER_STATS *Stats,
    OUT UINTN *OutSuggestedDelayUs,
    OUT UINTN *OutSuggestedBurst)
{
  (VOID) Udp4;
  (VOID) CtrlSock;
  (VOID) Stats;

  // Start moderately: accelerate only with fresh feedback from the READY cohort.
  if (OutSuggestedDelayUs != NULL)
    *OutSuggestedDelayUs = NC_GOV_START_DELAY_US;
  if (OutSuggestedBurst != NULL)
    *OutSuggestedBurst = 4u;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneServerRunNackCalibration(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_CTRL_SOCKET *CtrlSock,
    IN OUT NETCLONE_SERVER_STATS *Stats,
    IN OUT UINTN *InOutDelayUs,
    IN OUT UINTN *InOutBurst,
    OUT BOOLEAN *OutStartRealSend)
{
  EFI_STATUS Status;
  EFI_EVENT TxEvent;
  NETCLONE_TX_CONTEXT TxCtx;
  NETCLONE_RETX_CACHE Retx;
  UINT64 Seq;
  UINT32 LastPrintMs;
  UINT64 StartNackRx;
  UINT64 StartHit;
  UINT64 StartMiss;
  UINT64 StartRetxTx;
  UINT64 StartRetxFail;
  UINTN DelayUs;
  UINTN Burst;

  if (OutStartRealSend != NULL)
  {
    *OutStartRealSend = FALSE;
  }
  if ((Udp4 == NULL) || (CtrlSock == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  DelayUs = (InOutDelayUs != NULL) ? *InOutDelayUs : 5u;
  Burst = (InOutBurst != NULL) ? *InOutBurst : 4u;
  if (DelayUs > 20000u)
  {
    DelayUs = 20000u;
  }
  if (Burst < 1u)
  {
    Burst = 1u;
  }
  if (Burst > 64u)
  {
    Burst = 64u;
  }

  ZeroMem(&Retx, sizeof(Retx));
  Status = NetCloneRetxCacheInit(&Retx);
  if (EFI_ERROR(Status))
  {
    ZeroMem(&Retx, sizeof(Retx));
  }

  TxEvent = NULL;
  ZeroMem(&TxCtx, sizeof(TxCtx));
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnTxComplete, (VOID *)&TxCtx, &TxEvent);
  if (EFI_ERROR(Status))
  {
    NetCloneRetxCacheFree(&Retx);
    return Status;
  }

  Seq = 0;
  LastPrintMs = gServerTickMs;

  StartNackRx = (Stats != NULL) ? Stats->NackRx : 0;
  StartHit = (Stats != NULL) ? Stats->NackCacheHit : 0;
  StartMiss = (Stats != NULL) ? Stats->NackCacheMiss : 0;
  StartRetxTx = (Stats != NULL) ? Stats->NackRetxTx : 0;
  StartRetxFail = (Stats != NULL) ? Stats->NackRetxFail : 0;

  Print(L"\n[NACK CALIBRATION] Sending trash packets (safe).\n");
  Print(L"Arrows: Left/Right=bust  Up/Down=delay(us).  S/Enter=start real send.  Q=exit.\n");

  for (;;)
  {
    UINTN i;
    EFI_INPUT_KEY K;
    BOOLEAN HasKey;

    // Update tick (used for throttled logs and NACK service).
    gServerTickMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);

    // Keep the dashboard values in sync.
    if (Stats != NULL)
    {
      Stats->McastLastDelayUs = (UINT32)DelayUs;
      Stats->McastLastBurst = (UINT32)Burst;
    }

    // Send one paced burst.
    for (i = 0; i < Burst; i++)
    {
      Status = NetCloneUdp4SendPacket(Udp4, TxEvent, &TxCtx, &Seq, NULL, (UINT32)NETCLONE_CALIB_MAGIC_SIZE);
      if (EFI_ERROR(Status))
      {
        if (Stats != NULL)
        {
          Stats->McastLastStatus = Status;
        }
        Print(L"\n[NACK CALIBRATION] send failed: %r\n", Status);
        goto Exit;
      }

      // Cache the header-only packet so NACK retransmits work during calibration.
      NetCloneRetxCacheStore(&Retx, Seq - 1u, NULL, (UINT32)NETCLONE_CALIB_MAGIC_SIZE);
      NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
    }

    // Pause, but keep servicing NACKs during the pause.
    if (DelayUs != 0)
    {
      UINTN Pause = DelayUs;
      while (Pause != 0)
      {
        NetCloneServerServeNacks(Udp4, CtrlSock, &Retx, Stats);
        (VOID) Udp4->Poll(Udp4);
        {
          UINTN Step = (Pause > 200u) ? 200u : Pause;
          gBS->Stall(Step);
          Pause -= Step;
        }
      }
    }

    NetCloneServerMaybeRenderDashboard(Stats);

    // Log (server-only) once per second.
    if ((gServerTickMs - LastPrintMs) >= 1000u)
    {
      UINT64 dRx = (Stats != NULL) ? (Stats->NackRx - StartNackRx) : 0;
      UINT64 dHit = (Stats != NULL) ? (Stats->NackCacheHit - StartHit) : 0;
      UINT64 dMiss = (Stats != NULL) ? (Stats->NackCacheMiss - StartMiss) : 0;
      UINT64 dRetx = (Stats != NULL) ? (Stats->NackRetxTx - StartRetxTx) : 0;
      UINT64 dFail = (Stats != NULL) ? (Stats->NackRetxFail - StartRetxFail) : 0;
      EFI_STATUS LastSt = (Stats != NULL) ? Stats->NackLastRetxStatus : EFI_SUCCESS;
      LastPrintMs = gServerTickMs;
      Print(L"\r[CAL] delay=%u us burst=%u seq=%lu  NACK dRx=%lu dHit=%lu dMiss=%lu dRetx=%lu dFail=%lu lastRetx=%r   ",
            (UINT32)DelayUs, (UINT32)Burst, Seq, dRx, dHit, dMiss, dRetx, dFail, LastSt);
    }

    // Handle keys.
    ZeroMem(&K, sizeof(K));
    HasKey = NetCloneTryReadKey(&K);
    if (HasKey)
    {
      if (K.UnicodeChar == L'q' || K.UnicodeChar == L'Q')
      {
        Print(L"\n[NACK CALIBRATION] exit\n");
        goto Exit;
      }
      if ((K.UnicodeChar == L's') || (K.UnicodeChar == L'S') || (K.UnicodeChar == L'\r') || (K.UnicodeChar == L'\n'))
      {
        if (OutStartRealSend != NULL)
        {
          *OutStartRealSend = TRUE;
        }
        Print(L"\n[NACK CALIBRATION] start real send\n");
        goto Exit;
      }

      // Arrow keys use ScanCode.
      if (K.ScanCode == SCAN_LEFT)
      {
        if (Burst > 1u)
          Burst--;
      }
      else if (K.ScanCode == SCAN_RIGHT)
      {
        if (Burst < 64u)
          Burst++;
      }
      else if (K.ScanCode == SCAN_UP)
      {
        if (DelayUs < 20000u)
          DelayUs++;
      }
      else if (K.ScanCode == SCAN_DOWN)
      {
        if (DelayUs > 0u)
          DelayUs--;
      }
    }
  }

Exit:
  if (InOutDelayUs != NULL)
  {
    *InOutDelayUs = DelayUs;
  }
  if (InOutBurst != NULL)
  {
    *InOutBurst = Burst;
  }
  if (TxEvent != NULL)
  {
    gBS->CloseEvent(TxEvent);
  }
  NetCloneRetxCacheFree(&Retx);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneAllocAlignedPages(IN UINTN Size, IN UINTN Align, OUT NETCLONE_BUFFER *Out)
{
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS BaseAddr;
  UINTN Pages;
  UINTN ExtraPages;
  UINTN TotalPages;
  UINTN AlignMask;
  UINTN Base;
  UINTN Aligned;

  if ((Out == NULL) || (Size == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(Out, sizeof(*Out));
  if (Align < EFI_PAGE_SIZE)
  {
    Align = EFI_PAGE_SIZE;
  }

  Pages = (Size + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE;
  ExtraPages = (Align + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE;
  TotalPages = Pages + ExtraPages;
  BaseAddr = 0;

  Status = gBS->AllocatePages(AllocateAnyPages, EfiBootServicesData, TotalPages, &BaseAddr);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Base = (UINTN)BaseAddr;
  AlignMask = Align - 1;
  Aligned = (Base + AlignMask) & ~AlignMask;

  Out->Base = (VOID *)Base;
  Out->Pages = TotalPages;
  Out->Aligned = (VOID *)Aligned;
  Out->Size = Size;

  ZeroMem(Out->Aligned, Size);
  return EFI_SUCCESS;
}

STATIC BOOLEAN NetCloneIsAllZero(IN CONST VOID *Buffer, IN UINTN Size)
{
  CONST UINT8 *p;
  UINTN i;

  if ((Buffer == NULL) || (Size == 0))
  {
    return TRUE;
  }

  p = (CONST UINT8 *)Buffer;
  for (i = 0; i < Size; i++)
  {
    if (p[i] != 0)
    {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC VOID NetCloneInitSparseMagic(OUT UINT8 Magic[8])
{
  if (Magic == NULL)
  {
    return;
  }
  Magic[0] = NETCLONE_SPARSE_MAGIC0;
  Magic[1] = NETCLONE_SPARSE_MAGIC1;
  Magic[2] = NETCLONE_SPARSE_MAGIC2;
  Magic[3] = NETCLONE_SPARSE_MAGIC3;
  Magic[4] = NETCLONE_SPARSE_MAGIC4;
  Magic[5] = NETCLONE_SPARSE_MAGIC5;
  Magic[6] = NETCLONE_SPARSE_MAGIC6;
  Magic[7] = NETCLONE_SPARSE_MAGIC7;
}

STATIC BOOLEAN NetCloneIsSparseMagic(IN CONST UINT8 Magic[8])
{
  if (Magic == NULL)
  {
    return FALSE;
  }
  return (BOOLEAN)(Magic[0] == NETCLONE_SPARSE_MAGIC0 &&
                   Magic[1] == NETCLONE_SPARSE_MAGIC1 &&
                   Magic[2] == NETCLONE_SPARSE_MAGIC2 &&
                   Magic[3] == NETCLONE_SPARSE_MAGIC3 &&
                   Magic[4] == NETCLONE_SPARSE_MAGIC4 &&
                   Magic[5] == NETCLONE_SPARSE_MAGIC5 &&
                   Magic[6] == NETCLONE_SPARSE_MAGIC6 &&
                   Magic[7] == NETCLONE_SPARSE_MAGIC7);
}

STATIC VOID NetCloneFreeBuffer(IN OUT NETCLONE_BUFFER *Buf)
{
  if ((Buf != NULL) && (Buf->Base != NULL) && (Buf->Pages != 0))
  {
    gBS->FreePages((EFI_PHYSICAL_ADDRESS)(UINTN)Buf->Base, Buf->Pages);
  }
  if (Buf != NULL)
  {
    ZeroMem(Buf, sizeof(*Buf));
  }
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneFindTargetDisk(OUT EFI_HANDLE *OutHandle, OUT EFI_BLOCK_IO_PROTOCOL **OutBlockIo)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  EFI_HANDLE BestHandle;
  EFI_BLOCK_IO_PROTOCOL *BestBlockIo;
  UINT64 BestLastBlock;

  if ((OutHandle == NULL) || (OutBlockIo == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutHandle = NULL;
  *OutBlockIo = NULL;

  Handles = NULL;
  HandleCount = 0;
  BestHandle = NULL;
  BestBlockIo = NULL;
  BestLastBlock = 0;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++)
  {
    BlockIo = NULL;
    Status = gBS->HandleProtocol(Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo);
    if (EFI_ERROR(Status) || (BlockIo == NULL) || (BlockIo->Media == NULL))
    {
      continue;
    }

    if (BlockIo->Media->RemovableMedia || BlockIo->Media->LogicalPartition)
    {
      continue;
    }

    if (BlockIo->Media->LastBlock > BestLastBlock)
    {
      BestLastBlock = BlockIo->Media->LastBlock;
      BestHandle = Handles[Index];
      BestBlockIo = BlockIo;
    }
  }

  if (Handles != NULL)
  {
    FreePool(Handles);
  }

  if (BestBlockIo == NULL)
  {
    return EFI_NOT_FOUND;
  }

  *OutHandle = BestHandle;
  *OutBlockIo = BestBlockIo;
  return EFI_SUCCESS;
}

STATIC VOID NetClonePrintDiskIdentity(IN EFI_HANDLE Handle, IN EFI_BLOCK_IO_PROTOCOL *Bio);
STATIC VOID NetClonePrintDiskMountedVolumes(IN EFI_HANDLE DiskHandle);
STATIC VOID NetClonePrintDiskInfo(IN EFI_HANDLE DiskHandle, IN EFI_BLOCK_IO_PROTOCOL *BlockIo)
{

  if ((DiskHandle == NULL) || (BlockIo == NULL) || (BlockIo->Media == NULL))
  {
    return;
  }

  Print(L"Target disk: LastBlock=%lu BlockSize=%u IoAlign=%u MediaId=%u\n",
        BlockIo->Media->LastBlock,
        BlockIo->Media->BlockSize,
        BlockIo->Media->IoAlign,
        BlockIo->Media->MediaId);

  Print(L"Selected physical disk identity:\n");
  NetClonePrintDiskIdentity(DiskHandle, BlockIo);
  NetClonePrintDiskMountedVolumes(DiskHandle);
}
STATIC EFI_INPUT_KEY NetCloneReadKey(VOID);

/* Explicit operator policy for ALL four operating roles.
 * FAST skips cryptographic passes, never structural/length/write/flush checks. */
STATIC EFI_STATUS NetCloneAskVerificationPolicy(IN CHAR16 Operation)
{
  EFI_INPUT_KEY K;
  Print(L"\nVerification for mode %c:\n", Operation);
  Print(L"[1] FAST / NO SHA256: perform copy, structural and disk checks stay ON\n");
  Print(L"[2] VERIFY: enable source/received SHA256 and physical read-back where applicable\n");
  if (Operation == L'4') Print(L"Server VERIFY checks source; clients choose read-back independently.\n");
  if (Operation == L'3') Print(L"Client VERIFY compares received bytes to read-back (NOT sender authentication).\n");
  Print(L"Choose 1 or 2 (explicit, no Enter): ");
  {
    NC_GUI_FLOW_ITEM Rows[2];
    ZeroMem(Rows,sizeof(Rows));
    AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"FAST / NO SHA256");
    AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),
               "Structural checks, sector bounds and flush remain mandatory");
    AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"VERIFY / SHA256");
    AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),
               "Additional hashing/read-back where supported (slower)");
    NcGuiPresentOperator(NcGuiScopeVerification,
          Operation==L'4'?"SERVER / VERIFICATION":"CLIENT / VERIFICATION",
          "CHOOSE INTEGRITY POLICY BEFORE ANY DESTRUCTIVE ACTION",
          Operation==L'4'?"SERVER VERIFIES SOURCE; CLIENT SELECTS READ-BACK":
                          "FAST DOES NOT MEAN DATA IS SHA-VERIFIED",
          Rows,2u,0ull,0ull,FALSE);
  }
  K = NetCloneReadKey();
  if (K.UnicodeChar != L'1' && K.UnicodeChar != L'2')
  {
    Print(L"Verification choice cancelled: no disk writes authorized.\n");
    return EFI_ABORTED;
  }
  gNcVerification = (K.UnicodeChar == L'2') ? NC_VERIFY_FULL : NC_VERIFY_FAST;
  Print(L"%c\nVERIFY_POLICY=%s\n", K.UnicodeChar,
         NcVerifyEnabled(gNcVerification) ? L"VERIFY" : L"FAST_NO_SHA");
  return EFI_SUCCESS;
}

STATIC VOID NetCloneInitGop(VOID)
{
  EFI_STATUS Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;

  Gop = NULL;
  Status = gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR(Status) || (Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL))
  {
    Print(L"GOP: not available (%r)\n", Status);
    return;
  }

  Print(L"GOP detected: %ux%u PixelFormat=%d\n",
        Gop->Mode->Info->HorizontalResolution,
        Gop->Mode->Info->VerticalResolution,
        Gop->Mode->Info->PixelFormat);

  if (Gop->Mode->Info->PixelFormat == PixelBltOnly)
  {
    Print(L"GOP note: PixelBltOnly (no direct frame buffer). Using text output only.\n");
  }
}

STATIC VOID NetClonePause(VOID)
{
  if ((gST == NULL) || (gST->ConIn == NULL))
  {
    gBS->Stall(3 * 1000 * 1000);
    return;
  }
  if(gNcGui.Enabled)
    NcGuiPresentOperator(NcGuiScopeClientResult,
       gNcGuiClientRole?"CLIENT / STOPPED":"SERVER / SETUP STOPPED",
       "NO SUCCESS DECLARED / REVIEW THE DIAGNOSTIC LOG",
       "ANY KEY ACKNOWLEDGES. NO DISK OPERATION IS AUTOMATIC.",
       NULL,0u,0ull,0ull,TRUE);
  Print(L"Press any key to continue...\n");
  (VOID)NetCloneReadKey();
  if(gNcGui.Enabled) NcServerGuiClose(&gNcGui);
}

STATIC EFI_INPUT_KEY NetCloneReadKey(VOID)
{
  EFI_INPUT_KEY Key;
  EFI_STATUS Status;
  UINT32 IdleTicks=0u;
  ZeroMem(&Key,sizeof(Key));
  if(gST==NULL || gST->ConIn==NULL) return Key;
  /* A PXE firmware may not signal WaitForKey after graphical mode changes.
   * Poll the primary UEFI input protocol directly. No wait-event deadlock,
   * and a 30s heartbeat proves the menu is alive on a serial/text console. */
  for(;;)
  {
    Status=gST->ConIn->ReadKeyStroke(gST->ConIn,&Key);
    if(Status==EFI_NOT_READY)
    {
      gBS->Stall(10000u);
      if(++IdleTicks>=3000u)
      {
        IdleTicks=0u;
        Print(L"INPUT_IDLE: waiting for UEFI keyboard. Press listed key.\n");
      }
      continue;
    }
    if(EFI_ERROR(Status))
    {
      Print(L"INPUT_ERROR=%r; no destructive action authorized.\n",Status);
      ZeroMem(&Key,sizeof(Key));
      return Key;
    }
    /* G only changes presentation mode; no disk or send authorization. */
    if(!gNcReadingHostname && !gNcReadingCaptureName &&
       (Key.UnicodeChar==L'G'||Key.UnicodeChar==L'g'))
     {
       NcUiToggleGraphics();
       ZeroMem(&Key,sizeof(Key));
       continue;
     }
    return Key;
  }
}

STATIC BOOLEAN NetCloneTryReadKey(OUT EFI_INPUT_KEY *OutKey)
{
  EFI_STATUS Status;

  if (OutKey != NULL)
  {
    ZeroMem(OutKey, sizeof(*OutKey));
  }

  if ((gST == NULL) || (gST->ConIn == NULL))
  {
    return FALSE;
  }

  Status = gST->ConIn->ReadKeyStroke(gST->ConIn, OutKey);
  return (BOOLEAN)!EFI_ERROR(Status);
}


STATIC VOID NcProvisionShowTyping(IN CONST CHAR16 *Buffer)
{
  NC_GUI_FLOW_ITEM Row;
  CHAR8 Name[NC_PROV_NAME_SIZE];
  UINTN I;
  ZeroMem(&Row,sizeof(Row));
  ZeroMem(Name,sizeof(Name));
  for(I=0u;I+1u<NC_PROV_NAME_SIZE && Buffer[I]!=0u;I++)
    Name[I]=(CHAR8)((Buffer[I]>=32u && Buffer[I]<=126u)?Buffer[I]:'?');
  AsciiSPrint(Row.Title,sizeof(Row.Title),"STATION: %a",Name[0]!=0?Name:"(TYPE NAME)");
  AsciiSPrint(Row.Description,sizeof(Row.Description),
      "15 characters max, ENTER confirms");
  NcGuiPresentOperator(NcGuiScopeVerification,"TARGET COMPUTER NAME",
      "LAB-01 ... LAB-14 / EACH CLIENT UNIQUE",
      "THE WINDOWS TASK APPLIES THIS AFTER PHYSICAL RESTORE",
      &Row,1u,0ull,0ull,FALSE);
}
STATIC EFI_STATUS NetCloneReadLine(OUT CHAR16 *Buf, IN UINTN MaxChars)
{
  UINTN Len;

  if ((Buf == NULL) || (MaxChars < 2))
  {
    return EFI_INVALID_PARAMETER;
  }

  Len = 0;
  Buf[0] = L'\0';

  for (;;)
  {
    EFI_INPUT_KEY Key = NetCloneReadKey();
    CHAR16 Ch = Key.UnicodeChar;

    if ((Ch == L'\r') || (Ch == L'\n'))
    {
      Print(L"\n");
      Buf[Len] = L'\0';
      return EFI_SUCCESS;
    }

    if (Ch == L'\b')
    {
      if (Len > 0)
      {
        Len--;
        Buf[Len] = L'\0';
        // Erase last char on screen.
        Print(L"\b \b");
        if(gNcReadingHostname)NcProvisionShowTyping(Buf);
      }
      continue;
    }

    // Only accept printable ASCII-ish characters for simple numeric input.
    if ((Ch >= 0x20) && (Ch <= 0x7E))
    {
      if (Len + 1 < MaxChars)
      {
        Buf[Len++] = Ch;
        Buf[Len] = L'\0';
        Print(L"%c", Ch);
        if(gNcReadingHostname)NcProvisionShowTyping(Buf);
      }
    }
  }
}


/* Identical source images can carry one fixed Windows SYSTEM agent. The
 * per-machine hostname is staged only in local firmware variable storage
 * following a successful EFI disk Flush. No arbitrary remote commands. */
STATIC EFI_STATUS NcProvisionClearOldJob(VOID)
{
  EFI_STATUS S=gRT->SetVariable((CHAR16 *)gNcProvisionVar,
                    &gNcProvisionGuid,0u,0u,NULL);
  if(S==EFI_SUCCESS || S==EFI_NOT_FOUND) return EFI_SUCCESS;
  Print(L"PROVISION_STALE_JOB_CLEAR_FAILED=%r; no destructive write authorized\n",S);
  return S;
}
STATIC EFI_STATUS NcProvisionStageJob(VOID)
{
  EFI_STATUS S;
  UINT8 Data[NC_PROV_JOB_SIZE];
  if(!NcProvMakeJob(Data,gNcClientHostname)) return EFI_INVALID_PARAMETER;
  S=gRT->SetVariable((CHAR16 *)gNcProvisionVar,&gNcProvisionGuid,
       EFI_VARIABLE_NON_VOLATILE|EFI_VARIABLE_BOOTSERVICE_ACCESS|
       EFI_VARIABLE_RUNTIME_ACCESS,NC_PROV_JOB_SIZE,Data);
  if(EFI_ERROR(S))
    Print(L"PROVISION_STAGING_FAILED=%r name=%a (clone content unchanged)\n",
          S,gNcClientHostname);
  else
    Print(L"PROVISION_JOB_STAGED name=%a Windows rename NOT YET confirmed\n",
          gNcClientHostname);
  return S;
}
STATIC EFI_STATUS NcProvisionAskName(VOID)
{
  EFI_STATUS S;
  CHAR16 Input[NC_PROV_NAME_SIZE];
  UINT8 Name[NC_PROV_NAME_SIZE];
  UINTN I;
  NC_GUI_FLOW_ITEM Rows[2];
  ZeroMem(Input,sizeof(Input));ZeroMem(Name,sizeof(Name));
  ZeroMem(Rows,sizeof(Rows));
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"ENTER UNIQUE WINDOWS HOSTNAME");
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),
      "LAB-01 ... LAB-14; one per physical station");
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"FIRST BOOT PROVISIONING");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),
      "Windows agent MUST be installed in source image");
  NcGuiPresentOperator(NcGuiScopeVerification,"WINDOWS STATION IDENTITY",
      "TYPE A-Z / 0-9 / DASH; ENTER CONFIRMS",
      "NAME STAGED AFTER RESTORE; RENAME HAPPENS ON WINDOWS START",
      Rows,2u,0ull,0ull,FALSE);
  Print(L"\nClient hostname (for example LAB-01), then Enter: ");
  gNcReadingHostname=TRUE;
  S=NetCloneReadLine(Input,NC_PROV_NAME_SIZE);
  gNcReadingHostname=FALSE;
  if(EFI_ERROR(S))return S;
  for(I=0u;I<NC_PROV_NAME_SIZE && Input[I]!=0u;I++)
  {
    CHAR16 Ch=Input[I];
    if(Ch>=L'a' && Ch<=L'z')Ch=(CHAR16)(Ch-L'a'+L'A');
    if(Ch>127u) return EFI_INVALID_PARAMETER;
    Name[I]=(UINT8)Ch;
  }
  if(!NcProvValidName(Name))
  {
    Print(L"INVALID_HOSTNAME; 1-15 uppercase letters/digits/hyphens, "
          L"at least one letter, no edge hyphen\n");
    return EFI_INVALID_PARAMETER;
  }
  CopyMem(gNcClientHostname,Name,sizeof(Name));
  Print(L"CLIENT_NAME_SELECTED=%a (not yet server-approved)\n",gNcClientHostname);
  return EFI_SUCCESS;
}
STATIC BOOLEAN NetCloneParseU32Dec(IN CONST CHAR16 *Str, OUT UINT32 *OutVal)
{
  UINT64 Val;
  UINTN i;

  if ((Str == NULL) || (OutVal == NULL))
  {
    return FALSE;
  }

  Val = 0;
  i = 0;
  if (Str[0] == L'\0')
  {
    return FALSE;
  }

  while (Str[i] != L'\0')
  {
    CHAR16 c = Str[i];
    if (c < L'0' || c > L'9')
    {
      return FALSE;
    }
    Val = (Val * 10ull) + (UINT64)(c - L'0');
    if (Val > 0xFFFFFFFFull)
    {
      return FALSE;
    }
    i++;
  }

  *OutVal = (UINT32)Val;
  return TRUE;
}

STATIC BOOLEAN NetCloneParseIpv4(IN CONST CHAR16 *Str, OUT EFI_IPv4_ADDRESS *OutIp)
{
  CHAR16 Part[4][4];
  UINTN PartIdx;
  UINTN CharIdx;
  UINTN i;
  UINT32 v;

  if ((Str == NULL) || (OutIp == NULL))
  {
    return FALSE;
  }

  ZeroMem(OutIp, sizeof(*OutIp));
  ZeroMem(Part, sizeof(Part));

  PartIdx = 0;
  CharIdx = 0;
  for (i = 0; Str[i] != L'\0'; i++)
  {
    CHAR16 c = Str[i];
    if (c == L'.')
    {
      if (PartIdx >= 3 || CharIdx == 0)
      {
        return FALSE;
      }
      PartIdx++;
      CharIdx = 0;
      continue;
    }
    if (c < L'0' || c > L'9')
    {
      return FALSE;
    }
    if (CharIdx >= 3)
    {
      return FALSE;
    }
    Part[PartIdx][CharIdx++] = c;
  }
  if (PartIdx != 3 || CharIdx == 0)
  {
    return FALSE;
  }

  for (i = 0; i < 4; i++)
  {
    if (!NetCloneParseU32Dec(Part[i], &v) || v > 255)
    {
      return FALSE;
    }
    OutIp->Addr[i] = (UINT8)v;
  }
  return TRUE;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetClonePromptIpv4(
    IN CONST CHAR16 *Prompt,
    IN EFI_IPv4_ADDRESS DefaultIp,
    OUT EFI_IPv4_ADDRESS *OutIp)
{
  CHAR16 Line[64];
  EFI_IPv4_ADDRESS Ip;

  if ((Prompt == NULL) || (OutIp == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Print(L"%s (default %d.%d.%d.%d): ",
        Prompt,
        DefaultIp.Addr[0], DefaultIp.Addr[1], DefaultIp.Addr[2], DefaultIp.Addr[3]);
  ZeroMem(Line, sizeof(Line));
  (VOID) NetCloneReadLine(Line, (UINTN)(sizeof(Line) / sizeof(Line[0])));
  if (Line[0] == L'\0')
  {
    *OutIp = DefaultIp;
    return EFI_SUCCESS;
  }
  if (!NetCloneParseIpv4(Line, &Ip))
  {
    Print(L"Invalid IPv4: %s\n", Line);
    return EFI_INVALID_PARAMETER;
  }
  *OutIp = Ip;
  return EFI_SUCCESS;
}

#define NETCLONE_DHCP_SERVER_PORT 67
#define NETCLONE_DHCP_CLIENT_PORT 68
#define NETCLONE_TFTP_PORT 69
#define NETCLONE_PXE_PROXY_PORT 4011

#define NETCLONE_DHCP_MAGIC_COOKIE 0x63825363u

#pragma pack(push, 1)
typedef struct
{
  UINT8 Op;
  UINT8 Htype;
  UINT8 Hlen;
  UINT8 Hops;
  UINT32 Xid;
  UINT16 Secs;
  UINT16 Flags;
  UINT32 Ciaddr;
  UINT32 Yiaddr;
  UINT32 Siaddr;
  UINT32 Giaddr;
  UINT8 Chaddr[16];
  UINT8 Sname[64];
  UINT8 File[128];
  UINT32 Magic;
  UINT8 Options[1];
} NETCLONE_DHCP_HDR;
#pragma pack(pop)

typedef struct
{
  BOOLEAN InUse;
  UINT8 Mac[16];
  UINT8 Hlen;
  EFI_IPv4_ADDRESS Ip;
} NETCLONE_DHCP_LEASE;

STATIC UINT32 NetCloneIpv4ToU32(IN EFI_IPv4_ADDRESS Ip)
{
  return ((UINT32)Ip.Addr[0] << 24) | ((UINT32)Ip.Addr[1] << 16) | ((UINT32)Ip.Addr[2] << 8) | ((UINT32)Ip.Addr[3]);
}

STATIC EFI_IPv4_ADDRESS NetCloneU32ToIpv4(IN UINT32 V)
{
  EFI_IPv4_ADDRESS Ip;
  Ip.Addr[0] = (UINT8)((V >> 24) & 0xFF);
  Ip.Addr[1] = (UINT8)((V >> 16) & 0xFF);
  Ip.Addr[2] = (UINT8)((V >> 8) & 0xFF);
  Ip.Addr[3] = (UINT8)(V & 0xFF);
  return Ip;
}

STATIC BOOLEAN NetCloneMacEqual(IN CONST UINT8 *A, IN CONST UINT8 *B, IN UINT8 Len)
{
  UINTN i;
  for (i = 0; i < Len; i++)
  {
    if (A[i] != B[i])
    {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC NETCLONE_DHCP_LEASE *NetCloneFindOrAllocLease(
    IN OUT NETCLONE_DHCP_LEASE *Leases,
    IN UINTN LeaseCount,
    IN CONST UINT8 *Mac,
    IN UINT8 Hlen,
    IN EFI_IPv4_ADDRESS PoolStart,
    IN EFI_IPv4_ADDRESS PoolEnd)
{
  UINTN i;
  UINT32 Start;
  UINT32 End;
  UINT32 Candidate;

  if ((Leases == NULL) || (Mac == NULL) || (LeaseCount == 0) || (Hlen == 0))
  {
    return NULL;
  }

  for (i = 0; i < LeaseCount; i++)
  {
    if (Leases[i].InUse && (Leases[i].Hlen == Hlen) && NetCloneMacEqual(Leases[i].Mac, Mac, Hlen))
    {
      return &Leases[i];
    }
  }

  Start = NetCloneIpv4ToU32(PoolStart);
  End = NetCloneIpv4ToU32(PoolEnd);
  if (Start > End)
  {
    return NULL;
  }

  for (Candidate = Start; Candidate <= End; Candidate++)
  {
    EFI_IPv4_ADDRESS Ip = NetCloneU32ToIpv4(Candidate);
    BOOLEAN Taken = FALSE;

    for (i = 0; i < LeaseCount; i++)
    {
      if (Leases[i].InUse && (NetCloneIpv4ToU32(Leases[i].Ip) == Candidate))
      {
        Taken = TRUE;
        break;
      }
    }
    if (Taken)
    {
      continue;
    }

    for (i = 0; i < LeaseCount; i++)
    {
      if (!Leases[i].InUse)
      {
        Leases[i].InUse = TRUE;
        Leases[i].Hlen = Hlen;
        ZeroMem(Leases[i].Mac, sizeof(Leases[i].Mac));
        CopyMem(Leases[i].Mac, Mac, Hlen);
        Leases[i].Ip = Ip;
        return &Leases[i];
      }
    }
  }

  return NULL;
}

STATIC UINT8 NetCloneDhcpGetMsgType(IN CONST UINT8 *Options, IN UINTN OptionsLen)
{
  UINTN i;
  if ((Options == NULL) || (OptionsLen == 0))
  {
    return 0;
  }
  i = 0;
  while (i < OptionsLen)
  {
    UINT8 Code = Options[i++];
    if (Code == 0xFF)
    {
      break;
    }
    if (Code == 0x00)
    {
      continue;
    }
    if (i >= OptionsLen)
    {
      break;
    }
    UINT8 Len = Options[i++];
    if (i + Len > OptionsLen)
    {
      break;
    }
    if (Code == 53 && Len == 1)
    {
      return Options[i];
    }
    i += Len;
  }
  return 0;
}

// Only Ethernet BOOTREQUEST/DISCOVER or REQUEST packets are eligible for
// DHCP/ProxyDHCP replies. Never respond to our own OFFER/ACK BOOTREPLY packets:
// in OVMF multicast labs that caused a 1,000-packet/s amplification loop and
// crowded out the actual disk multicast traffic.
STATIC BOOLEAN NetCloneDhcpIsBootRequest(IN CONST NETCLONE_DHCP_HDR *Req, IN UINTN PacketLen)
{
  UINTN OptionOffset;
  UINT8 Type;

  if (Req == NULL || PacketLen < sizeof(NETCLONE_DHCP_HDR) ||
      Req->Op != 1 || Req->Htype != 1 || Req->Hlen != 6)
  {
    return FALSE;
  }
  OptionOffset = (UINTN)((CONST UINT8 *)Req->Options - (CONST UINT8 *)Req);
  if (PacketLen <= OptionOffset)
  {
    return FALSE;
  }
  Type = NetCloneDhcpGetMsgType(Req->Options, PacketLen - OptionOffset);
  if (Type != 1u && Type != 3u)
    return FALSE;
  /* DHCP is never the multicast eligibility signal. Only serve actual UEFI
   * PXE/UEFI x64 boot discovery here; Windows DHCP leases are ignored. */
  return NcPxeBootEligible(Req->Options, PacketLen - OptionOffset);
}

STATIC UINTN NetCloneDhcpAppendOption(IN OUT UINT8 *Opt, IN UINTN Cap, IN UINTN Off, IN UINT8 Code, IN CONST VOID *Data, IN UINT8 Len)
{
  if ((Opt == NULL) || (Off + 2u + (UINTN)Len > Cap))
  {
    return Off;
  }
  Opt[Off++] = Code;
  Opt[Off++] = Len;
  if (Len != 0 && Data != NULL)
  {
    CopyMem(&Opt[Off], Data, Len);
  }
  Off += Len;
  return Off;
}

STATIC VOID EFIAPI NetCloneOnEventNoop(IN EFI_EVENT Event, IN VOID *Context)
{
  (VOID) Event;
  (VOID) Context;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneUdp4SendBlocking(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN EFI_IPv4_ADDRESS DstIp,
    IN UINT16 DstPort,
    IN VOID *Buf,
    IN UINTN Len)
{
  EFI_STATUS Status;
  EFI_EVENT Event;
  EFI_UDP4_COMPLETION_TOKEN Token;
  EFI_UDP4_TRANSMIT_DATA Tx;
  EFI_UDP4_SESSION_DATA Sess;
  UINTN Index;

  if ((Udp4 == NULL) || (Buf == NULL) || (Len == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  Event = NULL;
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnEventNoop, NULL, &Event);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  ZeroMem(&Sess, sizeof(Sess));
  Sess.SourcePort = 0;
  Sess.DestinationPort = DstPort;
  CopyMem(&Sess.DestinationAddress, &DstIp, sizeof(Sess.DestinationAddress));

  ZeroMem(&Tx, sizeof(Tx));
  Tx.UdpSessionData = &Sess;
  Tx.DataLength = (UINT32)Len;
  Tx.FragmentCount = 1;
  Tx.FragmentTable[0].FragmentLength = (UINT32)Len;
  Tx.FragmentTable[0].FragmentBuffer = Buf;

  ZeroMem(&Token, sizeof(Token));
  Token.Event = Event;
  Token.Packet.TxData = &Tx;

  Status = Udp4->Transmit(Udp4, &Token);
  if (EFI_ERROR(Status))
  {
    gBS->CloseEvent(Event);
    return Status;
  }

  // Wait for completion.
  Status = gBS->WaitForEvent(1, &Event, &Index);
  gBS->CloseEvent(Event);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  return Token.Status;
}

STATIC EFI_STATUS NetCloneUdp4SendBlockingFrom(
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN UINT16 SrcPort,
    IN EFI_IPv4_ADDRESS DstIp,
    IN UINT16 DstPort,
    IN VOID *Buf,
    IN UINTN Len)
{
  EFI_STATUS Status;
  EFI_EVENT Event;
  EFI_UDP4_COMPLETION_TOKEN Token;
  EFI_UDP4_TRANSMIT_DATA Tx;
  EFI_UDP4_SESSION_DATA Sess;
  EFI_UDP4_CONFIG_DATA Cfg;

  if ((Udp4 == NULL) || (Buf == NULL) || (Len == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  Event = NULL;
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnEventNoop, NULL, &Event);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERR(NC_E_UDP_CREATE_EVENT_FAIL, Status, L"CreateEvent for UDP4 tx failed");
    return Status;
  }

  ZeroMem(&Sess, sizeof(Sess));
  // Some PXE firmwares are picky about the source IP.
  // Ensure we transmit from the configured station address, not 0.0.0.0.
  ZeroMem(&Cfg, sizeof(Cfg));
  Status = Udp4->GetModeData(Udp4, &Cfg, NULL, NULL, NULL);
  if (!EFI_ERROR(Status))
  {
    Sess.SourceAddress = Cfg.StationAddress;
  }
  Sess.SourcePort = SrcPort;
  Sess.DestinationPort = DstPort;
  CopyMem(&Sess.DestinationAddress, &DstIp, sizeof(Sess.DestinationAddress));

  ZeroMem(&Tx, sizeof(Tx));
  Tx.UdpSessionData = &Sess;
  Tx.DataLength = (UINT32)Len;
  Tx.FragmentCount = 1;
  Tx.FragmentTable[0].FragmentLength = (UINT32)Len;
  Tx.FragmentTable[0].FragmentBuffer = Buf;

  ZeroMem(&Token, sizeof(Token));
  Token.Event = Event;
  Token.Packet.TxData = &Tx;
  Token.Status = EFI_NOT_READY;

  Status = Udp4->Transmit(Udp4, &Token);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERR(NC_E_UDP_TX_SUBMIT_FAIL, Status, L"UDP4 Transmit() submit failed");
    gBS->CloseEvent(Event);
    return Status;
  }

  // Some firmwares return EFI_INVALID_PARAMETER from WaitForEvent in certain contexts.
  // Use a Poll-based completion loop instead; it avoids hard-freezing the client while NACKing.
  {
    UINT64 StartUs;
    EFI_STATUS PollSt;

    StartUs = NetCloneGetTimeUs();
    while (Token.Status == EFI_NOT_READY)
    {
      PollSt = Udp4->Poll(Udp4);
      NcClientRxDrainAfterPoll(Udp4);
      if (EFI_ERROR(PollSt) && (PollSt != EFI_NOT_READY))
      {
        NC_LOG_ERR(NC_E_UDP_TX_POLL_FAIL, PollSt, L"UDP4 Poll() failed while waiting for tx completion");
        break;
      }
      if ((NetCloneGetTimeUs() - StartUs) >= 200000ull)
      {
        // 200ms timeout is plenty for a small NACK/control packet.
        break;
      }
      gBS->Stall(50);
    }

    if (Token.Status == EFI_NOT_READY)
    {
      /* The event and stack TX state must remain alive through cancellation. */
      (VOID) NetCloneUdp4CancelAndDrain(Udp4, &Token);
      gBS->CloseEvent(Event);
      NC_LOG_ERR(NC_E_UDP_TX_TIMEOUT, EFI_TIMEOUT, L"UDP4 control tx timeout/cancelled");
      return EFI_TIMEOUT;
    }
    gBS->CloseEvent(Event);
    if (EFI_ERROR(Token.Status))
    {
      NC_LOG_ERR(NC_E_UDP_TX_TOKEN_FAIL, Token.Status, L"UDP4 tx completion token failed");
    }
    return Token.Status;
  }
}

STATIC EFI_STATUS NetCloneOpenUdp4OnController(
    IN EFI_HANDLE Controller,
    IN EFI_IPv4_ADDRESS Station,
    IN EFI_IPv4_ADDRESS Mask,
    IN UINT16 StationPort,
    IN BOOLEAN AcceptBroadcast,
    OUT EFI_HANDLE *OutChild,
    OUT EFI_UDP4_PROTOCOL **OutUdp4)
{
  EFI_STATUS Status;
  EFI_SERVICE_BINDING_PROTOCOL *Udp4Sb;
  EFI_HANDLE Child;
  EFI_UDP4_PROTOCOL *Udp4;
  EFI_UDP4_CONFIG_DATA Cfg;

  if ((Controller == NULL) || (OutChild == NULL) || (OutUdp4 == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  *OutChild = NULL;
  *OutUdp4 = NULL;

  Udp4Sb = NULL;
  Status = gBS->HandleProtocol(Controller, &gEfiUdp4ServiceBindingProtocolGuid, (VOID **)&Udp4Sb);
  if (EFI_ERROR(Status) || (Udp4Sb == NULL))
  {
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_UDP_OPEN_SB_FAIL, Status, L"HandleProtocol(Udp4ServiceBinding) failed");
    }
    return EFI_NOT_FOUND;
  }

  Child = NULL;
  Status = Udp4Sb->CreateChild(Udp4Sb, &Child);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Udp4 = NULL;
  Status = gBS->HandleProtocol(Child, &gEfiUdp4ProtocolGuid, (VOID **)&Udp4);
  if (EFI_ERROR(Status) || (Udp4 == NULL))
  {
    (VOID) Udp4Sb->DestroyChild(Udp4Sb, Child);
    return EFI_NOT_FOUND;
  }

  ZeroMem(&Cfg, sizeof(Cfg));
  Cfg.AcceptBroadcast = AcceptBroadcast;
  Cfg.AcceptPromiscuous = FALSE;
  // Explicit port binding prevents DHCP, TFTP, NACK and READY from
  // receiving each other's datagrams on different UDP ports.
  Cfg.AcceptAnyPort = FALSE;
  Cfg.AllowDuplicatePort = FALSE;
  Cfg.TimeToLive = 64;
  Cfg.DoNotFragment = FALSE;
  Cfg.ReceiveTimeout = 0;
  Cfg.TransmitTimeout = 0;
  Cfg.UseDefaultAddress = FALSE;
  Cfg.StationAddress = Station;
  Cfg.SubnetMask = Mask;
  Cfg.StationPort = StationPort;
  Cfg.RemotePort = 0;

  Status = Udp4->Configure(Udp4, &Cfg);
  if (EFI_ERROR(Status))
  {
    (VOID) Udp4Sb->DestroyChild(Udp4Sb, Child);
    return Status;
  }

  *OutChild = Child;
  *OutUdp4 = Udp4;
  return EFI_SUCCESS;
}

STATIC VOID NetCloneCloseUdp4ChildOnController(
    IN EFI_HANDLE Controller,
    IN OUT EFI_HANDLE *InOutChild,
    IN OUT EFI_UDP4_PROTOCOL **InOutUdp4)
{
  EFI_SERVICE_BINDING_PROTOCOL *Udp4Sb;
  EFI_HANDLE Child;

  if ((Controller == NULL) || (InOutChild == NULL) || (InOutUdp4 == NULL))
  {
    return;
  }

  if (*InOutUdp4 != NULL)
  {
    (VOID)(*InOutUdp4)->Configure(*InOutUdp4, NULL);
    *InOutUdp4 = NULL;
  }

  Child = *InOutChild;
  if (Child != NULL)
  {
    Udp4Sb = NULL;
    if (!EFI_ERROR(gBS->HandleProtocol(Controller, &gEfiUdp4ServiceBindingProtocolGuid, (VOID **)&Udp4Sb)) && (Udp4Sb != NULL))
    {
      (VOID)Udp4Sb->DestroyChild(Udp4Sb, Child);
    }
    *InOutChild = NULL;
  }
}

STATIC VOID NetCloneCtrlSockCloseOnController(IN EFI_HANDLE Controller, IN OUT NETCLONE_CTRL_SOCKET *S)
{
  if (S == NULL)
  {
    return;
  }

  if (S->RxEvent != NULL)
  {
    gBS->CloseEvent(S->RxEvent);
    S->RxEvent = NULL;
  }

  NetCloneCloseUdp4ChildOnController(Controller, &S->Child, &S->Udp4);

  ZeroMem(&S->RxToken, sizeof(S->RxToken));
  S->RxDone = FALSE;
}

typedef struct
{
  EFI_HANDLE Child;
  EFI_UDP4_PROTOCOL *Udp4;
  EFI_EVENT RxEvent;
  EFI_UDP4_COMPLETION_TOKEN RxToken;
  volatile BOOLEAN RxDone;
} NETCLONE_UDP_RX_SOCKET;

STATIC VOID EFIAPI NetCloneOnUdpRxComplete(IN EFI_EVENT Event, IN VOID *Context)
{
  NETCLONE_UDP_RX_SOCKET *S = (NETCLONE_UDP_RX_SOCKET *)Context;
  (VOID) Event;
  if (S != NULL)
  {
    S->RxDone = TRUE;
  }
}

STATIC EFI_STATUS NetCloneUdpArmReceive(IN OUT NETCLONE_UDP_RX_SOCKET *S)
{
  EFI_STATUS Status;
  if ((S == NULL) || (S->Udp4 == NULL) || (S->RxEvent == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  S->RxDone = FALSE;
  ZeroMem(&S->RxToken, sizeof(S->RxToken));
  S->RxToken.Event = S->RxEvent;
  S->RxToken.Packet.RxData = NULL;
  Status = S->Udp4->Receive(S->Udp4, &S->RxToken);
  return Status;
}

STATIC EFI_STATUS NetCloneGetLoadedImageBytes(
    IN EFI_HANDLE ImageHandle,
    OUT VOID **OutBase,
    OUT UINTN *OutSize)
{
  EFI_STATUS Status;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;

  if ((OutBase == NULL) || (OutSize == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  *OutBase = NULL;
  *OutSize = 0;

  Loaded = NULL;
  Status = gBS->HandleProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR(Status) || (Loaded == NULL) || (Loaded->ImageBase == NULL) || (Loaded->ImageSize == 0))
  {
    return EFI_NOT_FOUND;
  }

  *OutBase = Loaded->ImageBase;
  *OutSize = (UINTN)Loaded->ImageSize;
  return EFI_SUCCESS;
}

typedef struct
{
  BOOLEAN Active;
  EFI_IPv4_ADDRESS ClientIp;
  UINT16 ClientPort;
  UINT16 ServerPort;
  NETCLONE_UDP_RX_SOCKET Sock;
  UINT16 BlockSize;
  UINT16 NextBlock;
  BOOLEAN AwaitAck0;
  BOOLEAN WantsOptions;
  BOOLEAN OptReqBlkSize;
  BOOLEAN OptReqTsize;
  UINT32 LastSendTickMs;
  UINT32 RetryCount;
  UINTN FileSize;
  CONST UINT8 *FileBase;
  BOOLEAN SentLast;
  NETCLONE_SERVER_STATS *Stats;
} NETCLONE_TFTP_SESSION;

#define NETCLONE_TFTP_RETX_MS 800u
#define NETCLONE_TFTP_MAX_RETRIES 25u

STATIC NC_MAYBE_UNUSED VOID NetCloneTftpCloseSession(IN OUT NETCLONE_TFTP_SESSION *S)
{
  if (S == NULL)
  {
    return;
  }
  ZeroMem(S, sizeof(*S));
}

STATIC UINT16 NetCloneAllocTftpServerPort(VOID)
{
  // Use a stable ephemeral range that avoids well-known ports.
  // Many TFTP servers use ephemeral ports; the PXE client should accept the server TID.
  STATIC UINT16 Next = 30000;
  UINT16 Port = Next;
  Next++;
  if (Next < 30000 || Next > 39999)
  {
    Next = 30000;
  }
  return Port;
}

STATIC VOID NetCloneTftpCloseSessionOnController(IN EFI_HANDLE Controller, IN OUT NETCLONE_TFTP_SESSION *S)
{
  EFI_SERVICE_BINDING_PROTOCOL *Udp4Sb;

  if (S == NULL)
  {
    return;
  }

  if (S->Stats != NULL)
  {
    S->Stats->TftpSessionsClosed++;
  }

  if (S->Sock.RxEvent != NULL)
  {
    gBS->CloseEvent(S->Sock.RxEvent);
    S->Sock.RxEvent = NULL;
  }
  if (S->Sock.Udp4 != NULL)
  {
    (VOID) S->Sock.Udp4->Configure(S->Sock.Udp4, NULL);
    S->Sock.Udp4 = NULL;
  }

  if (S->Sock.Child != NULL)
  {
    Udp4Sb = NULL;
    if (!EFI_ERROR(gBS->HandleProtocol(Controller, &gEfiUdp4ServiceBindingProtocolGuid, (VOID **)&Udp4Sb)) && (Udp4Sb != NULL))
    {
      (VOID) Udp4Sb->DestroyChild(Udp4Sb, S->Sock.Child);
    }
    S->Sock.Child = NULL;
  }

  ZeroMem(S, sizeof(*S));
}

STATIC EFI_STATUS NetCloneTftpStartSession(
    IN EFI_HANDLE Controller,
    IN EFI_IPv4_ADDRESS ServerIp,
    IN EFI_IPv4_ADDRESS Mask,
    IN EFI_IPv4_ADDRESS ClientIp,
    IN UINT16 ClientPort,
    IN CONST UINT8 *FileBase,
    IN UINTN FileSize,
    IN UINT16 BlockSize,
    OUT NETCLONE_TFTP_SESSION *Out)
{
  EFI_STATUS Status;

  if ((Out == NULL) || (FileBase == NULL) || (FileSize == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(Out, sizeof(*Out));
  Out->Active = TRUE;
  Out->ClientIp = ClientIp;
  Out->ClientPort = ClientPort;
  Out->ServerPort = NetCloneAllocTftpServerPort();
  Out->BlockSize = (BlockSize == 0) ? 512 : BlockSize;
  if (Out->BlockSize > 512)
  {
    // Keep initial implementation maximally compatible.
    Out->BlockSize = 512;
  }
  Out->NextBlock = 1;
  Out->AwaitAck0 = FALSE;
  Out->WantsOptions = FALSE;
  Out->OptReqBlkSize = FALSE;
  Out->OptReqTsize = FALSE;
  Out->LastSendTickMs = 0;
  Out->RetryCount = 0;
  Out->FileBase = FileBase;
  Out->FileSize = FileSize;
  Out->SentLast = FALSE;

  ZeroMem(&Out->Sock, sizeof(Out->Sock));
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnUdpRxComplete, &Out->Sock, &Out->Sock.RxEvent);
  if (EFI_ERROR(Status))
  {
    Out->Active = FALSE;
    return Status;
  }

  Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, Out->ServerPort, FALSE, &Out->Sock.Child, &Out->Sock.Udp4);
  if (EFI_ERROR(Status))
  {
    gBS->CloseEvent(Out->Sock.RxEvent);
    ZeroMem(Out, sizeof(*Out));
    return Status;
  }

  (VOID) NetCloneUdpArmReceive(&Out->Sock);
  return EFI_SUCCESS;
}

STATIC NETCLONE_TFTP_SESSION *NetCloneTftpFindSession(
    IN OUT NETCLONE_TFTP_SESSION *Sessions,
    IN UINTN Count,
    IN EFI_IPv4_ADDRESS ClientIp,
    IN UINT16 ClientPort)
{
  UINTN i;
  if (Sessions == NULL)
  {
    return NULL;
  }
  for (i = 0; i < Count; i++)
  {
    if (Sessions[i].Active &&
        (CompareMem(&Sessions[i].ClientIp, &ClientIp, sizeof(ClientIp)) == 0) &&
        (Sessions[i].ClientPort == ClientPort))
    {
      return &Sessions[i];
    }
  }
  return NULL;
}

STATIC NETCLONE_TFTP_SESSION *NetCloneTftpAllocSession(
    IN OUT NETCLONE_TFTP_SESSION *Sessions,
    IN UINTN Count)
{
  UINTN i;
  if (Sessions == NULL)
  {
    return NULL;
  }
  for (i = 0; i < Count; i++)
  {
    if (!Sessions[i].Active)
    {
      return &Sessions[i];
    }
  }
  return NULL;
}

STATIC BOOLEAN NetCloneAsciiEqualsInsensitive(
    IN CONST CHAR8 *A,
    IN CONST CHAR8 *B)
{
  UINTN i;
  if ((A == NULL) || (B == NULL))
  {
    return FALSE;
  }
  for (i = 0; A[i] != 0 && B[i] != 0; i++)
  {
    CHAR8 Ca = A[i];
    CHAR8 Cb = B[i];
    if (Ca >= 'A' && Ca <= 'Z')
      Ca = (CHAR8)(Ca - 'A' + 'a');
    if (Cb >= 'A' && Cb <= 'Z')
      Cb = (CHAR8)(Cb - 'A' + 'a');
    if (Ca != Cb)
    {
      return FALSE;
    }
  }
  return (BOOLEAN)(A[i] == 0 && B[i] == 0);
}

STATIC BOOLEAN NetCloneParseU32DecAscii(IN CONST CHAR8 *Str, OUT UINT32 *OutVal)
{
  UINT32 Val;
  UINTN i;

  if ((Str == NULL) || (OutVal == NULL))
  {
    return FALSE;
  }

  Val = 0;
  if (Str[0] == 0)
  {
    return FALSE;
  }

  for (i = 0; Str[i] != 0; i++)
  {
    CHAR8 C = Str[i];
    if (C < '0' || C > '9')
    {
      return FALSE;
    }
    if (Val > 0xFFFFFFFFu / 10u)
    {
      return FALSE;
    }
    Val = (Val * 10u) + (UINT32)(C - '0');
  }

  *OutVal = Val;
  return TRUE;
}

STATIC VOID NetCloneTftpParseRrqOptions(
    IN CONST UINT8 *Buf,
    IN UINTN Len,
    OUT BOOLEAN *OutWantsOptions,
    OUT UINT16 *OutReqBlockSize,
    OUT BOOLEAN *OutReqBlkSize,
    OUT BOOLEAN *OutReqTsize)
{
  UINTN i;
  BOOLEAN Wants;
  UINT16 ReqBlk;
  BOOLEAN ReqBlkPresent;
  BOOLEAN ReqTsizePresent;

  if (OutWantsOptions != NULL)
  {
    *OutWantsOptions = FALSE;
  }
  if (OutReqBlockSize != NULL)
  {
    *OutReqBlockSize = 512;
  }
  if (OutReqBlkSize != NULL)
  {
    *OutReqBlkSize = FALSE;
  }
  if (OutReqTsize != NULL)
  {
    *OutReqTsize = FALSE;
  }

  if ((Buf == NULL) || (Len < 4))
  {
    return;
  }

  // RRQ format: 2 bytes opcode, then filename\0, mode\0, then (opt\0val\0)*
  i = 2;
  while (i < Len && Buf[i] != 0)
    i++;
  if (i >= Len)
    return;
  i++; // NUL
  while (i < Len && Buf[i] != 0)
    i++;
  if (i >= Len)
    return;
  i++; // NUL

  Wants = FALSE;
  ReqBlk = 512;
  ReqBlkPresent = FALSE;
  ReqTsizePresent = FALSE;

  while (i < Len)
  {
    CONST CHAR8 *Opt;
    CONST CHAR8 *Val;
    UINTN OptStart = i;
    while (i < Len && Buf[i] != 0)
      i++;
    if (i >= Len)
      break;
    if (i == OptStart)
    {
      break;
    }
    Opt = (CONST CHAR8 *)&Buf[OptStart];
    i++; // NUL

    UINTN ValStart = i;
    while (i < Len && Buf[i] != 0)
      i++;
    if (i > Len)
      break;
    Val = (CONST CHAR8 *)&Buf[ValStart];
    if (i >= Len)
      break;
    i++; // NUL

    if (NetCloneAsciiEqualsInsensitive(Opt, "blksize"))
    {
      UINT32 V;
      if (NetCloneParseU32DecAscii(Val, &V) && V >= 8 && V <= 2048)
      {
        ReqBlk = (UINT16)V;
        ReqBlkPresent = TRUE;
      }
    }
    else if (NetCloneAsciiEqualsInsensitive(Opt, "tsize"))
    {
      // Client requested tsize; value may be 0. We'll respond with actual size.
      ReqTsizePresent = TRUE;
    }
  }

  Wants = (BOOLEAN)(ReqBlkPresent || ReqTsizePresent);

  if (OutWantsOptions != NULL)
  {
    *OutWantsOptions = Wants;
  }
  if (OutReqBlockSize != NULL)
  {
    *OutReqBlockSize = ReqBlk;
  }
  if (OutReqBlkSize != NULL)
  {
    *OutReqBlkSize = ReqBlkPresent;
  }
  if (OutReqTsize != NULL)
  {
    *OutReqTsize = ReqTsizePresent;
  }
}

STATIC EFI_STATUS NetCloneTftpSendData(IN EFI_UDP4_PROTOCOL *Udp4, IN OUT NETCLONE_TFTP_SESSION *S)
{
  UINT8 Packet[4 + 2048];
  UINTN DataOff;
  UINTN FileOff;
  UINTN CopyLen;
  BOOLEAN WillBeLast;

  if ((Udp4 == NULL) || (S == NULL) || (S->FileBase == NULL) || (S->BlockSize == 0))
  {
    return EFI_INVALID_PARAMETER;
  }
  if (S->BlockSize > 2048)
  {
    return EFI_INVALID_PARAMETER;
  }

  // opcode=3
  //   Packet[0] = 0;
  //   Packet[1] = 3;
  //   Packet[2] = (UINT8)((S->NextBlock >> 8) & 0xFF);
  //   Packet[3] = (UINT8)(S->NextBlock & 0xFF);
  //   DataOff = 4;
  // --- START FIX: Endianness Correction ---

  //   // 1. צור מצביע עזר שרואה את הפאקט כמספרים של 16 ביט
  //   UINT16 *Header = (UINT16 *)Packet;

  //   // 2. כתוב את ה-OpCode 3 בצורה הפוכה (Big Endian)
  //   // זה כותב בפועל לבייטים 0 ו-1 של Packet
  //   Header[0] = SwapBytes16(3);

  //   // 3. כתוב את מספר הבלוק בצורה הפוכה
  //   // זה כותב בפועל לבייטים 2 ו-3 של Packet
  //   Header[1] = SwapBytes16((UINT16)S->NextBlock);

  //   // 4. נקודת ההתחלה של המידע נשארת אחרי 4 בייטים
  //   DataOff = 4;

  //   // --- END FIX ---

  // opcode=3 (Big Endian: 00 03)
  Packet[0] = 0;
  Packet[1] = 3;

  // Block Number (Big Endian)
  Packet[2] = (UINT8)((S->NextBlock >> 8) & 0xFF);
  Packet[3] = (UINT8)(S->NextBlock & 0xFF);

  DataOff = 4;

  FileOff = ((UINTN)(S->NextBlock - 1)) * (UINTN)S->BlockSize;
  if (FileOff >= S->FileSize)
  {
    CopyLen = 0;
  }
  else
  {
    UINTN Rem = S->FileSize - FileOff;
    CopyLen = (Rem > (UINTN)S->BlockSize) ? (UINTN)S->BlockSize : Rem;
    CopyMem(&Packet[DataOff], S->FileBase + FileOff, CopyLen);
  }

  if (CopyLen < (UINTN)S->BlockSize)
  {
    S->SentLast = TRUE;
  }

  WillBeLast = (CopyLen < (UINTN)S->BlockSize);

  if (S->Stats != NULL)
  {
    S->Stats->TftpDataTx++;
  }

  if (((S->NextBlock == 1) || WillBeLast) && ((S->Stats == NULL) || S->Stats->Verbose))
  {
    Print(
        L"TFTP TX DATA blk=%u len=%u -> %d.%d.%d.%d:%u (src=%u)\n",
        (UINT32)S->NextBlock,
        (UINT32)CopyLen,
        S->ClientIp.Addr[0], S->ClientIp.Addr[1], S->ClientIp.Addr[2], S->ClientIp.Addr[3],
        (UINT32)S->ClientPort,
        (UINT32)S->ServerPort);
  }

  {
    EFI_STATUS Status;
    Status = NetCloneUdp4SendBlockingFrom(Udp4, S->ServerPort, S->ClientIp, S->ClientPort, Packet, DataOff + CopyLen);
    return Status;
  }
}

STATIC EFI_STATUS NetCloneTftpSendOack(IN EFI_UDP4_PROTOCOL *Udp4, IN NETCLONE_TFTP_SESSION *S)
{
  UINT8 Packet[128]; // באפר קטן מספיק ל-OACK
  UINTN Off;
  CHAR8 Val[32];
  UINTN Need;

  if ((Udp4 == NULL) || (S == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  // 1. בנה את הכותרת ידנית (בטוח יותר מ-SwapBytes)
  Off = 0;
  Packet[Off++] = 0;
  Packet[Off++] = 6; // OpCode 6 (OACK)

  // RFC2347: only include options that were requested in RRQ.
  if (S->OptReqBlkSize)
  {
    Need = AsciiStrLen("blksize") + 1;
    if (Off + Need >= sizeof(Packet))
    {
      return EFI_BUFFER_TOO_SMALL;
    }
    CopyMem(&Packet[Off], "blksize", Need);
    Off += Need;

    AsciiSPrint(Val, sizeof(Val), "%u", (UINT32)S->BlockSize);
    Need = AsciiStrLen(Val) + 1;
    if (Off + Need >= sizeof(Packet))
    {
      return EFI_BUFFER_TOO_SMALL;
    }
    CopyMem(&Packet[Off], Val, Need);
    Off += Need;
  }

  if (S->OptReqTsize)
  {
    Need = AsciiStrLen("tsize") + 1;
    if (Off + Need >= sizeof(Packet))
    {
      return EFI_BUFFER_TOO_SMALL;
    }
    CopyMem(&Packet[Off], "tsize", Need);
    Off += Need;

    AsciiSPrint(Val, sizeof(Val), "%u", (UINT32)S->FileSize);
    Need = AsciiStrLen(Val) + 1;
    if (Off + Need >= sizeof(Packet))
    {
      return EFI_BUFFER_TOO_SMALL;
    }
    CopyMem(&Packet[Off], Val, Need);
    Off += Need;
  }

  {
    EFI_STATUS Status;

    if (S->Stats != NULL)
    {
      S->Stats->TftpOackTx++;
    }

    if ((S->Stats == NULL) || S->Stats->Verbose)
    {
      Print(
          L"TFTP TX OACK blksize=%u tsize=%u -> %d.%d.%d.%d:%u (src=%u)\n",
          (UINT32)S->BlockSize,
          (UINT32)S->FileSize,
          S->ClientIp.Addr[0], S->ClientIp.Addr[1], S->ClientIp.Addr[2], S->ClientIp.Addr[3],
          (UINT32)S->ClientPort,
          (UINT32)S->ServerPort);
    }
    Status = NetCloneUdp4SendBlockingFrom(Udp4, S->ServerPort, S->ClientIp, S->ClientPort, Packet, Off);
    return Status;
  }
}

STATIC VOID NetCloneTftpHandleAck(
    IN EFI_HANDLE Controller,
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_TFTP_SESSION *S,
    IN UINT16 AckBlock,
    IN UINT32 TickMs)
{
  if ((Udp4 == NULL) || (S == NULL) || !S->Active)
  {
    return;
  }

  if (S->Stats != NULL)
  {
    S->Stats->TftpAckRx++;
  }

  // RFC2347: if we sent OACK, client must ACK block 0 before DATA(1).
  if (S->AwaitAck0)
  {
    if (AckBlock == 0)
    {
      S->AwaitAck0 = FALSE;
      S->RetryCount = 0;
      S->NextBlock = 1;
      if (!EFI_ERROR(NetCloneTftpSendData(Udp4, S)))
      {
        S->LastSendTickMs = TickMs;
      }
    }
    return;
  }

  if (AckBlock == S->NextBlock)
  {
    if (AckBlock == 1)
    {
      if ((S->Stats == NULL) || S->Stats->Verbose)
      {
        Print(L"TFTP ACK1 from %d.%d.%d.%d:%u\n", S->ClientIp.Addr[0], S->ClientIp.Addr[1], S->ClientIp.Addr[2], S->ClientIp.Addr[3], (UINT32)S->ClientPort);
      }
    }
    S->RetryCount = 0;
    if (S->SentLast)
    {
      if ((S->Stats == NULL) || S->Stats->Verbose)
      {
        Print(L"TFTP done for %d.%d.%d.%d\n", S->ClientIp.Addr[0], S->ClientIp.Addr[1], S->ClientIp.Addr[2], S->ClientIp.Addr[3]);
      }
      NetCloneTftpCloseSessionOnController(Controller, S);
    }
    else
    {
      S->NextBlock++;
      if (!EFI_ERROR(NetCloneTftpSendData(Udp4, S)))
      {
        S->LastSendTickMs = TickMs;
      }
    }
  }
}

STATIC VOID NcGuiScanImageCatalog(IN EFI_FILE_PROTOCOL *Root,
                                  IN OUT NETCLONE_SERVER_STATS *S,
                                  IN CONST CHAR16 *Active);
/* Cooperative EFI service pump: DHCP, ProxyDHCP, TFTP and READY remain
 * operational while sender streams data and hashes source. No preemptive
 * threads, no nested pump. Late clients remain in the next-wave queue. */
typedef struct {
  NETCLONE_UDP_RX_SOCKET *Dhcp, *Proxy, *TftpListen, *ReadyListen;
  NETCLONE_READY_CLIENT *ReadyClients;
  NETCLONE_DHCP_LEASE *Leases;
  NETCLONE_TFTP_SESSION *Sessions;
  UINTN ReadyCount, LeaseCount, SessionCount;
  EFI_HANDLE Controller;
  EFI_IPv4_ADDRESS ServerIp, Mask, PoolStart, PoolEnd, Broadcast;
  CONST UINT8 *BootBase;
  UINTN BootSize;
  UINT32 LastServiceMs;
  BOOLEAN InPump, AdmissionClosed;
  EFI_STATUS Error;
  UINT64 ServiceQuantaDuringSend, LateReadyArrivals, ExistingReadyHeartbeats;
} NETCLONE_PXE_SERVICE_CONTEXT;
STATIC NETCLONE_PXE_SERVICE_CONTEXT *gNcPxeService = NULL;

STATIC EFI_STATUS NetCloneServicePxeOnce(IN OUT NETCLONE_PXE_SERVICE_CONTEXT *Ctx,
                                         IN UINT32 NowMs)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINTN i;
  BOOLEAN Quiet;
  if (Ctx == NULL || Ctx->InPump) return EFI_NOT_READY;
  if (EFI_ERROR(Ctx->Error)) return Ctx->Error;
  Ctx->InPump = TRUE;
  gServerTickMs = NowMs;
  if(gServerStats!=NULL) gServerStats->DashServerTickMs=NowMs;
  Quiet = (BOOLEAN)(gServerStats != NULL &&
                     gServerStats->DashboardEnabled && !gServerStats->Verbose);

    // Poll sockets.
    if ((*Ctx->Dhcp).Udp4 != NULL)
    {
      (VOID) (*Ctx->Dhcp).Udp4->Poll((*Ctx->Dhcp).Udp4);
    }
    if ((*Ctx->Proxy).Udp4 != NULL)
    {
      (VOID) (*Ctx->Proxy).Udp4->Poll((*Ctx->Proxy).Udp4);
    }
    if ((*Ctx->TftpListen).Udp4 != NULL)
    {
      (VOID) (*Ctx->TftpListen).Udp4->Poll((*Ctx->TftpListen).Udp4);
    }
    if ((*Ctx->ReadyListen).Udp4 != NULL)
    {
      (VOID) (*Ctx->ReadyListen).Udp4->Poll((*Ctx->ReadyListen).Udp4);
    }

    if ((*Ctx->ReadyListen).RxDone)
    {
      EFI_UDP4_RECEIVE_DATA *Rx = (*Ctx->ReadyListen).RxToken.Packet.RxData;
      (*Ctx->ReadyListen).RxDone = FALSE;
      if (!EFI_ERROR((*Ctx->ReadyListen).RxToken.Status) && Rx != NULL && Rx->DataLength == 8u)
      {
        UINT8 Msg[8];
        UINTN Copied = 0;
        UINT32 Frag;
        for (Frag = 0; Frag < Rx->FragmentCount && Copied < sizeof(Msg); Frag++)
        {
          UINTN Size = (UINTN)Rx->FragmentTable[Frag].FragmentLength;
          VOID *Ptr = Rx->FragmentTable[Frag].FragmentBuffer;
          if (Ptr == NULL || Size > sizeof(Msg) - Copied)
            break;
          CopyMem(Msg + Copied, Ptr, Size);
          Copied += Size;
        }
        if (Copied == sizeof(Msg))
        {
          UINT32 MagicBe, VersionBe;
          UINT32 ClientAddr = NetCloneIpv4ToU32(Rx->UdpSession.SourceAddress);
          UINT32 Subnet = NetCloneIpv4ToU32(Ctx->Mask);
          CopyMem(&MagicBe, Msg, 4);
          CopyMem(&VersionBe, Msg + 4, 4);
          if (SwapBytes32(MagicBe) == NETCLONE_READY_MAGIC &&
              SwapBytes32(VersionBe) == NETCLONE_READY_VERSION &&
              (ClientAddr & Subnet) == (NetCloneIpv4ToU32(Ctx->ServerIp) & Subnet) &&
              ClientAddr != NetCloneIpv4ToU32(Ctx->ServerIp))
          {
            UINTN CIdx;
            NetCloneServerStatsTouchClient(Rx->UdpSession.SourceAddress, NowMs,
                                         FALSE, FALSE, FALSE, FALSE);
            if (gServerStats != NULL)
            {
              for (CIdx = 0; CIdx < NETCLONE_MAX_CLIENTS; CIdx++)
              {
                NETCLONE_SERVER_CLIENT *C = &gServerStats->Clients[CIdx];
                if (C->Active &&
                    CompareMem(&C->Ip, &Rx->UdpSession.SourceAddress, sizeof(C->Ip)) == 0)
                {
                  C->ReadySeen = TRUE;
                  C->ReadyLastSeenMs = NowMs;
                  break;
                }
              }
            }
            if (Ctx->AdmissionClosed &&
                NetCloneCohortContains(gServerStats, Rx->UdpSession.SourceAddress))
              Ctx->ExistingReadyHeartbeats++;
            else if (NetCloneReadyTouch(Ctx->ReadyClients,
                                  Ctx->ReadyCount,
                                  Rx->UdpSession.SourceAddress, NowMs))
            {
              if (Ctx->AdmissionClosed)
              {
                Ctx->LateReadyArrivals++;
                if (gServerStats != NULL)
                {
                  gServerStats->DashReadyActive = (UINT32)NetCloneReadyActiveCount(
                      Ctx->ReadyClients, Ctx->ReadyCount, NowMs);
                  UnicodeSPrint(gServerStats->UiEvent, sizeof(gServerStats->UiEvent),
                      L"NEW PXE WAITING: queued next wave; active cohort protected");
                  gServerStats->ProgressRevision++;
                }
                Print(L"READY_QUEUED_NEXT_WAVE (active transfer unchanged)\n");
              }
              Print(L"READY_REGISTERED %u.%u.%u.%u count=%u\n",
                    Rx->UdpSession.SourceAddress.Addr[0],
                    Rx->UdpSession.SourceAddress.Addr[1],
                    Rx->UdpSession.SourceAddress.Addr[2],
                    Rx->UdpSession.SourceAddress.Addr[3],
                    (UINT32)NetCloneReadyActiveCount(
                        Ctx->ReadyClients, Ctx->ReadyCount, NowMs));
            }
          }
        }
      }
      /* Separate strict NCNM name frame. READY v3 stays exactly 8 bytes;
       * a station is admitted to a send cohort only after valid identity.
       * This isolated LAN control protocol is NOT authenticated. */
      if(!EFI_ERROR((*Ctx->ReadyListen).RxToken.Status) &&
         Rx!=NULL && Rx->DataLength==NC_PROV_FRAME_SIZE)
      {
        UINT8 Frame[NC_PROV_FRAME_SIZE],Name[NC_PROV_NAME_SIZE];
        UINTN Copied=0u,Frag,Slot=Ctx->ReadyCount,J;
        UINT32 Source=NetCloneIpv4ToU32(Rx->UdpSession.SourceAddress);
        UINT32 Subnet=NetCloneIpv4ToU32(Ctx->Mask);
        BOOLEAN Collision=FALSE;
        for(Frag=0u;Frag<Rx->FragmentCount && Copied<sizeof(Frame);Frag++)
        {
          UINTN Size=(UINTN)Rx->FragmentTable[Frag].FragmentLength;
          VOID *Ptr=Rx->FragmentTable[Frag].FragmentBuffer;
          if(Ptr==NULL || Size>sizeof(Frame)-Copied)break;
          CopyMem(Frame+Copied,Ptr,Size);Copied+=Size;
        }
        if(Copied==sizeof(Frame) &&
           NcProvParseFrame(Frame,(UINT32)Copied,Name) &&
           (Source&Subnet)==(NetCloneIpv4ToU32(Ctx->ServerIp)&Subnet) &&
           Source!=NetCloneIpv4ToU32(Ctx->ServerIp))
        {
          for(J=0u;J<Ctx->ReadyCount;J++)
          {
            NETCLONE_READY_CLIENT *Client=&Ctx->ReadyClients[J];
            if(Client->InUse &&
               CompareMem(&Client->Ip,&Rx->UdpSession.SourceAddress,
                          sizeof(Client->Ip))==0 &&
               (UINT32)(NowMs-Client->LastSeenMs)<=NETCLONE_READY_TTL_MS)
            { Slot=J;break; }
          }
          if(Slot!=Ctx->ReadyCount)
          {
            for(J=0u;J<Ctx->ReadyCount;J++)
            {
              NETCLONE_READY_CLIENT *Other=&Ctx->ReadyClients[J];
              if(J!=Slot && Other->InUse &&
                 (UINT32)(NowMs-Other->LastSeenMs)<=NETCLONE_READY_TTL_MS &&
                 CompareMem(Other->Hostname,Name,NC_PROV_NAME_SIZE)==0)
              { Collision=TRUE;break; }
            }
            if(Ctx->ReadyClients[Slot].Hostname[0]!=0u &&
               CompareMem(Ctx->ReadyClients[Slot].Hostname,Name,
                          NC_PROV_NAME_SIZE)!=0)
              Collision=TRUE; /* no silent rename while client READY */
            if(Collision)
            {
              if(gServerStats!=NULL)
              {
                UnicodeSPrint(gServerStats->UiEvent,sizeof(gServerStats->UiEvent),
                    L"REJECT DUPLICATE HOSTNAME: %a",Name);
                gServerStats->ProgressRevision++;
              }
              Print(L"PROVISION_NAME_CONFLICT name=%a source=%u.%u.%u.%u "
                    L"(not admitted, choose another name)\n",
                    Name,Rx->UdpSession.SourceAddress.Addr[0],
                    Rx->UdpSession.SourceAddress.Addr[1],
                    Rx->UdpSession.SourceAddress.Addr[2],
                    Rx->UdpSession.SourceAddress.Addr[3]);
            }
            else if(Ctx->ReadyClients[Slot].Hostname[0]==0u)
            {
              CopyMem(Ctx->ReadyClients[Slot].Hostname,Name,NC_PROV_NAME_SIZE);
              NetCloneServerStatsTouchClient(Rx->UdpSession.SourceAddress,
                                           NowMs,FALSE,FALSE,FALSE,FALSE);
              if(gServerStats!=NULL)
                for(J=0u;J<NETCLONE_MAX_CLIENTS;J++)
                {
                  NETCLONE_SERVER_CLIENT *C=&gServerStats->Clients[J];
                  if(C->Active && CompareMem(&C->Ip,
                      &Rx->UdpSession.SourceAddress,sizeof(C->Ip))==0)
                  {
                    CopyMem(C->Hostname,Name,NC_PROV_NAME_SIZE);
                    gServerStats->DashReadyActive=(UINT32)NetCloneReadyActiveCount(
                         Ctx->ReadyClients,Ctx->ReadyCount,NowMs);
                    gServerStats->ProgressRevision++;
                    UnicodeSPrint(gServerStats->UiEvent,
                         sizeof(gServerStats->UiEvent),
                         L"CLIENT NAME ACCEPTED: %a",Name);
                    break;
                  }
                }
              Print(L"PROVISION_NAME_REGISTERED ip=%u.%u.%u.%u name=%a "
                    L"readyNamed=%u\n",
                    Rx->UdpSession.SourceAddress.Addr[0],
                    Rx->UdpSession.SourceAddress.Addr[1],
                    Rx->UdpSession.SourceAddress.Addr[2],
                    Rx->UdpSession.SourceAddress.Addr[3],
                    Name,(UINT32)NetCloneReadyActiveCount(Ctx->ReadyClients,
                                                      Ctx->ReadyCount,NowMs));
            }
          }
        }
      }
      if (Rx != NULL)
        (VOID) gBS->SignalEvent(Rx->RecycleSignal);
      Status = NetCloneUdpArmReceive(&(*Ctx->ReadyListen));
      if (EFI_ERROR(Status))
      {
        Print(L"READY receive rearm failed: %r\n", Status);
        goto PumpExit;
      }
    }

    // Poll active TFTP sessions (ephemeral ports).
    for (i = 0; i < (Ctx->SessionCount); i++)
    {
      if (Ctx->Sessions[i].Active && Ctx->Sessions[i].Sock.Udp4 != NULL)
      {
        (VOID) Ctx->Sessions[i].Sock.Udp4->Poll(Ctx->Sessions[i].Sock.Udp4);
      }
    }


    // DHCP packet ready?
    if ((*Ctx->Dhcp).RxDone)
    {
      EFI_UDP4_RECEIVE_DATA *Rx = (*Ctx->Dhcp).RxToken.Packet.RxData;
      (*Ctx->Dhcp).RxDone = FALSE;

      if ((Rx != NULL) && (Rx->FragmentCount == 1) &&
        (Rx->FragmentTable[0].FragmentBuffer != NULL) &&
        (Rx->FragmentTable[0].FragmentLength >= Rx->DataLength) &&
        (Rx->DataLength >= sizeof(NETCLONE_DHCP_HDR)))
      {
        UINT8 *Buf = (UINT8 *)Rx->FragmentTable[0].FragmentBuffer;
        UINTN Len = Rx->DataLength;
        NETCLONE_DHCP_HDR *Req = (NETCLONE_DHCP_HDR *)Buf;
        UINT32 Magic = SwapBytes32(Req->Magic);

        if ((Magic == NETCLONE_DHCP_MAGIC_COOKIE) &&
            NetCloneDhcpIsBootRequest(Req, Len) &&
            (CompareMem(&Rx->UdpSession.SourceAddress, &Ctx->ServerIp, sizeof(Ctx->ServerIp)) != 0))
        {
          UINT8 MsgType;
          UINTN OptOff;
          UINTN OptLen;
          NETCLONE_DHCP_LEASE *Lease;
          UINT8 Reply[600];
          NETCLONE_DHCP_HDR *Rep;
          UINT8 Mt;
          EFI_IPv4_ADDRESS Yi;
          UINT32 LeaseTime;
          UINT8 ServerId[4];
          UINT8 Subnet[4];

          OptOff = (UINTN)((UINT8 *)Req->Options - Buf);
          OptLen = (Len > OptOff) ? (Len - OptOff) : 0;
          MsgType = NetCloneDhcpGetMsgType(Req->Options, OptLen);

          Lease = NetCloneFindOrAllocLease(Ctx->Leases, Ctx->LeaseCount, Req->Chaddr, Req->Hlen, Ctx->PoolStart, Ctx->PoolEnd);
          if (Lease != NULL)
          {
            Yi = Lease->Ip;
            if (gServerStats != NULL)
            {
              gServerStats->DhcpRx++;
              NetCloneServerStatsTouchClient(Yi, NowMs, TRUE, FALSE, FALSE, FALSE);
            }

            if (!Quiet)
            {
              Print(L"DHCP: type=%u -> %d.%d.%d.%d\n", (UINT32)MsgType, Yi.Addr[0], Yi.Addr[1], Yi.Addr[2], Yi.Addr[3]);
            }

            ZeroMem(Reply, sizeof(Reply));
            Rep = (NETCLONE_DHCP_HDR *)Reply;
            Rep->Op = 2; // BOOTREPLY
            Rep->Htype = Req->Htype;
            Rep->Hlen = Req->Hlen;
            Rep->Hops = 0;
            Rep->Xid = Req->Xid;
            Rep->Secs = 0;
            Rep->Flags = Req->Flags;
            Rep->Ciaddr = 0;
            Rep->Yiaddr = SwapBytes32(NetCloneIpv4ToU32(Yi));
            Rep->Siaddr = SwapBytes32(NetCloneIpv4ToU32(Ctx->ServerIp));
            Rep->Giaddr = 0;
            CopyMem(Rep->Chaddr, Req->Chaddr, sizeof(Rep->Chaddr));
            // Offer boot filename.
            {
              CONST CHAR8 *Boot = "EFI/BOOT/BOOTX64.EFI";
              UINTN j;
              for (j = 0; j < 127 && Boot[j] != 0; j++)
              {
                Rep->File[j] = (UINT8)Boot[j];
              }
              Rep->File[127] = 0;
            }
            Rep->Magic = SwapBytes32(NETCLONE_DHCP_MAGIC_COOKIE);

            // Options
            OptOff = (UINTN)((UINT8 *)Rep->Options - Reply);
            OptLen = sizeof(Reply);

            if (MsgType == 1)
            {
              Mt = 2; // OFFER
              if (gServerStats != NULL)
                gServerStats->DhcpOfferTx++;
            }
            else if (MsgType == 3)
            {
              Mt = 5; // ACK
              if (gServerStats != NULL)
                gServerStats->DhcpAckTx++;
            }
            else
            {
              Mt = 2;
              if (gServerStats != NULL)
                gServerStats->DhcpOfferTx++;
            }
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 53, &Mt, 1);

            // Server identifier
            ServerId[0] = Ctx->ServerIp.Addr[0];
            ServerId[1] = Ctx->ServerIp.Addr[1];
            ServerId[2] = Ctx->ServerIp.Addr[2];
            ServerId[3] = Ctx->ServerIp.Addr[3];
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 54, ServerId, 4);

            // Subnet mask
            Subnet[0] = Ctx->Mask.Addr[0];
            Subnet[1] = Ctx->Mask.Addr[1];
            Subnet[2] = Ctx->Mask.Addr[2];
            Subnet[3] = Ctx->Mask.Addr[3];
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 1, Subnet, 4);

            // Router (default gateway) -> server itself
            {
              UINT8 RouterOpt[4];
              RouterOpt[0] = Ctx->ServerIp.Addr[0];
              RouterOpt[1] = Ctx->ServerIp.Addr[1];
              RouterOpt[2] = Ctx->ServerIp.Addr[2];
              RouterOpt[3] = Ctx->ServerIp.Addr[3];
              OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 3, RouterOpt, 4);
            }

            // DNS -> server itself
            {
              UINT8 DnsOpt[4];
              DnsOpt[0] = Ctx->ServerIp.Addr[0];
              DnsOpt[1] = Ctx->ServerIp.Addr[1];
              DnsOpt[2] = Ctx->ServerIp.Addr[2];
              DnsOpt[3] = Ctx->ServerIp.Addr[3];
              OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 6, DnsOpt, 4);
            }

            // Ctx->Broadcast address
            {
              UINT8 BcOpt[4];
              BcOpt[0] = 192;
              BcOpt[1] = 168;
              BcOpt[2] = 10;
              BcOpt[3] = 255;
              OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 28, BcOpt, 4);
            }

            // Lease time
            LeaseTime = SwapBytes32(3600);
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 51, &LeaseTime, 4);

            // Bootfile name (option 67). Many PXE clients also accept the DHCP 'file' field.
            {
              CONST CHAR8 *BootName = "EFI/BOOT/BOOTX64.EFI";
              OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 67, BootName, (UINT8)AsciiStrLen(BootName));
            }

            // TFTP server name (option 66). Some PXE clients require this even if siaddr/file are set.
            {
              CHAR8 TftpName[32];
              AsciiSPrint(TftpName, sizeof(TftpName), "%u.%u.%u.%u",
                          (UINT32)Ctx->ServerIp.Addr[0], (UINT32)Ctx->ServerIp.Addr[1], (UINT32)Ctx->ServerIp.Addr[2], (UINT32)Ctx->ServerIp.Addr[3]);
              OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 66, TftpName, (UINT8)AsciiStrLen(TftpName));
            }

            // End
            if (OptOff < OptLen)
            {
              Reply[OptOff++] = 0xFF;
            }

            (VOID) NetCloneUdp4SendBlockingFrom((*Ctx->Dhcp).Udp4, NETCLONE_DHCP_SERVER_PORT, Ctx->Broadcast, NETCLONE_DHCP_CLIENT_PORT, Reply, OptOff);
          }
        }
      }

      if (Rx != NULL)
      {
        (VOID) gBS->SignalEvent(Rx->RecycleSignal);
      }
      (VOID) NetCloneUdpArmReceive(&(*Ctx->Dhcp));
    }

    // ProxyDHCP packet ready?
    if ((*Ctx->Proxy).RxDone)
    {
      EFI_UDP4_RECEIVE_DATA *Rx = (*Ctx->Proxy).RxToken.Packet.RxData;
      (*Ctx->Proxy).RxDone = FALSE;

      if ((Rx != NULL) && (Rx->FragmentCount == 1) &&
        (Rx->FragmentTable[0].FragmentBuffer != NULL) &&
        (Rx->FragmentTable[0].FragmentLength >= Rx->DataLength) &&
        (Rx->DataLength >= sizeof(NETCLONE_DHCP_HDR)))
      {
        UINT8 *Buf = (UINT8 *)Rx->FragmentTable[0].FragmentBuffer;
        UINTN Len = Rx->DataLength;
        NETCLONE_DHCP_HDR *Req = (NETCLONE_DHCP_HDR *)Buf;
        UINT32 Magic = SwapBytes32(Req->Magic);

        if ((Magic == NETCLONE_DHCP_MAGIC_COOKIE) &&
            NetCloneDhcpIsBootRequest(Req, Len) &&
            (CompareMem(&Rx->UdpSession.SourceAddress, &Ctx->ServerIp, sizeof(Ctx->ServerIp)) != 0))
        {
          UINT8 MsgType;
          UINTN OptOff;
          UINTN OptLen;
          UINT8 Reply[600];
          NETCLONE_DHCP_HDR *Rep;
          UINT8 Mt;
          UINT32 LeaseTime;
          UINT8 ServerId[4];
          UINT8 Subnet[4];

          OptOff = (UINTN)((UINT8 *)Req->Options - Buf);
          OptLen = (Len > OptOff) ? (Len - OptOff) : 0;
          MsgType = NetCloneDhcpGetMsgType(Req->Options, OptLen);

          if (gServerStats != NULL)
          {
            gServerStats->ProxyRx++;
            NetCloneServerStatsTouchClient(Rx->UdpSession.SourceAddress, NowMs, FALSE, TRUE, FALSE, FALSE);
          }

          if (!Quiet)
          {
            Print(L"ProxyDHCP: type=%u\n", (UINT32)MsgType);
          }

          ZeroMem(Reply, sizeof(Reply));
          Rep = (NETCLONE_DHCP_HDR *)Reply;
          Rep->Op = 2; // BOOTREPLY
          Rep->Htype = Req->Htype;
          Rep->Hlen = Req->Hlen;
          Rep->Hops = 0;
          Rep->Xid = Req->Xid;
          Rep->Secs = 0;
          Rep->Flags = Req->Flags;
          Rep->Ciaddr = 0;
          Rep->Yiaddr = 0; // ProxyDHCP does not assign an IP
          Rep->Siaddr = SwapBytes32(NetCloneIpv4ToU32(Ctx->ServerIp));
          Rep->Giaddr = 0;
          CopyMem(Rep->Chaddr, Req->Chaddr, sizeof(Rep->Chaddr));
          {
            CONST CHAR8 *Boot = "EFI/BOOT/BOOTX64.EFI";
            UINTN j;
            for (j = 0; j < 127 && Boot[j] != 0; j++)
            {
              Rep->File[j] = (UINT8)Boot[j];
            }
            Rep->File[127] = 0;
          }
          Rep->Magic = SwapBytes32(NETCLONE_DHCP_MAGIC_COOKIE);

          OptOff = (UINTN)((UINT8 *)Rep->Options - Reply);
          OptLen = sizeof(Reply);

          if (MsgType == 1)
          {
            Mt = 2; // OFFER
            if (gServerStats != NULL)
              gServerStats->ProxyOfferTx++;
          }
          else if (MsgType == 3)
          {
            Mt = 5; // ACK
            if (gServerStats != NULL)
              gServerStats->ProxyAckTx++;
          }
          else
          {
            Mt = 2;
            if (gServerStats != NULL)
              gServerStats->ProxyOfferTx++;
          }
          OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 53, &Mt, 1);

          ServerId[0] = Ctx->ServerIp.Addr[0];
          ServerId[1] = Ctx->ServerIp.Addr[1];
          ServerId[2] = Ctx->ServerIp.Addr[2];
          ServerId[3] = Ctx->ServerIp.Addr[3];
          OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 54, ServerId, 4);

          Subnet[0] = Ctx->Mask.Addr[0];
          Subnet[1] = Ctx->Mask.Addr[1];
          Subnet[2] = Ctx->Mask.Addr[2];
          Subnet[3] = Ctx->Mask.Addr[3];
          OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 1, Subnet, 4);

          LeaseTime = SwapBytes32(3600);
          OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 51, &LeaseTime, 4);

          {
            CONST CHAR8 *BootName = "EFI/BOOT/BOOTX64.EFI";
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 67, BootName, (UINT8)AsciiStrLen(BootName));
          }
          {
            CHAR8 TftpName[32];
            AsciiSPrint(TftpName, sizeof(TftpName), "%u.%u.%u.%u",
                        (UINT32)Ctx->ServerIp.Addr[0], (UINT32)Ctx->ServerIp.Addr[1], (UINT32)Ctx->ServerIp.Addr[2], (UINT32)Ctx->ServerIp.Addr[3]);
            OptOff = NetCloneDhcpAppendOption(Reply, OptLen, OptOff, 66, TftpName, (UINT8)AsciiStrLen(TftpName));
          }

          if (OptOff < OptLen)
          {
            Reply[OptOff++] = 0xFF;
          }

          (VOID) NetCloneUdp4SendBlockingFrom((*Ctx->Proxy).Udp4, NETCLONE_PXE_PROXY_PORT, Ctx->Broadcast, NETCLONE_DHCP_CLIENT_PORT, Reply, OptOff);
        }
      }

      if (Rx != NULL)
      {
        (VOID) gBS->SignalEvent(Rx->RecycleSignal);
      }
      (VOID) NetCloneUdpArmReceive(&(*Ctx->Proxy));
    }

    // TFTP RRQ packet ready on port 69?
    if ((*Ctx->TftpListen).RxDone)
    {
      EFI_UDP4_RECEIVE_DATA *Rx = (*Ctx->TftpListen).RxToken.Packet.RxData;
      (*Ctx->TftpListen).RxDone = FALSE;

      if ((Rx != NULL) && (Rx->DataLength >= 4))
      {
        UINT8 *Buf = (UINT8 *)Rx->FragmentTable[0].FragmentBuffer;
        UINTN Len = Rx->DataLength;
        UINT16 Op = (UINT16)((Buf[0] << 8) | Buf[1]);
        if (Op == 1)
        {
          // RRQ
          EFI_IPv4_ADDRESS ClientIp = Rx->UdpSession.SourceAddress;
          UINT16 ClientPort = Rx->UdpSession.SourcePort;
          UINT16 BlockSize = 512;
          BOOLEAN WantsOptions = FALSE;
          BOOLEAN ReqBlkOpt = FALSE;
          BOOLEAN ReqTsizeOpt = FALSE;
          NETCLONE_TFTP_SESSION *S;

          if (gServerStats != NULL)
          {
            gServerStats->TftpRrqRx++;
            NetCloneServerStatsTouchClient(ClientIp, NowMs, FALSE, FALSE, TRUE, FALSE);
          }

          if (!Quiet)
          {
            Print(L"TFTP RRQ from %d.%d.%d.%d:%u (len=%u)\n", ClientIp.Addr[0], ClientIp.Addr[1], ClientIp.Addr[2], ClientIp.Addr[3], (UINT32)ClientPort, (UINT32)Len);
          }

          // Parse option-extension RRQ (RFC2347). If options are present, we must
          // respond with OACK and then wait for ACK(0) before sending DATA(1).
          NetCloneTftpParseRrqOptions(Buf, Len, &WantsOptions, &BlockSize, &ReqBlkOpt, &ReqTsizeOpt);

          S = NetCloneTftpFindSession(Ctx->Sessions, (Ctx->SessionCount), ClientIp, ClientPort);
          if (S != NULL && S->Active)
          {
            // Retransmit from the session's server TID.
            if (!Quiet)
            {
              Print(L"TFTP RRQ retransmit (client %u) -> serverport=%u\n", (UINT32)ClientPort, (UINT32)S->ServerPort);
            }
            if (S->AwaitAck0)
            {
              (VOID) NetCloneTftpSendOack(S->Sock.Udp4, S);
            }
            else
            {
              (VOID) NetCloneTftpSendData(S->Sock.Udp4, S);
            }
            S->LastSendTickMs = NowMs;
            S->RetryCount = 0;
          }
          else
          {
            S = NetCloneTftpAllocSession(Ctx->Sessions, (Ctx->SessionCount));
            if (S == NULL)
            {
              if (!Quiet)
              {
                Print(L"No free TFTP session slots.\n");
              }
            }
            else
            {
              Status = NetCloneTftpStartSession(
                  Ctx->Controller,
                  Ctx->ServerIp,
                  Ctx->Mask,
                  ClientIp,
                  ClientPort,
                  (CONST UINT8 *)Ctx->BootBase,
                  Ctx->BootSize,
                  BlockSize,
                  S);
              if (EFI_ERROR(Status))
              {
                if (gServerStats != NULL)
                  gServerStats->TftpErrors++;
                if (!Quiet)
                {
                  Print(L"TFTP session start failed: %r\n", Status);
                }
                NetCloneTftpCloseSessionOnController(Ctx->Controller, S);
              }
              else
              {
                S->Stats = gServerStats;
                if (gServerStats != NULL)
                  gServerStats->TftpSessionsStarted++;

                if (!Quiet)
                {
                  Print(L"TFTP session: clientport=%u blksize=%u serverport=%u\n", (UINT32)S->ClientPort, (UINT32)S->BlockSize, (UINT32)S->ServerPort);
                }
                // // --- FIX: Disable OACK (Options) to prevent Error Code 4/8 ---
                // // We ignore the client's option requests and force standard mode.
                // S->WantsOptions = FALSE;
                // S->AwaitAck0 = FALSE;

                // // Immediately send the first DATA block (Block 1)
                // (VOID)NetCloneTftpSendData(S->Sock.Udp4, S);
                // S->LastSendTickMs = NowMs;
                // // -------------------------------------------------------------
                S->WantsOptions = WantsOptions;
                S->OptReqBlkSize = ReqBlkOpt;
                S->OptReqTsize = ReqTsizeOpt;
                if (WantsOptions)
                {
                  // מחזירים את ה-OACK לפעולה!
                  S->AwaitAck0 = TRUE;
                  (VOID) NetCloneTftpSendOack(S->Sock.Udp4, S);
                  S->LastSendTickMs = NowMs;
                }
                else
                {
                  (VOID) NetCloneTftpSendData(S->Sock.Udp4, S);
                  S->LastSendTickMs = NowMs;
                }
              }
            }
          }
        }
      }

      if (Rx != NULL)
      {
        (VOID) gBS->SignalEvent(Rx->RecycleSignal);
      }
      (VOID) NetCloneUdpArmReceive(&(*Ctx->TftpListen));
    }

    // Service active TFTP sessions (ACK receive + retransmit).
    for (i = 0; i < (Ctx->SessionCount); i++)
    {
      NETCLONE_TFTP_SESSION *S = &Ctx->Sessions[i];
      if (!S->Active)
      {
        continue;
      }

      // ACK/ERROR ready on the session port?
      if (S->Sock.RxDone)
      {
        EFI_UDP4_RECEIVE_DATA *Rx = S->Sock.RxToken.Packet.RxData;
        S->Sock.RxDone = FALSE;

        if ((Rx != NULL) && (Rx->DataLength >= 4))
        {
          UINT8 *Buf = (UINT8 *)Rx->FragmentTable[0].FragmentBuffer;
          UINT16 Op = (UINT16)((Buf[0] << 8) | Buf[1]);
          EFI_IPv4_ADDRESS SrcIp = Rx->UdpSession.SourceAddress;
          UINT16 SrcPort = Rx->UdpSession.SourcePort;

          if ((CompareMem(&SrcIp, &S->ClientIp, sizeof(SrcIp)) != 0) || (SrcPort != S->ClientPort))
          {
            // Wrong transfer ID/client; ignore.
          }
          else if (Op == 4)
          {
            UINT16 AckBlock = (UINT16)((Buf[2] << 8) | Buf[3]);
            NetCloneTftpHandleAck(Ctx->Controller, S->Sock.Udp4, S, AckBlock, NowMs);
          }
          else if (Op == 5)
          {
            UINT16 ErrCode = (UINT16)((Buf[2] << 8) | Buf[3]);
            if (gServerStats != NULL)
              gServerStats->TftpErrors++;
            if (!Quiet)
            {
              Print(L"TFTP ERROR code=%u from %d.%d.%d.%d:%u (closing)\n",
                    (UINT32)ErrCode,
                    SrcIp.Addr[0], SrcIp.Addr[1], SrcIp.Addr[2], SrcIp.Addr[3],
                    (UINT32)SrcPort);
            }
            NetCloneTftpCloseSessionOnController(Ctx->Controller, S);
          }
        }

        if (Rx != NULL)
        {
          (VOID) gBS->SignalEvent(Rx->RecycleSignal);
        }

        if (S->Active)
        {
          (VOID) NetCloneUdpArmReceive(&S->Sock);
        }
      }

      if (S->Active)
      {
        if ((NowMs - S->LastSendTickMs) >= NETCLONE_TFTP_RETX_MS)
        {
          if (S->RetryCount >= NETCLONE_TFTP_MAX_RETRIES)
          {
            if (gServerStats != NULL)
              gServerStats->TftpTimeouts++;
            if (!Quiet)
            {
              Print(L"TFTP timeout for %d.%d.%d.%d (closing)\n", S->ClientIp.Addr[0], S->ClientIp.Addr[1], S->ClientIp.Addr[2], S->ClientIp.Addr[3]);
            }
            NetCloneTftpCloseSessionOnController(Ctx->Controller, S);
          }
          else
          {
            S->RetryCount++;
            S->LastSendTickMs = NowMs;
            if (S->AwaitAck0)
            {
              (VOID) NetCloneTftpSendOack(S->Sock.Udp4, S);
            }
            else
            {
              // Resend the current data block.
              (VOID) NetCloneTftpSendData(S->Sock.Udp4, S);
            }
          }
        }
      }
    }


  /* Handled per-session TFTP errors must not kill the main PXE socket. */
  Status = EFI_SUCCESS;
PumpExit:
  if(gServerStats!=NULL)
  {
    UINT32 Active=(UINT32)NetCloneReadyActiveCount(
        Ctx->ReadyClients,Ctx->ReadyCount,NowMs);
    if(gServerStats->DashReadyActive!=Active)
    {
      gServerStats->DashReadyActive=Active;
      gServerStats->ProgressRevision++;
    }
  }
  Ctx->LastServiceMs = NowMs;
  Ctx->InPump = FALSE;
  if (EFI_ERROR(Status)) Ctx->Error = Status;
  return Status;
}

STATIC VOID NetCloneServerPumpBootDuringSend(VOID)
{
  NETCLONE_PXE_SERVICE_CONTEXT *Ctx = gNcPxeService;
  UINT32 NowMs;
  if (Ctx == NULL || Ctx->InPump || EFI_ERROR(Ctx->Error)) return;
  NowMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
  if ((UINT32)(NowMs - Ctx->LastServiceMs) < 5u) return;
  Ctx->ServiceQuantaDuringSend++;
  (VOID)NetCloneServicePxeOnce(Ctx, NowMs);
}


STATIC VOID NcServerPrintNicLinkInfo(IN EFI_HANDLE Controller)
{
  EFI_SIMPLE_NETWORK_PROTOCOL *Nic=NULL;
  EFI_STATUS St=gBS->HandleProtocol(Controller,&gEfiSimpleNetworkProtocolGuid,
                                   (VOID **)&Nic);
  if(EFI_ERROR(St)||Nic==NULL||Nic->Mode==NULL)
    Print(L"NET_PHY_INFO negotiatedMbps=UNKNOWN SNP=UNAVAILABLE_ON_SELECTED_HANDLE\n");
  else
    Print(L"NET_PHY_INFO negotiatedMbps=UNKNOWN mediaPresent=%u "
          L"maxPacketBytes=%u multipleTxSupported=%u "
          L"(check physical switch port for 100/1000 Mbps)\n",
          (UINT32)Nic->Mode->MediaPresent,Nic->Mode->MaxPacketSize,
          (UINT32)Nic->Mode->MultipleTxSupported);
}
STATIC EFI_STATUS NetCloneRunServerMode(IN EFI_HANDLE ImageHandle, IN EFI_FILE_PROTOCOL *Root, IN CONST CHAR16 *ImgPath)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  EFI_HANDLE Controller;
  EFI_IPv4_ADDRESS ServerIp;
  EFI_IPv4_ADDRESS Mask;
  EFI_IPv4_ADDRESS PoolStart;
  EFI_IPv4_ADDRESS PoolEnd;
  EFI_IPv4_ADDRESS Broadcast;
  VOID *BootBase;
  UINTN BootSize;

  NETCLONE_UDP_RX_SOCKET Dhcp;
  NETCLONE_UDP_RX_SOCKET Proxy;
  NETCLONE_UDP_RX_SOCKET TftpListen;
  NETCLONE_UDP_RX_SOCKET ReadyListen;
  STATIC NETCLONE_READY_CLIENT ReadyClients[NETCLONE_MAX_CLIENTS];
  UINTN RequiredReadyClients;
  BOOLEAN SelectingReadyCount;
  UINTN ReadyCountEntry;
  BOOLEAN ReadyCountHasDigits;
  STATIC NETCLONE_DHCP_LEASE Leases[NETCLONE_MAX_CLIENTS];
  STATIC NETCLONE_TFTP_SESSION Sessions[NETCLONE_MAX_CONCURRENT_TFTP];
  NETCLONE_PXE_SERVICE_CONTEXT PxeService;

  UINTN i;
  UINT32 TickMs;
  STATIC NETCLONE_SERVER_STATS Stats;
  BOOLEAN Quiet;
  // Final sender pacing settings.
  // Defaults are conservative; auto-negotiation will override when clients report.
  // 50
  // Begin at ~47 Mbps (1ms per 4x1460 bytes). AIMD gates acceleration
  // on reports from the entire READY cohort and backs off on loss/stale.
  UINTN FinalDelay = NC_GOV_START_DELAY_US;
  // 1
  UINTN FinalBurst = 4u;

  // UINTN FinalBurst = 1u; // שורה קיימת

  // --- הוסף את השורה הזו ---
  // -------------------------

  /* All boot/verification/image picker flows share GOP. The real server
   * GUI still opens with G, preserving the tested PXE boot/control sequence. */
  /* Retain the active GOP session during source-to-server handoff.
   * Closing it briefly exposed the underlying text and broke continuity. */
  ZeroMem(&Dhcp, sizeof(Dhcp));
  ZeroMem(&Proxy, sizeof(Proxy));
  ZeroMem(&TftpListen, sizeof(TftpListen));
  ZeroMem(&ReadyListen, sizeof(ReadyListen));
  ZeroMem(ReadyClients, sizeof(ReadyClients));
  RequiredReadyClients = 1;
  SelectingReadyCount = FALSE;
  ReadyCountEntry = 0;
  ReadyCountHasDigits = FALSE;
  ZeroMem(Leases, sizeof(Leases));
  ZeroMem(Sessions, sizeof(Sessions));

  TickMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
  ZeroMem(&PxeService, sizeof(PxeService));

  ZeroMem(&Stats, sizeof(Stats));
  Stats.DashboardEnabled = TRUE;
  Stats.Verbose = FALSE;
  UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"PXE services online; awaiting READY");
  gServerStats = &Stats;
  gServerTickMs = 0;

  Broadcast.Addr[0] = 255;
  Broadcast.Addr[1] = 255;
  Broadcast.Addr[2] = 255;
  Broadcast.Addr[3] = 255;

  Handles = NULL;
  HandleCount = 0;

  // Best-effort: ensure NIC drivers/controllers are connected so the IP/UDP stack can be installed.
  // Some OVMF builds do not dispatch the full network stack until something connects the NIC.
  NetCloneConnectAllNics();

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUdp4ServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status) || HandleCount == 0)
  {
    // Retry once after a short stall to allow any newly connected drivers to install protocols.
    gBS->Stall(300000);
    if (Handles != NULL)
    {
      FreePool(Handles);
      Handles = NULL;
    }
    HandleCount = 0;
    Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUdp4ServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
  }

  if (EFI_ERROR(Status) || HandleCount == 0)
  {
    if (Handles != NULL)
      FreePool(Handles);
    Print(L"No UDP4 service binding found. Enable UEFI Network Stack.\n");
    return EFI_NOT_FOUND;
  }
  Controller = Handles[0];
  FreePool(Handles);
  NcServerPrintNicLinkInfo(Controller);

  Status = NetCloneGetLoadedImageBytes(ImageHandle, &BootBase, &BootSize);
  if (EFI_ERROR(Status))
  {
    Print(L"Cannot access loaded image bytes: %r\n", Status);
    return Status;
  }

  {
    UINT64 Expanded = 0ull;
    Status = NetCloneProbeLogicalImage(Root, ImgPath, &Expanded);
    if (EFI_ERROR(Status))
    {
      Print(L"IMAGE_PREFLIGHT_METADATA_INVALID=%r; refusing server start.\n", Status);
      return Status;
    }
    Stats.FleetImageBytes = Expanded;
    NcGuiScanImageCatalog(Root,&Stats,ImgPath);
    Print(L"IMAGE_DISCOVERED_EXPANDED_BYTES=%lu (%lu MiB), SHA check on S\n",
          Expanded, Expanded >> 20);
  }
  Print(L"\nServer mode (AUTO): this EFI runs PXE (DHCP+TFTP) and can multicast-send an image.\n");
  Print(L"No manual IP settings are required.\n");
  Print(L"Clients PXE boot this same NetClone EFI, then choose mode [3] to receive multicast.\n\n");

  // Automatic server network configuration (no prompts).
  // In an isolated switch/VLAN with no other DHCP server, the main station must choose a stable IP.
  // Default: 192.168.10.1/24, pool 192.168.10.100-200.
  ZeroMem(&ServerIp, sizeof(ServerIp));
  ZeroMem(&Mask, sizeof(Mask));
  ZeroMem(&PoolStart, sizeof(PoolStart));
  ZeroMem(&PoolEnd, sizeof(PoolEnd));
  ServerIp.Addr[0] = 192;
  ServerIp.Addr[1] = 168;
  ServerIp.Addr[2] = 10;
  ServerIp.Addr[3] = 1;
  Mask.Addr[0] = 255;
  Mask.Addr[1] = 255;
  Mask.Addr[2] = 255;
  Mask.Addr[3] = 0;
  PoolStart.Addr[0] = 192;
  PoolStart.Addr[1] = 168;
  PoolStart.Addr[2] = 10;
  PoolStart.Addr[3] = 100;
  PoolEnd.Addr[0] = 192;
  PoolEnd.Addr[1] = 168;
  PoolEnd.Addr[2] = 10;
  PoolEnd.Addr[3] = 240; // 141 usable addresses in 192.168.10.100-.240 for <=128 active clients

  // Open DHCP and TFTP listeners.
  Dhcp.Child = NULL;
  Dhcp.Udp4 = NULL;
  Dhcp.RxEvent = NULL;
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnUdpRxComplete, &Dhcp, &Dhcp.RxEvent);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, NETCLONE_DHCP_SERVER_PORT, TRUE, &Dhcp.Child, &Dhcp.Udp4);
  if (EFI_ERROR(Status))
  {
    Print(L"DHCP UDP bind failed: %r\n", Status);
    gBS->CloseEvent(Dhcp.RxEvent);
    return Status;
  }
  (VOID) NetCloneUdpArmReceive(&Dhcp);

  // ProxyDHCP (PXE) listener. Helps when another DHCP server assigns IPs.
  Proxy.Child = NULL;
  Proxy.Udp4 = NULL;
  Proxy.RxEvent = NULL;
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnUdpRxComplete, &Proxy, &Proxy.RxEvent);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, NETCLONE_PXE_PROXY_PORT, TRUE, &Proxy.Child, &Proxy.Udp4);
  if (EFI_ERROR(Status))
  {
    Print(L"ProxyDHCP UDP bind failed: %r\n", Status);
    gBS->CloseEvent(Proxy.RxEvent);
    return Status;
  }
  (VOID) NetCloneUdpArmReceive(&Proxy);

  TftpListen.Child = NULL;
  TftpListen.Udp4 = NULL;
  TftpListen.RxEvent = NULL;
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnUdpRxComplete, &TftpListen, &TftpListen.RxEvent);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, NETCLONE_TFTP_PORT, FALSE, &TftpListen.Child, &TftpListen.Udp4);
  if (EFI_ERROR(Status))
  {
    Print(L"TFTP UDP bind failed: %r\n", Status);
    gBS->CloseEvent(TftpListen.RxEvent);
    return Status;
  }
  (VOID) NetCloneUdpArmReceive(&TftpListen);

  // Start the READY listener BEFORE a user can command any multicast.
  // A receiver announces only after its UDP4 RX ring and disk buffers exist.
  Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK,
                            NetCloneOnUdpRxComplete, &ReadyListen, &ReadyListen.RxEvent);
  if (EFI_ERROR(Status))
    return Status;
  Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask,
                                       (UINT16)NETCLONE_READY_PORT, FALSE,
                                       &ReadyListen.Child, &ReadyListen.Udp4);
  if (!EFI_ERROR(Status))
    Status = NetCloneUdpArmReceive(&ReadyListen);
  if (EFI_ERROR(Status))
  {
    Print(L"READY listener failed: %r\\n", Status);
    NetCloneCloseUdp4ChildOnController(Controller, &ReadyListen.Child, &ReadyListen.Udp4);
    gBS->CloseEvent(ReadyListen.RxEvent);
    return Status;
  }

  Print(L"PXE server running on %d.%d.%d.%d (DHCP 67, ProxyDHCP 4011, TFTP 69).\n",
        ServerIp.Addr[0], ServerIp.Addr[1], ServerIp.Addr[2], ServerIp.Addr[3]);
  Print(L"Auto config: %d.%d.%d.%d/%d.%d.%d.%d  Pool %d.%d.%d.%d-%d.%d.%d.%d\n",
        ServerIp.Addr[0], ServerIp.Addr[1], ServerIp.Addr[2], ServerIp.Addr[3],
        Mask.Addr[0], Mask.Addr[1], Mask.Addr[2], Mask.Addr[3],
        PoolStart.Addr[0], PoolStart.Addr[1], PoolStart.Addr[2], PoolStart.Addr[3],
        PoolEnd.Addr[0], PoolEnd.Addr[1], PoolEnd.Addr[2], PoolEnd.Addr[3]);
  Print(L"Press 'S' to send after READY quorum. N=set expected clients (1-128), R=status, C=calibrate, D=dashboard, Q=quit.\n");
  if (ImgPath != NULL)
  {
    Print(L"Selected image to send: %s\n", ImgPath);
  }

  PxeService.Dhcp = &Dhcp;
  PxeService.Proxy = &Proxy;
  PxeService.TftpListen = &TftpListen;
  PxeService.ReadyListen = &ReadyListen;
  PxeService.ReadyClients = ReadyClients;
  PxeService.ReadyCount = sizeof(ReadyClients) / sizeof(ReadyClients[0]);
  PxeService.Leases = Leases;
  PxeService.LeaseCount = sizeof(Leases) / sizeof(Leases[0]);
  PxeService.Sessions = Sessions;
  PxeService.SessionCount = sizeof(Sessions) / sizeof(Sessions[0]);
  PxeService.Controller = Controller;
  PxeService.ServerIp = ServerIp;
  PxeService.Mask = Mask;
  PxeService.PoolStart = PoolStart;
  PxeService.PoolEnd = PoolEnd;
  PxeService.Broadcast = Broadcast;
  PxeService.BootBase = (CONST UINT8 *)BootBase;
  PxeService.BootSize = BootSize;
  PxeService.Error = EFI_SUCCESS;
  PxeService.LastServiceMs = TickMs;
  gNcPxeService = &PxeService;

  for (;;)
  {
    EFI_INPUT_KEY K;
    BOOLEAN HasKey;

    ZeroMem(&K, sizeof(K));
    HasKey = FALSE;

    TickMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
    gServerTickMs = TickMs;
    Stats.DashServerTickMs = TickMs;
    Quiet = (gServerStats != NULL && gServerStats->DashboardEnabled && !gServerStats->Verbose);

    Status = NetCloneServicePxeOnce(&PxeService, TickMs);
    if (EFI_ERROR(Status))
    {
      Print(L"PXE_SERVICE_FAILURE=%r; server stopping cleanly\n", Status);
      break;
    }
    if(gNcGui.Enabled)
    {
      NC_GUI_ACTION Action=NcServerGuiPollInput(
          &gNcGui,(gNcGui.Tab==3u) ? Stats.GuiImageCount :
             (UINT32)(Stats.AuthorizedCount!=0u ?
               Stats.AuthorizedCount:Stats.DashReadyActive));
      if(Action==NcGuiExitToConsole)
      {
        NcServerGuiClose(&gNcGui);
        Stats.LastRenderTickMs=0u;
        Stats.DashLastClearTickMs=0u;
        Print(L"GUI_EXIT_CONSOLE\n");
      }
      else if(Action==NcGuiNavigationChanged)
        Stats.ProgressRevision++;
    }
    HasKey = NetCloneTryReadKey(&K);

    if (HasKey)
    {
      if(K.UnicodeChar==L'g' || K.UnicodeChar==L'G')
       {
         NcUiToggleGraphics();
         continue;
       }
      if(gNcGui.Enabled)
      {
        if(K.UnicodeChar>=L'1' && K.UnicodeChar<=L'5')
        {
          NcServerGuiSetTab(&gNcGui,(UINT32)(K.UnicodeChar-L'1'));
          Stats.ProgressRevision++;
          Stats.LastRenderTickMs=0u;
          NetCloneServerMaybeRenderDashboard(&Stats);
          continue;
        }
        if(K.UnicodeChar==L'[' || K.UnicodeChar==L']')
        {
          UINT32 Count=(gNcGui.Tab==3u) ? Stats.GuiImageCount :
             (UINT32)(Stats.AuthorizedCount ?
              Stats.AuthorizedCount:Stats.DashReadyActive);
          if(K.UnicodeChar==L'[' && gNcGui.Page>0u)
            gNcGui.Page--;
          else if(K.UnicodeChar==L']')
            gNcGui.Page=NcGuiClampPage(gNcGui.Page+1u,Count);
          Stats.ProgressRevision++;
          NetCloneServerMaybeRenderDashboard(&Stats);
          continue;
        }
        if(K.UnicodeChar==L'D' || K.UnicodeChar==L'd')
        {
          NcServerGuiSetTab(&gNcGui,2u); /* live network diagnostics */
          Stats.ProgressRevision++;
          Stats.LastRenderTickMs=0u;
          NetCloneServerMaybeRenderDashboard(&Stats);
          continue;
        }
        if(K.UnicodeChar==L'C' || K.UnicodeChar==L'c')
        {
          /* Calibration is a blocking text-oriented workflow, not safe
           * to imply it runs interactively inside the live GOP cockpit. */
          UnicodeSPrint(Stats.UiEvent,sizeof(Stats.UiEvent),
              L"CALIBRATION: press G then C (explicit console control)");
          Stats.ProgressRevision++;
          Stats.LastRenderTickMs=0u;
          NetCloneServerMaybeRenderDashboard(&Stats);
          continue;
        }
      }
      if (SelectingReadyCount)
      {
        if (K.UnicodeChar >= L'0' && K.UnicodeChar <= L'9')
        {
          ReadyCountHasDigits = TRUE;
          ReadyCountEntry = ReadyCountEntry * 10u + (UINTN)(K.UnicodeChar - L'0');
          if (ReadyCountEntry > NETCLONE_MAX_CLIENTS)
          {
            SelectingReadyCount = FALSE;
            Print(L"READY count exceeds %u; unchanged.\n", (UINT32)NETCLONE_MAX_CLIENTS);
          }
        }
        else if (K.UnicodeChar == L'\r' || K.UnicodeChar == L'\n')
        {
          SelectingReadyCount = FALSE;
          if (ReadyCountHasDigits && ReadyCountEntry >= 1u &&
              ReadyCountEntry <= NETCLONE_MAX_CLIENTS)
          {
            RequiredReadyClients = ReadyCountEntry;
            UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"N cohort=%u clients", (UINT32)RequiredReadyClients);
            Print(L"REQUIRED_READY=%u\n", (UINT32)RequiredReadyClients);
          }
          else
            Print(L"READY count unchanged; enter 1..%u.\n", (UINT32)NETCLONE_MAX_CLIENTS);
        }
        else if (K.ScanCode == SCAN_ESC)
        {
          SelectingReadyCount = FALSE;
          Print(L"READY count edit cancelled.\n");
        }
        Stats.GuiEditingCount=SelectingReadyCount;
        Stats.GuiEnteredCount=(UINT32)ReadyCountEntry;
        if(gNcGui.Enabled)
        {
          Stats.LastRenderTickMs=0u;
          Stats.ProgressRevision++;
          NetCloneServerMaybeRenderDashboard(&Stats);
        }
        continue;
      }
      if (K.UnicodeChar == L'n' || K.UnicodeChar == L'N')
      {
        SelectingReadyCount = TRUE;
        ReadyCountEntry = 0;
        ReadyCountHasDigits = FALSE;
        Stats.GuiEditingCount=TRUE;
        Stats.GuiEnteredCount=0u;
        Print(L"Required ready client count (1-%u), then Enter: ", (UINT32)NETCLONE_MAX_CLIENTS);
        if(gNcGui.Enabled)
        {
          Stats.LastRenderTickMs=0u;
          Stats.ProgressRevision++;
          NetCloneServerMaybeRenderDashboard(&Stats);
        }
        continue;
      }
      if (K.UnicodeChar == L'r' || K.UnicodeChar == L'R')
      {
        UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"R READY=%u REQUIRED=%u",
          (UINT32)NetCloneReadyActiveCount(ReadyClients, sizeof(ReadyClients)/sizeof(ReadyClients[0]), TickMs),
          (UINT32)RequiredReadyClients);
        Stats.ProgressRevision++;
        Print(L"READY_ACTIVE=%u REQUIRED=%u\n",
              (UINT32)NetCloneReadyActiveCount(
                  ReadyClients, sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs),
              (UINT32)RequiredReadyClients);
        continue;
      }
      if (K.UnicodeChar == L'q' || K.UnicodeChar == L'Q')
      {
        break;
      }
      if (K.UnicodeChar == L'd' || K.UnicodeChar == L'D')
      {
        if (gServerStats != NULL)
        {
          gServerStats->DashboardEnabled = (BOOLEAN)!gServerStats->DashboardEnabled;
          gServerStats->LastRenderTickMs = 0;
          gServerStats->DashLastClearTickMs = 0;

          if (!gNcGui.Enabled && gST != NULL && gST->ConOut != NULL)
          {
            (VOID) gST->ConOut->ClearScreen(gST->ConOut);
            (VOID) gST->ConOut->SetCursorPosition(gST->ConOut, 0, 0);
          }
          Print(L"Dashboard %s\n", gServerStats->DashboardEnabled ? L"ON" : L"OFF");
        }
      }
      if (K.UnicodeChar == L'c' || K.UnicodeChar == L'C')
      {
        EFI_HANDLE UdpChild;
        EFI_UDP4_PROTOCOL *Udp4;
        NETCLONE_CTRL_SOCKET CtrlSock;
        BOOLEAN StartReal;

        UdpChild = NULL;
        Udp4 = NULL;
        ZeroMem(&CtrlSock, sizeof(CtrlSock));
        StartReal = FALSE;

        if (!Quiet)
        {
          Print(L"\nEntering NACK calibration...\n");
        }

        Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, 0, FALSE, &UdpChild, &Udp4);
        if (EFI_ERROR(Status))
        {
          Print(L"UDP4 init failed: %r\n", Status);
        }
        else
        {
          // Start unicast control listener for NACK requests.
          Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnCtrlRxComplete, &CtrlSock, &CtrlSock.RxEvent);
          if (!EFI_ERROR(Status))
          {
            Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, (UINT16)NETCLONE_CTRL_PORT, FALSE, &CtrlSock.Child, &CtrlSock.Udp4);
            if (!EFI_ERROR(Status))
            {
              (VOID) NetCloneCtrlArmReceive(&CtrlSock);
            }
          }

          if (CtrlSock.Udp4 == NULL)
          {
            Print(L"Control socket init failed; cannot calibrate safely.\n");
            NetCloneCtrlSockCloseOnController(Controller, &CtrlSock);
            NetCloneCloseUdp4ChildOnController(Controller, &UdpChild, &Udp4);
            continue;
          }

          // Ensure we have a sane starting point.
          if (FinalDelay < NC_GOV_START_DELAY_US)
            FinalDelay = NC_GOV_START_DELAY_US;
          if (FinalBurst < 4u)
            FinalBurst = 4u;

          (VOID) NetCloneServerRunNackCalibration(Udp4, &CtrlSock, gServerStats, &FinalDelay, &FinalBurst, &StartReal);

          if (StartReal && ImgPath != NULL)
          {
            UINTN ActiveReady = NetCloneReadyActiveCount(
                ReadyClients, sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs);
            if (ActiveReady < RequiredReadyClients)
            {
              Print(L"WAITING_FOR_READY active=%u required=%u; calibration cannot start real disk multicast\n",
                    (UINT32)ActiveReady, (UINT32)RequiredReadyClients);
              StartReal = FALSE;
            }
            else
            {
              if (gServerStats != NULL)
              {
                NetCloneFreezeCohort(gServerStats, ReadyClients,
                    sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs);
                PxeService.AdmissionClosed = TRUE;
                gServerStats->DashReadyRequired = RequiredReadyClients;
              }
              ZeroMem(ReadyClients, sizeof(ReadyClients));
              Print(L"READY_QUORUM_OK=%u; calibrated multicast authorized\n", (UINT32)ActiveReady);
            }
          }
          if (StartReal && ImgPath != NULL)
          {
            // Flush any calibration-era control traffic by reopening the control socket.
            // This avoids spending the first seconds of the real stream servicing old calibration NACKs.
            NetCloneCtrlSockCloseOnController(Controller, &CtrlSock);
            Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnCtrlRxComplete, &CtrlSock, &CtrlSock.RxEvent);
            if (!EFI_ERROR(Status))
            {
              Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, (UINT16)NETCLONE_CTRL_PORT, FALSE, &CtrlSock.Child, &CtrlSock.Udp4);
              if (!EFI_ERROR(Status))
              {
                (VOID)NetCloneCtrlArmReceive(&CtrlSock);
              }
            }
            if (CtrlSock.Udp4 == NULL)
            {
              Print(L"Control socket reopen failed; aborting real send.\n");
              NetCloneCtrlSockCloseOnController(Controller, &CtrlSock);
              NetCloneCloseUdp4ChildOnController(Controller, &UdpChild, &Udp4);
              continue;
            }

            if (NETCLONE_PRE_STREAM_DELAY_US != 0)
            {
              if (!Quiet)
              {
                Print(L"[AUTO] Waiting %u ms for clients to settle...\n", (UINT32)(NETCLONE_PRE_STREAM_DELAY_US / 1000u));
              }
              gBS->Stall(NETCLONE_PRE_STREAM_DELAY_US);
            }

            if (!Quiet)
            {
              Print(L"\nStarting real multicast send...\n");
            }
            Status = NetCloneSendImageFileMulticast(Udp4, &CtrlSock, Root, ImgPath, FinalDelay, FinalBurst, gServerStats);
          PxeService.AdmissionClosed = FALSE;
            if (!Quiet)
            {
              Print(L"Multicast send finished: %r\n", Status);
              Print(L"PXE server continues. Press 'S' to resend.\n");
            }
          }
          else if (StartReal && ImgPath == NULL)
          {
            Print(L"No image selected; cannot start real send.\n");
          }

          NetCloneCtrlSockCloseOnController(Controller, &CtrlSock);
          NetCloneCloseUdp4ChildOnController(Controller, &UdpChild, &Udp4);
        }

        continue;
      }
      if (((K.UnicodeChar == L's' || K.UnicodeChar == L'S') || (K.UnicodeChar == L'\r') || (K.UnicodeChar == L'\n')) && (ImgPath != NULL))
      {
        UINTN ActiveReady = NetCloneReadyActiveCount(
            ReadyClients, sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs);
        if (ActiveReady < RequiredReadyClients)
        {
          UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"S denied READY=%u REQUIRED=%u", (UINT32)ActiveReady, (UINT32)RequiredReadyClients);
          Stats.ProgressRevision++;
          Print(L"WAITING_FOR_READY active=%u required=%u; no multicast sent\n",
                (UINT32)ActiveReady, (UINT32)RequiredReadyClients);
          continue;
        }
        if (gServerStats != NULL)
        {
          NetCloneFreezeCohort(gServerStats, ReadyClients,
              sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs);
          PxeService.AdmissionClosed = TRUE;
          gServerStats->DashReadyRequired = RequiredReadyClients;
        }
        ZeroMem(ReadyClients, sizeof(ReadyClients));
        UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"S accepted READY=%u. Source preflight...", (UINT32)ActiveReady);
        Stats.ProgressRevision++;
        NetCloneServerMaybeRenderDashboard(&Stats);
        Print(L"READY_QUORUM_OK=%u; multicast authorized\n", (UINT32)ActiveReady);
        EFI_HANDLE UdpChild;
        EFI_UDP4_PROTOCOL *Udp4;
        NETCLONE_CTRL_SOCKET CtrlSock;

        if (!Quiet)
        {
          Print(L"\nStarting multicast send using Server IP...\n");
        }

        // הערה: לא עושים ConnectAllNics כי הרשת כבר עובדת

        UdpChild = NULL;
        Udp4 = NULL;

        ZeroMem(&CtrlSock, sizeof(CtrlSock));
        CtrlSock.Child = NULL;
        CtrlSock.Udp4 = NULL;
        CtrlSock.RxEvent = NULL;

        // --- תיקון: שימוש ב-IP הסטטי של השרת ---
        // אנו משתמשים בפונקציית העזר OnController עם הנתונים הידועים (ServerIp).
        // פורט 0 אומר למערכת לבחור פורט שליחה רנדומלי (Ephemeral).
        Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, 0, FALSE, &UdpChild, &Udp4);
        // ----------------------------------------
        if (EFI_ERROR(Status))
        {
          Print(L"UDP4 init failed: %r\n", Status);
        }
        else
        {
          // Start unicast control listener for NACK requests.
          Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnCtrlRxComplete, &CtrlSock, &CtrlSock.RxEvent);
          if (!EFI_ERROR(Status))
          {
            Status = NetCloneOpenUdp4OnController(Controller, ServerIp, Mask, (UINT16)NETCLONE_CTRL_PORT, FALSE, &CtrlSock.Child, &CtrlSock.Udp4);
            if (!EFI_ERROR(Status))
            {
              (VOID) NetCloneCtrlArmReceive(&CtrlSock);
            }
          }

          // Step 0: Optional auto-tune hook (currently returns defaults)
          {
            UINTN SuggestedDelay = 0;
            UINTN SuggestedBurst = 0;
            (VOID) NetCloneServerAutoNegotiate(Udp4, &CtrlSock, gServerStats, &SuggestedDelay, &SuggestedBurst);
            if (SuggestedDelay > FinalDelay)
              FinalDelay = SuggestedDelay; // never accelerate an unproven receiver
            if (SuggestedBurst != 0)
              FinalBurst = SuggestedBurst;
          }
          if (NETCLONE_PRE_STREAM_DELAY_US != 0)
          {
            if (!Quiet)
            {
              Print(L"[AUTO] Waiting %u ms for clients to settle...\n", (UINT32)(NETCLONE_PRE_STREAM_DELAY_US / 1000u));
            }
            gBS->Stall(NETCLONE_PRE_STREAM_DELAY_US);
          }

          // Step 1: Real send using the negotiated settings
          Status = NetCloneSendImageFileMulticast(Udp4, &CtrlSock, Root, ImgPath, FinalDelay, FinalBurst, gServerStats);
          PxeService.AdmissionClosed = FALSE;
          UnicodeSPrint(Stats.UiEvent, sizeof(Stats.UiEvent), L"S finished status=%r; client verify still required", Status);
          Stats.ProgressRevision++;

          NetCloneCtrlSockCloseOnController(Controller, &CtrlSock);
          NetCloneCloseUdp4ChildOnController(Controller, &UdpChild, &Udp4);
        }
        if (!Quiet)
        {
          Print(L"Multicast send finished: %r\n", Status);
          Print(L"PXE server continues. Press 'S' to resend.\n");
        }
      }
    }

    if (gServerStats != NULL && gServerStats->DashboardEnabled)
    {
      UINTN LeaseUsed;
      UINTN ActiveTftp;

      LeaseUsed = 0;
      for (i = 0; i < (sizeof(Leases) / sizeof(Leases[0])); i++)
      {
        if (Leases[i].InUse)
          LeaseUsed++;
      }

      ActiveTftp = 0;
      for (i = 0; i < (sizeof(Sessions) / sizeof(Sessions[0])); i++)
      {
        if (Sessions[i].Active)
          ActiveTftp++;
      }

      // The send loop also uses NetCloneGetTimeUs; never mix the local
      // DHCP/TFTP TickMs with global monotonic UI milliseconds.
      // Otherwise unsigned underflow causes full-screen redraw storms.
      UINT32 RenderMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);
      if ((UINT32)(RenderMs - gServerStats->LastRenderTickMs) >= 1000u ||
          (gNcGui.Enabled && !gServerStats->McastSending &&
           ActiveTftp==0u && !gNcGui.ReducedMotion &&
           NcServerGuiHasMotion(&gNcGui) &&
           (UINT32)(RenderMs-gServerStats->LastRenderTickMs)>=70u))
      {
        gServerStats->LastRenderTickMs = RenderMs;
        gServerStats->LastProgressDrawRevision = gServerStats->ProgressRevision;
        gServerStats->DashServerIp = ServerIp;
        gServerStats->DashMask = Mask;
        gServerStats->DashPoolStart = PoolStart;
        gServerStats->DashPoolEnd = PoolEnd;
        gServerStats->DashImgPath = ImgPath;
        gServerStats->DashLeaseUsed = LeaseUsed;
        gServerStats->DashActiveTftp = ActiveTftp;
        gServerStats->DashReadyActive = NetCloneReadyActiveCount(
            ReadyClients, sizeof(ReadyClients) / sizeof(ReadyClients[0]), TickMs);
        gServerStats->DashReadyRequired = RequiredReadyClients;

        if(gNcGui.Enabled)
        {
          UINT64 FrameStartUs=NetCloneGetTimeUs();
          EFI_STATUS Paint=NcGuiRenderServer(gServerStats);
          UINT64 FrameUs=NetCloneGetTimeUs()-FrameStartUs;
          /* On slow firmware, turn off decorative motion permanently
           * during this boot. Transport and disk operations retain priority. */
          if(FrameUs>50000ull)
          {
            gNcGui.ReducedMotion=TRUE;
            gNcGui.NavAnimating=FALSE;
          }
          if(EFI_ERROR(Paint))
          {
            NcServerGuiClose(&gNcGui);
            gServerStats->DashLastClearTickMs=0u;
            Print(L"GOP_RENDER_FAILED=%r; console fallback\n",Paint);
          }
        }
        else
          NetCloneServerDashboardRender(gServerStats, LeaseUsed, ActiveTftp,
                            ServerIp, Mask, PoolStart, PoolEnd, ImgPath, RenderMs);
      }
    }

    gBS->Stall(1000);
  }

  gNcPxeService = NULL;
  Print(L"PXE_PUMP_QUANTA_DURING_SEND=%lu LATE_READY=%lu ACTIVE_HEARTBEATS=%lu\n",
        PxeService.ServiceQuantaDuringSend, PxeService.LateReadyArrivals,
        PxeService.ExistingReadyHeartbeats);
  if(gNcGui.Enabled) NcServerGuiClose(&gNcGui);
  // Cleanup: release the persistent READY/9002 service binding child.
  if (ReadyListen.RxEvent != NULL)
    gBS->CloseEvent(ReadyListen.RxEvent);
  NetCloneCloseUdp4ChildOnController(Controller, &ReadyListen.Child, &ReadyListen.Udp4);
  for (i = 0; i < (sizeof(Sessions) / sizeof(Sessions[0])); i++)
  {
    if (Sessions[i].Active)
    {
      NetCloneTftpCloseSessionOnController(Controller, &Sessions[i]);
    }
  }
  if (Dhcp.RxEvent != NULL)
  {
    gBS->CloseEvent(Dhcp.RxEvent);
  }
  if (Dhcp.Udp4 != NULL)
  {
    (VOID) Dhcp.Udp4->Configure(Dhcp.Udp4, NULL);
  }
  if (Proxy.RxEvent != NULL)
  {
    gBS->CloseEvent(Proxy.RxEvent);
  }
  if (Proxy.Udp4 != NULL)
  {
    (VOID) Proxy.Udp4->Configure(Proxy.Udp4, NULL);
  }

  gServerStats = NULL;
  gServerTickMs = 0;
  if (TftpListen.RxEvent != NULL)
  {
    gBS->CloseEvent(TftpListen.RxEvent);
  }
  if (TftpListen.Udp4 != NULL)
  {
    (VOID) TftpListen.Udp4->Configure(TftpListen.Udp4, NULL);
  }

  Print(L"Server mode exiting.\n");
  return EFI_SUCCESS;
}

STATIC BOOLEAN NetCloneEndsWithInsensitive(IN CONST CHAR16 *Str, IN CONST CHAR16 *Suffix)
{
  UINTN LenStr;
  UINTN LenSuf;
  UINTN Index;

  if ((Str == NULL) || (Suffix == NULL))
  {
    return FALSE;
  }

  LenStr = StrLen(Str);
  LenSuf = StrLen(Suffix);
  if (LenSuf == 0 || LenSuf > LenStr)
  {
    return FALSE;
  }

  for (Index = 0; Index < LenSuf; Index++)
  {
    CHAR16 A = Str[LenStr - LenSuf + Index];
    CHAR16 B = Suffix[Index];
    if (A >= L'A' && A <= L'Z')
      A = (CHAR16)(A - L'A' + L'a');
    if (B >= L'A' && B <= L'Z')
      B = (CHAR16)(B - L'A' + L'a');
    if (A != B)
    {
      return FALSE;
    }
  }

  return TRUE;
}



/* Bounded, read-only scan of image files from the already-selected source
 * volume. Runs before opening PXE services; never scans in the hot RX loop.
 * An OK probe confirms basic image metadata, NOT byte integrity. */
/* A single metadata path for the picker and the existing server dashboard.
 * Indexed images are directories, not a replacement GUI. */
#define NC_PICK_MAX 128u
#define NC_PICK_PAGE 5u
typedef struct {
 CHAR16 *Path;UINT64 Stored,Expanded;BOOLEAN MetadataOk,Indexed;
} NC_IMAGE_PICK;
static VOID NcFreeImagePicks(NC_IMAGE_PICK *Items,UINTN Count){
 for(UINTN I=0;I<Count;I++)if(Items[I].Path)FreePool(Items[I].Path);
}
static EFI_STATUS NcScanImagePicks(EFI_FILE_PROTOCOL *Root,NC_IMAGE_PICK *Items,UINTN Limit,UINTN *Count){
 EFI_STATUS S;EFI_FILE_INFO *Info;UINTN N,Scanned=0;
 *Count=0;S=Root->SetPosition(Root,0);if(EFI_ERROR(S))return S;
 Info=AllocateZeroPool(4096u);if(!Info)return EFI_OUT_OF_RESOURCES;
 for(;;){
  CHAR16 *Path=NULL;UINTN Len=0,Cap;BOOLEAN Indexed=FALSE;UINT64 Logical=0,Stored=0;
  N=4096u;S=Root->Read(Root,&N,Info);if(EFI_ERROR(S)||!N)break;
  if(++Scanned>8192u||N>4096u||N<OFFSET_OF(EFI_FILE_INFO,FileName)+sizeof(CHAR16)){S=EFI_COMPROMISED_DATA;break;}
  Cap=(N-OFFSET_OF(EFI_FILE_INFO,FileName))/sizeof(CHAR16);
  while(Len<Cap&&Info->FileName[Len])Len++;
  if(!Len||Len>=Cap||Len>255u)continue;
  if(Info->Attribute&EFI_FILE_DIRECTORY){
   Path=NcIxCatalogPath(Root,Info,N);
   if(!Path)continue;
   Indexed=TRUE;
  }else{
   if(!NetCloneEndsWithInsensitive(Info->FileName,L".img"))continue;
   Path=AllocateZeroPool((Len+2u)*sizeof(CHAR16));
   if(!Path){S=EFI_OUT_OF_RESOURCES;break;}
   Path[0]=L'\\';CopyMem(Path+1,Info->FileName,(Len+1u)*sizeof(CHAR16));
   Stored=Info->FileSize;
  }
  if(*Count>=Limit){FreePool(Path);S=EFI_OUT_OF_RESOURCES;break;}
  if(Indexed){
   NC_IX_READER *R=NULL;
   EFI_STATUS Probe=NcIxOpen(Root,Path,&R);
   if(!EFI_ERROR(Probe)){
    Logical=R->Manifest.bytes;
    for(UINT64 I=0;I<R->Manifest.count;I++){NC_IX_OBJECT O;if(NcIxManifestAt(&R->Manifest,I,&O)){Probe=EFI_COMPROMISED_DATA;break;}Stored+=O.stored;}
    NcIxClose(R);
   }
   Items[*Count].MetadataOk=(BOOLEAN)!EFI_ERROR(Probe);
  }else Items[*Count].MetadataOk=(BOOLEAN)!EFI_ERROR(NetCloneProbeLogicalImage(Root,Path,&Logical));
  Items[*Count].Path=Path;Items[*Count].Stored=Stored;Items[*Count].Expanded=Logical;Items[*Count].Indexed=Indexed;(*Count)++;
 }
 FreePool(Info);
 if(EFI_ERROR(S)){NcFreeImagePicks(Items,*Count);*Count=0;}
 return S;
}
STATIC VOID NcGuiScanImageCatalog(IN EFI_FILE_PROTOCOL *Root,
                                  IN OUT NETCLONE_SERVER_STATS *S,
                                  IN CONST CHAR16 *Active)
{
 NC_IMAGE_PICK *Items;UINTN Count=0,I;
 if(!Root||!S)return;
 S->GuiImageCount=0u;S->GuiImageTruncated=0u;ZeroMem(S->GuiImages,sizeof(S->GuiImages));
 Items=AllocateZeroPool(NC_PICK_MAX*sizeof(*Items));if(!Items)return;
 if(EFI_ERROR(NcScanImagePicks(Root,Items,NC_PICK_MAX,&Count))){S->GuiImageTruncated=1u;FreePool(Items);return;}
 for(I=0;I<Count&&I<NC_GUI_IMAGE_MAX;I++){
  NC_GUI_IMAGE *E=&S->GuiImages[S->GuiImageCount++];
  NcGuiAscii(E->Name,sizeof(E->Name),Items[I].Path+1);
  E->FirstPartBytes=Items[I].Stored;E->ExpandedBytes=Items[I].Expanded;E->MetadataOk=Items[I].MetadataOk;
  E->Selected=(BOOLEAN)(Active&&StrCmp(Items[I].Path,Active)==0);
 }
 if(I<Count)S->GuiImageTruncated=1u;
 NcFreeImagePicks(Items,Count);FreePool(Items);
 Print(L"GUI_IMAGE_CATALOG count=%u truncated=%u (metadata only; no full SHA)\n",S->GuiImageCount,S->GuiImageTruncated);
}

/* Disk identity is obtained from firmware only. Raw disks cannot in general
 * expose "used bytes" (encrypted/unsupported file systems are opaque). */
STATIC EFI_HANDLE gNcBootVolumeHandle = NULL;
STATIC BOOLEAN gNcBootAuditSelection=FALSE;
STATIC BOOLEAN gNcPostRestoreBootAudit=FALSE;
STATIC EFI_HANDLE gNcImageSourceVolumeHandle = NULL;
STATIC UINT64 gNcRequiredTargetBytes = 0ull;
STATIC UINT32 gNcRequiredTargetBlockSize = 0u;
STATIC BOOLEAN gNcExactTargetBytes = FALSE;
STATIC BOOLEAN NetCloneImageVolumeIsSeparateDisk(IN EFI_HANDLE DiskHandle, IN EFI_HANDLE FsHandle);

STATIC VOID NcAtaString(IN CONST UINT8 *Raw, IN UINTN RawBytes,
                       OUT CHAR16 *Out, IN UINTN OutChars)
{
  UINTN I, Begin, End;
  if (Out == NULL || OutChars == 0u) return;
  Out[0] = 0;
  if (Raw == NULL || RawBytes + 1u > OutChars) return;
  for (I = 0; I < RawBytes; I++)
  {
    UINT8 C = Raw[I ^ 1u]; /* ATA IDENTIFY words contain byte-swapped ASCII. */
    Out[I] = (C >= 32u && C < 127u) ? (CHAR16)C : L' ';
  }
  Out[RawBytes] = 0;
  Begin = 0;
  End = RawBytes;
  while (Begin < End && Out[Begin] == L' ') Begin++;
  while (End > Begin && Out[End - 1u] == L' ') End--;
  Out[End] = 0;
  if (Begin != 0u)
    CopyMem(Out, Out + Begin, (End - Begin + 1u) * sizeof(CHAR16));
}


/* Host-visible friendly identity. Never MMIO-reset the NVMe controller:
 * standard firmware NvmExpressPassThru IDENTIFY (admin opcode 06h) is
 * read-only, and may fail or be absent on some BIOS implementations. */
STATIC VOID NcTrimAscii(IN CONST UINT8 *Raw, IN UINTN Length,
                        OUT CHAR16 *Out, IN UINTN Capacity)
{
  UINTN Begin = 0, End = Length, I;
  if (Capacity == 0u) return;
  Out[0] = 0;
  if (Raw == NULL || Capacity <= Length) return;
  while (Begin < End && (Raw[Begin] == ' ' || Raw[Begin] == 0u)) Begin++;
  while (End > Begin && (Raw[End - 1u] == ' ' || Raw[End - 1u] == 0u)) End--;
  for (I = 0; I < End - Begin; I++)
  {
    UINT8 C = Raw[Begin + I];
    Out[I] = (C >= 32u && C < 127u) ? (CHAR16)C : L'?';
  }
  Out[I] = 0;
}

STATIC BOOLEAN NcPrintNvmeControllerIdentity(IN EFI_HANDLE Handle)
{
  EFI_DEVICE_PATH_PROTOCOL *Dp = DevicePathFromHandle(Handle);
  EFI_DEVICE_PATH_PROTOCOL *Remaining;
  EFI_HANDLE Controller = NULL;
  EFI_NVM_EXPRESS_PASS_THRU_PROTOCOL *Nvme = NULL;
  EFI_NVM_EXPRESS_COMMAND Cmd;
  EFI_NVM_EXPRESS_COMPLETION Cpl;
  EFI_NVM_EXPRESS_PASS_THRU_COMMAND_PACKET Packet;
  EFI_STATUS Status;
  VOID *Raw;
  CHAR16 Model[41], Serial[21];
  if (Dp == NULL) return FALSE;
  Remaining = Dp;
  Status = gBS->LocateDevicePath(&gEfiNvmExpressPassThruProtocolGuid,
                                  &Remaining, &Controller);
  if (EFI_ERROR(Status) || Controller == NULL ||
      EFI_ERROR(gBS->HandleProtocol(Controller,
             &gEfiNvmExpressPassThruProtocolGuid, (VOID **)&Nvme)) ||
      Nvme == NULL) return FALSE;
  Raw = AllocatePages(EFI_SIZE_TO_PAGES(4096u));
  if (Raw == NULL) return FALSE;
  ZeroMem(Raw, 4096u);
  ZeroMem(&Cmd, sizeof(Cmd));
  ZeroMem(&Cpl, sizeof(Cpl));
  ZeroMem(&Packet, sizeof(Packet));
  Cmd.Cdw0.Opcode = 0x06u; /* NVMe Identify (READ ONLY) */
  Cmd.Flags = CDW10_VALID;
  Cmd.Cdw10 = 1u; /* Identify Controller */
  Packet.CommandTimeout = 20000000ull; /* 2s bounded read-only probe */
  Packet.TransferBuffer = Raw;
  Packet.TransferLength = 4096u;
  Packet.QueueType = NVME_ADMIN_QUEUE;
  Packet.NvmeCmd = &Cmd;
  Packet.NvmeCompletion = &Cpl;
  Status = Nvme->PassThru(Nvme, 0u, &Packet, NULL);
  if (!EFI_ERROR(Status) && Packet.TransferLength >= 64u)
  {
    NcTrimAscii((UINT8 *)Raw + 24u, 40u, Model, 41u);
    NcTrimAscii((UINT8 *)Raw + 4u, 20u, Serial, 21u);
    Print(L"      NVMe model: %s | serial: %s\n", Model, Serial);
  }
  FreePages(Raw, EFI_SIZE_TO_PAGES(4096u));
  return (BOOLEAN)(!EFI_ERROR(Status) && Packet.TransferLength >= 64u);
}


/* Firmware-originated disk identity for graphical destructive confirmation.
 * No model/serial guesses: a failed firmware probe is shown as unavailable.
 * Discovery is READ-ONLY (NVMe admin IDENTIFY, ATA identify, SCSI inquiry). */
STATIC BOOLEAN NcGuiDiskIdentify(IN EFI_HANDLE Handle,
                                 OUT CHAR8 *Model, IN UINTN ModelCap,
                                 OUT CHAR8 *Serial, IN UINTN SerialCap)
{
  EFI_DEVICE_PATH_PROTOCOL *Dp=DevicePathFromHandle(Handle);
  EFI_DEVICE_PATH_PROTOCOL *Remain;
  EFI_HANDLE Controller=NULL;
  EFI_NVM_EXPRESS_PASS_THRU_PROTOCOL *Nvme=NULL;
  EFI_DISK_INFO_PROTOCOL *Di=NULL;
  EFI_STATUS S;
  if(Model==NULL||Serial==NULL||ModelCap==0u||SerialCap==0u) return FALSE;
  AsciiSPrint(Model,ModelCap,"MODEL NOT REPORTED BY FIRMWARE");
  AsciiSPrint(Serial,SerialCap,"SERIAL UNAVAILABLE");
  if(Dp!=NULL)
  {
    Remain=Dp;
    S=gBS->LocateDevicePath(&gEfiNvmExpressPassThruProtocolGuid,&Remain,&Controller);
    if(!EFI_ERROR(S)&&Controller!=NULL &&
       !EFI_ERROR(gBS->HandleProtocol(Controller,&gEfiNvmExpressPassThruProtocolGuid,(VOID**)&Nvme)) &&
       Nvme!=NULL)
    {
      VOID *Raw=AllocatePages(EFI_SIZE_TO_PAGES(4096u));
      if(Raw!=NULL)
      {
        EFI_NVM_EXPRESS_COMMAND Cmd;
        EFI_NVM_EXPRESS_COMPLETION Cpl;
        EFI_NVM_EXPRESS_PASS_THRU_COMMAND_PACKET Packet;
        CHAR16 WModel[41],WSerial[21];
        ZeroMem(Raw,4096u);
        ZeroMem(&Cmd,sizeof(Cmd));ZeroMem(&Cpl,sizeof(Cpl));
        ZeroMem(&Packet,sizeof(Packet));
        Cmd.Cdw0.Opcode=0x06u;
        Cmd.Flags=CDW10_VALID;
        Cmd.Cdw10=1u;
        Packet.CommandTimeout=20000000ull;
        Packet.TransferBuffer=Raw;
        Packet.TransferLength=4096u;
        Packet.QueueType=NVME_ADMIN_QUEUE;
        Packet.NvmeCmd=&Cmd;
        Packet.NvmeCompletion=&Cpl;
        S=Nvme->PassThru(Nvme,0u,&Packet,NULL);
        if(!EFI_ERROR(S)&&Packet.TransferLength>=64u)
        {
          NcTrimAscii((UINT8*)Raw+24u,40u,WModel,41u);
          NcTrimAscii((UINT8*)Raw+4u,20u,WSerial,21u);
          NcGuiAscii(Model,ModelCap,WModel);
          NcGuiAscii(Serial,SerialCap,WSerial);
          FreePages(Raw,EFI_SIZE_TO_PAGES(4096u));
          return (BOOLEAN)(Model[0]!=0 && Serial[0]!=0);
        }
        FreePages(Raw,EFI_SIZE_TO_PAGES(4096u));
      }
    }
  }
  if(!EFI_ERROR(gBS->HandleProtocol(Handle,&gEfiDiskInfoProtocolGuid,(VOID**)&Di)) &&
     Di!=NULL)
  {
    CHAR16 WModel[41],WSerial[21];
    if(CompareGuid(&Di->Interface,&gEfiDiskInfoAhciInterfaceGuid) ||
       CompareGuid(&Di->Interface,&gEfiDiskInfoIdeInterfaceGuid))
    {
      UINT8 Raw[512];UINT32 Size=sizeof(Raw);
      if(!EFI_ERROR(Di->Identify(Di,Raw,&Size)) && Size>=94u)
      {
        NcAtaString(Raw+54u,40u,WModel,41u);
        NcAtaString(Raw+20u,20u,WSerial,21u);
        NcGuiAscii(Model,ModelCap,WModel);
        NcGuiAscii(Serial,SerialCap,WSerial);
        return (BOOLEAN)(Model[0]!=0 && Serial[0]!=0);
      }
    }
    if(CompareGuid(&Di->Interface,&gEfiDiskInfoUsbInterfaceGuid) ||
       CompareGuid(&Di->Interface,&gEfiDiskInfoScsiInterfaceGuid))
    {
      UINT8 Raw[96];UINT32 Size=sizeof(Raw);
      if(!EFI_ERROR(Di->Inquiry(Di,Raw,&Size)) && Size>=36u)
      {
        NcTrimAscii(Raw+16u,16u,WModel,41u);
        NcGuiAscii(Model,ModelCap,WModel);
        AsciiSPrint(Serial,SerialCap,"SERIAL UNAVAILABLE");
        /* USB/SCSI INQUIRY vendor is not a physical serial number. */
        return FALSE;
      }
    }
  }
  return FALSE;
}

STATIC VOID NetClonePrintDiskIdentity(IN EFI_HANDLE Handle, IN EFI_BLOCK_IO_PROTOCOL *Bio)
{
  EFI_DISK_INFO_PROTOCOL *Di = NULL;
  EFI_DEVICE_PATH_PROTOCOL *Dp = DevicePathFromHandle(Handle);
  EFI_DEVICE_PATH_PROTOCOL *Node;
  BOOLEAN Found = FALSE;
  BOOLEAN IsNvme = FALSE;
  if (Handle == NULL || Bio == NULL || Bio->Media == NULL) return;
  if (Dp != NULL)
  {
    for (Node = Dp; !IsDevicePathEnd(Node); Node = NextDevicePathNode(Node))
    {
      if (DevicePathType(Node) == MESSAGING_DEVICE_PATH &&
          DevicePathSubType(Node) == MSG_NVME_NAMESPACE_DP)
      {
        NVME_NAMESPACE_DEVICE_PATH *N = (NVME_NAMESPACE_DEVICE_PATH *)Node;
        Print(L"      Interface: NVMe | namespace=%u | EUI/UUID=%lx\n",
              N->NamespaceId, N->NamespaceUuid);
        IsNvme = TRUE;
      }
      else if (DevicePathType(Node) == MESSAGING_DEVICE_PATH &&
               DevicePathSubType(Node) == MSG_USB_DP)
        Print(L"      Interface: USB removable/attached storage\n");
    }
  }
  if (IsNvme)
    Found = NcPrintNvmeControllerIdentity(Handle);
  if (!Found &&
      !EFI_ERROR(gBS->HandleProtocol(Handle, &gEfiDiskInfoProtocolGuid, (VOID **)&Di)) &&
      Di != NULL)
  {
    if (CompareGuid(&Di->Interface, &gEfiDiskInfoAhciInterfaceGuid) ||
        CompareGuid(&Di->Interface, &gEfiDiskInfoIdeInterfaceGuid))
    {
      UINT8 Raw[512];
      UINT32 Size = sizeof(Raw);
      CHAR16 Model[41], Serial[21];
      EFI_STATUS Status = Di->Identify(Di, Raw, &Size);
      if (!EFI_ERROR(Status) && Size >= 94u)
      {
        NcAtaString(Raw + 54u, 40u, Model, 41u);
        NcAtaString(Raw + 20u, 20u, Serial, 21u);
        Print(L"      SATA/ATA model: %s | serial: %s\n", Model, Serial);
        Found = TRUE;
      }
    }
    else if (CompareGuid(&Di->Interface, &gEfiDiskInfoUsbInterfaceGuid) ||
             CompareGuid(&Di->Interface, &gEfiDiskInfoScsiInterfaceGuid))
    {
      UINT8 Inquiry[96];
      UINT32 Size = sizeof(Inquiry);
      CHAR16 Vendor[9], Model[17];
      if (!EFI_ERROR(Di->Inquiry(Di, Inquiry, &Size)) && Size >= 36u)
      {
        NcTrimAscii(Inquiry + 8u, 8u, Vendor, 9u);
        NcTrimAscii(Inquiry + 16u, 16u, Model, 17u);
        Print(L"      USB/SCSI vendor: %s | product: %s\n", Vendor, Model);
        Found = TRUE;
      }
    }
  }
  Print(L"      Capacity: %lu MiB | LogicalSector=%u | MediaId=%u | %s\n",
        (Bio->Media->LastBlock + 1ull) * (UINT64)Bio->Media->BlockSize >> 20,
        Bio->Media->BlockSize, Bio->Media->MediaId,
        Bio->Media->ReadOnly ? L"READ-ONLY" : L"writable");
  if (!Found)
    Print(L"      Model unavailable in firmware; use capacity and hardware path.\n");
  {
    CHAR16 *Text = (Dp != NULL) ? ConvertDevicePathToText(Dp, TRUE, TRUE) : NULL;
    Print(L"      Hardware path (firmware): %s\n",
          Text != NULL ? Text : L"unavailable");
    if (Text != NULL) FreePool(Text);
  }
}

/* Enumerate mounted filesystem volumes belonging to this raw disk. Their
 * usage is per volume, not a claim of full-disk utilization. */
STATIC VOID NetClonePrintDiskMountedVolumes(IN EFI_HANDLE DiskHandle)
{
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I;
  UINTN Found = 0;
  EFI_STATUS Status = gBS->LocateHandleBuffer(
      ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR(Status)) return;
  for (I = 0; I < Count; I++)
  {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL;
    EFI_FILE_SYSTEM_INFO *Info = NULL;
    UINTN InfoSize = 0;
    if (NetCloneImageVolumeIsSeparateDisk(DiskHandle, Handles[I]))
      continue;
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) || Fs == NULL)
      continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root)) || Root == NULL)
      continue;
    Status = Root->GetInfo(Root, &gEfiFileSystemInfoGuid, &InfoSize, NULL);
    if (Status == EFI_BUFFER_TOO_SMALL && InfoSize >= sizeof(EFI_FILE_SYSTEM_INFO))
    {
      Info = AllocateZeroPool(InfoSize);
      if (Info != NULL &&
          !EFI_ERROR(Root->GetInfo(Root, &gEfiFileSystemInfoGuid, &InfoSize, Info)) &&
          Info->VolumeSize >= Info->FreeSpace)
      {
        Print(L"      Volume %s: used=%lu MiB / %lu MiB  free=%lu MiB\n",
              Info->VolumeLabel,
              (Info->VolumeSize - Info->FreeSpace) >> 20,
              Info->VolumeSize >> 20, Info->FreeSpace >> 20);
        Found++;
      }
    }
    if (Info != NULL) FreePool(Info);
    (VOID)Root->Close(Root);
  }
  if (Handles != NULL) FreePool(Handles);
  if (Found == 0)
    Print(L"      Filesystem utilization: unavailable (raw, encrypted or unsupported).\n");
}

STATIC EFI_STATUS NetCloneSelectTargetDisk(IN BOOLEAN Destructive, OUT EFI_HANDLE *OutHandle, OUT EFI_BLOCK_IO_PROTOCOL **OutBlockIo)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  EFI_HANDLE Candidates[64];
  EFI_BLOCK_IO_PROTOCOL *CandidateBios[64];
  UINTN CandidateCount;

  if ((OutHandle == NULL) || (OutBlockIo == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutHandle = NULL;
  *OutBlockIo = NULL;

  Handles = NULL;
  HandleCount = 0;
  CandidateCount = 0;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++)
  {
    BlockIo = NULL;
    Status = gBS->HandleProtocol(Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo);
    if (EFI_ERROR(Status) || (BlockIo == NULL) || (BlockIo->Media == NULL))
    {
      continue;
    }
    if (BlockIo->Media->LogicalPartition ||
        !BlockIo->Media->MediaPresent || (Destructive && BlockIo->Media->ReadOnly))
      continue;
    if (Destructive &&
        (BlockIo->Media->BlockSize == 0u ||
         BlockIo->Media->LastBlock == ~(UINT64)0 ||
         BlockIo->Media->LastBlock + 1ull >
            (~(UINT64)0) / (UINT64)BlockIo->Media->BlockSize))
      continue;
    if (Destructive && gNcRequiredTargetBytes != 0ull &&
        ((BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockIo->Media->BlockSize <
          gNcRequiredTargetBytes ||
         (gNcRequiredTargetBlockSize != 0u &&
          BlockIo->Media->BlockSize != gNcRequiredTargetBlockSize) ||
         (gNcExactTargetBytes &&
          (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockIo->Media->BlockSize != gNcRequiredTargetBytes)))
    {
      Print(L"TARGET_EXCLUDED: capacity or logical sector incompatible with source image\n");
      continue;
    }
    if (Destructive &&
        ((gNcBootVolumeHandle != NULL &&
          !NetCloneImageVolumeIsSeparateDisk(Handles[Index], gNcBootVolumeHandle)) ||
         (gNcImageSourceVolumeHandle != NULL &&
          !NetCloneImageVolumeIsSeparateDisk(Handles[Index], gNcImageSourceVolumeHandle))))
    {
      Print(L"PROTECTED_DISK_EXCLUDED: boot or source image volume\n");
      continue;
    }

    if(CandidateCount>=64u){FreePool(Handles);Print(L"DISK_LIST_TOO_LARGE; no automatic truncation\n");return EFI_OUT_OF_RESOURCES;}
    Candidates[CandidateCount] = Handles[Index];
    CandidateBios[CandidateCount] = BlockIo;
    CandidateCount++;
  }

  if (Handles != NULL)
  {
    FreePool(Handles);
  }

  if (CandidateCount == 0)
  {
    return EFI_NOT_FOUND;
  }

  {
    UINTN Chosen=0,Page=0;
    BOOLEAN Detail=FALSE;
    /* Keep the original GOP renderer; cache the same identity strings used
     * by the text page. Page indices are explicit, never a default Enter. */
    NC_GUI_FLOW_ITEM Snapshot[64];
    BOOLEAN KnownRows[64];
    UINT32 MediaIds[64],Sectors[64];UINT64 LastBlocks[64];
    UINT8 PathHashes[64][32];BOOLEAN HasPath[64];
    ZeroMem(Snapshot,sizeof(Snapshot));ZeroMem(PathHashes,sizeof(PathHashes));
    for(Index=0;Index<CandidateCount;Index++){
      CHAR8 Model[52],Serial[25],Id[17];UINT64 Capacity;
      EFI_DEVICE_PATH_PROTOCOL *Dp=DevicePathFromHandle(Candidates[Index]);
      EFI_BLOCK_IO_MEDIA *M=CandidateBios[Index]->Media;
      KnownRows[Index]=NcGuiDiskIdentify(Candidates[Index],Model,sizeof(Model),Serial,sizeof(Serial));
      MediaIds[Index]=M->MediaId;Sectors[Index]=M->BlockSize;LastBlocks[Index]=M->LastBlock;
      Capacity=M->BlockSize&&M->LastBlock<~(UINT64)0/M->BlockSize?(M->LastBlock+1ull)*M->BlockSize:0ull;
      HasPath[Index]=(BOOLEAN)(Dp&&IsDevicePathValid(Dp,4096u));
      if(HasPath[Index]){
        STATIC CONST CHAR8 Hex[]="0123456789abcdef";
        NcIxSha(Dp,GetDevicePathSize(Dp),PathHashes[Index]);
        for(UINTN J=0;J<8u;J++){Id[2u*J]=Hex[PathHashes[Index][J]>>4];Id[2u*J+1u]=Hex[PathHashes[Index][J]&15u];}
        Id[16]=0;
      }else AsciiSPrint(Id,sizeof(Id),"UNKNOWN");
      AsciiSPrint(Snapshot[Index].Title,sizeof(Snapshot[Index].Title),"%a",Model);
      AsciiSPrint(Snapshot[Index].Description,sizeof(Snapshot[Index].Description),"%lu MiB | Sector %u | %a",Capacity>>20,M->BlockSize,Serial);
      KnownRows[Index]=(BOOLEAN)(KnownRows[Index]&&HasPath[Index]);
      AsciiSPrint(Snapshot[Index].Meta,sizeof(Snapshot[Index].Meta),"ID:%a %a",Id,!KnownRows[Index]?"CHECK CONSOLE":(M->RemovableMedia?"REMOVABLE":"FIXED"));
    }
    for(;;){
      EFI_INPUT_KEY Key;UINTN First=Page*NC_PICK_PAGE,Shown=CandidateCount-First;
      CHAR8 Heading[64];
      if(Shown>NC_PICK_PAGE)Shown=NC_PICK_PAGE;
      if(!gNcGui.Enabled&&gST&&gST->ConOut)(VOID)gST->ConOut->ClearScreen(gST->ConOut);
      Print(L"\n%s (0-%u). No automatic default. Page %u/%u\n",gNcBootAuditSelection?L"BOOT AUDIT / READ ONLY":L"Select physical disk",(UINT32)(Shown-1),(UINT32)(Page+1),(UINT32)((CandidateCount+NC_PICK_PAGE-1)/NC_PICK_PAGE));
      for(Index=0;Index<Shown;Index++){
        UINTN J=First+Index;EFI_BLOCK_IO_MEDIA *M=CandidateBios[J]->Media;
        UINT64 Bytes=M->BlockSize&&M->LastBlock<~(UINT64)0/M->BlockSize?(M->LastBlock+1ull)*M->BlockSize:0ull;
        Print(L"  [%u] %lu MiB  BlockSize=%u IoAlign=%u\n",(UINT32)Index,Bytes>>20,M->BlockSize,M->IoAlign);
        Print(L"      %a | %a\n      %a / MediaId=%u\n",Snapshot[J].Title,Snapshot[J].Description,Snapshot[J].Meta,M->MediaId);
      }
      AsciiSPrint(Heading,sizeof(Heading),"%a / PAGE %u OF %u",Destructive?"CHOOSE DISK TO ERASE":(gNcBootAuditSelection?"BOOT AUDIT":"SELECT SOURCE DISK"),(UINT32)(Page+1),(UINT32)((CandidateCount+NC_PICK_PAGE-1)/NC_PICK_PAGE));
      NcGuiPresentOperator(NcGuiScopeDisk,Heading,"PHYSICAL DISKS / MODEL / SERIAL / PATH ID",
           "N/P PAGES | D THEN NUMBER: FULL DETAILS | G MODE | NUMBER SELECTS",
           Snapshot+First,Shown,0ull,0ull,Destructive);
      Print(L"N/P page; D then number for full details (no writes).\nChoice (press 0-%u, Enter is not accepted): ",(UINT32)(Shown-1));
      Key=NetCloneReadKey();
      if(Key.ScanCode==SCAN_PAGE_DOWN||Key.UnicodeChar==L'n'||Key.UnicodeChar==L'N'){if(First+Shown<CandidateCount)Page++;continue;}
      if(Key.ScanCode==SCAN_PAGE_UP||Key.UnicodeChar==L'p'||Key.UnicodeChar==L'P'){if(Page)Page--;continue;}
      if(Key.UnicodeChar==L'D'||Key.UnicodeChar==L'd'){
        Print(L"Details for which visible disk? ");
        Key=NetCloneReadKey();Detail=TRUE;
      }
      if(Key.UnicodeChar<L'0'||Key.UnicodeChar>(CHAR16)(L'0'+Shown-1)){
        Print(L"Disk selection cancelled; explicit selection required.\n");return EFI_ABORTED;
      }
      Chosen=First+(UINTN)(Key.UnicodeChar-L'0');
      if(Detail){
        NC_GUI_FLOW_ITEM Details[10];UINTN Count=1;
        EFI_DEVICE_PATH_PROTOCOL *Dp=DevicePathFromHandle(Candidates[Chosen]);
        CHAR16 *Full=Dp?ConvertDevicePathToText(Dp,TRUE,TRUE):NULL;
        Detail=FALSE;ZeroMem(Details,sizeof(Details));CopyMem(Details,&Snapshot[Chosen],sizeof(Details[0]));
        NetClonePrintDiskIdentity(Candidates[Chosen],CandidateBios[Chosen]);
        NetClonePrintDiskMountedVolumes(Candidates[Chosen]);
        if(Full){
          UINTN Off=0,Len=StrLen(Full);
          while(Off<Len&&Count<10u){
            UINTN Take=Len-Off>50u?50u:Len-Off;
            for(UINTN J=0;J<Take;J++)Details[Count].Title[J]=(CHAR8)(Full[Off+J]<=126u&&Full[Off+J]>=32u?Full[Off+J]:'?');
            Off+=Take;Count++;
          }
          FreePool(Full);
        }
        NcGuiPresentOperator(NcGuiScopeDisk,"DISK DETAILS / READ ONLY","MODEL / SERIAL / HARDWARE PATH","G CONSOLE FOR COMPLETE VOLUME DETAILS | ANY KEY BACK",Details,Count,0ull,0ull,FALSE);
        Print(L"Any key returns to selection. No disk write authorized.\n");
        (VOID)NetCloneReadKey();continue;
      }
      Print(L"%c\n",Key.UnicodeChar);break;
    }
    if (Destructive)
    {
      EFI_INPUT_KEY Confirm;
      Print(L"WARNING: Disk [%u] will be OVERWRITTEN. Press uppercase W to authorize (w also accepted, no Enter): ", (UINT32)Chosen);
      {
        NC_GUI_FLOW_ITEM Selected;
        BOOLEAN Known=KnownRows[Chosen];
        CopyMem(&Selected,&Snapshot[Chosen],sizeof(Selected));
        if(!Known)
        {
          /* Even if this step starts in text mode, an opt-in G must never
           * switch to a graphical W authorization for an unknown disk.
           * Snapshot the blocked state in BOTH presentation modes. */
          NcGuiPresentOperator(NcGuiScopeUnknownDisk,
              "TARGET IDENTITY UNAVAILABLE",
              "DESTRUCTIVE WRITE BLOCKED IN GRAPHICS MODE",
              "PRESS G TO VIEW FULL HARDWARE PATH BEFORE W",
              &Selected,1u,0ull,0ull,TRUE);
          Print(L"DISK IDENTITY INCOMPLETE: hardware path shown below.\n");
          NetClonePrintDiskInfo(Candidates[Chosen],CandidateBios[Chosen]);
          Print(L"GUI DISK ID UNAVAILABLE: verify device path/capacity before W\n");
        }
        else
          NcGuiPresentOperator(NcGuiScopeAuthorize,"DESTRUCTIVE DISK ERASE",
             "AUTHORIZE ONLY THE EXACT DISK IDENTIFIED BELOW",
             "W = IRREVERSIBLE WRITE  /  ANY OTHER KEY = CANCEL",
             &Selected,1u,0ull,0ull,TRUE);
        do {
          Confirm = NetCloneReadKey();
        } while (Confirm.UnicodeChar == L'\r' || Confirm.UnicodeChar == L'\n');
        if(!Known && gNcGui.Enabled)
        {
          Print(L"TARGET_ERASE_BLOCKED: press G and inspect console before W.\n");
          return EFI_ACCESS_DENIED;
        }
      }
      if (Confirm.UnicodeChar != L'W' && Confirm.UnicodeChar != L'w')
      {
        Print(L"Cancelled: destructive write was not authorized.\n");
        return EFI_ABORTED;
      }
      {
        EFI_BLOCK_IO_PROTOCOL *Current=NULL;EFI_DEVICE_PATH_PROTOCOL *Dp=DevicePathFromHandle(Candidates[Chosen]);UINT8 H[32];
        if(EFI_ERROR(gBS->HandleProtocol(Candidates[Chosen],&gEfiBlockIoProtocolGuid,(VOID **)&Current))||Current!=CandidateBios[Chosen]||
           !Current->Media||!Current->Media->MediaPresent||Current->Media->ReadOnly||Current->Media->MediaId!=MediaIds[Chosen]||Current->Media->BlockSize!=Sectors[Chosen]||Current->Media->LastBlock!=LastBlocks[Chosen])
          return EFI_MEDIA_CHANGED;
        if(HasPath[Chosen]){
          if(!Dp||!IsDevicePathValid(Dp,4096u))return EFI_MEDIA_CHANGED;
          NcIxSha(Dp,GetDevicePathSize(Dp),H);if(!NcIxEqual(H,PathHashes[Chosen],32))return EFI_MEDIA_CHANGED;
        }
        if((gNcBootVolumeHandle&&!NetCloneImageVolumeIsSeparateDisk(Candidates[Chosen],gNcBootVolumeHandle))||
           (gNcImageSourceVolumeHandle&&!NetCloneImageVolumeIsSeparateDisk(Candidates[Chosen],gNcImageSourceVolumeHandle)))return EFI_SECURITY_VIOLATION;
      }
      Print(L"Write target confirmed.\n");
    }

    *OutHandle = Candidates[Chosen];
    *OutBlockIo = CandidateBios[Chosen];
    return EFI_SUCCESS;
  }
}

STATIC EFI_STATUS NetCloneProbeVolumeWritable(IN EFI_FILE_PROTOCOL *Root)
{
  EFI_STATUS Status;
  EFI_FILE_PROTOCOL *Test;
  UINT8 Byte;
  UINTN Size;

  if (Root == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Test = NULL;
  Status = Root->Open(
      Root,
      &Test,
      L"\\NETCLONE.WRT",
      EFI_FILE_MODE_CREATE | EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
      0);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Byte = 0xA5;
  Size = 1;
  Status = Test->Write(Test, &Size, &Byte);
  if (!EFI_ERROR(Status))
  {
    (VOID) Test->Flush(Test);
  }

  // Delete() also closes the handle.
  {
    EFI_STATUS DelStatus = Test->Delete(Test);
    if (EFI_ERROR(Status))
    {
      return Status;
    }
    return DelStatus;
  }
}

STATIC EFI_STATUS NetCloneSelectFileSystem(OUT EFI_HANDLE *OutFsHandle, OUT EFI_FILE_PROTOCOL **OutRoot, IN BOOLEAN RequireWrite)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Sfs;
  EFI_HANDLE Candidates[10];
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *CandidateSfs[10];
  UINTN CandidateCount;

  if ((OutFsHandle == NULL) || (OutRoot == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutFsHandle = NULL;
  *OutRoot = NULL;

  Handles = NULL;
  HandleCount = 0;
  CandidateCount = 0;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  for (Index = 0; Index < HandleCount && CandidateCount < 10; Index++)
  {
    Sfs = NULL;
    Status = gBS->HandleProtocol(Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
    if (EFI_ERROR(Status) || (Sfs == NULL))
    {
      continue;
    }
    Candidates[CandidateCount] = Handles[Index];
    CandidateSfs[CandidateCount] = Sfs;
    CandidateCount++;
  }

  if (Handles != NULL)
  {
    FreePool(Handles);
  }

  if (CandidateCount == 0)
  {
    return EFI_NOT_FOUND;
  }

  Print(L"\nSelect destination volume (0-%u).\n", (UINT32)(CandidateCount - 1));
  if (RequireWrite)
  {
    Print(L"(Create mode requires a writable volume.)\n");
  }
  for (Index = 0; Index < CandidateCount; Index++)
  {
    EFI_FILE_PROTOCOL *ProbeRoot = NULL;
    EFI_FILE_SYSTEM_INFO *Info = NULL;
    UINTN InfoSize = 0;
    EFI_STATUS DetailStatus;
    EFI_HANDLE *Disks = NULL;
    UINTN DiskCount = 0, J;
    BOOLEAN ParentFound = FALSE;
    Print(L"  [%u] Filesystem volume:\n", (UINT32)Index);
    DetailStatus = CandidateSfs[Index]->OpenVolume(CandidateSfs[Index], &ProbeRoot);
    if (!EFI_ERROR(DetailStatus) && ProbeRoot != NULL)
    {
      DetailStatus = ProbeRoot->GetInfo(ProbeRoot, &gEfiFileSystemInfoGuid, &InfoSize, NULL);
      if (DetailStatus == EFI_BUFFER_TOO_SMALL && InfoSize >= SIZE_OF_EFI_FILE_SYSTEM_INFO)
      {
        Info = AllocateZeroPool(InfoSize);
        if (Info != NULL && !EFI_ERROR(ProbeRoot->GetInfo(ProbeRoot, &gEfiFileSystemInfoGuid,
                                                         &InfoSize, Info)) &&
            Info->VolumeSize >= Info->FreeSpace)
        {
          Print(L"      Label: %s | total=%lu MiB | used=%lu MiB | free=%lu MiB\n",
                Info->VolumeLabel[0] ? Info->VolumeLabel : L"(no label)",
                Info->VolumeSize >> 20, (Info->VolumeSize - Info->FreeSpace) >> 20,
                Info->FreeSpace >> 20);
          Print(L"      Volume writable: %s\n", Info->ReadOnly ? L"NO" : L"YES");
        }
        else
          Print(L"      Label/used/free: unavailable from firmware\n");
      }
      else
        Print(L"      Label/used/free: unavailable from firmware\n");
      if (Info != NULL) FreePool(Info);
      (VOID)ProbeRoot->Close(ProbeRoot);
    }
    else
      Print(L"      Cannot open volume: %r\n", DetailStatus);
    if (!EFI_ERROR(gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid,
                                           NULL, &DiskCount, &Disks)))
    {
      for (J = 0; J < DiskCount; J++)
      {
        EFI_BLOCK_IO_PROTOCOL *Disk = NULL;
        if (EFI_ERROR(gBS->HandleProtocol(Disks[J], &gEfiBlockIoProtocolGuid,
                                          (VOID **)&Disk)) ||
            Disk == NULL || Disk->Media == NULL || Disk->Media->LogicalPartition)
          continue;
        if (!NetCloneImageVolumeIsSeparateDisk(Disks[J], Candidates[Index]))
        {
          Print(L"      Backing drive:\n");
          NetClonePrintDiskIdentity(Disks[J], Disk);
          ParentFound = TRUE;
          break;
        }
      }
    }
    if (Disks != NULL) FreePool(Disks);
    if (!ParentFound)
      Print(L"      Backing drive: not exposed (cannot safely infer model)\n");
  }

  for (;;)
  {
    EFI_INPUT_KEY Key;

    Print(L"Choice (press 0-%u): ", (UINT32)(CandidateCount - 1));
    {
      NC_GUI_FLOW_ITEM VolumeRows[10];
      ZeroMem(VolumeRows,sizeof(VolumeRows));
      for (Index=0u; Index<CandidateCount; Index++)
      {
        EFI_FILE_PROTOCOL *InfoRoot=NULL;
        EFI_FILE_SYSTEM_INFO *FsInfo=NULL;
        UINTN FsInfoBytes=0u;
        EFI_STATUS Detail=CandidateSfs[Index]->OpenVolume(CandidateSfs[Index],&InfoRoot);
        AsciiSPrint(VolumeRows[Index].Title,sizeof(VolumeRows[Index].Title),
                   "FILESYSTEM VOLUME %u",(UINT32)Index);
        AsciiSPrint(VolumeRows[Index].Description,sizeof(VolumeRows[Index].Description),
                   "Capacity / free space unavailable in firmware");
        AsciiSPrint(VolumeRows[Index].Meta,sizeof(VolumeRows[Index].Meta),"PROBE UNKNOWN");
        if(!EFI_ERROR(Detail) && InfoRoot!=NULL)
        {
          Detail=InfoRoot->GetInfo(InfoRoot,&gEfiFileSystemInfoGuid,&FsInfoBytes,NULL);
          if(Detail==EFI_BUFFER_TOO_SMALL && FsInfoBytes>=SIZE_OF_EFI_FILE_SYSTEM_INFO &&
             FsInfoBytes<=65536u)
          {
            FsInfo=AllocateZeroPool(FsInfoBytes);
            if(FsInfo!=NULL &&
               !EFI_ERROR(InfoRoot->GetInfo(InfoRoot,&gEfiFileSystemInfoGuid,&FsInfoBytes,FsInfo)) &&
               FsInfo->VolumeSize>=FsInfo->FreeSpace)
            {
              CHAR8 Label[36];
              NcGuiAscii(Label,sizeof(Label),FsInfo->VolumeLabel);
              AsciiSPrint(VolumeRows[Index].Title,sizeof(VolumeRows[Index].Title),
                         "%a",Label[0]!=0?Label:"UNNAMED VOLUME");
              AsciiSPrint(VolumeRows[Index].Description,sizeof(VolumeRows[Index].Description),
                         "TOTAL %lu MiB  /  USED %lu  /  FREE %lu",
                         FsInfo->VolumeSize>>20,
                         (FsInfo->VolumeSize-FsInfo->FreeSpace)>>20,
                         FsInfo->FreeSpace>>20);
              AsciiSPrint(VolumeRows[Index].Meta,sizeof(VolumeRows[Index].Meta),
                         "%a",FsInfo->ReadOnly?"READ ONLY":"WRITABLE");
            }
            if(FsInfo!=NULL) FreePool(FsInfo);
          }
          (VOID)InfoRoot->Close(InfoRoot);
        }
      }
      NcGuiPresentOperator(NcGuiScopeVolume,
          RequireWrite?"CHOOSE BACKUP VOLUME":"CHOOSE IMAGE VOLUME",
          "FILESYSTEMS / VOLUME NAME, USED AND FREE SPACE",
          RequireWrite?"DESTINATION MUST NOT BE ON THE SOURCE DISK":
                       "NO DISK WRITES WILL OCCUR WHILE SELECTING SOURCE",
          VolumeRows,CandidateCount,0ull,0ull,FALSE);
    }
    Key = NetCloneReadKey();
    Print(L"%c\n", (Key.UnicodeChar == 0) ? L'\n' : Key.UnicodeChar);

    if (!(Key.UnicodeChar >= L'0' && Key.UnicodeChar <= (CHAR16)(L'0' + (CandidateCount - 1))))
    {
      return EFI_INVALID_PARAMETER;
    }

    Index = (UINTN)(Key.UnicodeChar - L'0');
    *OutFsHandle = Candidates[Index];

    Status = CandidateSfs[Index]->OpenVolume(CandidateSfs[Index], OutRoot);
    if (EFI_ERROR(Status))
    {
      Print(L"OpenVolume failed: %r\n", Status);
      return Status;
    }

    if (RequireWrite)
    {
      EFI_STATUS Probe;
      Probe = NetCloneProbeVolumeWritable(*OutRoot);
      if (EFI_ERROR(Probe))
      {
        if (Probe == EFI_WRITE_PROTECTED)
        {
          Print(L"Selected volume is write-protected. Choose another volume.\n");
        }
        else
        {
          Print(L"Selected volume is not writable: %r\n", Probe);
        }
        (VOID)(*OutRoot)->Close(*OutRoot);
        *OutRoot = NULL;
        continue;
      }
    }

    return EFI_SUCCESS;
  }
}

// Fail closed when a source image is on the physical disk being imaged or
// overwritten. A partition's device path extends the parent disk path.
STATIC BOOLEAN NetCloneImageVolumeIsSeparateDisk(IN EFI_HANDLE DiskHandle, IN EFI_HANDLE FsHandle)
{
  EFI_DEVICE_PATH_PROTOCOL *DiskPath;
  EFI_DEVICE_PATH_PROTOCOL *FsPath;
  UINTN DiskSize;
  UINTN FsSize;
  UINTN PrefixLength;

  DiskPath = DevicePathFromHandle(DiskHandle);
  FsPath = DevicePathFromHandle(FsHandle);
  if (DiskPath == NULL || FsPath == NULL)
    return FALSE;
  DiskSize = GetDevicePathSize(DiskPath);
  FsSize = GetDevicePathSize(FsPath);
  if (DiskSize <= END_DEVICE_PATH_LENGTH || FsSize <= END_DEVICE_PATH_LENGTH)
    return FALSE;

  PrefixLength = DiskSize - END_DEVICE_PATH_LENGTH;
  if ((FsSize - END_DEVICE_PATH_LENGTH) >= PrefixLength &&
      CompareMem(DiskPath, FsPath, PrefixLength) == 0)
    return FALSE;
  return TRUE;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneGetFileSize(IN EFI_FILE_PROTOCOL *File, OUT UINT64 *OutSize)
{
  EFI_STATUS Status;
  EFI_FILE_INFO *Info;
  UINTN InfoSize;

  if ((File == NULL) || (OutSize == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutSize = 0;
  Info = NULL;
  InfoSize = 0;

  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL || InfoSize == 0)
  {
    return Status;
  }

  Info = AllocateZeroPool(InfoSize);
  if (Info == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (!EFI_ERROR(Status))
  {
    *OutSize = Info->FileSize;
  }

  FreePool(Info);
  return Status;
}

/* Select a unique image basename before opening the capture writer.
 * No default Enter choice can silently overwrite an earlier capture. */
STATIC EFI_STATUS NetCloneChooseCapturePath(
    IN EFI_FILE_PROTOCOL *Root,OUT CHAR16 **OutPath)
{
  CHAR16 Name[NC_CAPTURE_MAX_NAME+1u];
  CHAR16 *Path;
  UINTN Length=0u;
  EFI_INPUT_KEY Key;
  EFI_FILE_PROTOCOL *Existing=NULL;
  EFI_STATUS Status;
  if(Root==NULL || OutPath==NULL)return EFI_INVALID_PARAMETER;
  *OutPath=NULL;
  /* Text entry must be visible: the GOP operator overlay suppresses
   * Print() to avoid framebuffer corruption. Transition to console
   * explicitly before accepting any typed capture filename. */
  if(gNcGui.Enabled && gNcUiAllowGraphics)
  {
    gNcUiAllowGraphics=FALSE;
    NcServerGuiClose(&gNcGui);
    NcUiShowRecentLog();
    Print(L"CAPTURE_FILENAME_INPUT=CONSOLE\n");
  }
  ZeroMem(Name,sizeof(Name));
  Print(L"\nNEW CAPTURE NAME (1-48 letters, digits, _ or -):\n");
  Print(L"Type name only; .img appended automatically. ENTER=confirm ESC=cancel.\n");
  Print(L"Existing captures are never overwritten.\n");
  gNcReadingCaptureName=TRUE;
  while(TRUE)
  {
    Key=NetCloneReadKey();
    if(Key.ScanCode==SCAN_ESC)
    {
      gNcReadingCaptureName=FALSE;
      return EFI_ABORTED;
    }
    if(Key.UnicodeChar==L'\r' || Key.UnicodeChar==L'\n')
    {
      if(NcCaptureNameValid((CONST unsigned short *)Name,NC_CAPTURE_MAX_NAME+1u))
        break;
      Print(L"\nCAPTURE_NAME_INVALID: enter at least one valid character\n");
      continue;
    }
    if(Key.UnicodeChar==L'\b')
    {
      if(Length>0u)
      {
        Name[--Length]=0;
        Print(L"\b \b");
      }
      continue;
    }
    if(Key.UnicodeChar!=0 && NcCaptureNameChar(Key.UnicodeChar))
    {
      if(Length>=NC_CAPTURE_MAX_NAME)
      {
        Print(L"\nCAPTURE_NAME_TOO_LONG (48 maximum)\n");
        continue;
      }
      Name[Length++]=Key.UnicodeChar;
      Print(L"%c",Key.UnicodeChar);
    }
    else if(Key.UnicodeChar!=0)
      Print(L"\nCAPTURE_NAME_BAD_CHAR: letters/digits/_/- only\n");
  }
  gNcReadingCaptureName=FALSE;
  Path=AllocateZeroPool((Length+1u+4u+1u)*sizeof(CHAR16));
  if(Path==NULL)return EFI_OUT_OF_RESOURCES;
  Path[0]=L'\\';
  CopyMem(Path+1u,Name,Length*sizeof(CHAR16));
  CopyMem(Path+1u+Length,L".img",5u*sizeof(CHAR16));
  Status=Root->Open(Root,&Existing,Path,EFI_FILE_MODE_READ,0);
  if(!EFI_ERROR(Status))
  {
    (VOID)Existing->Close(Existing);
    Print(L"\nCAPTURE_NAME_EXISTS=%s; existing capture preserved\n",Path);
    FreePool(Path);
    return EFI_ALREADY_STARTED;
  }
  if(Status!=EFI_NOT_FOUND)
  {
    Print(L"\nCAPTURE_NAME_PROBE_FAILED=%r\n",Status);
    FreePool(Path);
    return Status;
  }
  Print(L"\nCAPTURE_NEW_IMAGE=%s\n",Path);
  *OutPath=Path;
  return EFI_SUCCESS;
}

/* Capture planning and emission use exactly the same extent walker.
 * No filesystem free-space assumption is allowed in exact mode. */
STATIC EFI_STATUS NcCaptureGptHeader(EFI_BLOCK_IO_PROTOCOL *D,NETCLONE_BUFFER *B,
                                    UINT64 Lba,NETCLONE_GPT_HEADER *H)
{
  EFI_STATUS S;
  UINT32 Crc,Stored;
  UINT64 Last=D->Media->LastBlock,Bytes,Blocks;
  UINTN Bs=D->Media->BlockSize;
  S=D->ReadBlocks(D,D->Media->MediaId,Lba,Bs,B->Aligned);
  if(EFI_ERROR(S))return S;
  CopyMem(H,B->Aligned,sizeof(*H));
  if(H->Signature!=SIGNATURE_64('E','F','I',' ','P','A','R','T') ||
     H->HeaderSize<sizeof(*H) || H->HeaderSize>Bs || H->MyLba!=Lba ||
     H->FirstUsableLba<2ull || H->FirstUsableLba>H->LastUsableLba ||
     H->LastUsableLba>=Last || H->NumberOfPartitionEntries==0u ||
     H->NumberOfPartitionEntries>4096u || H->SizeOfPartitionEntry<128u ||
     H->SizeOfPartitionEntry>4096u || (H->SizeOfPartitionEntry%128u)!=0u)
    return EFI_COMPROMISED_DATA;
  Stored=H->HeaderCrc32;
  ((NETCLONE_GPT_HEADER *)B->Aligned)->HeaderCrc32=0u;
  S=gBS->CalculateCrc32(B->Aligned,H->HeaderSize,&Crc);
  if(EFI_ERROR(S) || Crc!=Stored)return EFI_CRC_ERROR;
  Bytes=(UINT64)H->NumberOfPartitionEntries*H->SizeOfPartitionEntry;
  Blocks=(Bytes+Bs-1u)/Bs;
  if(Blocks> B->Size/Bs || H->PartitionEntryLba<2ull ||
     H->PartitionEntryLba>=Last || Blocks>Last-H->PartitionEntryLba)
    return EFI_COMPROMISED_DATA;
  if(Lba==1ull){
    if(H->AlternateLba!=Last || H->PartitionEntryLba+Blocks>H->FirstUsableLba)
      return EFI_COMPROMISED_DATA;
  }else if(H->AlternateLba!=1ull || H->PartitionEntryLba<=H->LastUsableLba)
    return EFI_COMPROMISED_DATA;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS NcCaptureValidatedGpt(EFI_BLOCK_IO_PROTOCOL *D,NETCLONE_BUFFER *B,
                                        NC_CAPTURE_MAP *Map)
{
  NETCLONE_GPT_HEADER P,Q;
  EFI_STATUS S;
  UINTN Bs=D->Media->BlockSize,Bytes,Rounded,I;
  UINT32 Crc;
  UINT8 *Table=NULL,*Mbr;
  UINT64 Last=D->Media->LastBlock;
  ZeroMem(Map,sizeof(*Map));
  if(Last<34ull)return EFI_UNSUPPORTED;
  S=D->ReadBlocks(D,D->Media->MediaId,0ull,Bs,B->Aligned);
  if(EFI_ERROR(S))return S;
  Mbr=(UINT8 *)B->Aligned;
  if(Mbr[510]!=0x55u || Mbr[511]!=0xaau ||
     Mbr[450]!=0xeeu || Mbr[466]!=0u || Mbr[482]!=0u || Mbr[498]!=0u ||
     NetCloneReadU32Le(Mbr+454)!=1u ||
     NetCloneReadU32Le(Mbr+458)!=(Last>0xffffffffull?0xffffffffu:(UINT32)Last))
    return EFI_UNSUPPORTED; /* hybrid or non-protective MBR: preserve everything */
  S=NcCaptureGptHeader(D,B,1ull,&P);
  if(EFI_ERROR(S))return S;
  S=NcCaptureGptHeader(D,B,Last,&Q);
  if(EFI_ERROR(S))return S;
  if(P.FirstUsableLba!=Q.FirstUsableLba || P.LastUsableLba!=Q.LastUsableLba ||
     P.NumberOfPartitionEntries!=Q.NumberOfPartitionEntries ||
     P.SizeOfPartitionEntry!=Q.SizeOfPartitionEntry ||
     P.PartitionEntryArrayCrc32!=Q.PartitionEntryArrayCrc32 ||
     !CompareGuid(&P.DiskGuid,&Q.DiskGuid))return EFI_COMPROMISED_DATA;
  Bytes=(UINTN)P.NumberOfPartitionEntries*P.SizeOfPartitionEntry;
  Rounded=((Bytes+Bs-1u)/Bs)*Bs;
  S=D->ReadBlocks(D,D->Media->MediaId,P.PartitionEntryLba,Rounded,B->Aligned);
  if(EFI_ERROR(S))return S;
  S=gBS->CalculateCrc32(B->Aligned,Bytes,&Crc);
  if(EFI_ERROR(S) || Crc!=P.PartitionEntryArrayCrc32)return EFI_CRC_ERROR;
  Table=AllocateCopyPool(Bytes,B->Aligned);
  if(!Table)return EFI_OUT_OF_RESOURCES;
  S=D->ReadBlocks(D,D->Media->MediaId,Q.PartitionEntryLba,Rounded,B->Aligned);
  if(!EFI_ERROR(S))S=gBS->CalculateCrc32(B->Aligned,Bytes,&Crc);
  if(!EFI_ERROR(S) && (Crc!=Q.PartitionEntryArrayCrc32 ||
       CompareMem(Table,B->Aligned,Bytes)!=0))S=EFI_COMPROMISED_DATA;
  if(EFI_ERROR(S))goto Done;
  Map->FirstUsable=P.FirstUsableLba;Map->LastUsable=P.LastUsableLba;
  for(I=0u;I<P.NumberOfPartitionEntries;I++){
    NETCLONE_GPT_ENTRY E;
    CopyMem(&E,Table+I*P.SizeOfPartitionEntry,sizeof(E));
    if(CompareGuid(&E.PartitionTypeGuid,&gEfiPartTypeUnusedGuid))continue;
    if(!NcCaptureAddRange(Map,E.StartingLba,E.EndingLba)){
      S=EFI_COMPROMISED_DATA;goto Done;
    }
  }
  /* Empty GPTs may be intentional, but do not silently discard them. */
  if(Map->Count==0u)S=EFI_UNSUPPORTED;
Done:
  FreePool(Table);
  return S;
}
STATIC EFI_STATUS NcCaptureFree(EFI_FILE_PROTOCOL *Root,UINT64 *Free,UINT64 *Cluster)
{
  EFI_STATUS S;
  EFI_FILE_SYSTEM_INFO *Info;
  UINTN N=0u;
  S=Root->GetInfo(Root,&gEfiFileSystemInfoGuid,&N,NULL);
  if(S!=EFI_BUFFER_TOO_SMALL || N<SIZE_OF_EFI_FILE_SYSTEM_INFO || N>65536u)
    return EFI_UNSUPPORTED;
  Info=AllocateZeroPool(N);
  if(!Info)return EFI_OUT_OF_RESOURCES;
  S=Root->GetInfo(Root,&gEfiFileSystemInfoGuid,&N,Info);
  if(!EFI_ERROR(S)){
    if(Info->ReadOnly || Info->FreeSpace>Info->VolumeSize || Info->BlockSize==0u)
      S=EFI_VOLUME_CORRUPTED;
    else {*Free=Info->FreeSpace;*Cluster=Info->BlockSize;}
  }
  FreePool(Info);return S;
}
STATIC EFI_STATUS NcCaptureRecord(NETCLONE_MP_WRITER *W,UINT64 *Stored,
             CONST UINT8 *Data,UINTN Bytes,BOOLEAN Zero,UINT64 Budget,
             UINT64 Cluster,NC_SHA256_CONTEXT *Hash)
{
  NETCLONE_SPARSE_REC Rec;
  EFI_STATUS S;
  if(!NcCaptureCount(Stored,Bytes,sizeof(Rec),Zero))return EFI_BAD_BUFFER_SIZE;
  if(W==NULL)return EFI_SUCCESS;
  if(!NcCaptureFits(*Stored,Budget,NETCLONE_MP_MAX_PART_BYTES,Cluster))
    return EFI_VOLUME_FULL;
  Rec.Kind=Zero?NETCLONE_REC_ZERO:NETCLONE_REC_DATA;
  Rec.Length=(UINT32)Bytes;
  S=NetCloneMpWriterWrite(W,&Rec,sizeof(Rec));
  if(!EFI_ERROR(S) && !Zero)S=NetCloneMpWriterWrite(W,Data,Bytes);
  if(!EFI_ERROR(S) && Hash!=NULL)NcSha256Update(Hash,Data,Bytes);
  return S;
}
STATIC EFI_STATUS NcCapturePass(EFI_BLOCK_IO_PROTOCOL *D,NETCLONE_BUFFER *B,
     CONST NC_CAPTURE_MAP *Map,NETCLONE_MP_WRITER *W,UINT64 Budget,UINT64 Cluster,
     NC_SHA256_CONTEXT *Hash,UINT64 *Stored,UINT64 *Normalized)
{
  UINT64 Lba=0ull,Total=D->Media->LastBlock+1ull,NextReport=0ull;
  UINTN Bs=D->Media->BlockSize,Unit=Bs>4096u?Bs:4096u;
  EFI_STATUS S;
  *Stored=sizeof(NETCLONE_SPARSE_HEADER)+sizeof(NETCLONE_SPARSE_REC);
  *Normalized=0ull;
  while(Lba<Total){
    UINT64 Span=Total-Lba,Limit=B->Size/Bs;
    UINTN Bytes,Off;
    UINT8 *Data=(UINT8 *)B->Aligned;
    int Normalize=0;
    if(Span>Limit)Span=Limit;
    Span=NcCaptureSpan(Map,Lba,Span,&Normalize);
    if(Span==0ull)return EFI_COMPROMISED_DATA;
    Bytes=(UINTN)Span*Bs;
    if(Normalize){
      if(Hash!=NULL)ZeroMem(Data,Bytes);
      S=NcCaptureRecord(W,Stored,Data,Bytes,TRUE,Budget,Cluster,Hash);
      if(EFI_ERROR(S))goto Failed;
      *Normalized+=Bytes;
    }else{
      S=D->ReadBlocks(D,D->Media->MediaId,Lba,Bytes,Data);
      if(EFI_ERROR(S))goto Failed;
      for(Off=0u;Off<Bytes;){
        UINTN Start=Off,Take=Bytes-Off<Unit?Bytes-Off:Unit;
        BOOLEAN Zero=NetCloneIsAllZero(Data+Off,Take);
        Off+=Take;
        while(Off<Bytes){
          Take=Bytes-Off<Unit?Bytes-Off:Unit;
          if(NetCloneIsAllZero(Data+Off,Take)!=Zero)break;
          Off+=Take;
        }
        S=NcCaptureRecord(W,Stored,Data+Start,Off-Start,Zero,Budget,Cluster,Hash);
        if(EFI_ERROR(S))goto Failed;
      }
    }
    Lba+=Span;
    if(W!=NULL)NcGuiClientProgress("CAPTURE DISK IMAGE",Lba*Bs,Total*Bs,FALSE,FALSE);
    if(Lba*Bs>=NextReport || Lba==Total){
      Print(L"CAPTURE_%s logical=%lu/%lu MiB stored=%lu MiB normalized=%lu MiB\n",
            W==NULL?L"PLAN":L"WRITE",(Lba*Bs)>>20,(Total*Bs)>>20,
            *Stored>>20,*Normalized>>20);
      if(W!=NULL){
        UINT64 LiveFree,LiveCluster;
        EFI_STATUS Live=NcCaptureFree(W->Root,&LiveFree,&LiveCluster);
        if(!EFI_ERROR(Live))Print(L"CAPTURE_LIVE_FREE=%lu MiB\n",LiveFree>>20);
      }
      NextReport=Lba*Bs+1024ull*1024ull*1024ull;
    }
  }
  return EFI_SUCCESS;
Failed:
  Print(L"CAPTURE_IO_FAILED lba=%lu stored=%lu status=%r\n",Lba,*Stored,S);
  return S;
}
STATIC EFI_STATUS NetCloneVerifyDiskReadback(EFI_BLOCK_IO_PROTOCOL *BlockIo,
    UINT64 ExpandedBytes,CONST UINT8 Expected[NC_SHA256_BYTES]);

STATIC EFI_STATUS NetCloneCreateImageToFile(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN EFI_FILE_PROTOCOL *Root,
    IN CONST CHAR16 *Path)
{
  EFI_STATUS Status;
  NETCLONE_MP_WRITER Mp;
  NETCLONE_BUFFER Buf;
  NETCLONE_SPARSE_HEADER Hdr;
  NETCLONE_SPARSE_REC Eof;
  NC_CAPTURE_MAP Map,*ActiveMap=NULL;
  EFI_FILE_PROTOCOL *Marker=NULL;
  UINT64 Total,Free,Cluster,Stored,Normalized,Worst,Units,Plan=0ull;
  UINTN Bs,Unit;
  BOOLEAN Compact=FALSE,Verify=NcVerifyEnabled(gNcVerification);
  NC_SHA256_CONTEXT Hash;
  UINT8 Digest[NC_SHA256_BYTES],Expected[NC_SHA256_BYTES];
  EFI_INPUT_KEY K;
  if(!BlockIo || !BlockIo->Media || !Root || !Path)return EFI_INVALID_PARAMETER;
  Bs=BlockIo->Media->BlockSize;
  if(Bs<512u || Bs>65536u || (Bs&(Bs-1u))!=0u ||
     BlockIo->Media->LastBlock>=~0ull/Bs)return EFI_UNSUPPORTED;
  Total=(BlockIo->Media->LastBlock+1ull)*Bs;
  Unit=Bs>4096u?Bs:4096u;
  ZeroMem(&Mp,sizeof(Mp));ZeroMem(&Buf,sizeof(Buf));
  Print(L"BACKUP_LOGICAL_SOURCE_BYTES=%lu\n",Total);
  Print(L"[1] Exact sector-by-sector (lossless; actual zeros only)\n");
  Print(L"[2] Compact GPT (zero unallocated GPT gaps; all partition bytes preserved)\n");
  Print(L"NTFS $Bitmap normalization disabled pending parser qualification.\n");
  Print(L"Choice 1 or 2 (no Enter): ");
  K=NetCloneReadKey();
  if(K.UnicodeChar!=L'1' && K.UnicodeChar!=L'2')return EFI_ABORTED;
  Compact=(BOOLEAN)(K.UnicodeChar==L'2');
  Status=NetCloneAllocAlignedPages(4u*1024u*1024u,BlockIo->Media->IoAlign,&Buf);
  if(EFI_ERROR(Status))return Status;
  if(Compact){
    Status=NcCaptureValidatedGpt(BlockIo,&Buf,&Map);
    if(EFI_ERROR(Status)){
      Print(L"CAPTURE_GPT_UNTRUSTED=%r; refusing normalization, choose exact\n",Status);
      goto Done;
    }
    Print(L"CAPTURE_GPT_VALIDATED partitions=%u; partition data and GPT metadata retained\n",Map.Count);
    Print(L"Unallocated GPT contents will be replaced by zeros; source disk unchanged.\n");
    Print(L"Press Z to authorize normalization; any other key cancels: ");
    K=NetCloneReadKey();
    if(K.UnicodeChar!=L'Z' && K.UnicodeChar!=L'z'){Status=EFI_ABORTED;goto Done;}
    ActiveMap=&Map;
  }
  Status=NcCaptureFree(Root,&Free,&Cluster);
  if(EFI_ERROR(Status))goto Done;
  Print(L"CAPTURE_DEST_FREE=%lu MiB cluster=%lu bytes\n",Free>>20,Cluster);
  if(Free<=NC_CAPTURE_RESERVE_BYTES){
    Print(L"CAPTURE_CAPACITY_REFUSED: firmware reports insufficient free space; no image written\n");
    Status=EFI_VOLUME_FULL;goto Done;
  }
  Units=Total/Unit+(Total%Unit!=0ull);
  Worst=Total;
  if(!NcCaptureCount(&Worst,0ull,sizeof(Hdr)+sizeof(Eof),TRUE) ||
     Units>(~0ull-Worst)/sizeof(Eof)){Status=EFI_BAD_BUFFER_SIZE;goto Done;}
  Worst+=Units*sizeof(Eof);
  /* When destination cannot hold the worst case, count exact encoded
   * bytes before creating any image or pending marker. */
  if(Compact || !NcCaptureFits(Worst,Free,NETCLONE_MP_MAX_PART_BYTES,Cluster)){
    Print(L"CAPTURE_PREFLIGHT: read-only exact encoded size scan\n");
    Status=NcCapturePass(BlockIo,&Buf,ActiveMap,NULL,0ull,0ull,NULL,&Plan,&Normalized);
    if(EFI_ERROR(Status))goto Done;
    Status=NcCaptureFree(Root,&Free,&Cluster);
    if(EFI_ERROR(Status))goto Done;
    Print(L"CAPTURE_PLAN stored=%lu MiB free=%lu MiB normalized=%lu MiB\n",
          Plan>>20,Free>>20,Normalized>>20);
    if(!NcCaptureFits(Plan,Free,NETCLONE_MP_MAX_PART_BYTES,Cluster)){
      Print(L"CAPTURE_CAPACITY_REFUSED: need=%lu bytes free=%lu bytes (plus reserve); no image written\n",Plan,Free);
      Status=EFI_VOLUME_FULL;goto Done;
    }
  }
  if(Compact){
    NC_CAPTURE_MAP Recheck;
    Status=NcCaptureValidatedGpt(BlockIo,&Buf,&Recheck);
    if(EFI_ERROR(Status) || CompareMem(&Map,&Recheck,sizeof(Map))!=0){
      Print(L"CAPTURE_GPT_CHANGED; no image written\n");
      Status=EFI_COMPROMISED_DATA;goto Done;
    }
  }
  Status=NcCaptureBegin(Root,Path,&Marker);
  if(EFI_ERROR(Status))goto Done;
  Status=NetCloneMpWriterInit(&Mp,Root,Path);
  if(EFI_ERROR(Status))goto Done;
  ZeroMem(&Hdr,sizeof(Hdr));NetCloneInitSparseMagic(Hdr.Magic);
  Hdr.Version=NETCLONE_SPARSE_VERSION;Hdr.BlockSize=(UINT32)Bs;Hdr.DiskBytes=Total;
  Status=NetCloneMpWriterWrite(&Mp,&Hdr,sizeof(Hdr));
  if(EFI_ERROR(Status))goto Done;
  if(Verify && Compact)NcSha256Init(&Hash);
  Status=NcCapturePass(BlockIo,&Buf,ActiveMap,&Mp,Free,Cluster,
                  Verify&&Compact?&Hash:NULL,&Stored,&Normalized);
  if(EFI_ERROR(Status))goto Done;
  if(Plan!=0ull && Plan!=Stored){
    Print(L"CAPTURE_PLAN_CHANGED expected=%lu actual=%lu; source changed or scan differed\n",Plan,Stored);
    Status=EFI_COMPROMISED_DATA;goto Done;
  }
  Eof.Kind=NETCLONE_REC_EOF;Eof.Length=0u;
  Status=NetCloneMpWriterWrite(&Mp,&Eof,sizeof(Eof));
  if(!EFI_ERROR(Status))Status=Mp.File->Flush(Mp.File);
  if(EFI_ERROR(Status))goto Done;
  Status=Mp.File->Close(Mp.File);Mp.File=NULL;
  if(EFI_ERROR(Status))goto Done;
  if(Verify){
    NETCLONE_MP_READER Reader;
    if(Compact)NcSha256Final(&Hash,Expected);
    Status=NetCloneMpReaderInitInternal(&Reader,Root,Path,TRUE);
    if(!EFI_ERROR(Status)){
      Status=NetCloneHashExpandedImage(&Reader,TRUE,Total,(UINT32)Bs,Digest,NULL);
      NetCloneMpReaderClose(&Reader);
    }
    if(!EFI_ERROR(Status)){
      if(Compact){
        if(CompareMem(Digest,Expected,NC_SHA256_BYTES)!=0)Status=EFI_CRC_ERROR;
      }else Status=NetCloneVerifyDiskReadback(BlockIo,Total,Digest);
    }
    if(EFI_ERROR(Status)){Print(L"BACKUP_VERIFICATION_FAILED=%r\n",Status);goto Done;}
  }
  /* Delete closes the marker. A warning is NOT a committed capture. */
  Status=Marker->Delete(Marker);Marker=NULL;
  if(Status!=EFI_SUCCESS){Status=EFI_DEVICE_ERROR;goto Done;}
  Print(L"CAPTURE_COMMITTED stored=%lu MiB logical=%lu MiB normalized=%lu MiB\n",
        Stored>>20,Total>>20,Normalized>>20);
  if(Verify){
    if(Compact)Print(L"BACKUP VERIFIED: captured image == normalized source stream SHA256 (not raw disk)\n");
    else Print(L"BACKUP VERIFIED: captured image == source disk SHA256\n");
  }else Print(L"BACKUP FAST COMPLETE: image flushed, no SHA256 validation\n");
Done:
  NetCloneMpWriterClose(&Mp);
  if(Marker!=NULL){
    (VOID)Marker->Close(Marker);
    Print(L"CAPTURE_INCOMPLETE: pending marker retained; restore refused\n");
  }
  NetCloneFreeBuffer(&Buf);
  return Status;
}

STATIC EFI_STATUS NetClonePickImageFileFromRoot(IN EFI_FILE_PROTOCOL *Root, OUT CHAR16 **OutPath)
{
 EFI_STATUS Status;NC_IMAGE_PICK *Items;UINTN Count=0,Page=0;
 if(!Root||!OutPath)return EFI_INVALID_PARAMETER;
 *OutPath=NULL;
 Items=AllocateZeroPool(NC_PICK_MAX*sizeof(*Items));if(!Items)return EFI_OUT_OF_RESOURCES;
 Status=NcScanImagePicks(Root,Items,NC_PICK_MAX,&Count);
 if(EFI_ERROR(Status))goto Done;
 if(!Count){Print(L"No .img files or committed TITANIX1 bundles found in volume root.\n");Status=EFI_NOT_FOUND;goto Done;}
 for(;;){
  UINTN First=Page*NC_PICK_PAGE,Shown=Count-First,I;EFI_INPUT_KEY K;NC_GUI_FLOW_ITEM Rows[NC_PICK_PAGE];CHAR8 Heading[64];
  if(Shown>NC_PICK_PAGE)Shown=NC_PICK_PAGE;
  ZeroMem(Rows,sizeof(Rows));
  if(!gNcGui.Enabled&&gST&&gST->ConOut)(VOID)gST->ConOut->ClearScreen(gST->ConOut);
  Print(L"\nSelect image file (0-%u): page %u/%u\n",(UINT32)(Shown-1),(UINT32)(Page+1),(UINT32)((Count+NC_PICK_PAGE-1)/NC_PICK_PAGE));
  for(I=0;I<Shown;I++){
   NC_IMAGE_PICK *E=&Items[First+I];
   Print(L"  [%u] %s %s\n",(UINT32)I,E->Path+1,E->MetadataOk?L"":L"[BLOCKED]");
   Print(L"      %s stored%s=%lu MiB logical=%lu MiB\n",E->Indexed?L"TITANIX1":L"RAW/SPARSE",E->Indexed?L"":L" first-part",E->Stored>>20,E->Expanded>>20);
   NcGuiAscii(Rows[I].Title,sizeof(Rows[I].Title),E->Path+1);
   AsciiSPrint(Rows[I].Description,sizeof(Rows[I].Description),"%a | STORED %lu / LOGICAL %lu MiB",
     E->Indexed?"TITANIX1":"RAW/SPARSE",E->Stored>>20,E->Expanded>>20);
   AsciiSPrint(Rows[I].Meta,sizeof(Rows[I].Meta),"%a",E->MetadataOk?"INDEX / METADATA OK":"BLOCKED / INVALID");
  }
  AsciiSPrint(Heading,sizeof(Heading),"SELECT IMAGE / PAGE %u OF %u",(UINT32)(Page+1),(UINT32)((Count+NC_PICK_PAGE-1)/NC_PICK_PAGE));
  NcGuiPresentOperator(NcGuiScopeImage,Heading,"RAW / SPARSE / NEXT INDEXED IMAGES",
      "N/P OR PAGE UP/DOWN | NUMBER SELECTS | ESC CANCELS",Rows,Shown,0ull,0ull,FALSE);
  Print(L"N/P next/previous page; Esc cancels.\nChoice (press 0-%u): ",(UINT32)(Shown-1));
  K=NetCloneReadKey();
  if(K.ScanCode==SCAN_PAGE_DOWN||K.UnicodeChar==L'n'||K.UnicodeChar==L'N'){if(First+Shown<Count)Page++;continue;}
  if(K.ScanCode==SCAN_PAGE_UP||K.UnicodeChar==L'p'||K.UnicodeChar==L'P'){if(Page)Page--;continue;}
  if(K.UnicodeChar<L'0'||K.UnicodeChar>(CHAR16)(L'0'+Shown-1)){Status=EFI_ABORTED;break;}
  I=First+(UINTN)(K.UnicodeChar-L'0');
  if(!Items[I].MetadataOk){Print(L"IMAGE_METADATA_BLOCKED\n");continue;}
  *OutPath=Items[I].Path;Items[I].Path=NULL;
  Print(L"IMAGE_SELECTED first-part=%lu MiB expanded=%lu MiB bytes=%lu\n",Items[I].Stored>>20,Items[I].Expanded>>20,Items[I].Expanded);
  Status=EFI_SUCCESS;break;
 }
Done:
 NcFreeImagePicks(Items,Count);FreePool(Items);return Status;
}


/* Read back the PHYSICAL target after a successful FlushBlocks and compare
 * the exact expanded source digest. No integrity claim without this pass. */
STATIC EFI_STATUS NetCloneVerifyDiskReadback(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo, IN UINT64 ExpandedBytes,
    IN CONST UINT8 Expected[NC_SHA256_BYTES])
{
  EFI_STATUS Status;
  NETCLONE_BUFFER Buffer;
  NC_SHA256_CONTEXT Hash;
  UINT8 Digest[NC_SHA256_BYTES];
  UINT64 Position = 0ull;
  UINT64 NextReport = 1024ull * 1024ull * 1024ull;
  UINT32 BlockSize;
  if (BlockIo == NULL || BlockIo->Media == NULL || Expected == NULL)
    return EFI_INVALID_PARAMETER;
  BlockSize = BlockIo->Media->BlockSize;
  if (BlockSize == 0u || ExpandedBytes == 0ull ||
      ExpandedBytes % (UINT64)BlockSize != 0ull ||
      ExpandedBytes > (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize)
    return EFI_BAD_BUFFER_SIZE;
  ZeroMem(&Buffer, sizeof(Buffer));
  Status = NetCloneAllocAlignedPages(1024u * 1024u, BlockIo->Media->IoAlign, &Buffer);
  if (EFI_ERROR(Status)) return Status;
  NcSha256Init(&Hash);
  while (Position < ExpandedBytes)
  {
    UINT64 Left = ExpandedBytes - Position;
    UINTN Take = (Left > (UINT64)Buffer.Size) ? Buffer.Size : (UINTN)Left;
    if (Take == 0u || Take % BlockSize != 0u)
    {
      Status = EFI_BAD_BUFFER_SIZE;
      break;
    }
    Status = BlockIo->ReadBlocks(BlockIo, BlockIo->Media->MediaId,
                                 Position / (UINT64)BlockSize,
                                 Take, Buffer.Aligned);
    if (EFI_ERROR(Status))
    {
      Print(L"DISK_READBACK_READ_FAILURE offset=%lu status=%r\n", Position, Status);
      break;
    }
    NcSha256Update(&Hash, Buffer.Aligned, Take);
    Position += Take;
    if (Position >= NextReport)
    {
      Print(L"DISK_READBACK_PROGRESS=%lu/%lu MiB\n",
            Position >> 20, ExpandedBytes >> 20);
      NextReport += 1024ull * 1024ull * 1024ull;
    }
  }
  if (!EFI_ERROR(Status))
  {
    NcSha256Final(&Hash, Digest);
    if (!NcSha256Equal(Expected, Digest))
    {
      Print(L"DISK_READBACK_SHA256_MISMATCH: restore NOT verified!\n");
      Status = EFI_COMPROMISED_DATA;
    }
    else
      Print(L"DISK_READBACK_SHA256_MATCH bytes=%lu\n", ExpandedBytes);
  }
  NetCloneFreeBuffer(&Buffer);
  return Status;
}

STATIC EFI_STATUS NetCloneRestoreFromImageFile(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN EFI_FILE_PROTOCOL *Root,
    IN CONST CHAR16 *Path)
{
  EFI_STATUS Status;
  NETCLONE_MP_READER Mp;
  NETCLONE_BUFFER Buf;
  UINT64 FileSize;
  UINT64 DoneBytes;
  UINT64 BytesWritten;
  UINTN BlockSize;
  UINT64 ReportAt;
  NETCLONE_SPARSE_HEADER Hdr;
  BOOLEAN IsSparse;
  UINT64 DiskBytes;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (Root == NULL) || (Path == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlockIo->Media->BlockSize;
  BytesWritten = 0;
  DoneBytes = 0;
  ReportAt = 256ull * 1024ull * 1024ull;

  Print(L"\nRestoring image to disk: %s\n", Path);

  ZeroMem(&Mp, sizeof(Mp));
  Status = NetCloneMpReaderInit(&Mp, Root, Path);
  if (EFI_ERROR(Status))
  {
    Print(L"Open image (multipart) failed: %r\n", Status);
    return Status;
  }

  // Detect sparse image header.
  ZeroMem(&Hdr, sizeof(Hdr));
  {
    UINTN ReadSize = sizeof(Hdr);
    Status = NetCloneMpReaderRead(&Mp, &ReadSize, &Hdr);
    if (EFI_ERROR(Status))
    {
      Print(L"Read header failed: %r\n", Status);
      NetCloneMpReaderClose(&Mp);
      return Status;
    }
    IsSparse = (BOOLEAN)((ReadSize == sizeof(Hdr)) && NetCloneIsSparseMagic(Hdr.Magic) && (Hdr.Version == NETCLONE_SPARSE_VERSION));
  }

  if (!IsSparse)
  {
    // Legacy raw image: rewind multipart reader.
    Status = NetCloneMpReaderReset(&Mp);
    if (EFI_ERROR(Status))
    {
      Print(L"Rewind image failed: %r\n", Status);
      NetCloneMpReaderClose(&Mp);
      return Status;
    }
  }

  if (IsSparse)
  {
    if (Hdr.BlockSize != (UINT32)BlockSize)
    {
      Print(L"Sparse image BlockSize mismatch: img=%u disk=%u\n", Hdr.BlockSize, (UINT32)BlockSize);
      NetCloneMpReaderClose(&Mp);
      return EFI_UNSUPPORTED;
    }
    DiskBytes = Hdr.DiskBytes;
    if ((DiskBytes == 0) || ((DiskBytes % BlockSize) != 0))
    {
      Print(L"Sparse image DiskBytes not sector-aligned: %lu (BlockSize=%u)\n", DiskBytes, (UINT32)BlockSize);
      NetCloneMpReaderClose(&Mp);
      return EFI_BAD_BUFFER_SIZE;
    }
    if (NcIxManifestPath(Path) && DiskBytes != (BlockIo->Media->LastBlock+1ull)*(UINT64)BlockSize)
    {
      NetCloneMpReaderClose(&Mp);return EFI_BAD_BUFFER_SIZE;
    }
    if (DiskBytes > (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize)
    {
      Print(L"REFUSED: expanded sparse image %lu exceeds target capacity.\n", DiskBytes);
      NetCloneMpReaderClose(&Mp);
      return EFI_VOLUME_FULL;
    }
    Print(L"Format: sparse\n");
    Print(L"Disk bytes in image: %lu MiB\n", DiskBytes / (1024ull * 1024ull));
  }
  else
  {
    FileSize = 0;
    Status = NetCloneRawImageSize(Root, Path, &FileSize);
    if (EFI_ERROR(Status) || FileSize == 0ull ||
        FileSize % (UINT64)BlockSize != 0ull ||
        FileSize > (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize)
    {
      Print(L"REFUSED: RAW image multipart size invalid: bytes=%lu status=%r\n", FileSize, Status);
      NetCloneMpReaderClose(&Mp);
      return EFI_COMPROMISED_DATA;
    }
    Print(L"Format: raw multipart source=%lu MiB; target=%lu MiB\n",
          FileSize >> 20, ((BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize) >> 20);
    if (FileSize != (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize)
    {
      Print(L"REFUSED: legacy RAW bytes=%lu do not cover entire target=%lu bytes.\n",
            FileSize, (BlockIo->Media->LastBlock + 1ull) * (UINT64)BlockSize);
      NetCloneMpReaderClose(&Mp);
      return EFI_SECURITY_VIOLATION;
    }
  }

  Status = NetCloneAllocAlignedPages(4u * 1024u * 1024u, BlockIo->Media->IoAlign, &Buf);
  if (EFI_ERROR(Status))
  {
    NetCloneMpReaderClose(&Mp);
    return Status;
  }

  if (!IsSparse)
  {
    // Stream until EOF. Requires sector-aligned file sizes.
    for (;;)
    {
      UINTN ReadSize = Buf.Size;
      Status = NetCloneMpReaderRead(&Mp, &ReadSize, Buf.Aligned);
      if (EFI_ERROR(Status))
      {
        Print(L"File read failed: %r\n", Status);
        break;
      }
      if (ReadSize == 0)
      {
        Status = NcRestoreRawSourceComplete(FileSize, DoneBytes, (UINT32)BlockSize) ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
        if (EFI_ERROR(Status)) Print(L"RAW_SOURCE_SHORT expected=%lu wrote=%lu\n", FileSize, DoneBytes);
        break;
      }
      if (ReadSize > FileSize - DoneBytes)
      {
        Status = EFI_COMPROMISED_DATA;
        break;
      }
      if ((ReadSize % BlockSize) != 0)
      {
        Print(L"Raw image chunk not sector-aligned: %u bytes (BlockSize=%u)\n", (UINT32)ReadSize, (UINT32)BlockSize);
        Status = EFI_BAD_BUFFER_SIZE;
        break;
      }
      Status = NetCloneWriteBlocks(BlockIo, &BytesWritten, Buf.Aligned, ReadSize);
      if (EFI_ERROR(Status))
      {
        Print(L"Disk write failed: %r\n", Status);
        break;
      }
      DoneBytes += ReadSize;
      NcGuiClientProgress("LOCAL RAW RESTORE",DoneBytes,FileSize,FALSE,FALSE);
      if (DoneBytes >= ReportAt)
      {
        Print(L"Progress: %lu MiB\n", DoneBytes / (1024ull * 1024ull));
        ReportAt += 256ull * 1024ull * 1024ull;
      }
    }
  }
  else
  {
    /* Coalesce logical records into aligned 4MiB writes.  A DATA read
     * never contaminates a subsequent ZERO extent.  Progress is based
     * on completed writes, not merely parsed record lengths. */
    UINT64 RestoredBytes = 0,WriteCalls=0,Records=0;
    UINTN Staged=0;
    while(RestoredBytes<DiskBytes)
    {
      NETCLONE_SPARSE_REC Rec;
      UINTN ReadSize=sizeof(Rec);
      UINT64 Left;
      Status=NetCloneMpReaderRead(&Mp,&ReadSize,&Rec);
      if(EFI_ERROR(Status)||ReadSize!=sizeof(Rec)||
         (Rec.Kind!=NETCLONE_REC_ZERO&&Rec.Kind!=NETCLONE_REC_DATA)||
         !Rec.Length||Rec.Length%BlockSize||(UINT64)Rec.Length>DiskBytes-RestoredBytes){
        Status=EFI_COMPROMISED_DATA;
        Print(L"SPARSE_RECORD_REJECTED at=%lu\n",RestoredBytes);break;
      }
      Records++;
      Left=Rec.Length;
      while(Left){
        UINTN Take=Buf.Size-Staged;
        UINT8 *Dest=(UINT8 *)Buf.Aligned+Staged;
        if((UINT64)Take>Left)Take=(UINTN)Left;
        if(Rec.Kind==NETCLONE_REC_ZERO)ZeroMem(Dest,Take);
        else {
          UINTN Got=Take;
          Status=NetCloneMpReaderRead(&Mp,&Got,Dest);
          if(EFI_ERROR(Status)||Got!=Take){Status=EFI_COMPROMISED_DATA;break;}
        }
        Staged+=Take;RestoredBytes+=Take;Left-=Take;
        if(Staged==Buf.Size){
          Status=NetCloneWriteBlocks(BlockIo,&BytesWritten,Buf.Aligned,Staged);
          if(EFI_ERROR(Status))break;
          WriteCalls++;Staged=0;
          NcGuiClientProgress("LOCAL SPARSE RESTORE",BytesWritten,DiskBytes,FALSE,FALSE);
          if(BytesWritten>=ReportAt){
            Print(L"Progress: %lu MiB / %lu MiB\n",BytesWritten>>20,DiskBytes>>20);
            ReportAt=BytesWritten+256ull*1024ull*1024ull;
          }
        }
      }
      if(EFI_ERROR(Status))break;
    }
    if(!EFI_ERROR(Status)&&Staged){
      Status=NetCloneWriteBlocks(BlockIo,&BytesWritten,Buf.Aligned,Staged);
      if(!EFI_ERROR(Status))WriteCalls++;
    }
    DoneBytes=RestoredBytes;
    Print(L"LOCAL_SPARSE_BATCH records=%lu writeCalls=%lu committed=%lu status=%r\n",Records,WriteCalls,BytesWritten,Status);
    if(!EFI_ERROR(Status))NcGuiClientProgress("LOCAL SPARSE RESTORE",BytesWritten,DiskBytes,FALSE,FALSE);
  }

  if (!EFI_ERROR(Status) && IsSparse)
  {
    NETCLONE_SPARSE_REC FinalRec;
    UINTN FinalSize = sizeof(FinalRec);
    UINTN ExtraSize = 1u;
    UINT8 Extra = 0u;
    Status = NetCloneMpReaderRead(&Mp, &FinalSize, &FinalRec);
    if (EFI_ERROR(Status) || FinalSize != sizeof(FinalRec) ||
        !NcRestoreSparseSourceComplete(DiskBytes, DoneBytes, BytesWritten,
               (UINT32)BlockSize, FinalRec.Kind, FinalRec.Length))
    {
      Print(L"SPARSE_INCOMPLETE: expanded=%lu expected=%lu written=%lu status=%r\n",
            DoneBytes, DiskBytes, BytesWritten, Status);
      Status = EFI_COMPROMISED_DATA;
    }
    else
    {
      Status = NetCloneMpReaderRead(&Mp, &ExtraSize, &Extra);
      if (EFI_ERROR(Status) || ExtraSize != 0u)
      {
        Print(L"SPARSE_TRAILING_BYTES_OR_PART_ERROR\n");
        Status = EFI_COMPROMISED_DATA;
      }
    }
  }
  if (!EFI_ERROR(Status) && !IsSparse && BytesWritten != FileSize)
  {
    Print(L"RAW_INCOMPLETE: written=%lu expected=%lu\n", BytesWritten, FileSize);
    Status = EFI_COMPROMISED_DATA;
  }
  if (!EFI_ERROR(Status))
  {
    Status = BlockIo->FlushBlocks(BlockIo);
    if (EFI_ERROR(Status))
      Print(L"RESTORE_FLUSH_FAILED=%r (not complete)\n", Status);
    else
      Print(L"RESTORE_WRITE_FLUSH_OK. Written=%lu MiB; disk read-back still required.\n",
            BytesWritten / (1024ull * 1024ull));
  }

  NetCloneFreeBuffer(&Buf);
  NetCloneMpReaderClose(&Mp);
  return Status;
}

STATIC BOOLEAN NetCloneIsZeroIp(IN EFI_IPv4_ADDRESS *Ip)
{
  if (Ip == NULL)
  {
    return TRUE;
  }
  return (BOOLEAN)((Ip->Addr[0] == 0) && (Ip->Addr[1] == 0) && (Ip->Addr[2] == 0) && (Ip->Addr[3] == 0));
}

STATIC EFI_STATUS NetCloneGetPxeStationIp(OUT EFI_IPv4_ADDRESS *OutIp, OUT EFI_IPv4_ADDRESS *OutMask)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;
  EFI_PXE_BASE_CODE_PROTOCOL *Pxe;

  if ((OutIp == NULL) || (OutMask == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(OutIp, sizeof(*OutIp));
  ZeroMem(OutMask, sizeof(*OutMask));

  Handles = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiPxeBaseCodeProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++)
  {
    Pxe = NULL;
    Status = gBS->HandleProtocol(Handles[Index], &gEfiPxeBaseCodeProtocolGuid, (VOID **)&Pxe);
    if (EFI_ERROR(Status) || (Pxe == NULL) || (Pxe->Mode == NULL))
    {
      continue;
    }

    if (!Pxe->Mode->Started)
    {
      // Best-effort: start PXE and request DHCP to obtain an IPv4 address.
      Status = Pxe->Start(Pxe, FALSE);
      Print(L"PXE: Start(IPv4) -> %r\n", Status);
      if (EFI_ERROR(Status) && (Status != EFI_ALREADY_STARTED))
      {
        continue;
      }

      Status = Pxe->Dhcp(Pxe, TRUE);
      Print(L"PXE: Dhcp() -> %r\n", Status);
      if (EFI_ERROR(Status))
      {
        continue;
      }
    }

    if (Pxe->Mode->UsingIpv6)
    {
      Print(L"PXE: using IPv6, skipping\n");
      continue;
    }

    *OutIp = Pxe->Mode->StationIp.v4;
    *OutMask = Pxe->Mode->SubnetMask.v4;

    Print(L"PXE: StationIp=%d.%d.%d.%d Mask=%d.%d.%d.%d\n",
          OutIp->Addr[0], OutIp->Addr[1], OutIp->Addr[2], OutIp->Addr[3],
          OutMask->Addr[0], OutMask->Addr[1], OutMask->Addr[2], OutMask->Addr[3]);
    if (!NetCloneIsZeroIp(OutIp))
    {
      FreePool(Handles);
      return EFI_SUCCESS;
    }
  }

  FreePool(Handles);
  return EFI_NOT_FOUND;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS NetCloneGetIp4Config2InterfaceInfo(
    IN EFI_IP4_CONFIG2_PROTOCOL *Ip4Cfg2,
    OUT EFI_IP4_CONFIG2_INTERFACE_INFO **OutInfo,
    OUT UINTN *OutInfoSize)
{
  EFI_STATUS Status;
  EFI_IP4_CONFIG2_INTERFACE_INFO *Info;
  UINTN Size;

  if ((Ip4Cfg2 == NULL) || (OutInfo == NULL) || (OutInfoSize == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutInfo = NULL;
  *OutInfoSize = 0;

  Size = 0;
  Status = Ip4Cfg2->GetData(Ip4Cfg2, Ip4Config2DataTypeInterfaceInfo, &Size, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL || Size == 0)
  {
    return Status;
  }

  Info = AllocateZeroPool(Size);
  if (Info == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = Ip4Cfg2->GetData(Ip4Cfg2, Ip4Config2DataTypeInterfaceInfo, &Size, Info);
  if (EFI_ERROR(Status))
  {
    FreePool(Info);
    return Status;
  }

  *OutInfo = Info;
  *OutInfoSize = Size;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneDhcp4AcquireOnController(
    IN EFI_HANDLE Controller,
    OUT EFI_IPv4_ADDRESS *OutIp,
    OUT EFI_IPv4_ADDRESS *OutMask)
{
  EFI_STATUS Status;
  EFI_SERVICE_BINDING_PROTOCOL *Dhcp4Sb;
  EFI_HANDLE DhcpChild;
  EFI_DHCP4_PROTOCOL *Dhcp4;
  EFI_DHCP4_CONFIG_DATA Cfg;
  EFI_DHCP4_MODE_DATA Mode;
  UINT32 DiscoverTimeouts[4];
  UINT32 RequestTimeouts[4];

  if ((Controller == NULL) || (OutIp == NULL) || (OutMask == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem(OutIp, sizeof(*OutIp));
  ZeroMem(OutMask, sizeof(*OutMask));

  Dhcp4Sb = NULL;
  Status = gBS->HandleProtocol(Controller, &gEfiDhcp4ServiceBindingProtocolGuid, (VOID **)&Dhcp4Sb);
  if (EFI_ERROR(Status) || (Dhcp4Sb == NULL))
  {
    return EFI_NOT_FOUND;
  }

  DhcpChild = NULL;
  Status = Dhcp4Sb->CreateChild(Dhcp4Sb, &DhcpChild);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Dhcp4 = NULL;
  Status = gBS->HandleProtocol(DhcpChild, &gEfiDhcp4ProtocolGuid, (VOID **)&Dhcp4);
  if (EFI_ERROR(Status) || (Dhcp4 == NULL))
  {
    (VOID) Dhcp4Sb->DestroyChild(Dhcp4Sb, DhcpChild);
    return EFI_NOT_FOUND;
  }

  ZeroMem(&Cfg, sizeof(Cfg));
  DiscoverTimeouts[0] = 1;
  DiscoverTimeouts[1] = 2;
  DiscoverTimeouts[2] = 4;
  DiscoverTimeouts[3] = 8;
  RequestTimeouts[0] = 1;
  RequestTimeouts[1] = 2;
  RequestTimeouts[2] = 4;
  RequestTimeouts[3] = 8;
  Cfg.DiscoverTryCount = 4;
  Cfg.DiscoverTimeout = DiscoverTimeouts;
  Cfg.RequestTryCount = 4;
  Cfg.RequestTimeout = RequestTimeouts;
  ZeroMem(&Cfg.ClientAddress, sizeof(Cfg.ClientAddress));
  Cfg.Dhcp4Callback = NULL;
  Cfg.CallbackContext = NULL;
  Cfg.OptionCount = 0;
  Cfg.OptionList = NULL;

  Status = Dhcp4->Configure(Dhcp4, &Cfg);
  if (EFI_ERROR(Status))
  {
    (VOID) Dhcp4Sb->DestroyChild(Dhcp4Sb, DhcpChild);
    return Status;
  }

  Status = Dhcp4->Start(Dhcp4, NULL);
  if (EFI_ERROR(Status))
  {
    (VOID) Dhcp4->Configure(Dhcp4, NULL);
    (VOID) Dhcp4Sb->DestroyChild(Dhcp4Sb, DhcpChild);
    return Status;
  }

  ZeroMem(&Mode, sizeof(Mode));
  Status = Dhcp4->GetModeData(Dhcp4, &Mode);
  if (EFI_ERROR(Status))
  {
    (VOID) Dhcp4->Configure(Dhcp4, NULL);
    (VOID) Dhcp4Sb->DestroyChild(Dhcp4Sb, DhcpChild);
    return Status;
  }

  *OutIp = Mode.ClientAddress;
  *OutMask = Mode.SubnetMask;

  (VOID) Dhcp4->Configure(Dhcp4, NULL);
  (VOID) Dhcp4Sb->DestroyChild(Dhcp4Sb, DhcpChild);

  if (NetCloneIsZeroIp(OutIp))
  {
    return EFI_NO_MAPPING;
  }

  return EFI_SUCCESS;
}

STATIC VOID NetCloneConnectAllNics(VOID)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN Index;
  EFI_SIMPLE_NETWORK_PROTOCOL *Snp;

  Handles = NULL;
  HandleCount = 0;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleNetworkProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status))
  {
    return;
  }

  for (Index = 0; Index < HandleCount; Index++)
  {
    (VOID) gBS->ConnectController(Handles[Index], NULL, NULL, TRUE);

    // Best-effort: ensure the NIC is actually started/initialized so IP stack can get a mapping.
    Snp = NULL;
    Status = gBS->HandleProtocol(Handles[Index], &gEfiSimpleNetworkProtocolGuid, (VOID **)&Snp);
    if (!EFI_ERROR(Status) && (Snp != NULL))
    {
      if (Snp->Mode != NULL)
      {
        Print(L"NIC: State=%d MediaPresent=%d\n", Snp->Mode->State, Snp->Mode->MediaPresent ? 1 : 0);
        if (Snp->Mode->State == EfiSimpleNetworkStopped)
        {
          (VOID) Snp->Start(Snp);
        }
        if (Snp->Mode->State == EfiSimpleNetworkStarted)
        {
          (VOID) Snp->Initialize(Snp, 0, 0);
        }
      }
    }
  }

  if (Handles != NULL)
  {
    FreePool(Handles);
  }
}

STATIC EFI_STATUS NetCloneOpenUdp4(OUT EFI_HANDLE *OutChildHandle, OUT EFI_UDP4_PROTOCOL **OutUdp4)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  EFI_SERVICE_BINDING_PROTOCOL *Udp4Sb;
  EFI_HANDLE Controller;
  EFI_HANDLE Child;
  EFI_UDP4_PROTOCOL *Udp4;
  EFI_UDP4_CONFIG_DATA Cfg;
  EFI_IPv4_ADDRESS PxeIp;
  EFI_IPv4_ADDRESS PxeMask;
  BOOLEAN FoundPxe;

  if ((OutChildHandle == NULL) || (OutUdp4 == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  *OutChildHandle = NULL;
  *OutUdp4 = NULL;

  // 1. איתור ה-Service Binding
  Handles = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUdp4ServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status) || (HandleCount == 0))
  {
    if (Handles != NULL)
    {
      FreePool(Handles);
      Handles = NULL;
    }

    // Best-effort: connect NICs and retry once.
    NetCloneConnectAllNics();
    gBS->Stall(300000);

    HandleCount = 0;
    Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUdp4ServiceBindingProtocolGuid, NULL, &HandleCount, &Handles);
    if (EFI_ERROR(Status))
    {
      return Status;
    }
    if (HandleCount == 0)
    {
      return EFI_NOT_FOUND;
    }
  }

  Controller = Handles[0];
  Udp4Sb = NULL;
  Status = gBS->HandleProtocol(Controller, &gEfiUdp4ServiceBindingProtocolGuid, (VOID **)&Udp4Sb);
  FreePool(Handles);
  if (EFI_ERROR(Status) || (Udp4Sb == NULL))
    return EFI_NOT_FOUND;

  // 2. יצירת Child (עדיין לא מוגדר)
  Child = NULL;
  Status = Udp4Sb->CreateChild(Udp4Sb, &Child);
  if (EFI_ERROR(Status))
    return Status;

  Udp4 = NULL;
  Status = gBS->HandleProtocol(Child, &gEfiUdp4ProtocolGuid, (VOID **)&Udp4);
  if (EFI_ERROR(Status) || (Udp4 == NULL))
  {
    (VOID) Udp4Sb->DestroyChild(Udp4Sb, Child);
    return EFI_NOT_FOUND;
  }

  // 3. הכנת ההגדרות הבסיסיות
  ZeroMem(&Cfg, sizeof(Cfg));
  Cfg.AcceptBroadcast = FALSE;
  Cfg.AcceptPromiscuous = FALSE;
  Cfg.AcceptAnyPort = FALSE;
  Cfg.AllowDuplicatePort = FALSE;
  Cfg.TimeToLive = 16;
  Cfg.DoNotFragment = FALSE;
  Cfg.StationPort = NETCLONE_UDP_PORT;
  Cfg.RemotePort = 0; // <--- תיקון: קבל מכל פורט מרוחק שהוא

  // --- השינוי הגדול: בדיקה מקדימה ---
  // אנחנו בודקים אם יש IP מ-PXE *לפני* שאנחנו נוגעים ב-Configure של ה-UDP4.
  FoundPxe = FALSE;
  if (!EFI_ERROR(NetCloneGetPxeStationIp(&PxeIp, &PxeMask)))
  {
    // מצאנו! נשתמש בזה מיד.
    Print(L"UDP4: Found active PXE IP: %d.%d.%d.%d. Configuring directly.\n",
          PxeIp.Addr[0], PxeIp.Addr[1], PxeIp.Addr[2], PxeIp.Addr[3]);

    Cfg.UseDefaultAddress = FALSE;
    Cfg.StationAddress = PxeIp;
    Cfg.SubnetMask = PxeMask;
    FoundPxe = TRUE;
  }
  else
  {
    // לא מצאנו PXE, נלך על ברירת מחדל
    Print(L"UDP4: No PXE IP found. Attempting default config.\n");
    Cfg.UseDefaultAddress = TRUE;
  }

  // 4. ביצוע Configure (פעם אחת בלבד!)
  Status = Udp4->Configure(Udp4, &Cfg);

  // 5. טיפול במקרה קצה: לא היה PXE, והדיפולט נכשל (ננסה DHCP כמוצא אחרון)
  if (EFI_ERROR(Status) && (Status == EFI_NO_MAPPING) && !FoundPxe)
  {
    Print(L"UDP4: Default config failed. Trying explicit DHCP4...\n");
    // כאן אנחנו חייבים לאפס כי הניסיון הראשון נכשל
    Udp4->Configure(Udp4, NULL);

    Status = NetCloneDhcp4AcquireOnController(Controller, &PxeIp, &PxeMask);
    if (!EFI_ERROR(Status) && !NetCloneIsZeroIp(&PxeIp))
    {
      Cfg.UseDefaultAddress = FALSE;
      Cfg.StationAddress = PxeIp;
      Cfg.SubnetMask = PxeMask;
      Status = Udp4->Configure(Udp4, &Cfg);
    }
  }

  if (EFI_ERROR(Status))
  {
    Print(L"UDP4 Final Configuration Failed: %r\n", Status);
    (VOID) Udp4->Configure(Udp4, NULL);
    (VOID) Udp4Sb->DestroyChild(Udp4Sb, Child);
    return Status;
  }

  // 6. הצטרפות ל-Multicast
  Status = Udp4->Groups(Udp4, TRUE, (EFI_IPv4_ADDRESS *)&mMulticastIp);
  if (EFI_ERROR(Status) && (Status != EFI_ALREADY_STARTED))
  {
    (VOID) Udp4->Configure(Udp4, NULL);
    (VOID) Udp4Sb->DestroyChild(Udp4Sb, Child);
    return Status;
  }

  {
    EFI_UDP4_CONFIG_DATA Effective;
    EFI_STATUS IpStatus;
    ZeroMem(&Effective, sizeof(Effective));
    IpStatus = Udp4->GetModeData(Udp4, &Effective, NULL, NULL, NULL);
    if (!EFI_ERROR(IpStatus))
    {
      Print(L"CLIENT_NET_CONFIG ip=%u.%u.%u.%u mask=%u.%u.%u.%u udp=%u multicast=239.0.0.1:9000\n",
            Effective.StationAddress.Addr[0], Effective.StationAddress.Addr[1],
            Effective.StationAddress.Addr[2], Effective.StationAddress.Addr[3],
            Effective.SubnetMask.Addr[0], Effective.SubnetMask.Addr[1],
            Effective.SubnetMask.Addr[2], Effective.SubnetMask.Addr[3],
            (UINT32)Effective.StationPort);
    }
    else
    {
      Print(L"CLIENT_NET_CONFIG unavailable=%r\n", IpStatus);
    }
  }
  *OutChildHandle = Child;
  *OutUdp4 = Udp4;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneWriteBlocks(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN UINT64 *InOutBytesWritten,
    IN VOID *Buffer,
    IN UINTN BufferSize)
{
  EFI_STATUS Status;
  UINTN BlockSize;
  UINT64 Lba;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (InOutBytesWritten == NULL) || (Buffer == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || ((BufferSize % BlockSize) != 0))
  {
    return EFI_BAD_BUFFER_SIZE;
  }

  Lba = (*InOutBytesWritten) / BlockSize;
  Status = BlockIo->WriteBlocks(BlockIo, BlockIo->Media->MediaId, Lba, BufferSize, Buffer);
  if (!EFI_ERROR(Status))
  {
    *InOutBytesWritten += BufferSize;
  }
  return Status;
}

// =============================================================
// Fast NVMe (polled, bare-metal) write path
// =============================================================

// NOTE:
// - This is a minimal NVMe 1.x implementation intended to bypass slow firmware BlockIo paths.
// - Single-threaded, polled-mode only (no MSI-X / interrupts).
// - Uses EFI_PCI_IO_PROTOCOL for discovery + DMA mapping.
// - Safe-by-default: it is NOT wired into NetCloneRun automatically.

#define NVME_REG_CAP 0x0000u
#define NVME_REG_VS 0x0008u
#define NVME_REG_CC 0x0014u
#define NVME_REG_CSTS 0x001Cu
#define NVME_REG_AQA 0x0024u
#define NVME_REG_ASQ 0x0028u
#define NVME_REG_ACQ 0x0030u
#define NVME_REG_DBS 0x1000u

#define NVME_CC_EN (1u << 0)
#define NVME_CSTS_RDY (1u << 0)

#define NVME_ADMIN_OPC_DELETE_IO_SQ 0x00u
#define NVME_ADMIN_OPC_CREATE_IO_SQ 0x01u
#define NVME_ADMIN_OPC_GET_LOG_PAGE 0x02u
#define NVME_ADMIN_OPC_DELETE_IO_CQ 0x04u
#define NVME_ADMIN_OPC_CREATE_IO_CQ 0x05u
#define NVME_ADMIN_OPC_IDENTIFY 0x06u

#define NVME_NVM_OPC_FLUSH 0x00u
#define NVME_NVM_OPC_WRITE 0x01u

#define NVME_ADMIN_QID 0u
#define NVME_IO_QID 1u

#define NVME_PAGE_SIZE 4096ull

typedef struct
{
  UINT32 Cd0;
  UINT32 NsId;
  UINT32 Rsvd2;
  UINT32 Rsvd3;
  UINT64 Mptr;
  UINT64 Prp1;
  UINT64 Prp2;
  UINT32 Cdw10;
  UINT32 Cdw11;
  UINT32 Cdw12;
  UINT32 Cdw13;
  UINT32 Cdw14;
  UINT32 Cdw15;
} NVME_SQ_ENTRY;

typedef struct
{
  UINT32 Dw0;
  UINT32 Dw1;
  UINT16 SqHead;
  UINT16 SqId;
  UINT16 Cid;
  UINT16 StatusP;
} NVME_CQ_ENTRY;

STATIC UINT32 NvmeCqeStatusCode(IN UINT16 StatusP)
{
  // Status Field is bits 15:1 (bit0 is Phase).
  return (UINT32)((StatusP >> 1) & 0x7FFFu);
}

STATIC BOOLEAN NvmeCqePhase(IN UINT16 StatusP)
{
  return (BOOLEAN)(StatusP & 1u);
}

typedef struct
{
  EFI_PCI_IO_PROTOCOL *PciIo;
  EFI_PHYSICAL_ADDRESS Bar0;
  UINT32 Dstrd;

  // Optional poll hook (used to keep NetClone's Pump/Tank progressing while we spin on NVMe).
  VOID (*PollHook)(VOID *Ctx);
  VOID *PollHookCtx;

  // Admin queues (QID 0)
  volatile NVME_SQ_ENTRY *Asq;
  volatile NVME_CQ_ENTRY *Acq;
  EFI_PHYSICAL_ADDRESS AsqPa;
  EFI_PHYSICAL_ADDRESS AcqPa;
  UINT16 AdminQDepth;
  UINT16 AdminSqTail;
  UINT16 AdminCqHead;
  BOOLEAN AdminCqPhase;

  // IO queues (QID 1)
  volatile NVME_SQ_ENTRY *IoSq;
  volatile NVME_CQ_ENTRY *IoCq;
  EFI_PHYSICAL_ADDRESS IoSqPa;
  EFI_PHYSICAL_ADDRESS IoCqPa;
  UINT16 IoQDepth;
  UINT16 IoSqTail;
  UINT16 IoCqHead;
  BOOLEAN IoCqPhase;

  // Namespace
  UINT32 NsId;
  UINT32 LbaSize;
} FAST_NVME_CONTEXT;

STATIC VOID FastNvmeClose(IN OUT FAST_NVME_CONTEXT *C);

STATIC FAST_NVME_CONTEXT gFastNvme;
STATIC BOOLEAN gFastNvmeReady = FALSE;

#define NETCLONE_DP_TYPE_MESSAGING 0x03u
#define NETCLONE_DP_SUBTYPE_NVME_NAMESPACE 0x17u

#pragma pack(push, 1)
typedef struct
{
  EFI_DEVICE_PATH_PROTOCOL Header;
  UINT32 NamespaceId;
  UINT64 NamespaceEui;
} NETCLONE_NVME_NAMESPACE_DEVICE_PATH;
#pragma pack(pop)

STATIC BOOLEAN NetCloneDevicePathGetNvmeNsId(IN EFI_DEVICE_PATH_PROTOCOL *Dp, OUT UINT32 *OutNsId)
{
  if (OutNsId != NULL)
  {
    *OutNsId = 0;
  }
  if (Dp == NULL)
  {
    return FALSE;
  }

  while (!IsDevicePathEnd(Dp))
  {
    if ((DevicePathType(Dp) == NETCLONE_DP_TYPE_MESSAGING) && (DevicePathSubType(Dp) == NETCLONE_DP_SUBTYPE_NVME_NAMESPACE))
    {
      const NETCLONE_NVME_NAMESPACE_DEVICE_PATH *Nv = (const NETCLONE_NVME_NAMESPACE_DEVICE_PATH *)Dp;
      if (OutNsId != NULL)
      {
        *OutNsId = Nv->NamespaceId;
      }
      return TRUE;
    }
    Dp = NextDevicePathNode(Dp);
  }
  return FALSE;
}

STATIC EFI_PCI_IO_PROTOCOL *NetCloneFindPciIoForDevicePath(IN EFI_DEVICE_PATH_PROTOCOL *DiskDp)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN i;
  UINTN DiskPathSize;
  EFI_PCI_IO_PROTOCOL *Best;
  UINTN BestPrefixSize;

  if (DiskDp == NULL)
  {
    return NULL;
  }

  Handles = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiPciIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status) || Handles == NULL || HandleCount == 0)
  {
    if (Handles != NULL)
    {
      FreePool(Handles);
    }
    return NULL;
  }

  DiskPathSize = GetDevicePathSize(DiskDp);

  Best = NULL;
  BestPrefixSize = 0;

  for (i = 0; i < HandleCount; i++)
  {
    EFI_DEVICE_PATH_PROTOCOL *PciDp;
    EFI_PCI_IO_PROTOCOL *PciIo;
    UINTN PciPathSize;
    UINTN PrefixSize;
    UINT8 Class[3];

    PciDp = DevicePathFromHandle(Handles[i]);
    if (PciDp == NULL)
    {
      continue;
    }
    PciPathSize = GetDevicePathSize(PciDp);
    if (PciPathSize < END_DEVICE_PATH_LENGTH)
    {
      continue;
    }

    PrefixSize = PciPathSize - END_DEVICE_PATH_LENGTH;
    if ((DiskPathSize >= PrefixSize) && (CompareMem(DiskDp, PciDp, PrefixSize) == 0))
    {
      PciIo = NULL;
      Status = gBS->HandleProtocol(Handles[i], &gEfiPciIoProtocolGuid, (VOID **)&PciIo);
      if (EFI_ERROR(Status) || (PciIo == NULL))
      {
        continue;
      }

      // Only accept real NVMe controllers (BaseClass=0x01, SubClass=0x08, ProgIf=0x02).
      ZeroMem(Class, sizeof(Class));
      (VOID) PciIo->Pci.Read(PciIo, EfiPciIoWidthUint8, 0x09, 3, Class);
      if (!((Class[2] == 0x01u) && (Class[1] == 0x08u) && (Class[0] == 0x02u)))
      {
        continue;
      }

      // Prefer the longest prefix match (closest to the disk handle), to avoid selecting
      // upstream PCI bridges (e.g. 06.04.00) that also match as a prefix.
      if (PrefixSize > BestPrefixSize)
      {
        Best = PciIo;
        BestPrefixSize = PrefixSize;
      }
    }
  }

  FreePool(Handles);
  return Best;
}

STATIC UINT32 NvmeMmioRead32(IN CONST FAST_NVME_CONTEXT *C, IN UINT32 Off)
{
  return *(volatile UINT32 *)(UINTN)(C->Bar0 + (EFI_PHYSICAL_ADDRESS)Off);
}

STATIC VOID NvmeMmioWrite32(IN CONST FAST_NVME_CONTEXT *C, IN UINT32 Off, IN UINT32 Val)
{
  *(volatile UINT32 *)(UINTN)(C->Bar0 + (EFI_PHYSICAL_ADDRESS)Off) = Val;
}

STATIC UINT64 NvmeMmioRead64(IN CONST FAST_NVME_CONTEXT *C, IN UINT32 Off)
{
  return *(volatile UINT64 *)(UINTN)(C->Bar0 + (EFI_PHYSICAL_ADDRESS)Off);
}

STATIC VOID NvmeMmioWrite64(IN CONST FAST_NVME_CONTEXT *C, IN UINT32 Off, IN UINT64 Val)
{
  *(volatile UINT64 *)(UINTN)(C->Bar0 + (EFI_PHYSICAL_ADDRESS)Off) = Val;
}

STATIC UINT32 NvmeDoorbellStrideBytes(IN CONST FAST_NVME_CONTEXT *C)
{
  // 4 << DSTRD (DSTRD is CAP.DSTRD)
  return (UINT32)(4u << C->Dstrd);
}

STATIC UINT32 NvmeSqTailDbOff(IN CONST FAST_NVME_CONTEXT *C, IN UINT16 Qid)
{
  return (UINT32)(NVME_REG_DBS + ((UINT32)(2u * (UINT32)Qid) * NvmeDoorbellStrideBytes(C)));
}

STATIC UINT32 NvmeCqHeadDbOff(IN CONST FAST_NVME_CONTEXT *C, IN UINT16 Qid)
{
  return (UINT32)(NVME_REG_DBS + ((UINT32)((2u * (UINT32)Qid) + 1u) * NvmeDoorbellStrideBytes(C)));
}

STATIC EFI_STATUS NvmeAllocQueuePages(
    OUT EFI_PHYSICAL_ADDRESS *OutPa,
    OUT VOID **OutVa,
    IN UINTN Bytes)
{
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS Base;
  UINTN Pages;

  if ((OutPa == NULL) || (OutVa == NULL) || (Bytes == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  Pages = EFI_SIZE_TO_PAGES(Bytes);
  Base = 0;
  Status = gBS->AllocatePages(AllocateAnyPages, EfiBootServicesData, Pages, &Base);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  ZeroMem((VOID *)(UINTN)Base, Pages * 4096u);
  *OutPa = Base;
  *OutVa = (VOID *)(UINTN)Base;
  return EFI_SUCCESS;
}

typedef struct
{
  VOID *Mapping;
  EFI_PHYSICAL_ADDRESS DevAddr;
  UINTN MappedLen;
} NVME_DMA_MAP;

STATIC EFI_STATUS NvmeMapDma(
    IN EFI_PCI_IO_PROTOCOL *PciIo,
    IN EFI_PCI_IO_PROTOCOL_OPERATION Op,
    IN VOID *Host,
    IN UINTN Len,
    OUT NVME_DMA_MAP *Out)
{
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS Dev;
  VOID *Mapping;
  UINTN MappedLen;

  if ((PciIo == NULL) || (Host == NULL) || (Len == 0) || (Out == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Mapping = NULL;
  Dev = 0;
  MappedLen = Len;
  Status = PciIo->Map(PciIo, Op, Host, &MappedLen, &Dev, &Mapping);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  Out->Mapping = Mapping;
  Out->DevAddr = Dev;
  Out->MappedLen = MappedLen;
  return EFI_SUCCESS;
}

STATIC VOID NvmeUnmapDma(IN EFI_PCI_IO_PROTOCOL *PciIo, IN NVME_DMA_MAP *Map)
{
  if ((PciIo == NULL) || (Map == NULL) || (Map->Mapping == NULL))
  {
    return;
  }
  (VOID) PciIo->Unmap(PciIo, Map->Mapping);
  Map->Mapping = NULL;
  Map->DevAddr = 0;
  Map->MappedLen = 0;
}

typedef struct
{
  UINT64 Prp1;
  UINT64 Prp2;
  VOID *PrpListVa;
  EFI_PHYSICAL_ADDRESS PrpListPa;
  UINTN PrpListPages;
} NVME_PRP_MAP;

STATIC EFI_STATUS NvmeMapPrp(
    IN EFI_PHYSICAL_ADDRESS DmaAddr,
    IN UINTN Bytes,
    OUT NVME_PRP_MAP *Out)
{
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS First;
  EFI_PHYSICAL_ADDRESS Second;
  UINTN FirstPageRemain;
  UINTN Remaining;
  UINTN PageCountAfterFirst;
  UINTN NeededEntries;

  if ((Out == NULL) || (Bytes == 0))
  {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem(Out, sizeof(*Out));

  First = DmaAddr;
  Out->Prp1 = (UINT64)First;

  FirstPageRemain = (UINTN)(NVME_PAGE_SIZE - (First & (NVME_PAGE_SIZE - 1ull)));
  Remaining = (Bytes > FirstPageRemain) ? (Bytes - FirstPageRemain) : 0;
  if (Remaining == 0)
  {
    Out->Prp2 = 0;
    return EFI_SUCCESS;
  }

  Second = (First + (EFI_PHYSICAL_ADDRESS)FirstPageRemain);
  if (Remaining <= NVME_PAGE_SIZE)
  {
    // Fits in exactly 2 pages: PRP2 is the second page base.
    Out->Prp2 = (UINT64)(Second & ~(NVME_PAGE_SIZE - 1ull));
    return EFI_SUCCESS;
  }

  // More than 2 pages: PRP2 points to a PRP list.
  PageCountAfterFirst = (Remaining + (UINTN)NVME_PAGE_SIZE - 1u) / (UINTN)NVME_PAGE_SIZE;
  // PRP list contains addresses for page 2..N
  NeededEntries = PageCountAfterFirst;
  // One PRP list page holds 512 x 8-byte entries.
  Out->PrpListPages = (NeededEntries + 511u) / 512u;
  if (Out->PrpListPages == 0)
  {
    Out->PrpListPages = 1;
  }
  if (Out->PrpListPages > 4)
  {
    // Keep bounded for now; higher layers should chunk large writes.
    return EFI_BAD_BUFFER_SIZE;
  }

  Status = NvmeAllocQueuePages(&Out->PrpListPa, &Out->PrpListVa, Out->PrpListPages * (UINTN)NVME_PAGE_SIZE);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  {
    UINT64 *List = (UINT64 *)Out->PrpListVa;
    UINTN i;
    EFI_PHYSICAL_ADDRESS PageBase;
    PageBase = Second & ~(NVME_PAGE_SIZE - 1ull);
    for (i = 0; i < NeededEntries; i++)
    {
      List[i] = (UINT64)(PageBase + (EFI_PHYSICAL_ADDRESS)i * (EFI_PHYSICAL_ADDRESS)NVME_PAGE_SIZE);
    }

    // If multiple PRP list pages are needed, chain by placing the next list page address
    // in the last entry of the previous page.
    if (Out->PrpListPages > 1)
    {
      UINTN PageIdx;
      for (PageIdx = 0; PageIdx < (Out->PrpListPages - 1u); PageIdx++)
      {
        UINTN LastEntry = (PageIdx * 512u) + 511u;
        EFI_PHYSICAL_ADDRESS NextListPa = Out->PrpListPa + (EFI_PHYSICAL_ADDRESS)((PageIdx + 1u) * (UINTN)NVME_PAGE_SIZE);
        List[LastEntry] = (UINT64)NextListPa;
      }
    }
  }

  Out->Prp2 = (UINT64)Out->PrpListPa;
  return EFI_SUCCESS;
}

STATIC VOID NvmeFreePrpMap(IN OUT NVME_PRP_MAP *M)
{
  if (M == NULL)
  {
    return;
  }
  if ((M->PrpListPa != 0) && (M->PrpListPages != 0))
  {
    (VOID) gBS->FreePages(M->PrpListPa, M->PrpListPages);
  }
  ZeroMem(M, sizeof(*M));
}

STATIC EFI_STATUS NvmeWaitRdy(
    IN CONST FAST_NVME_CONTEXT *C,
    IN BOOLEAN WantRdy,
    IN UINT64 TimeoutUs)
{
  UINT64 Start;
  if (C == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Start = NetCloneGetTimeUs();
  for (;;)
  {
    UINT32 Csts = NvmeMmioRead32(C, NVME_REG_CSTS);
    BOOLEAN Rdy = (BOOLEAN)((Csts & NVME_CSTS_RDY) != 0);
    if (Rdy == WantRdy)
    {
      return EFI_SUCCESS;
    }
    if ((NetCloneGetTimeUs() - Start) >= TimeoutUs)
    {
      return EFI_TIMEOUT;
    }

    if ((C->PollHook != NULL) && (C->PollHookCtx != NULL))
    {
      C->PollHook(C->PollHookCtx);
    }
    gBS->Stall(50);
  }
}

STATIC EFI_STATUS NvmeSubmitAndWaitAdmin(
    IN OUT FAST_NVME_CONTEXT *C,
    IN CONST NVME_SQ_ENTRY *Cmd,
    OUT NVME_CQ_ENTRY *OutCqe)
{
  UINT16 Tail;
  UINT64 Start;

  if ((C == NULL) || (Cmd == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Tail = C->AdminSqTail;
  CopyMem((VOID *)&C->Asq[Tail], Cmd, sizeof(*Cmd));
  C->AdminSqTail = (UINT16)((Tail + 1u) % C->AdminQDepth);

  // Ring admin SQ tail doorbell.
  NvmeMmioWrite32(C, NvmeSqTailDbOff(C, NVME_ADMIN_QID), (UINT32)C->AdminSqTail);

  // Poll admin CQ for completion.
  Start = NetCloneGetTimeUs();
  for (;;)
  {
    NVME_CQ_ENTRY Cqe;
    CopyMem(&Cqe, (VOID *)&C->Acq[C->AdminCqHead], sizeof(Cqe));
    if (NvmeCqePhase(Cqe.StatusP) == C->AdminCqPhase)
    {
      // Consume.
      if (OutCqe != NULL)
      {
        *OutCqe = Cqe;
      }

      C->AdminCqHead++;
      if (C->AdminCqHead == C->AdminQDepth)
      {
        C->AdminCqHead = 0;
        C->AdminCqPhase = (BOOLEAN)!C->AdminCqPhase;
      }
      // Ring admin CQ head doorbell.
      NvmeMmioWrite32(C, NvmeCqHeadDbOff(C, NVME_ADMIN_QID), (UINT32)C->AdminCqHead);
      return (NvmeCqeStatusCode(Cqe.StatusP) == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
    }

    if ((NetCloneGetTimeUs() - Start) >= 5000000ull)
    {
      return EFI_TIMEOUT;
    }
  }
}

STATIC EFI_STATUS NvmeAdminIdentify(
    IN OUT FAST_NVME_CONTEXT *C,
    IN UINT32 NsId,
    IN UINT32 Cns,
    OUT VOID **OutBuf,
    OUT NVME_DMA_MAP *OutDma)
{
  EFI_STATUS Status;
  VOID *Buf;
  EFI_PHYSICAL_ADDRESS BufPa;
  NVME_SQ_ENTRY Cmd;
  NVME_CQ_ENTRY Cqe;
  NVME_DMA_MAP Dma;

  if ((C == NULL) || (OutBuf == NULL) || (OutDma == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Buf = NULL;
  BufPa = 0;
  Status = NvmeAllocQueuePages(&BufPa, &Buf, (UINTN)NVME_PAGE_SIZE);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  ZeroMem(&Dma, sizeof(Dma));
  // Identify returns data from device to host => BusMasterWrite.
  Status = NvmeMapDma(C->PciIo, EfiPciIoOperationBusMasterWrite, Buf, (UINTN)NVME_PAGE_SIZE, &Dma);
  if (EFI_ERROR(Status))
  {
    (VOID) gBS->FreePages(BufPa, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));
    return Status;
  }

  ZeroMem(&Cmd, sizeof(Cmd));
  Cmd.Cd0 = (UINT32)(NVME_ADMIN_OPC_IDENTIFY);
  Cmd.NsId = NsId;
  Cmd.Prp1 = (UINT64)Dma.DevAddr;
  Cmd.Prp2 = 0;
  Cmd.Cdw10 = (UINT32)(Cns & 0xFFu);
  Cmd.Cdw11 = 0;

  ZeroMem(&Cqe, sizeof(Cqe));
  Status = NvmeSubmitAndWaitAdmin(C, &Cmd, &Cqe);
  if (EFI_ERROR(Status))
  {
    NvmeUnmapDma(C->PciIo, &Dma);
    (VOID) gBS->FreePages(BufPa, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));
    return Status;
  }

  *OutBuf = Buf;
  *OutDma = Dma;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NvmeAdminCreateIoCq(IN OUT FAST_NVME_CONTEXT *C)
{
  NVME_SQ_ENTRY Cmd;
  NVME_CQ_ENTRY Cqe;
  UINT16 Qsize0;

  if (C == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Qsize0 = (UINT16)(C->IoQDepth - 1u);
  ZeroMem(&Cmd, sizeof(Cmd));
  Cmd.Cd0 = (UINT32)(NVME_ADMIN_OPC_CREATE_IO_CQ);
  Cmd.Prp1 = (UINT64)C->IoCqPa;
  Cmd.Prp2 = 0;
  // CDW10: QID (15:0), QSIZE (31:16)
  Cmd.Cdw10 = (UINT32)NVME_IO_QID | ((UINT32)Qsize0 << 16);
  // CDW11: PC=1 (bit0), IEN=0 (bit1), IV=0
  Cmd.Cdw11 = 1u;

  return NvmeSubmitAndWaitAdmin(C, &Cmd, &Cqe);
}

STATIC EFI_STATUS NvmeAdminCreateIoSq(IN OUT FAST_NVME_CONTEXT *C)
{
  NVME_SQ_ENTRY Cmd;
  NVME_CQ_ENTRY Cqe;
  UINT16 Qsize0;

  if (C == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }

  Qsize0 = (UINT16)(C->IoQDepth - 1u);
  ZeroMem(&Cmd, sizeof(Cmd));
  Cmd.Cd0 = (UINT32)(NVME_ADMIN_OPC_CREATE_IO_SQ);
  Cmd.Prp1 = (UINT64)C->IoSqPa;
  Cmd.Prp2 = 0;
  // CDW10: QID (15:0), QSIZE (31:16)
  Cmd.Cdw10 = (UINT32)NVME_IO_QID | ((UINT32)Qsize0 << 16);
  // CDW11: PC=1 (bit0), QPRIO=0 (bits 2:1), CQID in bits 31:16
  Cmd.Cdw11 = 1u | ((UINT32)NVME_IO_QID << 16);

  return NvmeSubmitAndWaitAdmin(C, &Cmd, &Cqe);
}

STATIC EFI_STATUS FastNvmeInitFromPciIo(
    IN EFI_PCI_IO_PROTOCOL *PciIo,
    IN UINT32 NsId,
    OUT FAST_NVME_CONTEXT *Out)
{
  EFI_STATUS Status;
  UINT8 Class[3];
  EFI_PHYSICAL_ADDRESS Bar0;
  EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR *Desc;
  VOID *Res;
  UINT64 Cap;
  UINT32 Cc;
  VOID *IdBuf;
  NVME_DMA_MAP IdDma;
  UINT32 Nn;
  UINT32 LbaSize;
  UINTN Seg, Bus, Dev, Func;
  BOOLEAN HasLoc;

  if ((PciIo == NULL) || (Out == NULL))
  {
    NC_LOG_ERR(NC_E_NVME_BAD_PARAM, EFI_INVALID_PARAMETER, L"FastNvmeInitFromPciIo: bad param");
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem(Out, sizeof(*Out));

  Seg = Bus = Dev = Func = 0;
  HasLoc = FALSE;
  Status = PciIo->GetLocation(PciIo, &Seg, &Bus, &Dev, &Func);
  if (!EFI_ERROR(Status))
  {
    HasLoc = TRUE;
  }

  ZeroMem(Class, sizeof(Class));
  (VOID) PciIo->Pci.Read(PciIo, EfiPciIoWidthUint8, 0x09, 3, Class);
  if (!((Class[2] == 0x01u) && (Class[1] == 0x08u) && (Class[0] == 0x02u)))
  {
    NC_LOG_ERRF(NC_E_NVME_CLASS_MISMATCH, EFI_NOT_FOUND, L"Not NVMe class: %02x.%02x.%02x", (UINT32)Class[2], (UINT32)Class[1], (UINT32)Class[0]);
    return EFI_NOT_FOUND;
  }

  Bar0 = 0;
  Res = NULL;
  Desc = NULL;
  Status = PciIo->GetBarAttributes(PciIo, 0, NULL, &Res);
  if (EFI_ERROR(Status) || Res == NULL)
  {
    if (HasLoc)
    {
      NC_LOG_ERRF(NC_E_NVME_BAR_ATTR_FAIL, Status, L"GetBarAttributes BAR0 failed at %u:%u:%u.%u", (UINT32)Seg, (UINT32)Bus, (UINT32)Dev, (UINT32)Func);
    }
    else
    {
      NC_LOG_ERR(NC_E_NVME_BAR_ATTR_FAIL, Status, L"GetBarAttributes BAR0 failed");
    }
    return EFI_NOT_FOUND;
  }
  Desc = (EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR *)Res;
  while (Desc->Desc == ACPI_ADDRESS_SPACE_DESCRIPTOR)
  {
    if (Desc->ResType == ACPI_ADDRESS_SPACE_TYPE_MEM)
    {
      Bar0 = (EFI_PHYSICAL_ADDRESS)Desc->AddrRangeMin;
      break;
    }
    Desc++;
  }
  FreePool(Res);
  if (Bar0 == 0)
  {
    if (HasLoc)
    {
      NC_LOG_ERRF(NC_E_NVME_BAR0_MISSING, EFI_NOT_FOUND, L"BAR0 MEM missing at %u:%u:%u.%u", (UINT32)Seg, (UINT32)Bus, (UINT32)Dev, (UINT32)Func);
    }
    else
    {
      NC_LOG_ERR(NC_E_NVME_BAR0_MISSING, EFI_NOT_FOUND, L"BAR0 MEM missing");
    }
    return EFI_NOT_FOUND;
  }

  // Enable MMIO + Bus Master.
  (VOID) PciIo->Attributes(PciIo, EfiPciIoAttributeOperationEnable,
                           EFI_PCI_DEVICE_ENABLE | EFI_PCI_IO_ATTRIBUTE_BUS_MASTER,
                           NULL);

  Out->PciIo = PciIo;
  Out->Bar0 = Bar0;
  Out->NsId = (NsId == 0) ? 1u : NsId;

  // Read CAP and derive doorbell stride.
  Cap = NvmeMmioRead64(Out, NVME_REG_CAP);
  Out->Dstrd = (UINT32)((Cap >> 32) & 0xFu);

  // Reset controller (take ownership).
  Cc = NvmeMmioRead32(Out, NVME_REG_CC);
  Cc &= ~NVME_CC_EN;
  NvmeMmioWrite32(Out, NVME_REG_CC, Cc);
  (VOID) NvmeWaitRdy(Out, FALSE, 5000000ull);

  // Admin queues: depth 32.
  Out->AdminQDepth = 32u;
  Status = NvmeAllocQueuePages(&Out->AsqPa, (VOID **)&Out->Asq, Out->AdminQDepth * sizeof(NVME_SQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NvmeAllocQueuePages(&Out->AcqPa, (VOID **)&Out->Acq, Out->AdminQDepth * sizeof(NVME_CQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    FastNvmeClose(Out);
    return Status;
  }
  Out->AdminSqTail = 0;
  Out->AdminCqHead = 0;
  Out->AdminCqPhase = TRUE;

  // Program AQA/ASQ/ACQ.
  NvmeMmioWrite32(Out, NVME_REG_AQA, (UINT32)(((Out->AdminQDepth - 1u) << 16) | (Out->AdminQDepth - 1u)));
  NvmeMmioWrite64(Out, NVME_REG_ASQ, (UINT64)Out->AsqPa);
  NvmeMmioWrite64(Out, NVME_REG_ACQ, (UINT64)Out->AcqPa);

  // Configure CC:
  // - IOSQES = 6 (64 bytes)
  // - IOCQES = 4 (16 bytes)
  // - MPS = 0 (4KB)
  // - CSS = 0 (NVM)
  Cc = 0;
  Cc |= (6u << 16); // IOSQES
  Cc |= (4u << 20); // IOCQES
  Cc |= NVME_CC_EN;
  NvmeMmioWrite32(Out, NVME_REG_CC, Cc);

  Status = NvmeWaitRdy(Out, TRUE, 5000000ull);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERR(NC_E_NVME_READY_TIMEOUT, Status, L"NVMe controller did not become ready");
    FastNvmeClose(Out);
    return Status;
  }

  // Identify controller to find NN.
  IdBuf = NULL;
  ZeroMem(&IdDma, sizeof(IdDma));
  Status = NvmeAdminIdentify(Out, 0u, 1u /* Identify Controller */, &IdBuf, &IdDma);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERR(NC_E_NVME_ID_CTRL_FAIL, Status, L"Identify controller failed");
    FastNvmeClose(Out);
    return Status;
  }
  CopyMem(&Nn, (UINT8 *)IdBuf + 516u, sizeof(Nn));
  NvmeUnmapDma(Out->PciIo, &IdDma);
  (VOID) gBS->FreePages((EFI_PHYSICAL_ADDRESS)(UINTN)IdBuf, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));
  if ((Nn == 0) || (Out->NsId > Nn))
  {
    NC_LOG_ERRF(NC_E_NVME_NS_OUT_OF_RANGE, EFI_NOT_FOUND, L"Namespace invalid ns=%u nn=%u", Out->NsId, Nn);
    FastNvmeClose(Out);
    return EFI_NOT_FOUND;
  }

  // Identify namespace for LBA size.
  IdBuf = NULL;
  ZeroMem(&IdDma, sizeof(IdDma));
  Status = NvmeAdminIdentify(Out, Out->NsId, 0u /* Identify Namespace */, &IdBuf, &IdDma);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERRF(NC_E_NVME_ID_NS_FAIL, Status, L"Identify namespace failed ns=%u", Out->NsId);
    FastNvmeClose(Out);
    return Status;
  }
  {
    UINT8 Flbas;
    UINT8 Lbads;
    UINTN LbafOff;
    Flbas = *((UINT8 *)IdBuf + 26u);
    LbafOff = 128u + ((UINTN)(Flbas & 0x0Fu) * 4u);
    Lbads = *((UINT8 *)IdBuf + LbafOff + 2u);
    LbaSize = 1u << Lbads;
  }
  NvmeUnmapDma(Out->PciIo, &IdDma);
  (VOID) gBS->FreePages((EFI_PHYSICAL_ADDRESS)(UINTN)IdBuf, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));

  if ((LbaSize == 0) || (LbaSize > (1024u * 1024u)))
  {
    FastNvmeClose(Out);
    return EFI_DEVICE_ERROR;
  }
  Out->LbaSize = LbaSize;

  // Create IO queues: depth 128.
  Out->IoQDepth = 128u;
  Status = NvmeAllocQueuePages(&Out->IoCqPa, (VOID **)&Out->IoCq, Out->IoQDepth * sizeof(NVME_CQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    FastNvmeClose(Out);
    return Status;
  }
  Status = NvmeAllocQueuePages(&Out->IoSqPa, (VOID **)&Out->IoSq, Out->IoQDepth * sizeof(NVME_SQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    FastNvmeClose(Out);
    return Status;
  }
  Out->IoSqTail = 0;
  Out->IoCqHead = 0;
  Out->IoCqPhase = TRUE;

  Status = NvmeAdminCreateIoCq(Out);
  if (EFI_ERROR(Status))
  {
    FastNvmeClose(Out);
    return Status;
  }
  Status = NvmeAdminCreateIoSq(Out);
  if (EFI_ERROR(Status))
  {
    FastNvmeClose(Out);
    return Status;
  }

  return EFI_SUCCESS;
}

STATIC NC_MAYBE_UNUSED EFI_STATUS FastNvmeInit(OUT FAST_NVME_CONTEXT *Out)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN HandleCount;
  UINTN i;
  EFI_PCI_IO_PROTOCOL *PciIo;
  UINT8 Class[3];
  EFI_PHYSICAL_ADDRESS Bar0;
  EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR *Desc;
  VOID *Res;
  UINT64 Cap;
  UINT32 Cc;
  VOID *IdBuf;
  NVME_DMA_MAP IdDma;
  UINT32 Nn;
  UINT32 LbaSize;

  if (Out == NULL)
  {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem(Out, sizeof(*Out));

  Handles = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiPciIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR(Status) || Handles == NULL || HandleCount == 0)
  {
    if (Handles != NULL)
      FreePool(Handles);
    return EFI_NOT_FOUND;
  }

  PciIo = NULL;
  Bar0 = 0;
  for (i = 0; i < HandleCount; i++)
  {
    PciIo = NULL;
    Status = gBS->HandleProtocol(Handles[i], &gEfiPciIoProtocolGuid, (VOID **)&PciIo);
    if (EFI_ERROR(Status) || PciIo == NULL)
    {
      continue;
    }

    // Class code is at PCI config offset 0x09..0x0B (ProgIf, SubClass, BaseClass)
    ZeroMem(Class, sizeof(Class));
    (VOID) PciIo->Pci.Read(PciIo, EfiPciIoWidthUint8, 0x09, 3, Class);
    if ((Class[2] == 0x01u) && (Class[1] == 0x08u) && (Class[0] == 0x02u))
    {
      // NVMe controller found.
      Res = NULL;
      Desc = NULL;
      Status = PciIo->GetBarAttributes(PciIo, 0, NULL, &Res);
      if (EFI_ERROR(Status) || Res == NULL)
      {
        continue;
      }
      Desc = (EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR *)Res;
      // Find the first memory range descriptor.
      while (Desc->Desc == ACPI_ADDRESS_SPACE_DESCRIPTOR)
      {
        if (Desc->ResType == ACPI_ADDRESS_SPACE_TYPE_MEM)
        {
          Bar0 = (EFI_PHYSICAL_ADDRESS)Desc->AddrRangeMin;
          break;
        }
        Desc++;
      }
      FreePool(Res);
      if (Bar0 == 0)
      {
        continue;
      }

      // Enable MMIO + Bus Master.
      (VOID) PciIo->Attributes(PciIo, EfiPciIoAttributeOperationEnable,
                               EFI_PCI_DEVICE_ENABLE | EFI_PCI_IO_ATTRIBUTE_BUS_MASTER,
                               NULL);
      break;
    }
  }

  FreePool(Handles);
  if ((PciIo == NULL) || (Bar0 == 0))
  {
    return EFI_NOT_FOUND;
  }

  Out->PciIo = PciIo;
  Out->Bar0 = Bar0;

  // Read CAP and derive doorbell stride.
  Cap = NvmeMmioRead64(Out, NVME_REG_CAP);
  Out->Dstrd = (UINT32)((Cap >> 32) & 0xFu);

  // Reset controller (take ownership).
  Cc = NvmeMmioRead32(Out, NVME_REG_CC);
  Cc &= ~NVME_CC_EN;
  NvmeMmioWrite32(Out, NVME_REG_CC, Cc);
  (VOID) NvmeWaitRdy(Out, FALSE, 5000000ull);

  // Admin queues: depth 32.
  Out->AdminQDepth = 32u;
  Status = NvmeAllocQueuePages(&Out->AsqPa, (VOID **)&Out->Asq, Out->AdminQDepth * sizeof(NVME_SQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NvmeAllocQueuePages(&Out->AcqPa, (VOID **)&Out->Acq, Out->AdminQDepth * sizeof(NVME_CQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    (VOID) gBS->FreePages(Out->AsqPa, EFI_SIZE_TO_PAGES(Out->AdminQDepth * sizeof(NVME_SQ_ENTRY)));
    ZeroMem(Out, sizeof(*Out));
    return Status;
  }
  Out->AdminSqTail = 0;
  Out->AdminCqHead = 0;
  Out->AdminCqPhase = TRUE;

  // Program AQA/ASQ/ACQ.
  NvmeMmioWrite32(Out, NVME_REG_AQA, (UINT32)(((Out->AdminQDepth - 1u) << 16) | (Out->AdminQDepth - 1u)));
  NvmeMmioWrite64(Out, NVME_REG_ASQ, (UINT64)Out->AsqPa);
  NvmeMmioWrite64(Out, NVME_REG_ACQ, (UINT64)Out->AcqPa);

  // Configure CC:
  // - IOSQES = 6 (64 bytes)
  // - IOCQES = 4 (16 bytes)
  // - MPS = 0 (4KB)
  // - CSS = 0 (NVM)
  Cc = 0;
  Cc |= (6u << 16); // IOSQES
  Cc |= (4u << 20); // IOCQES
  Cc |= NVME_CC_EN;
  NvmeMmioWrite32(Out, NVME_REG_CC, Cc);

  Status = NvmeWaitRdy(Out, TRUE, 5000000ull);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  // Identify controller to find NN.
  IdBuf = NULL;
  ZeroMem(&IdDma, sizeof(IdDma));
  Status = NvmeAdminIdentify(Out, 0u, 1u /* Identify Controller */, &IdBuf, &IdDma);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  // NN is dword at offset 516.
  CopyMem(&Nn, (UINT8 *)IdBuf + 516u, sizeof(Nn));
  NvmeUnmapDma(Out->PciIo, &IdDma);
  (VOID) gBS->FreePages((EFI_PHYSICAL_ADDRESS)(UINTN)IdBuf, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));

  if (Nn == 0)
  {
    return EFI_NOT_FOUND;
  }
  Out->NsId = 1u;

  // Identify namespace for LBA size.
  IdBuf = NULL;
  ZeroMem(&IdDma, sizeof(IdDma));
  Status = NvmeAdminIdentify(Out, Out->NsId, 0u /* Identify Namespace */, &IdBuf, &IdDma);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  {
    UINT8 Flbas;
    UINT8 Lbads;
    UINTN LbafOff;
    // FLBAS at offset 26; LBAF array at offset 128; each LBAF is 4 bytes; LBADS is byte 2.
    Flbas = *((UINT8 *)IdBuf + 26u);
    LbafOff = 128u + ((UINTN)(Flbas & 0x0Fu) * 4u);
    Lbads = *((UINT8 *)IdBuf + LbafOff + 2u);
    LbaSize = 1u << Lbads;
  }
  NvmeUnmapDma(Out->PciIo, &IdDma);
  (VOID) gBS->FreePages((EFI_PHYSICAL_ADDRESS)(UINTN)IdBuf, EFI_SIZE_TO_PAGES((UINTN)NVME_PAGE_SIZE));

  if ((LbaSize == 0) || (LbaSize > (1024u * 1024u)))
  {
    return EFI_DEVICE_ERROR;
  }
  Out->LbaSize = LbaSize;

  // Create IO queues: depth 128.
  Out->IoQDepth = 128u;
  Status = NvmeAllocQueuePages(&Out->IoCqPa, (VOID **)&Out->IoCq, Out->IoQDepth * sizeof(NVME_CQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NvmeAllocQueuePages(&Out->IoSqPa, (VOID **)&Out->IoSq, Out->IoQDepth * sizeof(NVME_SQ_ENTRY));
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Out->IoSqTail = 0;
  Out->IoCqHead = 0;
  Out->IoCqPhase = TRUE;

  Status = NvmeAdminCreateIoCq(Out);
  if (EFI_ERROR(Status))
  {
    return Status;
  }
  Status = NvmeAdminCreateIoSq(Out);
  if (EFI_ERROR(Status))
  {
    return Status;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS FastNvmeWrite(
    IN FAST_NVME_CONTEXT *C,
    IN UINT64 Lba,
    IN VOID *Buffer,
    IN UINT64 Bytes)
{
  EFI_STATUS Status;
  UINT64 Offset;

  if ((C == NULL) || (C->PciIo == NULL) || (C->IoSq == NULL) || (C->IoCq == NULL) || (Buffer == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }
  if ((C->LbaSize == 0) || ((Bytes % (UINT64)C->LbaSize) != 0))
  {
    return EFI_BAD_BUFFER_SIZE;
  }

  // Keep per-command mapping bounded (PRP list max 4 pages here).
  // 4 PRP list pages -> 4*512 pages beyond first => ~8 MiB max, but we keep it smaller for safety.
  // Choose 2 MiB chunks.
  for (Offset = 0; Offset < Bytes;)
  {
    UINT64 ThisBytes = Bytes - Offset;
    if (ThisBytes > (2ull * 1024ull * 1024ull))
    {
      ThisBytes = (2ull * 1024ull * 1024ull);
    }

    // Must be LBA-aligned.
    ThisBytes = (ThisBytes / (UINT64)C->LbaSize) * (UINT64)C->LbaSize;
    if (ThisBytes == 0)
    {
      break;
    }

    NVME_DMA_MAP Dma;
    NVME_PRP_MAP Prp;
    NVME_SQ_ENTRY Cmd;
    UINT16 Tail;
    UINT16 Cid;
    UINT64 Start;

    ZeroMem(&Dma, sizeof(Dma));
    ZeroMem(&Prp, sizeof(Prp));
    // Write command: device reads from host memory => BusMasterRead.
    Status = NvmeMapDma(C->PciIo, EfiPciIoOperationBusMasterRead, (UINT8 *)Buffer + (UINTN)Offset, (UINTN)ThisBytes, &Dma);
    if (EFI_ERROR(Status))
    {
      return Status;
    }

    Status = NvmeMapPrp(Dma.DevAddr, (UINTN)ThisBytes, &Prp);
    if (EFI_ERROR(Status))
    {
      NvmeUnmapDma(C->PciIo, &Dma);
      return Status;
    }

    Tail = C->IoSqTail;
    Cid = Tail;
    ZeroMem(&Cmd, sizeof(Cmd));
    Cmd.Cd0 = (UINT32)(NVME_NVM_OPC_WRITE) | ((UINT32)Cid << 16);
    Cmd.NsId = C->NsId;
    Cmd.Prp1 = Prp.Prp1;
    Cmd.Prp2 = Prp.Prp2;
    // CDW10/11 = SLBA
    Cmd.Cdw10 = (UINT32)(Lba & 0xFFFFFFFFu);
    Cmd.Cdw11 = (UINT32)((Lba >> 32) & 0xFFFFFFFFu);
    // CDW12 bits 15:0 = NLB (0-based)
    {
      UINT64 Nlb = (ThisBytes / (UINT64)C->LbaSize);
      if (Nlb == 0)
      {
        NvmeFreePrpMap(&Prp);
        NvmeUnmapDma(C->PciIo, &Dma);
        return EFI_BAD_BUFFER_SIZE;
      }
      Cmd.Cdw12 = (UINT32)((UINT32)(Nlb - 1u) & 0xFFFFu);
    }

    // Submit to IO SQ.
    CopyMem((VOID *)&C->IoSq[Tail], &Cmd, sizeof(Cmd));
    C->IoSqTail = (UINT16)((Tail + 1u) % C->IoQDepth);
    NvmeMmioWrite32(C, NvmeSqTailDbOff(C, NVME_IO_QID), (UINT32)C->IoSqTail);

    // Poll IO CQ for completion.
    Start = NetCloneGetTimeUs();
    for (;;)
    {
      NVME_CQ_ENTRY Cqe;
      CopyMem(&Cqe, (VOID *)&C->IoCq[C->IoCqHead], sizeof(Cqe));
      if (NvmeCqePhase(Cqe.StatusP) == C->IoCqPhase)
      {
        // Consume.
        C->IoCqHead++;
        if (C->IoCqHead == C->IoQDepth)
        {
          C->IoCqHead = 0;
          C->IoCqPhase = (BOOLEAN)!C->IoCqPhase;
        }
        NvmeMmioWrite32(C, NvmeCqHeadDbOff(C, NVME_IO_QID), (UINT32)C->IoCqHead);

        Status = (NvmeCqeStatusCode(Cqe.StatusP) == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
        break;
      }

      if ((C->PollHook != NULL) && (C->PollHookCtx != NULL))
      {
        C->PollHook(C->PollHookCtx);
      }
      if ((NetCloneGetTimeUs() - Start) >= 5000000ull)
      {
        Status = EFI_TIMEOUT;
        break;
      }
    }

    NvmeFreePrpMap(&Prp);
    NvmeUnmapDma(C->PciIo, &Dma);
    if (EFI_ERROR(Status))
    {
      return Status;
    }

    Offset += ThisBytes;
    Lba += (ThisBytes / (UINT64)C->LbaSize);
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS FastNvmeFlush(IN FAST_NVME_CONTEXT *C)
{
  EFI_STATUS Status;
  NVME_SQ_ENTRY Cmd;
  UINT16 Tail;
  UINT16 Cid;
  UINT64 Start;

  if ((C == NULL) || (C->PciIo == NULL) || (C->IoSq == NULL) || (C->IoCq == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Tail = C->IoSqTail;
  Cid = Tail;
  ZeroMem(&Cmd, sizeof(Cmd));
  Cmd.Cd0 = (UINT32)(NVME_NVM_OPC_FLUSH) | ((UINT32)Cid << 16);
  Cmd.NsId = C->NsId;

  CopyMem((VOID *)&C->IoSq[Tail], &Cmd, sizeof(Cmd));
  C->IoSqTail = (UINT16)((Tail + 1u) % C->IoQDepth);
  NvmeMmioWrite32(C, NvmeSqTailDbOff(C, NVME_IO_QID), (UINT32)C->IoSqTail);

  Start = NetCloneGetTimeUs();
  for (;;)
  {
    NVME_CQ_ENTRY Cqe;
    CopyMem(&Cqe, (VOID *)&C->IoCq[C->IoCqHead], sizeof(Cqe));
    if (NvmeCqePhase(Cqe.StatusP) == C->IoCqPhase)
    {
      C->IoCqHead++;
      if (C->IoCqHead == C->IoQDepth)
      {
        C->IoCqHead = 0;
        C->IoCqPhase = (BOOLEAN)!C->IoCqPhase;
      }
      NvmeMmioWrite32(C, NvmeCqHeadDbOff(C, NVME_IO_QID), (UINT32)C->IoCqHead);
      Status = (NvmeCqeStatusCode(Cqe.StatusP) == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
      break;
    }

    if ((C->PollHook != NULL) && (C->PollHookCtx != NULL))
    {
      C->PollHook(C->PollHookCtx);
    }

    if ((NetCloneGetTimeUs() - Start) >= 5000000ull)
    {
      Status = EFI_TIMEOUT;
      break;
    }
  }

  return Status;
}

STATIC VOID FastNvmeClose(IN OUT FAST_NVME_CONTEXT *C)
{
  if (C == NULL)
  {
    return;
  }

  if (C->AsqPa != 0)
  {
    (VOID) gBS->FreePages(C->AsqPa, EFI_SIZE_TO_PAGES(C->AdminQDepth * sizeof(NVME_SQ_ENTRY)));
  }
  if (C->AcqPa != 0)
  {
    (VOID) gBS->FreePages(C->AcqPa, EFI_SIZE_TO_PAGES(C->AdminQDepth * sizeof(NVME_CQ_ENTRY)));
  }
  if (C->IoSqPa != 0)
  {
    (VOID) gBS->FreePages(C->IoSqPa, EFI_SIZE_TO_PAGES(C->IoQDepth * sizeof(NVME_SQ_ENTRY)));
  }
  if (C->IoCqPa != 0)
  {
    (VOID) gBS->FreePages(C->IoCqPa, EFI_SIZE_TO_PAGES(C->IoQDepth * sizeof(NVME_CQ_ENTRY)));
  }

  ZeroMem(C, sizeof(*C));
}

STATIC VOID NetCloneNvmePollHook(IN VOID *Ctx)
{
  NETCLONE_PUMP_CONTEXT *P;
  P = (NETCLONE_PUMP_CONTEXT *)Ctx;
  if (P != NULL)
  {
    NetClonePumpTimerHandler(NULL, P);
  }
}

STATIC EFI_STATUS NetCloneDiskWrite(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN UINT64 *InOutBytesWritten,
    IN VOID *Buffer,
    IN UINTN BufferSize)
{
  EFI_STATUS Status;
  UINTN BlockSize;
  UINT64 Lba;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (InOutBytesWritten == NULL) || (Buffer == NULL))
  {
    NC_LOG_ERR(NC_E_ASYNC_DISK_WRITE_FAIL, EFI_INVALID_PARAMETER, L"NetCloneDiskWrite: invalid parameter");
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || ((BufferSize % BlockSize) != 0))
  {
    NC_LOG_ERRF(NC_E_ASYNC_DISK_WRITE_FAIL, EFI_BAD_BUFFER_SIZE, L"NetCloneDiskWrite: bad buffer size=%u block=%u", (UINT32)BufferSize, (UINT32)BlockSize);
    return EFI_BAD_BUFFER_SIZE;
  }

  if (gFastNvmeReady)
  {
    if (gFastNvme.LbaSize != (UINT32)BlockSize)
    {
      NC_LOG_ERRF(NC_E_NVME_LBA_MISMATCH, EFI_BAD_BUFFER_SIZE, L"NVMe LBA mismatch nvme=%u block=%u", gFastNvme.LbaSize, (UINT32)BlockSize);
      return EFI_BAD_BUFFER_SIZE;
    }
    Lba = (*InOutBytesWritten) / (UINT64)BlockSize;
    Status = FastNvmeWrite(&gFastNvme, Lba, Buffer, (UINT64)BufferSize);
    if (!EFI_ERROR(Status))
    {
      *InOutBytesWritten += (UINT64)BufferSize;
    }
    else
    {
      NC_LOG_ERRF(NC_E_NVME_WRITE_FAIL, Status, L"FastNvmeWrite failed lba=%lu bytes=%u", Lba, (UINT32)BufferSize);
    }
    return Status;
  }

  return NetCloneWriteBlocks(BlockIo, InOutBytesWritten, Buffer, BufferSize);
}

STATIC EFI_STATUS NetCloneDiskFlush(IN EFI_BLOCK_IO_PROTOCOL *BlockIo)
{
  if (gFastNvmeReady)
  {
    EFI_STATUS Fs = FastNvmeFlush(&gFastNvme);
    if (EFI_ERROR(Fs))
    {
      NC_LOG_ERR(NC_E_NVME_FLUSH_FAIL, Fs, L"FastNvmeFlush failed");
    }
    return Fs;
  }
  if (BlockIo != NULL)
  {
    EFI_STATUS Fs = BlockIo->FlushBlocks(BlockIo);
    if (EFI_ERROR(Fs))
    {
      NC_LOG_ERR(NC_E_ASYNC_DISK_WRITE_FAIL, Fs, L"BlockIo FlushBlocks failed");
    }
    return Fs;
  }
  NC_LOG_ERR(NC_E_ASYNC_DISK_WRITE_FAIL, EFI_INVALID_PARAMETER, L"NetCloneDiskFlush: BlockIo NULL");
  return EFI_INVALID_PARAMETER;
}

/* A synchronous disk slice can span many frame times. One Poll may
 * deliver only one datagram. Service a ready burst before the next
 * slice, bounded by posted RX depth and by time, and stop at quiescence.
 * No packet, write, credit, or checksum is completed by this helper. */
STATIC UINT64 gNcSliceCalls,gNcSliceUs,gNcSliceMaxUs,gNcSlicePolls,gNcSliceReady;
STATIC VOID NcServiceAfterWrite(EFI_UDP4_PROTOCOL *Udp4)
{
  UINT64 Start=NetCloneGetTimeUs();
  UINTN I;
  for(I=0u;I<NETCLONE_RX_RING;I++)
  {
    EFI_STATUS Result=Udp4->Poll(Udp4);
    NcClientRxDrainAfterPoll(Udp4);
    gNcSlicePolls++;
    if(Result!=EFI_SUCCESS)break;
    gNcSliceReady++;
    if(gNcActiveRxPump==NULL || gNcActiveRxPump->FatalRearmError ||
       NetCloneGetTimeUs()-Start>=1000ull)break;
  }
}

STATIC EFI_STATUS NetCloneWriteBlocksSliced(
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN UINT64 *InOutBytesWritten,
    IN VOID *Buffer,
    IN UINTN BufferSize,
    IN EFI_UDP4_PROTOCOL *Udp4)
{
  EFI_STATUS Status;
  UINTN BlockSize;
  UINTN Slice;
  UINTN Offset;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) || (InOutBytesWritten == NULL) || (Buffer == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlockIo->Media->BlockSize;
  if ((BlockSize == 0) || ((BufferSize % BlockSize) != 0))
  {
    return EFI_BAD_BUFFER_SIZE;
  }

  Slice = (UINTN)NETCLONE_DISK_WRITE_SLICE_BYTES;
  if (Slice < BlockSize)
  {
    Slice = BlockSize;
  }
  Slice = (Slice / BlockSize) * BlockSize;

  Offset = 0;
  while (Offset < BufferSize)
  {
    UINTN ThisSize = BufferSize - Offset;
    if (ThisSize > Slice)
    {
      ThisSize = Slice;
    }

    {
      UINT64 Start=NetCloneGetTimeUs(),Elapsed;
      Status = NetCloneDiskWrite(BlockIo, InOutBytesWritten, (UINT8 *)Buffer + Offset, ThisSize);
      Elapsed=NetCloneGetTimeUs()-Start;
      gNcSliceCalls++;
      gNcSliceUs+=Elapsed;
      if(Elapsed>gNcSliceMaxUs)gNcSliceMaxUs=Elapsed;
    }
    if (EFI_ERROR(Status))
    {
      return Status;
    }
    Offset += ThisSize;

    if (Udp4 != NULL)
    {
      NcServiceAfterWrite(Udp4);
    }
  }

  return EFI_SUCCESS;
}

#include "NetCloneRxDiagnostics.h"
STATIC NC_RX_DIAGNOSTICS gNcRxDiag;
STATIC UINT32 gNetCloneClientNackRequests = 0u;
STATIC UINT32 gNetCloneClientNackSendFailures = 0u;

STATIC VOID NetCloneClientSendNack(IN EFI_UDP4_PROTOCOL *Udp4, IN UINT64 MissingSeq)
{
  EFI_IPv4_ADDRESS ServerIp;
  NETCLONE_NACK_MSG Msg;

  if (Udp4 == NULL)
  {
    return;
  }

  // Server mode uses a fixed IP by design.
  ZeroMem(&ServerIp, sizeof(ServerIp));
  ServerIp.Addr[0] = 192;
  ServerIp.Addr[1] = 168;
  ServerIp.Addr[2] = 10;
  ServerIp.Addr[3] = 1;

  Msg.MagicBe = SwapBytes32((UINT32)NETCLONE_NACK_MAGIC);
  Msg.SeqBe = SwapBytes64(MissingSeq);

  {
    EFI_STATUS Tx = NetCloneUdp4SendBlockingFrom(
        Udp4, (UINT16)NETCLONE_UDP_PORT, ServerIp,
        (UINT16)NETCLONE_CTRL_PORT, &Msg, sizeof(Msg));
    if (!EFI_ERROR(Tx))
    {
      gNetCloneClientNackRequests++;
      /* The real path uses NCNK only for single tail probes. */
      if(gNcRxDiag.StartUs)
      {
        gNcRxDiag.Probes++;
        NcRxDiagRequest(&gNcRxDiag,MissingSeq);
      }
    }
    else
    {
      gNetCloneClientNackSendFailures++;
      if (gNetCloneClientNackSendFailures == 1u ||
          gNetCloneClientNackSendFailures % 1000u == 0u)
        Print(L"NACK_TX_FAILURE status=%r total_failures=%u\n",
              Tx, gNetCloneClientNackSendFailures);
    }
  }
}

// The legacy client sent 8 NACKs immediately on observing any gap, often
// requesting packets already received out of order. With 50+ stations this
// creates a feedback implosion and can occupy more LAN bandwidth than data.
// Wait for normal reordering, then request ONLY missing sequences, rate-limited.
#include "NetCloneSelectiveRetry.h"
STATIC NC_SELECTIVE_RETRY gNcSelectiveRetry;
STATIC UINT32 gNcClientReorderSlots=8192u;
STATIC UINT64 gNetCloneNackGapSeq = ~(UINT64)0;
STATIC UINT32 gNetCloneNackStationKey=0u;
STATIC UINT64 gNetCloneNackGapFirstUs = 0;
STATIC UINT64 gNetCloneNackLastBurstUs = 0;
STATIC UINT32 gNcBatchRttUs=0u,gNcBatchAttempts=0u;
STATIC UINT64 gNcBatchRequestUs=0ull;
#define NETCLONE_NACK_BURST_GAP_US 50000ull
#define NETCLONE_NACK_BURST_MAX 12u

STATIC VOID NetCloneClientSendSelectiveNacks(
    IN EFI_UDP4_PROTOCOL *Udp4, IN UINT64 FirstMissing, IN UINT64 Highest,
    IN UINTN ReorderBase, IN CONST UINT64 *ReorderSeq,
    IN CONST BOOLEAN *ReorderValid, IN BOOLEAN BatchEnabled, IN UINT64 RecoveryHead)
{
  UINT64 NowUs;
  UINT64 Span;
  UINTN Offset;
  UINTN Requests = 0;

  if (Udp4 == NULL || ReorderSeq == NULL || ReorderValid == NULL ||
      Highest <= FirstMissing)
    return;
  NowUs = NetCloneGetTimeUs();
  if (gNetCloneNackGapSeq != FirstMissing)
  {
    if(BatchEnabled && gNcBatchAttempts==1u && FirstMissing>gNetCloneNackGapSeq &&
       gNcBatchRequestUs!=0ull && NowUs-gNcBatchRequestUs<=100000ull)
      gNcBatchRttUs=NcBatchRttUpdate(gNcBatchRttUs,(UINT32)(NowUs-gNcBatchRequestUs));
    gNcBatchAttempts=0u;gNcBatchRequestUs=0ull;
    gNetCloneNackGapSeq = FirstMissing;
    gNetCloneNackGapFirstUs = NowUs;
    return;
  }

  // Each receiver uses its own stable IPv4 key, spreading synchronized
  // multicast losses across a bounded <48ms gap-repair window. This never
  // changes sequence ordering, and does not discard NACKs.
  if (NowUs - gNetCloneNackGapFirstUs <
          (BatchEnabled?2000ull+(UINT64)(NcRepairJitterUs(gNetCloneNackStationKey,FirstMissing)%6000u):
           NcRepairFirstRequestAfterUs(gNetCloneNackStationKey,FirstMissing)) ||
      (gNetCloneNackLastBurstUs != 0 &&
       NowUs - gNetCloneNackLastBurstUs <
            (BatchEnabled?(UINT64)NcSelectiveFrameGapUs(&gNcSelectiveRetry,FirstMissing,
                  gNcBatchRttUs,gNcBatchAttempts)+(UINT64)(NcRepairJitterUs(gNetCloneNackStationKey,FirstMissing)%4000u):
             NC_REPAIR_RETX_INTERVAL_US+(UINT64)(NcRepairJitterUs(gNetCloneNackStationKey,FirstMissing)/4u))))
    return;

  if(BatchEnabled)
  {
    UINT8 Msg[NC_BATCH_BYTES];
    EFI_IPv4_ADDRESS ServerIp;
    NETCLONE_PUMP_CONTEXT *P=gNcActiveRxPump;
    EFI_TPL OldTpl;
    UINT32 Count;
    /* Ingress publishes tags after successfully retaining a DATA/ZERO
     * record. The worker may not have moved it to ReorderValid yet.
     * Snapshot at the pump's TPL and send only at application TPL. */
    OldTpl=gBS->RaiseTPL(TPL_CALLBACK);
    if(P!=NULL && (P->Udp4!=Udp4 || !P->IngressActive))P=NULL;
    Count=NcSelectiveBuild(&gNcSelectiveRetry,Msg,FirstMissing,Highest,RecoveryHead,
        (UINT32)ReorderBase,gNcClientReorderSlots,ReorderSeq,ReorderValid,
        P!=NULL?P->IngressTags:NULL,P!=NULL?P->IngressSlots:0u,
        P!=NULL?P->IngressFloor:FirstMissing,NowUs,gNcBatchRttUs);
    gBS->RestoreTPL(OldTpl);
    if(Count==0u)return;
    ZeroMem(&ServerIp,sizeof(ServerIp));
    ServerIp.Addr[0]=192;ServerIp.Addr[1]=168;ServerIp.Addr[2]=10;ServerIp.Addr[3]=1;
    if(!EFI_ERROR(NetCloneUdp4SendBlockingFrom(Udp4,NETCLONE_UDP_PORT,ServerIp,
                     NETCLONE_CTRL_PORT,Msg,sizeof(Msg))))
    {
      UINT32 Attempts=NcSelectiveSent(&gNcSelectiveRetry,Msg,NowUs);
      gNetCloneClientNackRequests+=Count;
      NcRxDiagBitmap(&gNcRxDiag,Msg);
      if(Attempts!=0u)
      {
        gNcBatchAttempts=Attempts;
        gNcBatchRequestUs=NowUs;
      }
    }
    else gNetCloneClientNackSendFailures++;
    gNetCloneNackLastBurstUs=NowUs;
    return;
  }
  Span = Highest - FirstMissing;
  if (Span > 64ull)
    Span = 64ull;
  for (Offset = 0; Offset < (UINTN)Span && Requests < NETCLONE_NACK_BURST_MAX; Offset++)
  {
    UINT64 Want = FirstMissing + (UINT64)Offset;
    UINTN Slot = (ReorderBase + Offset) & ((UINTN)gNcClientReorderSlots - 1u);
    if (!ReorderValid[Slot] || ReorderSeq[Slot] != Want)
    {
      NetCloneClientSendNack(Udp4, Want);
      Requests++;
    }
  }
  if (Requests != 0)
    gNetCloneNackLastBurstUs = NowUs;
}

STATIC EFI_STATUS NetCloneClientSendName(IN EFI_UDP4_PROTOCOL *Udp4)
{
  EFI_IPv4_ADDRESS ServerIp;
  UINT8 Frame[NC_PROV_FRAME_SIZE];
  if(!NcProvMakeFrame(Frame,gNcClientHostname))
    return EFI_INVALID_PARAMETER;
  ZeroMem(&ServerIp,sizeof(ServerIp));
  ServerIp.Addr[0]=192;ServerIp.Addr[1]=168;
  ServerIp.Addr[2]=10;ServerIp.Addr[3]=1;
  return NetCloneUdp4SendBlockingFrom(Udp4,(UINT16)NETCLONE_UDP_PORT,
          ServerIp,(UINT16)NETCLONE_READY_PORT,Frame,sizeof(Frame));
}
STATIC EFI_STATUS NetCloneClientSendReady(IN EFI_UDP4_PROTOCOL *Udp4)
{
  EFI_IPv4_ADDRESS ServerIp;
  UINT8 Msg[8];
  ZeroMem(&ServerIp, sizeof(ServerIp));
  ServerIp.Addr[0] = 192;
  ServerIp.Addr[1] = 168;
  ServerIp.Addr[2] = 10;
  ServerIp.Addr[3] = 1;
  NetCloneStoreU32Be(Msg, NETCLONE_READY_MAGIC);
  NetCloneStoreU32Be(Msg + 4, NETCLONE_READY_VERSION);
  return NetCloneUdp4SendBlockingFrom(Udp4, (UINT16)NETCLONE_UDP_PORT,
                                      ServerIp, (UINT16)NETCLONE_READY_PORT,
                                      Msg, sizeof(Msg));
}

// Backward-compatible v2 NCFB: v1's 24 bytes followed by
// u64 committed disk bytes and u32 durability flags. This is not a
// cryptographic image verification or a reboot authorization.
STATIC EFI_STATUS NetCloneClientSendFeedback(IN EFI_UDP4_PROTOCOL *Udp4,
    IN UINT64 ExpectedSeq, IN UINT32 UsedPct, IN UINT32 Nacks,
    IN UINT64 CommittedBytes, IN UINT32 ProgressFlags)
{
  EFI_IPv4_ADDRESS ServerIp;
  UINT8 Msg[NC_PROGRESS_V3_BYTES];
  ZeroMem(&ServerIp, sizeof(ServerIp));
  ServerIp.Addr[0] = 192;
  ServerIp.Addr[1] = 168;
  ServerIp.Addr[2] = 10;
  ServerIp.Addr[3] = 1;
  NetCloneStoreU32Be(Msg, NC_GOV_FEEDBACK_MAGIC);
  NetCloneStoreU32Be(Msg + 4, NC_PROGRESS_V3_VERSION);
  NetCloneStoreU64Be(Msg + 8, ExpectedSeq);
  NetCloneStoreU32Be(Msg + 16, UsedPct);
  NetCloneStoreU32Be(Msg + 20, Nacks);
  NetCloneStoreU64Be(Msg + 24, CommittedBytes);
  NetCloneStoreU32Be(Msg + 32, ProgressFlags);
  NetCloneStoreU32Be(Msg + 36, gNcClientReorderSlots);
  return NetCloneUdp4SendBlockingFrom(
      Udp4, (UINT16)NETCLONE_UDP_PORT, ServerIp,
      (UINT16)NETCLONE_CTRL_PORT, Msg, sizeof(Msg));
}


/* A BlockIo2 buffer must remain immutable and allocated until token complete.
 * The receiver can continue polling UDP into its RX tank and assembling
 * the next buffer while the previous BlockIo2 write is outstanding.
 *
 * When the second buffer fills before the first write completes, wait for
 * disk completion without consuming/reordering another packet: the current
 * sequence remains owned by its reorder slot. RX callbacks still progress.
 */
#define NC_ASYNC_DISK_WAIT_US 30000000ull

STATIC EFI_STATUS NetCloneAsyncDiskWaitForCommit(
    IN OUT NETCLONE_ASYNC_DISK *D,
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT UINT64 *Committed,
    IN OUT NETCLONE_BUFFER **Reserve,
    IN OUT NETCLONE_BUFFER **Held)
{
  EFI_STATUS S;
  UINT64 Begin;
  if (D == NULL || Committed == NULL || Reserve == NULL || Held == NULL)
    return EFI_INVALID_PARAMETER;
  Begin = NetCloneGetTimeUs();
  while (D->InFlight)
  {
    S = NetCloneAsyncDiskPollComplete(D, Udp4, Committed);
    if (S == EFI_NOT_READY)
    {
      if (NetCloneGetTimeUs() - Begin >= NC_ASYNC_DISK_WAIT_US)
      {
        /* BlockIo2 has no cancellation primitive. The firmware may still be
         * reading the DMA buffer, so freeing it or falling back to BlockIo
         * here is unsafe. Require a deliberate power cycle, not fake success. */
        Print(L"\nFATAL_BLOCKIO2_TIMEOUT: no completion after 30s.\n");
        Print(L"DMA buffer retained; power-cycle station (clone incomplete).\n");
        for (;;) gBS->Stall(1000000u);
      }
      gBS->Stall(100u);
      continue;
    }
    if (EFI_ERROR(S))
      return S;
  }
  if (*Held != NULL)
  {
    if (*Reserve != NULL)
      return EFI_COMPROMISED_DATA;
    *Reserve = *Held;
    *Held = NULL;
  }
  return EFI_SUCCESS;
}

/* One function owns all flush transitions, both DATA and v2 ZERO.
 * A successful submission increases scheduled bytes, not committed bytes.
 * The immutable write buffer remains held until the completion callback.
 * A full second buffer waits for the first completion with network polling;
 * it never discards a staged reorder packet on backpressure. */
STATIC EFI_STATUS NetCloneReceiveFlushBuffer(
    IN OUT NETCLONE_ASYNC_DISK *Async,
    IN EFI_BLOCK_IO_PROTOCOL *BlockIo,
    IN EFI_UDP4_PROTOCOL *Udp4,
    IN OUT NETCLONE_BUFFER **Fill,
    IN OUT NETCLONE_BUFFER **Spare,
    IN OUT NETCLONE_BUFFER **Reserve,
    IN OUT NETCLONE_BUFFER **Held,
    IN OUT UINTN *FillBytes,
    IN UINTN FlushBytes,
    IN OUT UINT64 *Scheduled,
    IN OUT UINT64 *Committed,
    IN UINT64 ExpectedSeq)
{
  EFI_STATUS S;
  UINTN Tail;
  if (Async == NULL || BlockIo == NULL || BlockIo->Media == NULL ||
      Fill == NULL || *Fill == NULL || Spare == NULL ||
      Reserve == NULL || Held == NULL || FillBytes == NULL ||
      Scheduled == NULL || Committed == NULL)
    return EFI_INVALID_PARAMETER;
  if (FlushBytes == 0u || FlushBytes > *FillBytes ||
      FlushBytes % BlockIo->Media->BlockSize != 0u ||
      FlushBytes > (*Fill)->Size)
    return EFI_BAD_BUFFER_SIZE;
  Tail = *FillBytes - FlushBytes;
  if (Async->BlockIo2 == NULL)
  {
    if (*Scheduled != *Committed)
      return EFI_COMPROMISED_DATA;
    S = NetCloneWriteBlocksSliced(BlockIo, Committed,
                                (*Fill)->Aligned, FlushBytes, Udp4);
    if (EFI_ERROR(S)) return S;
    *Scheduled = *Committed;
    if (Tail != 0u)
      CopyMem((*Fill)->Aligned, (UINT8 *)(*Fill)->Aligned + FlushBytes, Tail);
    *FillBytes = Tail;
    return EFI_SUCCESS;
  }
  if ((*Scheduled < *Committed) ||
      (*Scheduled - *Committed) != (Async->InFlight ? Async->InFlightBytes : 0ull))
    return EFI_COMPROMISED_DATA;
  if (Async->InFlight)
  {
    /* Advertise high pressure before waiting for disk; server AIMD should
     * slow down. Polling continues to deliver RX completion notifications. */
    (VOID)NetCloneClientSendFeedback(Udp4, ExpectedSeq, 95u,
                                   gNetCloneClientNackRequests, *Committed, 0u);
    S = NetCloneAsyncDiskWaitForCommit(Async, Udp4, Committed, Reserve, Held);
    if (EFI_ERROR(S)) return S;
  }
  if (*Held != NULL || *Spare == NULL || *Reserve == NULL ||
      *Scheduled != *Committed)
    return EFI_COMPROMISED_DATA;
  if (Tail > (*Spare)->Size)
    return EFI_BUFFER_TOO_SMALL;
  if (Tail != 0u)
    CopyMem((*Spare)->Aligned, (UINT8 *)(*Fill)->Aligned + FlushBytes, Tail);
  S = NetCloneAsyncDiskSubmit(Async, Udp4, *Scheduled,
                              (*Fill)->Aligned, FlushBytes);
  if (EFI_ERROR(S))
    return S; /* no sync fallback after a failed async submission */
  *Scheduled += FlushBytes;
  *Held = *Fill;
  *Fill = *Spare;
  *Spare = *Reserve;
  *Reserve = NULL;
  *FillBytes = Tail;
  if ((*Scheduled < *Committed) ||
      (*Scheduled - *Committed) != Async->InFlightBytes)
    return EFI_COMPROMISED_DATA;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS NetCloneRun(IN EFI_HANDLE DiskHandle, IN EFI_BLOCK_IO_PROTOCOL *BlockIo, IN EFI_UDP4_PROTOCOL *Udp4)
{
  EFI_STATUS Status;
  NETCLONE_BUFFER BufA;
  NETCLONE_BUFFER BufB;
  NETCLONE_BUFFER BufC;
  NETCLONE_BUFFER *NetBuf;
  NETCLONE_BUFFER *DiskBuf;
  NETCLONE_BUFFER *ExtraBuf;
  NETCLONE_BUFFER *WriteHoldBuf;
  UINTN DiskOffset;
  UINTN FlushThresholdBytes;
  UINT64 BytesWritten;
  UINT64 BytesScheduled;
  UINT64 DiskTotalBytes;
  UINT64 ExpectedImageBytes;
  UINT64 GrantedImageBytes;
  BOOLEAN WaitForSessionLogged;
  NC_SHA256_CONTEXT ReceivedSha;
  UINT8 ReceivedDigest[NC_SHA256_BYTES];
  UINT64 ExpectedSeq;
  NETCLONE_RX_SLOT *RxRing;
  UINTN RxRingCount;
  UINTN RxRingIndex;

  // Reordering window state (for real stream; protects against UDP reorder)
  UINT8 *ReorderPayload;
  UINT64 *ReorderSeq;
  UINT32 *ReorderSize;
  BOOLEAN *ReorderValid;
  UINTN ReorderBaseIndex;
  UINTN ReorderOccupied=0u;
  UINT64 HighestSeqSeen;
  UINT64 RecoveryHead=0ull,LastRecoveryScanUs=0ull;
  UINTN GapNoProgressCount;
  BOOLEAN StreamActive;
  BOOLEAN RealStreamStarted;
  BOOLEAN CalibrationSeen;
  UINT64 LastRealProgressUs;
  UINT64 LastRxDiagUs;
  UINT64 LastTailNackUs;
  UINT32 TailProbeCount;
  UINT64 ZeroRunCount;
  UINT64 LateCalibrationDropCount;
  BOOLEAN StaleRealStartLogged;
  UINT64 LastReadySentUs;
  UINT64 LastFeedbackSentUs;
  UINT64 LastPressureLogUs=0ull;
  NC_FEEDBACK_CLOCK Feedback;
  UINT64 WorkerPollCalls;
  UINT64 WorkerPollErrors;
  EFI_STATUS WorkerLastPoll;
  UINT32 ReadySendSuccesses;
  UINT32 ReadySendFailures;
  EFI_STATUS ReadySendLastStatus;

  // משתנים למצב כיול (Calibration Mode)
  UINT64 CalibTotal = 0;
  UINT64 CalibLoss = 0;

  // Reliability/NACK state
  UINT64 RxPacketCount = 0;
  UINT64 LastNackAtRx = 0;
  UINT64 LastNackSeq = (UINT64)(~0ULL);
  UINTN LastNackAtGap = 0;

  NETCLONE_ASYNC_DISK AsyncDisk;
  NETCLONE_TANK Tank;
  NETCLONE_PUMP_CONTEXT Pump;
  EFI_EVENT PumpEvent;
  BOOLEAN OverflowAborted;
  BOOLEAN RxSafeToFree;

  if ((DiskHandle == NULL) || (BlockIo == NULL) || (BlockIo->Media == NULL) || (Udp4 == NULL))
  {
    NC_LOG_ERR(NC_E_RUN_BAD_PARAMS, EFI_INVALID_PARAMETER, L"NetCloneRun: invalid parameter(s)");
    return EFI_INVALID_PARAMETER;
  }

  BytesWritten = 0;
  BytesScheduled = 0;
  DiskTotalBytes = (BlockIo->Media->LastBlock + 1) * (UINT64)BlockIo->Media->BlockSize;
  ExpectedSeq = 0;
  ExpectedImageBytes = 0ull;
  GrantedImageBytes = 0ull;
  WaitForSessionLogged = FALSE;
  NcSha256Init(&ReceivedSha);
  DiskOffset = 0;
  FlushThresholdBytes = 0;
  RxRing = NULL;
  RxRingCount = 0;
  RxRingIndex = 0;

  ZeroMem(&BufA, sizeof(BufA));
  ZeroMem(&BufB, sizeof(BufB));
  ZeroMem(&BufC, sizeof(BufC));
  NetBuf = NULL;
  DiskBuf = NULL;
  ExtraBuf = NULL;
  WriteHoldBuf = NULL;
  DiskOffset = 0;
  BytesWritten = 0;
  BytesScheduled = 0;
  ZeroMem(&AsyncDisk, sizeof(AsyncDisk));
  ReorderPayload = NULL;
  ReorderSeq = NULL;
  ReorderSize = NULL;
  ReorderValid = NULL;
  ReorderBaseIndex = 0;
  HighestSeqSeen = 0;
  GapNoProgressCount = 0;
  StreamActive = FALSE;
  RealStreamStarted = FALSE;
  CalibrationSeen = FALSE;
  LastRealProgressUs = 0;
  LastRxDiagUs = 0;
  LastTailNackUs = 0ull;
  TailProbeCount = 0u;
  ZeroRunCount = 0ull;
  LateCalibrationDropCount = 0ull;
  StaleRealStartLogged = FALSE;
  LastReadySentUs = 0;
  LastFeedbackSentUs = 0;
  gNetCloneClientNackRequests = 0u;
  gNetCloneClientNackSendFailures = 0u;
  ZeroMem(&gNcClientLiveMetrics,sizeof(gNcClientLiveMetrics));
  gNetCloneNackGapSeq = ~(UINT64)0;
  gNetCloneNackGapFirstUs = 0;
  gNetCloneNackStationKey=0u;
  {
    EFI_UDP4_CONFIG_DATA Station;
    if(!EFI_ERROR(Udp4->GetModeData(Udp4,&Station,NULL,NULL,NULL)))
      gNetCloneNackStationKey=((UINT32)Station.StationAddress.Addr[0]<<24) |
          ((UINT32)Station.StationAddress.Addr[1]<<16) |
          ((UINT32)Station.StationAddress.Addr[2]<<8) |
          (UINT32)Station.StationAddress.Addr[3];
  }
  if(gNetCloneNackStationKey==0u)
  {
    /* Some PXE UDP4 bindings leave StationAddress 0 even on an active
     * interface. Fall back to local monotonic phase and protocol handle;
     * only dephasing, never packet identity, depends on this seed. */
    gNetCloneNackStationKey=NcRepairMix32(
        (UINT32)NetCloneGetTimeUs() ^ (UINT32)(UINTN)Udp4);
    if(gNetCloneNackStationKey==0u)gNetCloneNackStationKey=1u;
  }
  Print(L"NACK_SCHEDULE station=%08x maxJitterUs=%u serviceBudgetUs=%lu\n",
      gNetCloneNackStationKey,NC_REPAIR_MAX_JITTER_US,NC_REPAIR_CTRL_BUDGET_US);
  gNetCloneNackLastBurstUs = 0;
  gNcBatchRttUs=gNcBatchAttempts=0u;gNcBatchRequestUs=0ull;
  ZeroMem(&gNcSelectiveRetry,sizeof(gNcSelectiveRetry));
  ZeroMem(&gNcRxDiag,sizeof(gNcRxDiag));
  gNcSliceCalls=gNcSliceUs=gNcSliceMaxUs=gNcSlicePolls=gNcSliceReady=0ull;
  WorkerPollCalls = 0;
  WorkerPollErrors = 0;
  WorkerLastPoll = EFI_NOT_READY;
  ReadySendSuccesses = 0u;
  ReadySendFailures = 0u;
  ReadySendLastStatus = EFI_NOT_READY;

  ZeroMem(&Tank, sizeof(Tank));
  ZeroMem(&Pump, sizeof(Pump));
  PumpEvent = NULL;
  OverflowAborted = FALSE;
  RxSafeToFree = FALSE;

  for(gNcClientReorderSlots=NETCLONE_RX_REORDER_WINDOW;gNcClientReorderSlots>=8192u;
      gNcClientReorderSlots/=2u)
  {
    ReorderPayload=AllocateZeroPool((UINTN)gNcClientReorderSlots*(UINTN)NETCLONE_MAX_PAYLOAD);
    ReorderSeq=AllocateZeroPool((UINTN)gNcClientReorderSlots*sizeof(UINT64));
    ReorderSize=AllocateZeroPool((UINTN)gNcClientReorderSlots*sizeof(UINT32));
    ReorderValid=AllocateZeroPool((UINTN)gNcClientReorderSlots*sizeof(BOOLEAN));
    if(ReorderPayload && ReorderSeq && ReorderSize && ReorderValid)break;
    if(ReorderPayload)FreePool(ReorderPayload);
    if(ReorderSeq)FreePool(ReorderSeq);
    if(ReorderSize)FreePool(ReorderSize);
    if(ReorderValid)FreePool(ReorderValid);
  }
  if(gNcClientReorderSlots<8192u)return EFI_OUT_OF_RESOURCES;
  NcFeedbackInit(&Feedback,gNcClientReorderSlots,gNetCloneNackStationKey);
  Print(L"REORDER_CAPACITY slots=%u bitmapBits=%u\n",gNcClientReorderSlots,NC_BATCH_BITS);
  // RX ring: post multiple outstanding Receive tokens to survive disk-write “blindness”.
  RxRing = AllocateZeroPool(sizeof(NETCLONE_RX_SLOT) * (UINTN)NETCLONE_RX_RING);
  if (RxRing == NULL)
  {
    FreePool(ReorderValid);
    FreePool(ReorderSize);
    FreePool(ReorderSeq);
    FreePool(ReorderPayload);
    return EFI_OUT_OF_RESOURCES;
  }

  for (RxRingIndex = 0; RxRingIndex < (UINTN)NETCLONE_RX_RING; RxRingIndex++)
  {
    NETCLONE_RX_SLOT *Slot = &RxRing[RxRingIndex];
    Slot->Event = NULL;
    ZeroMem(&Slot->Token, sizeof(Slot->Token));
    ZeroMem(&Slot->Ctx, sizeof(Slot->Ctx));
    Slot->Ctx.Done = FALSE;
    Slot->Ctx.Token = &Slot->Token;
    Slot->Ctx.Index=RxRingIndex;

    Status = gBS->CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NetCloneOnRxComplete, (VOID *)&Slot->Ctx, &Slot->Event);
    if (EFI_ERROR(Status))
    {
      break;
    }
    Slot->Token.Event = Slot->Event;
    Status = Udp4->Receive(Udp4, &Slot->Token);
    if (EFI_ERROR(Status))
    {
      break;
    }
    RxRingCount++;
  }

  if (EFI_ERROR(Status) || (RxRingCount == 0))
  {
    if (RxRing != NULL)
    {
      EFI_STATUS Quiesce=NetCloneRxRingQuiesce(Udp4,RxRing,RxRingCount);
      if(!EFI_ERROR(Quiesce))
      {
        /* Include the last created event even if its Receive failed. */
        for(RxRingIndex=0u;RxRingIndex<NETCLONE_RX_RING;RxRingIndex++)
          if(RxRing[RxRingIndex].Event!=NULL)
            gBS->CloseEvent(RxRing[RxRingIndex].Event);
        FreePool(RxRing);
      }
      else
        Print(L"RX_INIT_FAILURE_STORAGE_RETAINED=%r (no use-after-free)\n",Quiesce);
    }
    FreePool(ReorderValid);
    FreePool(ReorderSize);
    FreePool(ReorderSeq);
    FreePool(ReorderPayload);
    return EFI_DEVICE_ERROR;
  }

  // Start the high-priority RX Pump and allocate the huge Tank.
  Status = NetCloneInitPump(Udp4, (VOID *)RxRing, RxRingCount, &Tank, &Pump, &PumpEvent);
  if (EFI_ERROR(Status))
  {
    NC_LOG_ERR(NC_E_PUMP_INIT_FAIL, Status, L"NetCloneInitPump failed");
    goto ExitRun;
  }

  {
    UINT64 *Tags=AllocateZeroPool((UINTN)gNcClientReorderSlots*sizeof(UINT64));
    EFI_TPL OldTpl=gBS->RaiseTPL(TPL_CALLBACK);
    Pump.IngressTags=Tags;
    Pump.IngressSlots=Tags!=NULL?gNcClientReorderSlots:0u;
    gBS->RestoreTPL(OldTpl);
    Print(L"RX_INGRESS_DEDUP slots=%u\n",Pump.IngressSlots);
  }
  gNcActiveRxPump=&Pump;
  // Physical safety: firmware may own the NVMe controller. No controller
  // reset or PCI MMIO during standard restores. Use firmware BlockIo/BlockIo2.
  Print(L"STORAGE_POLICY=UEFI_BLOCK_IO direct_nvme_mmio=%u async_opt_in=%u\n",
        (UINT32)NETCLONE_ALLOW_DIRECT_NVME_MMIO,
        (UINT32)gNcAsyncRequested);
  // Experimental direct NVMe path is disabled in production builds.
  // If enabled in a controlled hardware test, bind it only to the selected disk.
  // This avoids accidentally writing to the wrong NVMe controller in multi-disk systems.
  gFastNvmeReady = FALSE;
  ZeroMem(&gFastNvme, sizeof(gFastNvme));
  {
    EFI_DEVICE_PATH_PROTOCOL *DiskDp;
    UINT32 NsId;
    EFI_PCI_IO_PROTOCOL *PciIo;
    EFI_STATUS Ns;

    DiskDp = DevicePathFromHandle(DiskHandle);
    NsId = 0;
    if (NETCLONE_ALLOW_DIRECT_NVME_MMIO != 0u &&
        (DiskDp != NULL) && NetCloneDevicePathGetNvmeNsId(DiskDp, &NsId))
    {
      PciIo = NetCloneFindPciIoForDevicePath(DiskDp);
      if (PciIo != NULL)
      {
        Ns = FastNvmeInitFromPciIo(PciIo, NsId, &gFastNvme);
        if (!EFI_ERROR(Ns) && (BlockIo != NULL) && (BlockIo->Media != NULL) && (gFastNvme.LbaSize == (UINT32)BlockIo->Media->BlockSize))
        {
          gFastNvme.PollHook = NetCloneNvmePollHook;
          gFastNvme.PollHookCtx = &Pump;
          gFastNvmeReady = TRUE;
          Print(L"[NVME] Fast path enabled (ns=%u, lba=%u)\n", gFastNvme.NsId, gFastNvme.LbaSize);
        }
        else
        {
          if (EFI_ERROR(Ns))
          {
            if (Ns == EFI_NOT_FOUND)
            {
              // Not fatal: just fall back to firmware BlockIo path.
              NC_LOG_ERRF(NC_E_NVME_NOT_FOUND, Ns, L"NVMe fast path unavailable for ns=%u (fallback to BlockIo)", NsId);
            }
            else
            {
              NC_LOG_ERRF(NC_E_NVME_BIND_FAIL, Ns, L"FastNvmeInitFromPciIo failed ns=%u", NsId);
            }
          }
          else if ((BlockIo != NULL) && (BlockIo->Media != NULL) && (gFastNvme.LbaSize != (UINT32)BlockIo->Media->BlockSize))
          {
            NC_LOG_ERRF(NC_E_NVME_LBA_MISMATCH, EFI_BAD_BUFFER_SIZE, L"NVMe bind LBA mismatch nvme=%u block=%u", gFastNvme.LbaSize, (UINT32)BlockIo->Media->BlockSize);
          }
          FastNvmeClose(&gFastNvme);
        }
      }
    }
  }

  {
    UINTN BufBytes = NETCLONE_BUF_MB * 1024u * 1024u;
    UINTN MinBytes = 4u * 1024u * 1024u;

    // Allocate 3 rotating buffers (network fill, disk write, spare). Fall back if needed.
    for (;;)
    {
      Status = NetCloneAllocAlignedPages(BufBytes, BlockIo->Media->IoAlign, &BufA);
      if (EFI_ERROR(Status))
      {
        if (BufBytes <= MinBytes)
        {
          goto ExitRun;
        }
        BufBytes >>= 1;
        continue;
      }

      Status = NetCloneAllocAlignedPages(BufBytes, BlockIo->Media->IoAlign, &BufB);
      if (EFI_ERROR(Status))
      {
        NetCloneFreeBuffer(&BufA);
        ZeroMem(&BufA, sizeof(BufA));
        if (BufBytes <= MinBytes)
        {
          goto ExitRun;
        }
        BufBytes >>= 1;
        continue;
      }

      Status = NetCloneAllocAlignedPages(BufBytes, BlockIo->Media->IoAlign, &BufC);
      if (EFI_ERROR(Status))
      {
        NetCloneFreeBuffer(&BufB);
        NetCloneFreeBuffer(&BufA);
        ZeroMem(&BufB, sizeof(BufB));
        ZeroMem(&BufA, sizeof(BufA));
        if (BufBytes <= MinBytes)
        {
          goto ExitRun;
        }
        BufBytes >>= 1;
        continue;
      }

      // Success.
      break;
    }
  }

  (VOID) NetCloneAsyncDiskInit(&AsyncDisk, DiskHandle, BlockIo);
  Print(L"BLOCKIO2_MODE=%s\n",
        AsyncDisk.BlockIo2 != NULL ? L"ACTIVE single-flight double-buffer" :
        (gNcAsyncRequested ? L"UNAVAILABLE fallback SYNC" : L"SYNC"));
  if (gFastNvmeReady)
  {
    AsyncDisk.BlockIo2 = NULL;
    AsyncDisk.InFlight = FALSE;
  }

  NetBuf = &BufA;
  DiskBuf = &BufB;
  ExtraBuf = &BufC;
  WriteHoldBuf = NULL;

  // Flush threshold: larger than 4MiB to reduce write-call overhead, but not so large
  // that we accumulate too much unwritten data.
  FlushThresholdBytes = NetBuf->Size / 2u;
  if (FlushThresholdBytes < (4u * 1024u * 1024u))
  {
    FlushThresholdBytes = (4u * 1024u * 1024u);
  }
  if (BlockIo->Media->BlockSize != 0)
  {
    FlushThresholdBytes = (FlushThresholdBytes / BlockIo->Media->BlockSize) * BlockIo->Media->BlockSize;
  }

  Print(L"Waiting for stream (Calibration Mode or Real Stream)...\n");
  LastRxDiagUs = NetCloneGetTimeUs();

  for (;;)
  {
    BOOLEAN DidWork = FALSE;
    UINT64 FeedbackNowUs;
    NETCLONE_TANK_REC_HDR TankHdr;
    UINT8 *TankPayload;

    // Every ten seconds without a stream, publish whether firmware Poll()
    // is processing UDP4 completions. This distinguishes NIC/IGMP problems
    // from receive-token or disk-writer failures without dumping packet data.
    if (!RealStreamStarted && NetCloneGetTimeUs() - LastRxDiagUs >= 10000000ull)
    {
      LastRxDiagUs = NetCloneGetTimeUs();
      Print(L"RX_DIAG workerPolls=%lu workerErr=%lu workerLast=%r completed=%lu framed=%lu worker=%lu overflow=%lu readyOK=%u readyFail=%u readyLast=%r\n",
            WorkerPollCalls, WorkerPollErrors, WorkerLastPoll,
            Pump.CompletedTokens, Pump.ValidDatagrams, RxPacketCount, Tank.CriticalOverflow,
            ReadySendSuccesses, ReadySendFailures, ReadySendLastStatus);
    }

    // Firmware must never wait forever for a missing EOF or missing data.
    if (RealStreamStarted &&
        (NetCloneGetTimeUs() - LastRealProgressUs > NETCLONE_REAL_STREAM_STALL_ABORT_US))
    {
      Status = EFI_TIMEOUT;
      NC_LOG_ERRF(NC_E_TANK_OVERFLOW_ABORT, Status,
           L"Real stream stalled 120s seq=%lu written=%lu expected=%lu (no success)",
           ExpectedSeq, BytesWritten, ExpectedImageBytes);
      goto ExitRun;
    }

    /* Head is exclusive, may arrive while the sender intentionally holds.
     * Re-evaluate gaps independently of packet arrivals. The existing
     * per-gap adaptive retry timer still owns actual request cadence. */
    if(RealStreamStarted && RecoveryHead>ExpectedSeq &&
       (LastRecoveryScanUs==0ull || NetCloneGetTimeUs()-LastRecoveryScanUs>=2000ull) &&
       (NetCloneTankUsedBytes(&Tank)==0ull ||
        NetCloneGetTimeUs()-LastRealProgressUs>=250000ull))
    {
      LastRecoveryScanUs=NetCloneGetTimeUs();
      NetCloneClientSendSelectiveNacks(Udp4,ExpectedSeq,
          NcRecoveryBoundHead(ExpectedSeq,RecoveryHead,gNcClientReorderSlots),
          ReorderBaseIndex,ReorderSeq,ReorderValid,TRUE,RecoveryHead);
    }
    /* A missing last packet (or EOF) cannot be detected by gap tracking,
     * because no higher sequence number arrives. Periodically ask for the
     * first not-yet-committed sequence; an unsent seq yields harmless cache
     * miss, while a lost datagram can be repaired. Strict 2s bound. */
    if (RealStreamStarted && ExpectedImageBytes != 0ull && RecoveryHead<=ExpectedSeq &&
        NetCloneGetTimeUs() - LastRealProgressUs >= NC_TAIL_NACK_AFTER_US &&
        !NcSelectiveProbeFresh(&gNcSelectiveRetry,ExpectedSeq,
                               NetCloneGetTimeUs(),NC_TAIL_NACK_INTERVAL_US) &&
        (LastTailNackUs == 0ull ||
         NetCloneGetTimeUs() - LastTailNackUs >= NC_TAIL_NACK_INTERVAL_US))
    {
      LastTailNackUs = NetCloneGetTimeUs();
      (VOID)NetCloneClientSendNack(Udp4, ExpectedSeq);
      TailProbeCount++;
      if ((TailProbeCount % 5u) == 1u)
        Print(L"STREAM_RECOVERY_PROBE seq=%lu written=%lu MiB expected=%lu MiB\n",
              ExpectedSeq, BytesWritten >> 20, ExpectedImageBytes >> 20);
    }

    // Hard safety: if the Pump had to drop anything due to Tank full, abort.
    if (!OverflowAborted && Tank.CriticalOverflow != 0)
    {
      OverflowAborted = TRUE;
      Status = EFI_BUFFER_TOO_SMALL;
      NC_LOG_ERRF(NC_E_TANK_OVERFLOW_ABORT, Status, L"RX Tank overflow drops=%lu (abort to prevent corruption)", (UINT64)Tank.CriticalOverflow);
      goto ExitRun;
    }

    // Retransmit receiver READY every second until real data arrives.
    // Never advertise before disk buffers and UDP4 receives are armed.
    if (!RealStreamStarted &&
        (LastReadySentUs == 0 || NetCloneGetTimeUs() - LastReadySentUs >= 1000000ull))
    {
      LastReadySentUs = NetCloneGetTimeUs();
      ReadySendLastStatus = NetCloneClientSendReady(Udp4);
      if(!EFI_ERROR(ReadySendLastStatus))
      {
        EFI_STATUS NameStatus=NetCloneClientSendName(Udp4);
        if(EFI_ERROR(NameStatus))
        {
          Print(L"PROVISION_NAME_TX_FAILED=%r\n",NameStatus);
          ReadySendLastStatus=NameStatus;
        }
      }
      if (EFI_ERROR(ReadySendLastStatus))
      {
        ReadySendFailures++;
        if (ReadySendFailures == 1u)
          Print(L"READY_TX_FAILURE first_status=%r server=192.168.10.1:9002\n", ReadySendLastStatus);
      }
      else
      {
        ReadySendSuccesses++;
        if (ReadySendSuccesses == 1u)
          Print(L"READY_TX_SUCCESS server=192.168.10.1:9002\n");
      }
    }

    /* A stationary receiver still reports every 50 ms. An advancing
     * receiver also refreshes replay/repair credit before it runs out.
     * Disk waits and post-flush receipts retain their independent paths. */
    FeedbackNowUs=RealStreamStarted?NetCloneGetTimeUs():0ull;
    if(RealStreamStarted)NcRxDiagWorker(&gNcRxDiag,FeedbackNowUs);
    if (RealStreamStarted &&
        (LastFeedbackSentUs == 0 ||
         FeedbackNowUs - LastFeedbackSentUs >= 50000ull ||
         NcFeedbackEarly(&Feedback,FeedbackNowUs-LastFeedbackSentUs,
                         ExpectedSeq,RecoveryHead)))
    {
      UINT64 TankBytes = (Tank.Capacity != 0) ? NetCloneTankUsedBytes(&Tank) : 0u;
      UINT32 TankPct = (Tank.Capacity != 0) ?
          (UINT32)((TankBytes * 100ull) / Tank.Capacity) : 0u;
      UINT32 DiskBufPct = 0u;
      UINT32 ReorderPct = 0u;
      UINT32 UsedPct = TankPct;
      if (NetBuf != NULL && NetBuf->Size != 0)
      {
        DiskBufPct=(UINT32)(((UINT64)DiskOffset * 100ull) / NetBuf->Size);
        /* On the smallest allocation the normal pre-flush fill cycle
         * spans 100% of one of two rotating buffers. Normalize only that
         * staging signal. Preserve actual tank, reorder and disk waits. */
        UsedPct=NcGovMax(UsedPct,NcGovStagePressure(DiskBufPct,NetBuf->Size,FlushThresholdBytes));
      }
      /* An in-flight BlockIo2 write is NORMAL asynchronous operation, not
       * evidence of pressure. Reporting a fabricated 65% on every 200ms
       * heartbeat triggers NcGovTune's >=60% mild congestion backoff
       * indefinitely, even while every receiver is healthy. Actual tank,
       * staging-buffer and reorder occupancy are measured above/below.
       * When disk completion genuinely blocks reception, the separate
       * NetCloneClientSendFeedback(...95u...) path still reports pressure. */
      /* Reorder backlog is resident RAM and must influence sender pacing,
       * not just the network Tank and current disk staging buffer. */
      {
        ReorderPct=(UINT32)(ReorderOccupied * 100u / gNcClientReorderSlots);
        UsedPct=NcGovMax(UsedPct,ReorderPct);
      }
      /* Return credit before console and GOP work. Account synchronous
       * UDP4 time separately from local printing or screen refresh. */
      {
        UINT64 Begin=NetCloneGetTimeUs();
        EFI_STATUS Tx=NetCloneClientSendFeedback(
            Udp4, ExpectedSeq, NcGovMin(UsedPct, 100u),
            gNetCloneClientNackRequests, BytesWritten, 0u);
        NcFeedbackResult(&Feedback,ExpectedSeq,NetCloneGetTimeUs()-Begin,
            !EFI_ERROR(Tx),LastFeedbackSentUs!=0ull &&
            FeedbackNowUs-LastFeedbackSentUs<50000ull);
        LastFeedbackSentUs=EFI_ERROR(Tx)?NetCloneGetTimeUs():Begin;
      }
      /* One physical 5s sample of the feedback *inputs*, independent of
       * the server's pacing model. No per-packet logging or disk writes. */
      {
        UINT64 Stamp=NetCloneGetTimeUs();
        if(LastPressureLogUs==0ull || Stamp-LastPressureLogUs>=5000000ull)
        {
          LastPressureLogUs=Stamp;
          Print(L"CLIENT_PRESSURE_5S actualUsedPct=%u tankPct=%u diskStagePct=%u reorderPct=%u blockIo2InFlight=%u committedMiB=%lu\n",
              NcGovMin(UsedPct,100u),TankPct,DiskBufPct,ReorderPct,
              (UINT32)AsyncDisk.InFlight,BytesWritten>>20);
          Print(L"CLIENT_FEEDBACK_5S sent=%lu early=%lu errors=%lu txUs=%lu peakUs=%lu normalStep=%u recoveryStep=%u\n",
              Feedback.DeliveredLocally,Feedback.Early,Feedback.Errors,Feedback.TotalUs,
              Feedback.PeakUs,Feedback.NormalStep,Feedback.RecoveryStep);
          Print(L"CLIENT_RX_SERVICE_5S appDrains=%lu completed=%lu maxBatch=%lu rearmErrors=%lu slots=%u\n",
              Pump.AppDrains,Pump.CompletedTokens,Pump.MaxCompletedPerDrain,Pump.ReceiveRearmErrors,(UINT32)RxRingCount);
          Print(L"CLIENT_RX_DEDUP_5S floor=%lu old=%lu duplicate=%lu\n",
                 Pump.IngressFloor,Pump.IngressOld,Pump.IngressDuplicates);
          Print(L"CLIENT_BITMAP_5S frames=%lu requested=%lu retries=%lu retainedSkips=%lu cooldownSkips=%lu first=%lu repeat=%lu maxRun=%lu workerGapUs=%lu drainGapUs=%lu\n",
                gNcSelectiveRetry.Frames,gNcSelectiveRetry.Requested,gNcSelectiveRetry.Repeated,
                gNcSelectiveRetry.RetainedSkips,gNcSelectiveRetry.CooldownSkips,
                gNcRxDiag.First,gNcRxDiag.Repeat,gNcRxDiag.MaxRun,
                gNcRxDiag.WorkerGapUs,Pump.DrainGapUs);
          Print(L"CLIENT_REPAIR_TIMING_5S gapRttUs=%u attempts=%u retryUs=%u diskMode=%s overflow=%lu\n",
              gNcBatchRttUs,gNcBatchAttempts,NcSelectiveFrameGapUs(&gNcSelectiveRetry,
                  ExpectedSeq,gNcBatchRttUs,gNcBatchAttempts),
              AsyncDisk.BlockIo2!=NULL?L"ASYNC":L"SYNC",(UINT64)Tank.CriticalOverflow);
        }
      }
      /* Both the console and graphics show live packet/repair counts, not
       * merely percentage of bytes committed. Sample disk rate over one
       * second to avoid claiming burst rate for individual write calls. */
      {
        UINT64 Stamp=NetCloneGetTimeUs();
        gNcClientLiveMetrics.DatagramCount=RxPacketCount;
        gNcClientLiveMetrics.OrderedSeq=ExpectedSeq;
        gNcClientLiveMetrics.ZeroRuns=ZeroRunCount;
        gNcClientLiveMetrics.DiskCommitted=BytesWritten;
        gNcClientLiveMetrics.NacksSent=gNetCloneClientNackRequests;
        gNcClientLiveMetrics.NackTxErrors=gNetCloneClientNackSendFailures;
        gNcClientLiveMetrics.RamUsedPct=NcGovMin(UsedPct,100u);
        if(gNcClientLiveMetrics.LastRateSampleUs==0ull)
        {
          gNcClientLiveMetrics.LastRateSampleUs=Stamp;
          gNcClientLiveMetrics.LastRateBytes=BytesWritten;
        }
        else if(Stamp-gNcClientLiveMetrics.LastRateSampleUs>=1000000ull)
        {
          UINT64 DeltaBytes=BytesWritten>=gNcClientLiveMetrics.LastRateBytes?
              BytesWritten-gNcClientLiveMetrics.LastRateBytes:0ull;
          UINT64 DeltaUs=Stamp-gNcClientLiveMetrics.LastRateSampleUs;
          UINT64 KiBps=((DeltaBytes/1024ull)*1000000ull)/DeltaUs;
          gNcClientLiveMetrics.DiskWriteKiBps=KiBps>0xFFFFFFFFull?
              0xFFFFFFFFu:(UINT32)KiBps;
          gNcClientLiveMetrics.LastRateSampleUs=Stamp;
          gNcClientLiveMetrics.LastRateBytes=BytesWritten;
          if(gNcGui.Enabled)
            NcGuiClientProgress("PXE DISK RESTORE",BytesWritten,
                                ExpectedImageBytes,TRUE,FALSE);
        }
      }
    }

    // Deliver pending IP/MNP network callbacks at application TPL.
    // The timer pump executes at TPL_NOTIFY, where lower-TPL RX completion
    // callbacks can be deferred; firmware-only Poll() there may starve them.
    // Poll here as well so callbacks become runnable before checking the Tank.
    WorkerLastPoll = Udp4->Poll(Udp4);
    NcClientRxDrainAfterPoll(Udp4);
    WorkerPollCalls++;
    if(Pump.FatalRearmError)
    {
      Status=EFI_DEVICE_ERROR;
      Print(L"RX_REARM_FATAL: receive token rearm failed; no success\n");
      goto ExitRun;
    }
    if (EFI_ERROR(WorkerLastPoll) && WorkerLastPoll != EFI_NOT_READY)
      WorkerPollErrors++;


    // If an async write completed, commit its bytes and free the write buffer.
    if (AsyncDisk.InFlight)
    {
      EFI_STATUS Ds = NetCloneAsyncDiskPollComplete(&AsyncDisk, Udp4, &BytesWritten);
      if (!EFI_ERROR(Ds))
      {
        if (WriteHoldBuf != NULL)
        {
          if (ExtraBuf == NULL)
          {
            ExtraBuf = WriteHoldBuf;
          }
          else
          {
            // Keep one spare buffer in DiskBuf; park the freed one as the extra.
            ExtraBuf = WriteHoldBuf;
          }
          WriteHoldBuf = NULL;
        }
      }
      else if (Ds != EFI_NOT_READY)
      {
        Status = Ds;
        NC_LOG_ERR(NC_E_ASYNC_DISK_WRITE_FAIL, Status, L"Disk async write failed");
        goto ExitRun;
      }
    }

    // Consume from the Tank (RAM ring) - no blocking operations in the Pump.
    if (!NetCloneTankTryPop(&Tank, &TankHdr, &TankPayload))
    {
      // No data available right now.
    }
    else
    {
      UINT32 DataSize = TankHdr.Size;
      UINT64 Seq = TankHdr.Seq;
      UINTN PayloadOffset = 0;

      DidWork = TRUE;
      RxPacketCount++;

      /* A grant is directed only to a member of the frozen READY cohort.
       * A station that enters PXE midstream cannot trust the active image. */
      if (DataSize == NC_STREAM_GRANT_MARKER)
      {
        if (!NcStreamValidExpandedBytes(Seq, DiskTotalBytes,
                                        BlockIo->Media->BlockSize) ||
            (RealStreamStarted && GrantedImageBytes != Seq))
        {
          Status = EFI_COMPROMISED_DATA;
          NetCloneTankConsumeCurrent(&Tank, &TankHdr);
          goto ExitRun;
        }
        if (!RealStreamStarted)
        {
          GrantedImageBytes = Seq;
          if (ExpectedImageBytes != Seq) ExpectedImageBytes = 0ull;
          WaitForSessionLogged = FALSE;
          Print(L"TRANSFER_GRANT_RECEIVED bytes=%lu (not authenticated)\n", Seq);
        }
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }

      // Exact image size is announced out of band before sequence zero.
      // The marker uses Seq as the length and never counts as disk data.
      if (DataSize == NC_STREAM_LENGTH_MARKER)
      {
        if (!NcStreamValidExpandedBytes(Seq, DiskTotalBytes, BlockIo->Media->BlockSize) ||
            (GrantedImageBytes != 0ull && GrantedImageBytes != Seq) ||
            ((GrantedImageBytes != 0ull || RealStreamStarted) &&
             ExpectedImageBytes != 0ull && ExpectedImageBytes != Seq))
        {
          Status = EFI_COMPROMISED_DATA;
          Print(L"STREAM_LENGTH_ANNOUNCE_INVALID bytes=%lu capacity=%lu\n",
                Seq, DiskTotalBytes);
          NetCloneTankConsumeCurrent(&Tank, &TankHdr);
          goto ExitRun;
        }
        if (ExpectedImageBytes == 0ull)
          Print(L"STREAM_EXPECTED_BYTES=%lu\n", Seq);
        ExpectedImageBytes = Seq;
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }

      /* Only an admitted, real transfer may consume a head hint.
       * Do not update data reorder state or the write ledger here. */
      if(DataSize==NC_STREAM_HEAD_MARKER)
      {
        if(RealStreamStarted && GrantedImageBytes!=0ull &&
           GrantedImageBytes==ExpectedImageBytes && Seq>RecoveryHead &&
           Seq>=ExpectedSeq && Seq-ExpectedSeq<=(UINT64)gNcClientReorderSlots)
        {
          RecoveryHead=Seq;
          if(Seq==ExpectedSeq)
            NcFeedbackAtHead(&Feedback,ExpectedSeq,gNetCloneNackStationKey);
        }
        NetCloneTankConsumeCurrent(&Tank,&TankHdr);
        continue;
      }

      // --- Calibration Mode ---
      if (DataSize == NETCLONE_CALIB_MAGIC_SIZE)
      {
        /* Late calibration frames and retransmissions may arrive long after
         * sequence zero of the real restore. Never use them to change the
         * real reorder window, disk offset or expected sequence. */
        if (!NcStreamAcceptCalibration(RealStreamStarted))
        {
          LateCalibrationDropCount++;
          if (LateCalibrationDropCount == 1ull)
            Print(L"STALE_CALIBRATION_IGNORED: real restore is active\n");
          NetCloneTankConsumeCurrent(&Tank, &TankHdr);
          continue;
        }
        StreamActive = TRUE;
        CalibrationSeen = TRUE;
        CalibTotal++;

        // Treat calibration as a "no-write" stream that still exercises NACK/gap behavior.
        // No payload is stored; we only track sequence ordering.
        {
          UINTN Mask = (UINTN)gNcClientReorderSlots - 1u;

          if (Seq < ExpectedSeq)
          {
            NetCloneTankConsumeCurrent(&Tank, &TankHdr);
            continue;
          }

          if (Seq - ExpectedSeq >= (UINT64)gNcClientReorderSlots)
          {
            if (Seq > HighestSeqSeen)
            {
              HighestSeqSeen = Seq;
            }
            GapNoProgressCount++;
            if ((LastNackSeq != ExpectedSeq) ||
                ((RxPacketCount - LastNackAtRx) >= (UINT64)NETCLONE_NACK_RESEND_INTERVAL_PKTS) ||
                ((GapNoProgressCount - LastNackAtGap) >= (UINTN)NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS))
            {
              NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq, HighestSeqSeen,
                                         ReorderBaseIndex, ReorderSeq, ReorderValid, RealStreamStarted, RecoveryHead);
              LastNackSeq = ExpectedSeq;
              LastNackAtRx = RxPacketCount;
              LastNackAtGap = GapNoProgressCount;
            }
            CalibLoss++;
            NetCloneTankConsumeCurrent(&Tank, &TankHdr);
            continue;
          }

          {
            UINTN WSlot = (ReorderBaseIndex + (UINTN)(Seq - ExpectedSeq)) & Mask;
            ReorderSeq[WSlot] = Seq;
            if(!ReorderValid[WSlot])ReorderOccupied++;
            ReorderValid[WSlot] = TRUE;
            if (Seq > HighestSeqSeen)
            {
              HighestSeqSeen = Seq;
            }
          }

          for (;;)
          {
            UINTN RSlot = ReorderBaseIndex & Mask;
            if (!ReorderValid[RSlot] || (ReorderSeq[RSlot] != ExpectedSeq))
            {
              if (HighestSeqSeen > ExpectedSeq)
              {
                GapNoProgressCount++;
                if ((LastNackSeq != ExpectedSeq) ||
                    ((RxPacketCount - LastNackAtRx) >= (UINT64)NETCLONE_NACK_RESEND_INTERVAL_PKTS) ||
                    ((GapNoProgressCount - LastNackAtGap) >= (UINTN)NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS))
                {
                  NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq, HighestSeqSeen,
                                         ReorderBaseIndex, ReorderSeq, ReorderValid, RealStreamStarted, RecoveryHead);
                  LastNackSeq = ExpectedSeq;
                  LastNackAtRx = RxPacketCount;
                  LastNackAtGap = GapNoProgressCount;
                }
                CalibLoss++;
              }
              break;
            }

            ReorderOccupied--;
            ReorderValid[RSlot] = FALSE;
            ExpectedSeq++;
            ReorderBaseIndex = (ReorderBaseIndex + 1u) & Mask;
          }

          NetCloneTankConsumeCurrent(&Tank, &TankHdr);
          continue;
        }
      }

      /* Ignore foreign in-progress multicast and keep READY heartbeats
       * alive for the next wave. No grant+matching length means NO write. */
      if (GrantedImageBytes == 0ull || ExpectedImageBytes == 0ull ||
          GrantedImageBytes != ExpectedImageBytes)
      {
        if (!WaitForSessionLogged)
        {
          Print(L"WAITING_FOR_TRANSFER_GRANT: current stream not admitted; disk untouched\n");
          WaitForSessionLogged = TRUE;
        }
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }

      /* A duplicate real Seq=0 MUST NOT reset a transfer already in progress.
       * Previously this could zero all ledgers on a delayed retransmission,
       * while leaving physical disk writes in place. */
      if (RealStreamStarted && Seq == 0ull && ExpectedSeq != 0ull &&
          !StaleRealStartLogged)
      {
        Print(L"STALE_REAL_START_IGNORED: seq=0 expected=%lu (no reset)\n", ExpectedSeq);
        StaleRealStartLogged = TRUE;
      }

      // Validate real framing before changing any packet-stream epoch.
      if (DataSize > NETCLONE_MAX_PAYLOAD && DataSize != NC_STREAM_ZERO_1M_MARKER)
      {
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }
      /* Seq0 can be lost: an early Seq1+ still starts the real epoch.
       * Keep it in the reorder window and NACK missing Seq0 normally. */
      if (NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStreamStarted))
      {
        /* Calibration performs no disk writes. A nonzero byte ledger or
         * pending BlockIo2 operation here means we would overwrite existing
         * data if we reset. Fail closed instead of trying to recover. */
        if (AsyncDisk.InFlight || BytesScheduled != 0ull || BytesWritten != 0ull ||
            DiskOffset != 0u || WriteHoldBuf != NULL)
        {
          Status = EFI_COMPROMISED_DATA;
          Print(L"REAL_EPOCH_RESET_REFUSED: disk state already active\n");
          NetCloneTankConsumeCurrent(&Tank, &TankHdr);
          goto ExitRun;
        }
        Print(L"\nREAL STREAM STARTED (calibration state discarded)\n");
        ExpectedSeq = 0;
        BytesWritten = 0;
        BytesScheduled = 0;
        DiskOffset = 0;
        ReorderBaseIndex = 0;
        HighestSeqSeen = 0;
        RecoveryHead=LastRecoveryScanUs=0ull;
        GapNoProgressCount = 0;
        LastNackAtRx = RxPacketCount;
        LastNackSeq = (UINT64)(~0ULL);
        LastNackAtGap = 0;
        StreamActive = TRUE;
        RealStreamStarted = FALSE;
        LastRealProgressUs = 0;
        NcSha256Init(&ReceivedSha);
        LastTailNackUs = 0ull;
        TailProbeCount = 0u;
        ZeroRunCount = 0ull;
        StaleRealStartLogged = FALSE;
        ZeroMem(ReorderValid, (UINTN)gNcClientReorderSlots * sizeof(BOOLEAN));
        ReorderOccupied=0u;
      }
      if (!StreamActive)
      {
        StreamActive = TRUE;
      }

      // --- Reorder window (real stream) ---
      if (!RealStreamStarted)
      {
        RealStreamStarted = TRUE;
        NcRxPublishFloor(&Pump,ExpectedSeq);
        LastRealProgressUs = NetCloneGetTimeUs();
        gNcRxDiag.StartUs=gNcRxDiag.LastWorkerUs=LastRealProgressUs;
      }
      PayloadOffset = NETCLONE_HEADER_SIZE;
      PayloadOffset = 0;
      if (Seq < ExpectedSeq)
      {
        // Old/duplicate packet; drop and consume.
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }

      if(Seq-ExpectedSeq>gNcRxDiag.MaxAhead)gNcRxDiag.MaxAhead=Seq-ExpectedSeq;
      if (Seq - ExpectedSeq >= (UINT64)gNcClientReorderSlots)
      {
        gNcRxDiag.OutOfWindow++;
        // We are receiving packets far ahead of the missing one. Do NOT resync forward (would corrupt disk).
        // Instead, request the missing packet via unicast NACK and ignore out-of-window packets.
        if (Seq > HighestSeqSeen)
        {
          HighestSeqSeen = Seq;
        }
        if ((LastNackSeq != ExpectedSeq) ||
            ((RxPacketCount - LastNackAtRx) >= (UINT64)NETCLONE_NACK_RESEND_INTERVAL_PKTS) ||
            ((GapNoProgressCount - LastNackAtGap) >= (UINTN)NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS))
        {
          NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq, HighestSeqSeen,
                                         ReorderBaseIndex, ReorderSeq, ReorderValid, RealStreamStarted, RecoveryHead);
          LastNackSeq = ExpectedSeq;
          LastNackAtRx = RxPacketCount;
          LastNackAtGap = GapNoProgressCount;
        }

        // Out-of-window packet ignored; consume the Tank record.
        NetCloneTankConsumeCurrent(&Tank, &TankHdr);
        continue;
      }

      {
        UINTN Mask = (UINTN)gNcClientReorderSlots - 1u;
        UINTN WSlot = (ReorderBaseIndex + (UINTN)(Seq - ExpectedSeq)) & Mask;
        if (DataSize != NC_STREAM_ZERO_1M_MARKER)
          CopyMem(ReorderPayload + (WSlot * (UINTN)NETCLONE_MAX_PAYLOAD),
                  TankPayload + PayloadOffset, DataSize);
        ReorderSeq[WSlot] = Seq;
        ReorderSize[WSlot] = DataSize;
        if(!ReorderValid[WSlot])ReorderOccupied++;
        if(ReorderOccupied>gNcRxDiag.ReorderPeak)gNcRxDiag.ReorderPeak=ReorderOccupied;
        ReorderValid[WSlot] = TRUE;
        if (Seq > HighestSeqSeen)
        {
          HighestSeqSeen = Seq;
        }
      }

      for (;;)
      {
        UINTN Mask = (UINTN)gNcClientReorderSlots - 1u;
        UINTN RSlot = ReorderBaseIndex & Mask;
        UINT32 ThisSize;
        UINT8 *ThisPayload;

        if (!ReorderValid[RSlot] || (ReorderSeq[RSlot] != ExpectedSeq))
        {
          if (HighestSeqSeen > ExpectedSeq &&
              (RecoveryHead<=ExpectedSeq || NetCloneTankUsedBytes(&Tank)==0ull ||
               NetCloneGetTimeUs()-LastRealProgressUs>=250000ull))
          {
            GapNoProgressCount++;
            if ((LastNackSeq != ExpectedSeq) ||
                ((RxPacketCount - LastNackAtRx) >= (UINT64)NETCLONE_NACK_RESEND_INTERVAL_PKTS) ||
                ((GapNoProgressCount - LastNackAtGap) >= (UINTN)NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS))
            {
              NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq, HighestSeqSeen,
                                         ReorderBaseIndex, ReorderSeq, ReorderValid, RealStreamStarted, RecoveryHead);
              LastNackSeq = ExpectedSeq;
              LastNackAtRx = RxPacketCount;
              LastNackAtGap = GapNoProgressCount;
            }
            // if (GapNoProgressCount == NETCLONE_RX_GAP_TIMEOUT_PKTS)
            // {
            //   //Print(L"\nMissing seq=%lu (highest seen=%lu). Waiting for retransmit...\n", ExpectedSeq, HighestSeqSeen);
            // }
            if (GapNoProgressCount > NETCLONE_RX_GAP_ABORT_PKTS)
            {
              // Status = EFI_TIMEOUT;
              // Print(L"\nPACKET GAP ABORT. Missing seq=%lu (highest seen=%lu).\n", ExpectedSeq, HighestSeqSeen);
              GapNoProgressCount = 0;
            }
          }
          break;
        }
        GapNoProgressCount = 0;

        NcRxPollCatchup(&Pump,ExpectedSeq,LastRealProgressUs);
        if(Pump.FatalRearmError || Tank.CriticalOverflow!=0ull)
        {
          Status=Pump.FatalRearmError?EFI_DEVICE_ERROR:EFI_BUFFER_TOO_SMALL;
          Print(L"RX_CATCHUP_ABORT rearmFatal=%u overflow=%lu\n",
                (UINT32)Pump.FatalRearmError,(UINT64)Tank.CriticalOverflow);
          goto ExitRun;
        }
        ThisSize = ReorderSize[RSlot];
        ThisPayload = ReorderPayload + (RSlot * (UINTN)NETCLONE_MAX_PAYLOAD);
        /* Keep the slot present until it is fully staged/committed.
         * Clearing it before async backpressure would lose its only copy. */

        if (ThisSize == 0)
        {
          // Receiving an EOF marker alone is NOT transfer completion.
          // Missing or truncated metadata is also a hard failure.
          if (!NcStreamEofHasExactLength(
                  ExpectedImageBytes, BytesScheduled, (UINT64)DiskOffset))
          {
            Status = EFI_COMPROMISED_DATA;
            Print(L"STREAM_LENGTH_MISMATCH expected=%lu scheduled=%lu pending=%u\n",
                  ExpectedImageBytes, BytesScheduled, (UINT32)DiskOffset);
            goto ExitRun;
          }
          /* All data are contiguous, but the last staged bytes may still
           * be in RAM. Publish only the receive frontier, no durable flag.
           * An unanswered final disk flush must still fail on the server. */
          if(RealStreamStarted)
          {
            EFI_STATUS Frontier=NetCloneClientSendFeedback(Udp4,ExpectedSeq,0u,
                gNetCloneClientNackRequests,BytesWritten,0u);
            if(EFI_ERROR(Frontier))
              Print(L"CLIENT_FRONTIER_SEND_ERROR=%r\n",Frontier);
          }
          Print(L"\nEnd of stream received.\n");
          Status = EFI_SUCCESS;
          goto ExitRun;
        }


        /* v2 wire acceleration: one sequenced 12-byte marker expands into a
         * physical 1 MiB zero write. It remains replayable by normal NACK.
         * No TRIM/discard shortcut: actual zeros are written to target.
         * Firmware BlockIo sync path is deliberate until async resume is safe. */
        if (ThisSize == NC_STREAM_ZERO_1M_MARKER)
        {
          UINT64 RemainingZero = NC_STREAM_ZERO_1M_BYTES;
          UINTN SectorBytes = BlockIo->Media->BlockSize;
          if (ZeroRunCount == 0ull)
            Print(L"RECEIVER_ZERO_RUN_V2 first sequenced extent=1 MiB\n");
          if (SectorBytes == 0u ||
              !NcStreamZeroRunFits(ExpectedImageBytes,
                                   BytesScheduled, (UINT64)DiskOffset) ||
              (BytesScheduled > DiskTotalBytes ||
               DiskOffset > DiskTotalBytes - BytesScheduled ||
               RemainingZero > DiskTotalBytes - BytesScheduled - DiskOffset))
          {
            Status = EFI_COMPROMISED_DATA;
            Print(L"ZERO_RUN_INVALID expected=%lu committed=%lu pending=%u\n",
                  ExpectedImageBytes, BytesScheduled, (UINT32)DiskOffset);
            goto ExitRun;
          }
          while (RemainingZero != 0ull)
          {
            UINTN Room = NetBuf->Size - DiskOffset;
            UINTN Take;
            UINTN FlushSize;
            if (Room == 0u)
            {
              if (NetBuf->Size % SectorBytes != 0u)
              {
                Status = EFI_BAD_BUFFER_SIZE;
                goto ExitRun;
              }
              Status = NetCloneReceiveFlushBuffer(
                  &AsyncDisk, BlockIo, Udp4, &NetBuf, &DiskBuf, &ExtraBuf,
                  &WriteHoldBuf, &DiskOffset, NetBuf->Size, &BytesScheduled,
                  &BytesWritten, ExpectedSeq);
              if (EFI_ERROR(Status)) goto ExitRun;
              Room = NetBuf->Size;
            }
            Take = RemainingZero < (UINT64)Room ? (UINTN)RemainingZero : Room;
            ZeroMem((UINT8 *)NetBuf->Aligned + DiskOffset, Take);
            if (NcVerifyEnabled(gNcVerification))
              NcSha256Update(&ReceivedSha, (UINT8 *)NetBuf->Aligned + DiskOffset, Take);
            DiskOffset += Take;
            RemainingZero -= Take;
            FlushSize = (DiskOffset / SectorBytes) * SectorBytes;
            if (FlushSize < FlushThresholdBytes)
              continue;
            Status = NetCloneReceiveFlushBuffer(
                &AsyncDisk, BlockIo, Udp4, &NetBuf, &DiskBuf, &ExtraBuf,
                &WriteHoldBuf, &DiskOffset, FlushSize, &BytesScheduled,
                &BytesWritten, ExpectedSeq);
            if (EFI_ERROR(Status)) goto ExitRun;
          }
          ZeroRunCount++;
          ReorderOccupied--;
            ReorderValid[RSlot] = FALSE;
          ExpectedSeq++;
          LastRealProgressUs = NetCloneGetTimeUs();
          ReorderBaseIndex = (ReorderBaseIndex + 1u) & Mask;
          continue;
        }

        if (BlockIo->Media->BlockSize == 0)
        {
          Status = EFI_BAD_BUFFER_SIZE;
          Print(L"Invalid disk BlockSize=0\n");
          goto ExitRun;
        }
        if ((BytesScheduled + (UINT64)DiskOffset + (UINT64)ThisSize) > DiskTotalBytes)
        {
          Status = EFI_VOLUME_FULL;
          Print(L"Incoming stream exceeds disk size. written=%lu pending=%u data=%u disk=%lu\n",
                BytesScheduled, (UINT32)DiskOffset, ThisSize, DiskTotalBytes);
          goto ExitRun;
        }

        if (DiskOffset + (UINTN)ThisSize > NetBuf->Size)
        {
          UINTN BlockSize = BlockIo->Media->BlockSize;
          UINTN FlushSize = (DiskOffset / BlockSize) * BlockSize;
          if (FlushSize == 0u)
          {
            Status = EFI_BAD_BUFFER_SIZE;
            goto ExitRun;
          }
          Status = NetCloneReceiveFlushBuffer(
                &AsyncDisk, BlockIo, Udp4, &NetBuf, &DiskBuf, &ExtraBuf,
                &WriteHoldBuf, &DiskOffset, FlushSize, &BytesScheduled,
                &BytesWritten, ExpectedSeq);
          if (EFI_ERROR(Status)) goto ExitRun;
        }

        CopyMem((UINT8 *)NetBuf->Aligned + DiskOffset, ThisPayload, ThisSize);
        DiskOffset += (UINTN)ThisSize;

        {
          UINTN BlockSize = BlockIo->Media->BlockSize;
          UINTN FlushSize = (DiskOffset / BlockSize) * BlockSize;
          if (FlushSize >= FlushThresholdBytes)
          {
            Status = NetCloneReceiveFlushBuffer(
                  &AsyncDisk, BlockIo, Udp4, &NetBuf, &DiskBuf, &ExtraBuf,
                  &WriteHoldBuf, &DiskOffset, FlushSize, &BytesScheduled,
                  &BytesWritten, ExpectedSeq);
            if (EFI_ERROR(Status)) goto ExitRun;
            Print(L"\rWritten %lu MiB (scheduled=%lu MiB)   ",
                  BytesWritten >> 20, BytesScheduled >> 20);
            NcGuiClientProgress("PXE DISK RESTORE",BytesWritten,
                                ExpectedImageBytes,TRUE,FALSE);
          }
        }

        if (NcVerifyEnabled(gNcVerification))
          NcSha256Update(&ReceivedSha, ThisPayload, ThisSize);
        ReorderOccupied--;
            ReorderValid[RSlot] = FALSE;
        ExpectedSeq++;
        LastRealProgressUs = NetCloneGetTimeUs();
        ReorderBaseIndex = (ReorderBaseIndex + 1u) & Mask;
      }

      if(Pump.IngressFloor!=ExpectedSeq)NcRxPublishFloor(&Pump,ExpectedSeq);
      // Consume the Tank record only after we've copied it into the reorder window.
      NetCloneTankConsumeCurrent(&Tank, &TankHdr);
    }

    if (!DidWork)
    {
      // If the stream is active but we are stalled behind a gap, keep resending NACKs even when
      // no packets arrive (otherwise we can appear to "freeze" if the network goes quiet).
      if (StreamActive && (HighestSeqSeen > ExpectedSeq))
      {
        GapNoProgressCount++;
        if ((LastNackSeq != ExpectedSeq) ||
            ((GapNoProgressCount - LastNackAtGap) >= (UINTN)NETCLONE_NACK_RESEND_INTERVAL_GAPLOOPS))
        {
          NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq, HighestSeqSeen,
                                         ReorderBaseIndex, ReorderSeq, ReorderValid, RealStreamStarted, RecoveryHead);
          LastNackSeq = ExpectedSeq;
          LastNackAtGap = GapNoProgressCount;
        }
        // if (GapNoProgressCount == NETCLONE_RX_GAP_TIMEOUT_PKTS)
        // {
        //   //Print(L"\nMissing seq=%lu (highest seen=%lu). Waiting for retransmit...\n", ExpectedSeq, HighestSeqSeen);
        // }
        if (GapNoProgressCount > NETCLONE_RX_GAP_ABORT_PKTS)
        {
          // Status = EFI_TIMEOUT;
          // Print(L"\nPACKET GAP ABORT. Missing seq=%lu (highest seen=%lu).\n", ExpectedSeq, HighestSeqSeen);
          GapNoProgressCount = 0;
        }
      }
      /* A timer or callback can run while the worker checks the gap.
       * Preserve idle backoff when there is no ready receive work. */
      if(RealStreamStarted && (gNcRxWake || NetCloneTankUsedBytes(&Tank)!=0ull))
        Pump.IdleWakeups++;
      else
        gBS->Stall(100);
    }
  }

ExitRun:
  /* Keep network pump/Tank memory alive while waiting for a disk completion:
   * WaitForCommit polls UDP4, which can still invoke receive callbacks.
   * In particular, don't free the Tank before UDP4 callbacks are quiesced. */
  if (AsyncDisk.InFlight)
  {
    EFI_STATUS Ds = NetCloneAsyncDiskWaitForCommit(
        &AsyncDisk, Udp4, &BytesWritten, &ExtraBuf, &WriteHoldBuf);
    if (EFI_ERROR(Ds))
    {
      Print(L"Disk async completion FAILED: %r\n", Ds);
      Status = Ds;
    }
  }
  gNcActiveRxPump=NULL;
  if(Pump.FatalRearmError && !EFI_ERROR(Status))Status=EFI_DEVICE_ERROR;
  if (PumpEvent != NULL)
  {
    (VOID) gBS->SetTimer(PumpEvent, TimerCancel, 0);
    gBS->CloseEvent(PumpEvent);
    PumpEvent = NULL;
  }
  if(Pump.IngressTags!=NULL)
  {
    FreePool(Pump.IngressTags);
    Pump.IngressTags=NULL;
  }
  /* The timer no longer reposts packets. Explicitly cancel outstanding
   * UDP4 RX before destroying event callbacks, ring storage, or RAM tank. */
  if(RxRing!=NULL)
  {
    EFI_STATUS RxStop=NetCloneRxRingQuiesce(Udp4,RxRing,RxRingCount);
    RxSafeToFree=!EFI_ERROR(RxStop);
    if(EFI_ERROR(RxStop)) Status=RxStop;
  }
  else RxSafeToFree=TRUE;
  if (RxSafeToFree && Tank.AllocBase != 0 && Tank.AllocPages != 0)
  {
    (VOID) gBS->FreePages(Tank.AllocBase, Tank.AllocPages);
    ZeroMem(&Tank, sizeof(Tank));
  }

  /* Includes short jobs that end before a second 5 s sample. Counts
   * successful local request submissions, not proven packet losses. */
  if(RealStreamStarted)
  {
    Print(L"CLIENT_SYNC_SLICES calls=%lu writeUs=%lu peakUs=%lu polls=%lu ready=%lu\n",
          gNcSliceCalls,gNcSliceUs,gNcSliceMaxUs,gNcSlicePolls,gNcSliceReady);
    Print(L"CLIENT_REQUEST_RESULT frames=%lu bitmapBits=%lu probes=%lu first=%lu repeat=%lu firstSeq=%lu newRuns=%lu maxRun=%lu maxRunStart=%lu lastRepeat=%lu mostRepeated=%lu maxRepeats=%lu\n",
          gNcSelectiveRetry.Frames,gNcSelectiveRetry.Requested,gNcRxDiag.Probes,
          gNcRxDiag.First,gNcRxDiag.Repeat,gNcRxDiag.FirstSeq,gNcRxDiag.NewRuns,
          gNcRxDiag.MaxRun,gNcRxDiag.MaxRunStart,gNcRxDiag.LastRepeat,
          gNcRxDiag.MostRepeated,gNcRxDiag.MaxRepeats);
    Print(L"CLIENT_RX_RESULT elapsedUs=%lu ordered=%lu aheadMax=%lu reorderPeak=%lu outside=%lu workerGapUs=%lu appDrains=%lu drainGapUs=%lu tokens=%lu maxBatch=%lu tankPeakBytes=%lu old=%lu duplicate=%lu rearmErrors=%lu\n",
          NetCloneGetTimeUs()-gNcRxDiag.StartUs,ExpectedSeq,gNcRxDiag.MaxAhead,
          gNcRxDiag.ReorderPeak,gNcRxDiag.OutOfWindow,gNcRxDiag.WorkerGapUs,
          Pump.ActiveDrains,Pump.DrainGapUs,Pump.ActiveTokens,Pump.ActivePeak,
          Pump.ActiveTankPeak,Pump.IngressOld,Pump.IngressDuplicates,Pump.ReceiveRearmErrors);
  }
  // Never hide a scheduled-versus-committed discrepancy.
  if (!EFI_ERROR(Status) && BytesScheduled != BytesWritten)
  {
    Status = EFI_COMPROMISED_DATA;
    Print(L"ASYNC_COMMIT_LEDGER_MISMATCH scheduled=%lu committed=%lu\n",
          BytesScheduled, BytesWritten);
  }

  if(RealStreamStarted)
    Print(L"CLIENT_WAKE_RESULT wakeDrains=%lu singleDrains=%lu catchupPolls=%lu idleWakeups=%lu\n",
          Pump.WakeDrains,Pump.SingleDrains,Pump.CatchupPolls,Pump.IdleWakeups);
  // Flush final buffer: write full blocks, then pad tail (if any) to a block.
  if (!EFI_ERROR(Status) && (DiskOffset != 0))
  {
    UINTN BlockSize = BlockIo->Media->BlockSize;
    UINTN FlushSize = (DiskOffset / BlockSize) * BlockSize;
    UINTN TailBytes = DiskOffset - FlushSize;

    if (FlushSize != 0)
    {
      EFI_STATUS FlushStatus;
      FlushStatus = NetCloneDiskWrite(BlockIo, &BytesWritten, NetBuf->Aligned, FlushSize);
      if (EFI_ERROR(FlushStatus))
      {
        Print(L"Final flush write failed: %r\n", FlushStatus);
        Status = FlushStatus;
      }
      else
      {
        BytesScheduled = BytesWritten;
      }
    }

    if (!EFI_ERROR(Status) && (TailBytes != 0))
    {
      // Pad tail with zeros and write one final block.
      if ((BytesWritten + BlockSize) <= DiskTotalBytes)
      {
        EFI_STATUS TailStatus;
        ZeroMem((UINT8 *)NetBuf->Aligned + FlushSize + TailBytes, BlockSize - TailBytes);
        TailStatus = NetCloneDiskWrite(BlockIo, &BytesWritten, (UINT8 *)NetBuf->Aligned + FlushSize, BlockSize);
        if (EFI_ERROR(TailStatus))
        {
          Print(L"Final tail write failed: %r\n", TailStatus);
          Status = TailStatus;
        }
      }
      else
      {
        Status = EFI_VOLUME_FULL;
        Print(L"Tail write would exceed disk size.\n");
      }
    }
  }

  if (!EFI_ERROR(Status) &&
      !NcStreamDiskHasExactLength(ExpectedImageBytes, BytesWritten))
  {
    Status = EFI_COMPROMISED_DATA;
    Print(L"STREAM_COMMITTED_BYTES_MISMATCH expected=%lu written=%lu; no reboot.\n",
          ExpectedImageBytes, BytesWritten);
  }

  if (!EFI_ERROR(Status))
  {
    // Flush failure is an incomplete clone, never a successful deployment.
    // Automatic reboot must remain disabled until a future manifest/sha256
    // verification and per-client completion acknowledgement is certified.
    EFI_STATUS FlushStatus = NetCloneDiskFlush(BlockIo);
    if (EFI_ERROR(FlushStatus))
    {
      Status = FlushStatus;
      Print(L"FINAL DISK FLUSH FAILED: %r; restore incomplete, no reboot.\n", Status);
    }
    else
    {
      /* Disk durability acknowledgement belongs immediately after
       * FlushBlocks, not after an optional multi-hundred-GB SHA read-back.
       * Report only FLUSHED (NOT cryptographically verified), repeated
       * to survive a lost single feedback packet after EOF. */
      {
        UINTN Repeat;
        for (Repeat = 0u; Repeat < 8u; Repeat++)
        {
          EFI_STATUS Receipt = NetCloneClientSendFeedback(
               Udp4, ExpectedSeq, 0u, gNetCloneClientNackRequests,
               BytesWritten, NC_PROGRESS_FLUSHED);
          if (EFI_ERROR(Receipt))
            Print(L"CLIENT_FLUSH_RECEIPT_SEND_ERROR=%r\n", Receipt);
          if (Repeat < 7u)
          {
            (VOID)Udp4->Poll(Udp4);
            gBS->Stall(100000u);
          }
        }
        Print(L"DISK_FLUSHED bytes=%lu (SHA verification independent)\n", BytesWritten);
        Print(L"LOCAL_FLUSH_ONLY: server receipt is one-way UDP; no server acknowledgement was confirmed\n");
      }
      if (NcVerifyEnabled(gNcVerification))
      {
        if (ReceivedSha.TotalBytes != ExpectedImageBytes)
        {
          Status = EFI_COMPROMISED_DATA;
          Print(L"NETWORK_RECEIVED_HASH_SIZE_MISMATCH: no success\n");
        }
        else
        {
          NcSha256Final(&ReceivedSha, ReceivedDigest);
          Print(L"NETWORK_TARGET_READBACK: read-only physical disk SHA256...\n");
          Status = NetCloneVerifyDiskReadback(BlockIo, ExpectedImageBytes, ReceivedDigest);
          if (!EFI_ERROR(Status))
            Print(L"NETWORK_READBACK_MATCH_RECEIVED_BYTES (sender NOT authenticated)\n");
        }
      }
      if (!EFI_ERROR(Status))
      {
        Print(L"\nCLONING COMPLETE. Total written: %lu MiB; VERIFY=%s\n",
              BytesWritten / (1024ull * 1024ull),
              NcVerifyEnabled(gNcVerification) ?
                L"RECEIVED_BYTES_READBACK" : L"FAST_NO_SHA");
        Print(L"LOCAL_COMPLETE_ONLY: server ACK unconfirmed, Windows bootability not tested\n");
      }
    }
  }

  NetCloneAsyncDiskClose(&AsyncDisk);
  NetCloneFreeBuffer(&BufA);
  NetCloneFreeBuffer(&BufB);
  NetCloneFreeBuffer(&BufC);
  if (gFastNvmeReady)
  {
    FastNvmeClose(&gFastNvme);
    gFastNvmeReady = FALSE;
  }
  if (RxRing != NULL && RxSafeToFree)
  {
    UINTN I;
    for (I = 0; I < NETCLONE_RX_RING; I++)
    {
      if (RxRing[I].Event != NULL)
        gBS->CloseEvent(RxRing[I].Event);
    }
    FreePool(RxRing);
  }
  else if(RxRing != NULL)
    Print(L"RX_TEARDOWN_LIFETIME_RETAINED: firmware owns pending token(s)\n");
  if (ReorderValid != NULL)
    FreePool(ReorderValid);
  if (ReorderSize != NULL)
    FreePool(ReorderSize);
  if (ReorderSeq != NULL)
    FreePool(ReorderSeq);
  if (ReorderPayload != NULL)
    FreePool(ReorderPayload);
  return Status;
}


/* Read-only diagnostic, separate from copy completion and OS boot proof. */

/* This is a comparative fingerprint, not full-disk content validation. */
STATIC VOID NcFPrintHex(CONST UINT8 Digest[32], CHAR8 Out[65])
{
  STATIC CONST CHAR8 Hex[]="0123456789abcdef";
  UINTN I;
  for(I=0u;I<32u;I++)
  {
    Out[I*2u]=Hex[Digest[I]>>4u];
    Out[I*2u+1u]=Hex[Digest[I]&15u];
  }
  Out[64]='\0';
}
STATIC VOID NcFShowEvidence(CONST NC_BOOT_FORENSIC_REPORT *F,
                             NC_GUI_FLOW_ITEM *Items)
{
  CHAR8 Head[65],Tail[65],Bcd[65],Boot[65],Fallback[65];
  UINTN I;
  ZeroMem(Head,sizeof(Head));ZeroMem(Tail,sizeof(Tail));
  ZeroMem(Bcd,sizeof(Bcd));ZeroMem(Boot,sizeof(Boot));
  ZeroMem(Fallback,sizeof(Fallback));
  Print(L"BOOT_FORENSIC_V2 status=%r capacityBlocks=%lu sectorBytes=%u\n",
        F->Status,F->LastBlock+1ull,F->BlockBytes);
  Print(L"BOOT_FORENSIC_GPT primary=%u backup=%u primaryAlternate=%lu "
        L"backupAlternate=%lu primaryTableLba=%lu backupTableLba=%lu "
        L"primaryTableCrc=%08x backupTableCrc=%08x "
        L"primaryCount=%u backupCount=%u primaryEntrySize=%u backupEntrySize=%u\n",
        F->PrimaryHeaderValid,F->BackupHeaderValid,
        F->PrimaryAlternateLba,F->BackupAlternateLba,
        F->PrimaryTableLba,F->BackupTableLba,
        F->PrimaryTableCrc,F->BackupTableCrc,
        F->PrimaryEntryCount,F->BackupEntryCount,
        F->PrimaryEntrySize,F->BackupEntrySize);
  if(F->HeadHasSha256)
  {
    NcFPrintHex(F->HeadSha256,Head);
    Print(L"BOOT_FORENSIC_RAW_FIRST_1M_SHA256=%a\n",Head);
  }
  if(F->TailHasSha256)
  {
    NcFPrintHex(F->TailSha256,Tail);
    Print(L"BOOT_FORENSIC_RAW_LAST_1M_SHA256=%a\n",Tail);
  }
  Print(L"BOOT_FORENSIC_PARTITIONS entries=%u truncated=%u\n",
        (UINT32)F->PartCount,F->PartsTruncated);
  for(I=0u;I<F->PartCount;I++)
  {
    CHAR8 ThisHex[65];
    CONST NC_FORENSIC_PART *P=&F->Parts[I];
    Print(L"BOOT_FORENSIC_PART[%u] type=%g unique=%g first=%lu last=%lu attrs=%lx\n",
          (UINT32)I,&P->TypeGuid,&P->UniqueGuid,
          P->FirstLba,P->LastLba,P->Attributes);
    if(P->HeadHasSha256)
    {
      NcFPrintHex(P->HeadSha256,ThisHex);
      Print(L"BOOT_FORENSIC_PART[%u]_FIRST_1M_SHA256=%a\n",
            (UINT32)I,ThisHex);
    }
    if(P->TailHasSha256)
    {
      NcFPrintHex(P->TailSha256,ThisHex);
      Print(L"BOOT_FORENSIC_PART[%u]_LAST_1M_SHA256=%a\n",
            (UINT32)I,ThisHex);
    }
  }
  for(I=0u;I<NC_FORENSIC_FILE_SLOTS;I++)
  {
    CHAR8 Dig[65];
    CONST CHAR8 *Name=(I==NC_FORENSIC_FILE_BCD)?"BCD":
      (I==NC_FORENSIC_FILE_BOOTMGFW)?"BOOTMGFW":"FALLBACK";
    CONST NC_FORENSIC_FILE *File=&F->Files[I];
    if(File->HasSha256)
    {
      NcFPrintHex(File->Sha256,Dig);
      Print(L"BOOT_FORENSIC_FILE_%a_SHA256=%a size=%lu\n",
             Name,Dig,File->Size);
      if(I==NC_FORENSIC_FILE_BCD) CopyMem(Bcd,Dig,sizeof(Bcd));
      if(I==NC_FORENSIC_FILE_BOOTMGFW) CopyMem(Boot,Dig,sizeof(Boot));
      if(I==NC_FORENSIC_FILE_FALLBACK) CopyMem(Fallback,Dig,sizeof(Fallback));
    }
    else
      Print(L"BOOT_FORENSIC_FILE_%a_UNAVAILABLE status=%r present=%u size=%lu\n",
            Name,File->Status,File->Seen,File->Size);
  }
  Print(L"BOOT_FORENSIC_EFI_DIRS count=%u truncated=%u\n",
        (UINT32)F->VendorDirCount,F->VendorDirsTruncated);
  for(I=0u;I<F->VendorDirCount;I++)
    Print(L"BOOT_FORENSIC_EFI_DIR[%u]=\\EFI\\%s\n",
          (UINT32)I,F->VendorDirs[I]);
  Print(L"BOOT_FORENSIC_BOOTORDER readable=%u count=%u truncated=%u\n",
        F->BootOrderReadable,(UINT32)F->BootCount,F->BootTruncated);
  for(I=0u;I<F->BootCount;I++)
  {
    CONST NC_FORENSIC_BOOT_OPTION *O=&F->Boot[I];
    if(O->Present)
    {
      CHAR8 Dig[65];
      NcFPrintHex(O->Sha256,Dig);
      Print(L"BOOT_FORENSIC_BOOT%04x size=%u sha256=%a (FIRMWARE_LOCAL)\n",
             (UINT32)O->Number,(UINT32)O->Bytes,Dig);
    }
    else Print(L"BOOT_FORENSIC_BOOT%04x MISSING\n",(UINT32)O->Number);
  }
  AsciiSPrint(Items[0].Title,sizeof(Items[0].Title),"RAW DISK / FIRST 1 MIB SHA256");
  AsciiSPrint(Items[0].Description,sizeof(Items[0].Description),
             "%a",F->HeadHasSha256?Head:"READ FAILED");
  AsciiSPrint(Items[1].Title,sizeof(Items[1].Title),"RAW DISK / LAST 1 MIB SHA256");
  AsciiSPrint(Items[1].Description,sizeof(Items[1].Description),
             "%a",F->TailHasSha256?Tail:"READ FAILED");
  AsciiSPrint(Items[2].Title,sizeof(Items[2].Title),"WINDOWS BCD / SHA256");
  AsciiSPrint(Items[2].Description,sizeof(Items[2].Description),
             "%a",F->Files[NC_FORENSIC_FILE_BCD].HasSha256?Bcd:"UNAVAILABLE");
  AsciiSPrint(Items[3].Title,sizeof(Items[3].Title),"WINDOWS BOOTMGFW.EFI / SHA256");
  AsciiSPrint(Items[3].Description,sizeof(Items[3].Description),
             "%a",F->Files[NC_FORENSIC_FILE_BOOTMGFW].HasSha256?Boot:"UNAVAILABLE");
  AsciiSPrint(Items[4].Title,sizeof(Items[4].Title),"FALLBACK BOOTX64.EFI / SHA256");
  AsciiSPrint(Items[4].Description,sizeof(Items[4].Description),
             "%a",F->Files[NC_FORENSIC_FILE_FALLBACK].HasSha256?Fallback:"UNAVAILABLE");
  AsciiSPrint(Items[5].Title,sizeof(Items[5].Title),"PER-PARTITION + EFI VENDOR INVENTORY");
  AsciiSPrint(Items[5].Description,sizeof(Items[5].Description),
             "%u partition windows / %u EFI dirs / %u firmware boots",
             (UINT32)F->PartCount,(UINT32)F->VendorDirCount,(UINT32)F->BootCount);
}

STATIC EFI_STATUS NcBootAuditPresent(
    EFI_HANDLE Handle,EFI_BLOCK_IO_PROTOCOL *Disk,CONST CHAR16 *Context)
{
  NC_BOOT_AUDIT_REPORT R;
  NC_BOOT_FORENSIC_REPORT F;
  NC_GUI_FLOW_ITEM Items[10];
  EFI_STATUS A,DeepStatus;
  if(Handle==NULL || Disk==NULL) return EFI_INVALID_PARAMETER;
  ZeroMem(&R,sizeof(R));
  A=NcBootAuditDiskReadOnly(Handle,Disk,&R);
  Print(L"BOOT_AUDIT_READ_ONLY context=%s status=%r\n",Context,A);
  Print(L"GPT_PRIMARY=%u TABLE=%u BACKUP=%u BACKUP_TABLE=%u AGREEMENT=%u GUID=%g\n",
      R.PrimaryValid,R.GptTableCrcValid,R.BackupValid,
      R.BackupTableCrcValid,R.CrossHeadersAgree,&R.DiskGuid);
  Print(L"ESP=%u MOUNTED=%u BOOTMGFW=%u BCD=%u FALLBACK=%u DUPLICATE_GUID=%u\n",
      R.EspPresent,R.EspMounted,R.WindowsBootManagerFound,
      R.WindowsBcdFound,R.FallbackEfiFound,R.DuplicateDiskGuid);
  Print(L"NVRAM_BOOTORDER_READABLE=%u entries=%u (not a boot proof)\n",
      R.BootOrderReadable,R.BootOrderEntries);
  Print(L"BOOT_REPAIR_DISABLED: cannot rewrite GPT, BCD, vendor EFI or NVRAM on inference.\n");
  Print(L"BOOT_AUDIT_IS_NOT_CLONE_VERIFICATION: physical readback required.\n");
  ZeroMem(&F,sizeof(F));
  /* The structural GPT preflight is a prerequisite for walking firmware
   * partition/ESP handles.  After restoring a synthetic RAW image the
   * existing UEFI partition mapping can be stale or invalid.  Deep
   * inspection of that mapping caused an OVMF #GP in CI #216.  Do not
   * dereference the stale mapping; preserve the original GPT failure.
   * The independent full physical disk SHA256 remains available. */
  if(!EFI_ERROR(A))
  {
    DeepStatus=NcBootForensicsReadOnly(Handle,Disk,&F);
    Print(L"BOOT_FORENSIC_V2_AUDIT_STATUS=%r; fingerprints are NOT full-disk proof\n",DeepStatus);
  }
  else
  {
    DeepStatus=EFI_UNSUPPORTED;
    Print(L"BOOT_FORENSIC_DEEP_SKIPPED_INVALID_GPT preflight=%r; "
          L"no stale ESP/partition handle inspection; full readback still available\n",A);
  }
  if(R.EspPresent && !R.EspMounted)
    Print(L"ESP_NOT_MOUNTED: firmware partition re-enumeration may be required after restore.\n");
  ZeroMem(Items,sizeof(Items));
  AsciiSPrint(Items[0].Title,sizeof(Items[0].Title),"GPT / PRIMARY AND BACKUP");
  AsciiSPrint(Items[0].Description,sizeof(Items[0].Description),
      "Primary %a | backup %a | tables %a",
      R.PrimaryValid?"OK":"BAD",R.BackupValid?"OK":"BAD",
      R.GptTableCrcValid&&R.BackupTableCrcValid?"OK":"BAD");
  AsciiSPrint(Items[1].Title,sizeof(Items[1].Title),"ESP / EFI SYSTEM PARTITION");
  AsciiSPrint(Items[1].Description,sizeof(Items[1].Description),
      "GPT %a | mounted %a | disk GUID collision %a",
      R.EspPresent?"YES":"NO",R.EspMounted?"YES":"NO",
      R.DuplicateDiskGuid?"YES":"NO");
  AsciiSPrint(Items[2].Title,sizeof(Items[2].Title),"WINDOWS BOOT FILES (PRESENCE ONLY)");
  AsciiSPrint(Items[2].Description,sizeof(Items[2].Description),
      "bootmgfw %a | BCD %a | fallback EFI %a",
      R.WindowsBootManagerFound?"YES":"NO",R.WindowsBcdFound?"YES":"NO",
      R.FallbackEfiFound?"YES":"NO");
  if(!EFI_ERROR(A)) NcFShowEvidence(&F,&Items[4]);
  AsciiSPrint(Items[3].Title,sizeof(Items[3].Title),"NO AUTOMATIC BOOT REPAIR");
  AsciiSPrint(Items[3].Description,sizeof(Items[3].Description),
      "Read-only: no changes to disks or firmware variables");
  NcGuiPresentOperator(NcGuiScopeClientResult,"BOOT INTEGRITY AUDIT",
      "READ-ONLY / NOT CLONE OR WINDOWS BOOT PROOF",
      "NO GPT, BCD OR VENDOR LOADER MODIFICATION",
      Items,EFI_ERROR(A)?4u:10u,0ull,0ull,
      EFI_ERROR(A)||EFI_ERROR(DeepStatus));
  return A;
}

/* SHA-256 over all physical LBAs, by operator request only. */
STATIC VOID EFIAPI NcFullDiskHashProgress(UINT64 Done,UINT64 Total,
    UINT64 RangeStartLba,UINT64 RangeLength,
    CONST UINT8 RangeHash[32],VOID *Ctx)
{
  NC_GUI_FLOW_ITEM Rows[2];
  UINT32 Pct=Total >= 1024ull ?
      (UINT32)(((Done/1024ull)*100ull)/(Total/1024ull)) :
      (Total ? (UINT32)((Done*100ull)/Total) : 0u);
  (VOID)Ctx;
  if(RangeHash!=NULL)
  {
    CHAR8 RangeHex[65];
    NcFPrintHex(RangeHash,RangeHex);
    Print(L"BOOT_FORENSIC_FULL_RANGE startLba=%lu bytes=%lu sha256=%a\n",
      RangeStartLba,RangeLength,RangeHex);
  }
  Print(L"BOOT_FORENSIC_FULL_PROGRESS bytes=%lu total=%lu percent=%u\n",
    Done,Total,Pct);
  ZeroMem(Rows,sizeof(Rows));
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"PHYSICAL DISK SHA256 / %u PERCENT",Pct);
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),
      "%lu of %lu MiB read (no writes)",Done/1048576ull,Total/1048576ull);
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"RANGE SHA256 PER 4 GiB");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),
      "No final digest until all sectors read; ESC cancels");
  NcGuiPresentOperator(NcGuiScopeClientResult,"FULL DISK HASH / READ ONLY",
      "UNINTERRUPTED PHYSICAL SCAN / NO BOOT REPAIR",
      "COMPARE SOURCE AND TARGET CAPACITY + FULL SHA256",
      Rows,2u,Done,Total,FALSE);
}
STATIC EFI_STATUS NcFullDiskHashPrompt(EFI_BLOCK_IO_PROTOCOL *Disk)
{
  NC_GUI_FLOW_ITEM Rows[2];
  EFI_INPUT_KEY Key;
  EFI_STATUS St;
  UINT8 Digest[32];
  CHAR8 Hex[65];
  if(Disk==NULL || Disk->Media==NULL) return EFI_INVALID_PARAMETER;
  ZeroMem(Rows,sizeof(Rows));
  Print(L"BOOT_FORENSIC_FULL_DISK_PROMPT: [H] HASH ALL SECTORS [S] SKIP (read only)\n");
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"S / SKIP FULL PHYSICAL HASH");
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),"Keep sample/EFI diagnostics only");
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"H / HASH EVERY PHYSICAL SECTOR");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),"Full SHA256 + per-4GiB localization, can be slow");
  NcGuiPresentOperator(NcGuiScopeVerification,"COMPLETE PHYSICAL HASH?",
       "LONG READ OF EVERY LBA / ESC TO CANCEL",
       "READ ONLY; NO GPT, BCD, NVRAM OR VENDOR MODIFICATION",
       Rows,2u,0ull,0ull,FALSE);
  Key=NetCloneReadKey();
  if(Key.UnicodeChar==L's' || Key.UnicodeChar==L'S')
  { Print(L"BOOT_FORENSIC_FULL_DISK_SKIPPED_BY_OPERATOR\n"); return EFI_SUCCESS; }
  if(Key.UnicodeChar!=L'h' && Key.UnicodeChar!=L'H') return EFI_ABORTED;
  Print(L"BOOT_FORENSIC_FULL_DISK_START logicalBytes=%lu mediaId=%u\n",
       (Disk->Media->LastBlock+1ull)*Disk->Media->BlockSize,
       Disk->Media->MediaId);
  St=NcBootForensicsFullDiskHashReadOnly(Disk,Digest,NcFullDiskHashProgress,NULL);
  if(EFI_ERROR(St))
  {
    Print(L"BOOT_FORENSIC_FULL_DISK_FAILED=%r; NO FINAL DIGEST\n",St);
    NcGuiPresentOperator(NcGuiScopeClientResult,"PHYSICAL HASH FAILED",
       "INCOMPLETE READ; FULL HASH INVALID",
       "DO NOT USE PARTIAL DIGEST AS SOURCE/TARGET PROOF",
       NULL,0u,0ull,0ull,TRUE);
    return St;
  }
  NcFPrintHex(Digest,Hex);
  Print(L"BOOT_FORENSIC_FULL_DISK_SHA256=%a bytes=%lu success=1\n",
       Hex,(Disk->Media->LastBlock+1ull)*Disk->Media->BlockSize);
  ZeroMem(Rows,sizeof(Rows));
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"COMPLETE PHYSICAL SHA256");
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),"%a",Hex);
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"COMPARE SEPARATELY WITH SOURCE");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),
       "Require equal physical sizes and hashes");
  NcGuiPresentOperator(NcGuiScopeClientResult,"FULL SHA256 COMPLETE",
       "100 PERCENT DISK SECTORS READ / NO WRITES",
       "DOES NOT CERTIFY WINDOWS OR GREEN GUARD BOOT",
       Rows,2u,0ull,0ull,FALSE);
  return EFI_SUCCESS;
}


/* Image-side authoritative reference without choosing or writing a target
 * disk. Hashes expanded logical disk bytes, not sparse storage container.
 * Compare capacity and SHA-256 with the standalone full physical disk scan.
 */
STATIC EFI_STATUS NcForensicsImageHashOnly(VOID)
{
  EFI_STATUS St;
  EFI_HANDLE FsHandle=NULL;
  EFI_FILE_PROTOCOL *Root=NULL;
  CHAR16 *ImagePath=NULL;
  NETCLONE_MP_READER Reader;
  NETCLONE_SPARSE_HEADER Header;
  UINTN HeaderBytes=sizeof(Header);
  UINT64 LogicalBytes=0ull;
  UINT32 SectorBytes=0u;
  BOOLEAN Sparse=FALSE;
  UINT8 Digest[NC_SHA256_BYTES];
  CHAR8 Hex[65];
  NC_GUI_FLOW_ITEM Rows[2];
  ZeroMem(&Reader,sizeof(Reader));
  Print(L"BOOT_FORENSIC_IMAGE_READ_ONLY: select image-containing volume; "
        L"never select a destination disk\n");
  St=NetCloneSelectFileSystem(&FsHandle,&Root,FALSE);
  if(EFI_ERROR(St)) return St;
  St=NetClonePickImageFileFromRoot(Root,&ImagePath);
  if(EFI_ERROR(St) || ImagePath==NULL)
  {
    if(!EFI_ERROR(St)) St=EFI_NOT_FOUND;
    goto ImageCleanup;
  }
  St=NetCloneProbeLogicalImage(Root,ImagePath,&LogicalBytes);
  if(EFI_ERROR(St) || LogicalBytes==0ull)
  {
    if(!EFI_ERROR(St)) St=EFI_COMPROMISED_DATA;
    goto ImageCleanup;
  }
  St=NetCloneMpReaderInit(&Reader,Root,ImagePath);
  if(EFI_ERROR(St)) goto ImageCleanup;
  ZeroMem(&Header,sizeof(Header));
  St=NetCloneMpReaderRead(&Reader,&HeaderBytes,&Header);
  if(EFI_ERROR(St)) goto ImageReaderClose;
  if(HeaderBytes==sizeof(Header) && NetCloneIsSparseMagic(Header.Magic))
  {
    Sparse=TRUE;
    SectorBytes=Header.BlockSize;
  }
  Print(L"BOOT_FORENSIC_IMAGE_HASH_START path=%s type=%s "
        L"expandedBytes=%lu (source reference only)\n",
        ImagePath,Sparse?L"SPARSE":L"RAW",LogicalBytes);
  NcGuiPresentOperator(NcGuiScopeClientResult,"HASH ORIGINAL CAPTURE / READ ONLY",
       "SOURCE IMAGE / EXPANDED LOGICAL DISK SHA256",
       "NO DISK WRITES; HASH MAY BE SLOW ON LARGE SPARSE IMAGES",
       NULL,0u,0ull,0ull,FALSE);
  St=NetCloneHashExpandedImage(&Reader,Sparse,LogicalBytes,
                                SectorBytes,Digest,NULL);
  if(EFI_ERROR(St)) goto ImageReaderClose;
  NcFPrintHex(Digest,Hex);
  Print(L"BOOT_FORENSIC_IMAGE_EXPANDED_SHA256=%a "
        L"bytes=%lu type=%s\n",
        Hex,LogicalBytes,Sparse?L"SPARSE":L"RAW");
  ZeroMem(Rows,sizeof(Rows));
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"CAPTURED IMAGE / FULL EXPANDED SHA256");
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),"%a",Hex);
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"LOGICAL IMAGE LENGTH");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),
             "%lu bytes / %lu MiB; compare full physical target hash",
             LogicalBytes,LogicalBytes/1048576ull);
  NcGuiPresentOperator(NcGuiScopeClientResult,"IMAGE REFERENCE HASH COMPLETE",
       "COMPARE THIS HASH TO THE TARGET FULL PHYSICAL HASH",
       "MATCHING HASH DOES NOT CERTIFY WINDOWS OR GREEN GUARD",
       Rows,2u,0ull,0ull,FALSE);
ImageReaderClose:
  NetCloneMpReaderClose(&Reader);
ImageCleanup:
  if(ImagePath!=NULL) FreePool(ImagePath);
  if(Root!=NULL) (VOID)Root->Close(Root);
  if(EFI_ERROR(St))
  {
    Print(L"BOOT_FORENSIC_IMAGE_HASH_FAILED=%r; no reference digest\n",St);
    NcGuiPresentOperator(NcGuiScopeClientResult,"SOURCE IMAGE HASH FAILED",
      "NO COMPLETE IMAGE DIGEST IS AVAILABLE",
      "CHECK IMAGE FORMAT, ALL PARTS AND MEDIA READ ERRORS",
      NULL,0u,0ull,0ull,TRUE);
  }
  return St;
}

STATIC EFI_STATUS NcBootAuditOptIn(VOID)
{
  EFI_INPUT_KEY K;
  NC_GUI_FLOW_ITEM Rows[2];
  ZeroMem(Rows,sizeof(Rows));
  Print(L"Post-restore boot audit: [1] SKIP  [2] READ-ONLY AUDIT (no repair)\n");
  AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"SKIP / NORMAL RESTORE");
  AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"AUDIT AFTER RESTORE / READ ONLY");
  AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),"No post-copy boot diagnosis");
  AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),"GPT, ESP, Windows EFI files, BootOrder");
  NcGuiPresentOperator(NcGuiScopeVerification,"OPTIONAL BOOT AUDIT",
      "CHOOSE BEFORE COPY; DIAGNOSE AFTER COPY",
      "REPAIR NOT AVAILABLE UNTIL IMAGE INTEGRITY IS PROVEN",
      Rows,2u,0ull,0ull,FALSE);
  K=NetCloneReadKey();
  if(K.UnicodeChar!=L'1' && K.UnicodeChar!=L'2') return EFI_ABORTED;
  gNcPostRestoreBootAudit=(BOOLEAN)(K.UnicodeChar==L'2');
  Print(L"POST_RESTORE_AUDIT=%s\n",gNcPostRestoreBootAudit?L"READ_ONLY":L"SKIP");
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI UefiMain(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status;
  EFI_HANDLE FsHandle;
  EFI_FILE_PROTOCOL *Root;
  EFI_HANDLE UdpChild;
  EFI_UDP4_PROTOCOL *Udp4;

  // Protect the EFI boot device itself when choosing destructive targets.
  // PXE boot devices are NICs and cannot match an NVMe physical disk path.
  {
    EFI_LOADED_IMAGE_PROTOCOL *Loaded = NULL;
    if (!EFI_ERROR(gBS->HandleProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid,
                                      (VOID **)&Loaded)) && Loaded != NULL)
      gNcBootVolumeHandle = Loaded->DeviceHandle;
  }
  // Best-effort: load optional filesystem driver (e.g., NTFS) from boot device.
  NetCloneTryLoadFileSystemDriver(ImageHandle);

  (void)SystemTable;

  // Avoid firmware watchdog resets during long network/disk operations.
  (VOID) gBS->SetWatchdogTimer(0, 0, 0, NULL);

  gNcUiPxeSafeBoot=NcUiLoadedViaPxe(ImageHandle);
  /* No GOP call before the keyboard is operational; previous auto-draw
   * froze real PXE firmware at the four-option startup menu. */
  gNcUiAllowGraphics=FALSE;
  Print(L"NetClone v1.1 / PXE safe boot (%s)\n",
        gNcUiPxeSafeBoot?L"NETWORK":L"LOCAL");
  /* Never even LocateProtocol(GOP) during unattended PXE boot. Some NIC
   * firmwares share the same mode/display driver as the PXE loader.
   * A GOP call cannot be cancelled once a broken firmware enters it. */
  if(!gNcUiPxeSafeBoot) NetCloneInitGop();
  else Print(L"PXE_SAFE_UI=TEXT_FIRST; no automatic GOP calls\n");

  Print(L"\nSelect mode:\n");
  Print(L"  [1] Create image file from disk (offline)\n");
  Print(L"  [2] Restore disk from image file (offline)\n");
  Print(L"  [3] Restore disk from network stream (multicast)\n");
  Print(L"  [4] Server mode: PXE (DHCP+TFTP) + multicast image send\n");
  Print(L"  [5] Boot integrity audit existing disk (READ ONLY)\n");
  Print(L"  [6] Hash existing image (EXPANDED / READ ONLY)\n");
  Print(L"  [G] Enable graphic mode (experimental on PXE firmware)\n");
  Print(L"Choice (1-6): ");
  /* Snapshot menu state while operating in text. G may opt into the exact
   * state at any subsequent keyboard prompt. */
  {
    NC_GUI_FLOW_ITEM Modes[6];
    ZeroMem(Modes,sizeof(Modes));
    AsciiSPrint(Modes[0].Title,sizeof(Modes[0].Title),"CAPTURE DISK TO IMAGE");
    AsciiSPrint(Modes[0].Description,sizeof(Modes[0].Description),"Disk -> separate FAT32/other writable volume");
    AsciiSPrint(Modes[1].Title,sizeof(Modes[1].Title),"RESTORE IMAGE FROM FILE");
    AsciiSPrint(Modes[1].Description,sizeof(Modes[1].Description),"Local image -> explicitly authorized disk");
    AsciiSPrint(Modes[2].Title,sizeof(Modes[2].Title),"RECEIVE PXE MULTICAST");
    AsciiSPrint(Modes[2].Description,sizeof(Modes[2].Description),"Network server -> selected target disk");
    AsciiSPrint(Modes[3].Title,sizeof(Modes[3].Title),"RUN PXE MULTICAST SERVER");
    AsciiSPrint(Modes[3].Description,sizeof(Modes[3].Description),"Source image, DHCP/TFTP, READY cohort");
    AsciiSPrint(Modes[4].Title,sizeof(Modes[4].Title),"BOOT AUDIT / READ ONLY");
    AsciiSPrint(Modes[4].Description,sizeof(Modes[4].Description),"Inspect existing disk without changes");
    AsciiSPrint(Modes[5].Title,sizeof(Modes[5].Title),"HASH CAPTURED IMAGE / READ ONLY");
    AsciiSPrint(Modes[5].Description,sizeof(Modes[5].Description),"Expanded logical image SHA256 / no disk writes");
    NcGuiPresentOperator(NcGuiScopeLauncher,"CHOOSE YOUR ROLE",
          "CLIENT / CAPTURE / RESTORE   OR   SERVER / DISTRIBUTE",
          "G ENABLES GRAPHICS; G AGAIN RETURNS TO TEXT CONSOLE",
          Modes,6u,0ull,0ull,FALSE);
  }

  EFI_INPUT_KEY Key = NetCloneReadKey();
  Print(L"%c\n", (Key.UnicodeChar == 0) ? L'\n' : Key.UnicodeChar);

  if (!(Key.UnicodeChar == L'1' || Key.UnicodeChar == L'2' || Key.UnicodeChar == L'3' || Key.UnicodeChar == L'4' || Key.UnicodeChar == L'5' || Key.UnicodeChar == L'6'))
  {
    Status = EFI_INVALID_PARAMETER;
    NC_LOG_ERR(NC_E_MAIN_INVALID_CHOICE, Status, L"Invalid menu choice");
    Print(L"Invalid choice.\n");
    NetClonePause();
    return Status;
  }

  gNcGuiClientRole=(BOOLEAN)(Key.UnicodeChar!=L'4');
  if(Key.UnicodeChar!=L'5' && Key.UnicodeChar!=L'6')
  {
    Status=NetCloneAskVerificationPolicy(Key.UnicodeChar);
    if(EFI_ERROR(Status)) return Status;
  }
  if(Key.UnicodeChar==L'2' || Key.UnicodeChar==L'3')
  {
    Status=NcBootAuditOptIn();
    if(EFI_ERROR(Status)) return Status;
  }

  if (Key.UnicodeChar == L'3')
  {
    EFI_INPUT_KEY StorageChoice;
    Print(L"\nNetwork receiver storage engine:\n");
    Print(L"[1] SYNC: firmware BlockIo (baseline)\n");
    Print(L"[2] ASYNC: opt-in firmware BlockIo2, sync fallback if unavailable\n");
    Print(L"Choice 1 or 2 (no Enter): ");
    {
      NC_GUI_FLOW_ITEM Rows[2];
      ZeroMem(Rows,sizeof(Rows));
      AsciiSPrint(Rows[0].Title,sizeof(Rows[0].Title),"SYNC / FIRMWARE BLOCKIO");
      AsciiSPrint(Rows[0].Description,sizeof(Rows[0].Description),"Conservative proven path; no async overlap");
      AsciiSPrint(Rows[1].Title,sizeof(Rows[1].Title),"ASYNC / BLOCKIO2 EXPERIMENTAL");
      AsciiSPrint(Rows[1].Description,sizeof(Rows[1].Description),"Explicit opt-in; firmware may fall back to SYNC");
      NcGuiPresentOperator(NcGuiScopeStorage,"STORAGE ENGINE",
         "CLIENT / CHOOSE DISK I/O PIPELINE",
         "ASYNC IS UNVERIFIED ON REAL HARDWARE; SYNC IS THE BASELINE",
         Rows,2u,0ull,0ull,TRUE);
    }
    StorageChoice = NetCloneReadKey();
    if (StorageChoice.UnicodeChar != L'1' && StorageChoice.UnicodeChar != L'2')
    {
      Print(L"Storage choice cancelled; no writes.\n");
      return EFI_ABORTED;
    }
    gNcAsyncRequested = (BOOLEAN)(StorageChoice.UnicodeChar == L'2');
    Print(L"%c\nSTORAGE_REQUEST=%s\n", StorageChoice.UnicodeChar,
          gNcAsyncRequested ? L"ASYNC_OPT_IN" : L"SYNC");
  }

  if (Key.UnicodeChar == L'5')
  {
    EFI_HANDLE DiskHandle=NULL;
    EFI_BLOCK_IO_PROTOCOL *BlockIo=NULL;
    gNcBootAuditSelection=TRUE;
    Status=NetCloneSelectTargetDisk(FALSE,&DiskHandle,&BlockIo);
    gNcBootAuditSelection=FALSE;
    if(!EFI_ERROR(Status))
    {
      Print(L"BOOT_AUDIT_STANDALONE: no disk or NVRAM writes\n");
      NetClonePrintDiskInfo(DiskHandle,BlockIo);
      EFI_STATUS AuditStatus=NcBootAuditPresent(DiskHandle,BlockIo,L"STANDALONE");
      EFI_STATUS FullStatus=NcFullDiskHashPrompt(BlockIo);
      Status=EFI_ERROR(AuditStatus)?AuditStatus:FullStatus;
    }
  }
  else if (Key.UnicodeChar == L'6')
  {
    Status=NcForensicsImageHashOnly();
  }
  else if (Key.UnicodeChar == L'1')
  {
    EFI_HANDLE DiskHandle;
    EFI_BLOCK_IO_PROTOCOL *BlockIo;
    CHAR16 *CapturePath=NULL;
    DiskHandle = NULL;
    BlockIo = NULL;
    Status = NetCloneSelectTargetDisk(FALSE, &DiskHandle, &BlockIo);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_DISK_SELECT_FAILED, Status, L"Disk selection failed");
      Print(L"Disk selection failed: %r\n", Status);
      NetClonePause();
      return Status;
    }
    NetClonePrintDiskInfo(DiskHandle, BlockIo);

    FsHandle = NULL;
    Root = NULL;
    Status = NetCloneSelectFileSystem(&FsHandle, &Root, TRUE);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_FS_SELECT_FAILED, Status, L"Volume selection failed");
      Print(L"Volume selection failed: %r\n", Status);
      NetClonePause();
      return Status;
    }
    if (!NetCloneImageVolumeIsSeparateDisk(DiskHandle, FsHandle))
    {
      Print(L"REFUSED: backup destination is on the source disk (or topology is unknown).\n");
      (VOID) Root->Close(Root);
      return EFI_SECURITY_VIOLATION;
    }
    do
    {
      Status=NetCloneChooseCapturePath(Root,&CapturePath);
      if(Status==EFI_ALREADY_STARTED)
        Print(L"Please choose another name; the previous capture is untouched.\n");
    } while(Status==EFI_ALREADY_STARTED);
    if(EFI_ERROR(Status))
    {
      Print(L"CAPTURE_CANCELLED_OR_COLLISION=%r; no new image data written\n",Status);
      (VOID)Root->Close(Root);
      return Status;
    }
    Status=NetCloneCreateImageToFile(BlockIo,Root,CapturePath);
    if(CapturePath!=NULL)FreePool(CapturePath);
    (VOID) Root->Close(Root);
  }
  else if (Key.UnicodeChar == L'2')
  {
    EFI_HANDLE DiskHandle;
    EFI_BLOCK_IO_PROTOCOL *BlockIo;
    CHAR16 *ImgPath = NULL;
    DiskHandle = NULL;
    BlockIo = NULL;
    FsHandle = NULL;
    Root = NULL;
    // Select the IMAGE FIRST so the containing physical disk is excluded
    // from destructive disk choices, not merely checked after selection.
    Status = NetCloneSelectFileSystem(&FsHandle, &Root, FALSE);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_FS_SELECT_FAILED, Status, L"Volume selection failed");
      NetClonePause();
      return Status;
    }
    Status = NetClonePickImageFileFromRoot(Root, &ImgPath);
    if (EFI_ERROR(Status) || ImgPath == NULL)
    {
      Print(L"Image selection failed: %r\n", Status);
      (VOID) Root->Close(Root);
      NetClonePause();
      return EFI_ERROR(Status) ? Status : EFI_NOT_FOUND;
    }

    // Validate and hash all expanded source bytes BEFORE presenting a
    // destructive target choice. Invalid/truncated multipart is rejected.
    {
      UINT64 ExpandedBytes = 0ull;
      UINT32 SectorBytes = 0u;
      UINT8 SourceDigest[NC_SHA256_BYTES];
      BOOLEAN Sparse = FALSE;
      NETCLONE_MP_READER VerifyReader;
      NETCLONE_SPARSE_HEADER ImgHeader;
      UINTN HeaderSize = sizeof(ImgHeader);
      Status = NetCloneProbeLogicalImage(Root, ImgPath, &ExpandedBytes);
      if (EFI_ERROR(Status))
      {
        Print(L"RESTORE_SOURCE_METADATA_INVALID=%r\n", Status);
        FreePool(ImgPath);
        (VOID) Root->Close(Root);
        return Status;
      }
      ZeroMem(&VerifyReader, sizeof(VerifyReader));
      Status = NetCloneMpReaderInit(&VerifyReader, Root, ImgPath);
      if (EFI_ERROR(Status))
      {
        FreePool(ImgPath);
        (VOID) Root->Close(Root);
        return Status;
      }
      ZeroMem(&ImgHeader, sizeof(ImgHeader));
      Status = NetCloneMpReaderRead(&VerifyReader, &HeaderSize, &ImgHeader);
      if (!EFI_ERROR(Status) && HeaderSize == sizeof(ImgHeader) &&
          NetCloneIsSparseMagic(ImgHeader.Magic))
      {
        Sparse = TRUE;
        SectorBytes = ImgHeader.BlockSize;
      }
      if (!EFI_ERROR(Status) && NcVerifyEnabled(gNcVerification))
      {
        Print(L"RESTORE_SOURCE_PREFLIGHT type=%s expanded=%lu MiB (read-only)\n",
              Sparse ? L"SPARSE" : L"RAW", ExpandedBytes >> 20);
        Status = NetCloneHashExpandedImage(&VerifyReader, Sparse, ExpandedBytes,
                         SectorBytes, SourceDigest, NULL);
      }
      else if (!EFI_ERROR(Status))
        Print(L"RESTORE_FAST_NO_SHA: no source SHA pass; structure checked during copy.\n");
      NetCloneMpReaderClose(&VerifyReader);
      if (EFI_ERROR(Status))
      {
        Print(L"RESTORE_PREFLIGHT_FAILED=%r; no disk has been authorized.\n", Status);
        FreePool(ImgPath);
        (VOID) Root->Close(Root);
        return Status;
      }
      gNcRequiredTargetBytes = ExpandedBytes;
      gNcRequiredTargetBlockSize = SectorBytes;
      gNcExactTargetBytes = (BOOLEAN)(!Sparse || NcIxManifestPath(ImgPath));
      gNcImageSourceVolumeHandle = FsHandle;
      Status = NetCloneSelectTargetDisk(TRUE, &DiskHandle, &BlockIo);
      gNcImageSourceVolumeHandle = NULL;
      gNcRequiredTargetBytes = 0ull;
      gNcRequiredTargetBlockSize = 0u;
      gNcExactTargetBytes = FALSE;
      if (EFI_ERROR(Status))
      {
        Print(L"Destination disk selection rejected: %r\n", Status);
        FreePool(ImgPath);
        (VOID) Root->Close(Root);
        NetClonePause();
        return Status;
      }
      if (!NetCloneImageVolumeIsSeparateDisk(DiskHandle, FsHandle) ||
          (gNcBootVolumeHandle != NULL &&
           !NetCloneImageVolumeIsSeparateDisk(DiskHandle, gNcBootVolumeHandle)))
      {
        Print(L"REFUSED: target contains image or EFI boot device.\n");
        FreePool(ImgPath);
        (VOID) Root->Close(Root);
        return EFI_SECURITY_VIOLATION;
      }
      NetClonePrintDiskInfo(DiskHandle, BlockIo);
      Status = NetCloneRestoreFromImageFile(BlockIo, Root, ImgPath);
      if (!EFI_ERROR(Status) && NcVerifyEnabled(gNcVerification))
      {
        Print(L"RESTORE_READBACK_SHA256 verifying the physical disk...\n");
        Status = NetCloneVerifyDiskReadback(BlockIo, ExpandedBytes, SourceDigest);
        if (!EFI_ERROR(Status))
          Print(L"RESTORE VERIFIED COMPLETE: source==physical target SHA256 bytes=%lu\n", ExpandedBytes);
      }
      else if (!EFI_ERROR(Status))
        Print(L"RESTORE FAST COMPLETE: NO SHA256 / NO READBACK bytes=%lu\n", ExpandedBytes);
    }
    if(gNcPostRestoreBootAudit && !EFI_ERROR(Status))
    {
      EFI_STATUS Audit=NcBootAuditPresent(DiskHandle,BlockIo,L"LOCAL_POST_RESTORE");
      Print(L"BOOT_AUDIT_POST_RESTORE=%r (does not change restore result)\n",Audit);
      EFI_STATUS FullStatus=NcFullDiskHashPrompt(BlockIo);
      Print(L"BOOT_FORENSIC_POST_RESTORE_FULL=%r (restore status unchanged)\n",FullStatus);
    }
    FreePool(ImgPath);
    (VOID) Root->Close(Root);
  }
  else if (Key.UnicodeChar == L'3')
  {
    EFI_HANDLE DiskHandle;
    EFI_BLOCK_IO_PROTOCOL *BlockIo;
    DiskHandle = NULL;
    BlockIo = NULL;
    Status=NcProvisionAskName();
    if(EFI_ERROR(Status))return Status;
    Status=NcProvisionClearOldJob();
    if(EFI_ERROR(Status))return Status;
    Status = NetCloneSelectTargetDisk(TRUE, &DiskHandle, &BlockIo);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_DISK_SELECT_FAILED, Status, L"Disk selection failed");
      Print(L"Disk selection failed: %r\n", Status);
      NetClonePause();
      return Status;
    }
    NetClonePrintDiskInfo(DiskHandle, BlockIo);

    NetCloneConnectAllNics();
    UdpChild = NULL;
    Udp4 = NULL;
    Status = NetCloneOpenUdp4(&UdpChild, &Udp4);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_UDP_OPEN_FAIL, Status, L"UDP4 init failed");
      Print(L"UDP4 init failed: %r\n", Status);
      Print(L"Hint: enable UEFI Network Stack and ensure link is up.\n");
      NetClonePause();
      return Status;
    }

    Print(L"Listening on multicast %d.%d.%d.%d:%u\n", mMulticastIp.Addr[0], mMulticastIp.Addr[1], mMulticastIp.Addr[2], mMulticastIp.Addr[3], (UINT32)NETCLONE_UDP_PORT);
    gNcGuiClientLastDrawUs=0ull;
    NcGuiClientProgress("RECEIVING NETWORK IMAGE",0ull,0ull,TRUE,FALSE);
    Status = NetCloneRun(DiskHandle, BlockIo, Udp4);
    if(!EFI_ERROR(Status))
    {
      EFI_STATUS JobStatus=NcProvisionStageJob();
      if(EFI_ERROR(JobStatus))
      {
        Print(L"CLONE_DISK_FLUSHED_BUT_IDENTITY_NOT_STAGED\n");
        Status=JobStatus; /* do NOT report ready-to-use clone */
      }
    }
    if(gNcPostRestoreBootAudit)
    {
      EFI_STATUS Audit=NcBootAuditPresent(DiskHandle,BlockIo,L"NETWORK_POST_RESTORE");
      Print(L"BOOT_AUDIT_POST_RESTORE=%r (clone status=%r)\n",Audit,Status);
      EFI_STATUS FullStatus=NcFullDiskHashPrompt(BlockIo);
      Print(L"BOOT_FORENSIC_POST_RESTORE_FULL=%r (clone status remains %r)\n",FullStatus,Status);
    }
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_RUN_FAILED, Status, L"NetCloneRun failed");
    }

    if (Udp4 != NULL)
    {
      (VOID) Udp4->Groups(Udp4, FALSE, (EFI_IPv4_ADDRESS *)&mMulticastIp);
      (VOID) Udp4->Configure(Udp4, NULL);
    }
    (void)UdpChild;
  }
  else
  {
    // Server mode: PXE boot (DHCP+TFTP) + multicast image send.
    CHAR16 *ImgPath;

    FsHandle = NULL;
    Root = NULL;
    ImgPath = NULL;

    Status = NetCloneSelectFileSystem(&FsHandle, &Root, FALSE);
    if (EFI_ERROR(Status))
    {
      NC_LOG_ERR(NC_E_FS_SELECT_FAILED, Status, L"Volume selection failed");
      Print(L"Volume selection failed: %r\n", Status);
      NetClonePause();
      return Status;
    }

    Status = NetClonePickImageFileFromRoot(Root, &ImgPath);
    if (EFI_ERROR(Status) || (ImgPath == NULL))
    {
      Print(L"Pick image failed: %r\n", Status);
      (VOID) Root->Close(Root);
      NetClonePause();
      return Status;
    }

    Status = NetCloneRunServerMode(ImageHandle, Root, ImgPath);
    FreePool(ImgPath);
    (VOID) Root->Close(Root);
  }

  if (EFI_ERROR(Status))
  {
    Print(L"NetClone failed: %r\n", Status);
  }
  if(gNcGui.Enabled)
  {
    NcGuiPresentOperator(NcGuiScopeClientResult,
       EFI_ERROR(Status)?"OPERATION FAILED":"OPERATION FINISHED",
       EFI_ERROR(Status)?"CHECK DIAGNOSTICS BEFORE RETRY":"CLIENT / REVIEW RESULT",
       EFI_ERROR(Status)?"NO SUCCESS REPORTED; CHECK THE CONSOLE LOG":
                         "WRITE COMPLETION IS NOT AUTOMATICALLY SHA-VERIFIED",
       NULL,0u,0ull,0ull,EFI_ERROR(Status));
  }
  if(gNcGui.Enabled)
  {
    /* Show the result until the operator acknowledges it with ANY key.
     * Do not immediately erase the real GOP result with a text-mode Pause. */
    (VOID)NetCloneReadKey();
    NcServerGuiClose(&gNcGui);
  }
  else NetClonePause();
  return Status;
}
