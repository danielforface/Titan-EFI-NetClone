/** @file
  Opt-in graphical server operations cockpit. GOP + optional pointer/touch.
  Legacy text console is always available via G or the Console navigation.
**/
#ifndef NETCLONE_SERVER_GUI_H
#define NETCLONE_SERVER_GUI_H
#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimplePointer.h>
#include <Protocol/AbsolutePointer.h>
#include "NetCloneServerGuiModel.h"
#include "NetCloneGuiKeymap.h"
#include "NetCloneGuiDamage.h"
#define NC_GUI_STAGE_WAITING 0u
#define NC_GUI_STAGE_WRITING 1u
#define NC_GUI_STAGE_STALE 2u
#define NC_GUI_STAGE_FLUSHED 3u
#define NC_GUI_STAGE_UNCONFIRMED 4u
#define NC_GUI_IMAGE_MAX 16u
#define NC_GUI_IMAGE_NAME 64u

typedef struct {
  CHAR8 Name[16]; /* validated per-client hostname */
  UINT32 Ipv4;            /* network-order bit presentation: a.b.c.d */
  UINT32 Percent;         /* 0..100, from committed bytes */
  UINT32 WriteKiBps;
  UINT8 Stage;            /* NC_GUI_STAGE_*; FLUSHED != verified */
  UINT64 CommittedBytes;
} NC_GUI_STATION;
typedef struct {
  CHAR8 Name[NC_GUI_IMAGE_NAME];
  UINT64 FirstPartBytes;
  UINT64 ExpandedBytes;
  BOOLEAN MetadataOk;
  BOOLEAN Selected;
} NC_GUI_IMAGE;
typedef struct {
  UINT32 ServerIp;
  UINT32 Ready;
  UINT32 WaitingCount;
  UINT32 Required;
  BOOLEAN EditingCount;
  UINT32 ProposedCount;
  UINT32 TftpActive;
  UINT32 FleetCount;
  UINT32 FlowKbps; /* modeled kilobits/second, not measured */
  UINT32 RealWireKiBps; /* measured fresh-data KiB/s, sampled every 5 seconds */
  UINT32 PeakBufferPct;
  UINT32 StaleClients;
  UINT32 GovReporting;
  UINT32 GovExpected;
  UINT32 GovDelayUs;
  UINT32 GovBurst;
  UINT32 NacksPerSec;
  UINT32 RepairsPerSec;
  UINT32 CacheMissPerSec;
  UINT32 WorstLossPm;
  UINT64 RepeatedNacks;
  UINT64 ImageBytes;
  UINT64 WireBytes;
  UINT64 ZeroSavedBytes;
  UINT64 NackRequests;
  UINT64 NackCacheMiss;
  UINT64 RetxPackets;
  UINT64 DhcpOffers;
  UINT64 DhcpRequests;
  UINT64 ProxyRequests;
  UINT64 TftpRequests;
  UINT64 TftpDone;
  UINT64 TftpErrors;
  UINT64 NackCacheHits;
  UINT64 MulticastPackets;
  UINT32 ImageCount;
  UINT32 CatalogTruncated;
  NC_GUI_IMAGE Images[NC_GUI_IMAGE_MAX];
  BOOLEAN Preflight;
  BOOLEAN Sending;
  BOOLEAN TransferFailed;
  BOOLEAN VerifySource;
  CHAR8 ImageName[72];
  CHAR8 EventText[86];
  NC_GUI_STATION Fleet[NC_GUI_MAX_STATIONS];
} NC_GUI_SNAPSHOT;

typedef enum {
  NcGuiNoAction = 0,
  NcGuiExitToConsole = 1,
  NcGuiNavigationChanged = 2
} NC_GUI_ACTION;

typedef struct {
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EFI_SIMPLE_POINTER_PROTOCOL *Pointer;
  EFI_ABSOLUTE_POINTER_PROTOCOL *Touch;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixels;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *PresentedPixels; /* optional lossless cache */
  BOOLEAN PresentedValid;
  UINT32 LastBlitCalls, LastBlitRows;
  UINT64 RenderedFrames, SkippedFrames;
  UINT32 Width, Height;
  UINT32 MouseX, MouseY;
  UINT32 Page, Tab;
  UINT32 NavFromY, NavToY, NavStep;
  BOOLEAN NavAnimating;
  BOOLEAN ReducedMotion; /* render cost > budget: snap instead of animating */
  UINT32 Rates[NC_GUI_GRAPH_SAMPLES];
  UINT32 HistoryCount;
  UINT32 HistoryIndex;
  BOOLEAN Enabled;
  BOOLEAN MouseDown;
  BOOLEAN TouchDown;
} NC_SERVER_GUI;

/* Used for both roles: a screen is a snapshot of an existing safe workflow.
 * Rendering MUST NEVER authorize a disk operation or synthesize a key. */
typedef struct {
  CHAR8 Title[52];
  CHAR8 Description[76];
  CHAR8 Meta[42];
} NC_GUI_FLOW_ITEM;
typedef struct {
  NC_GUI_SCOPE Scope;
  BOOLEAN IsServer; /* server source wizard shares controls but never client styling */
  CONST CHAR8 *Title;
  CONST CHAR8 *Subtitle;
  CONST CHAR8 *Description;
  UINT32 ItemCount;
  NC_GUI_FLOW_ITEM Items[10];
  UINT64 CommittedBytes; /* disk-confirmed bytes, not network packets */
  UINT64 TotalBytes;
  BOOLEAN Verified;
  BOOLEAN Warning;
} NC_GUI_FLOW_SCREEN;
EFI_STATUS NcGuiRenderOperator(IN OUT NC_SERVER_GUI *Gui,
                               IN CONST NC_GUI_FLOW_SCREEN *View);
VOID NcServerGuiSetTab(IN OUT NC_SERVER_GUI *Gui, IN UINT32 Tab);
BOOLEAN NcServerGuiHasMotion(IN CONST NC_SERVER_GUI *Gui);
EFI_STATUS NcServerGuiOpen(OUT NC_SERVER_GUI *Gui);
VOID NcServerGuiClose(IN OUT NC_SERVER_GUI *Gui);
EFI_STATUS NcServerGuiRender(IN OUT NC_SERVER_GUI *Gui, IN CONST NC_GUI_SNAPSHOT *Data);
NC_GUI_ACTION NcServerGuiPollInput(IN OUT NC_SERVER_GUI *Gui, IN UINT32 FleetCount);
#endif
