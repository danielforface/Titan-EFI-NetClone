/* Deterministic host shim exercises THE production TX pipeline. */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t BOOLEAN;
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef void VOID;
typedef int EFI_STATUS;
typedef void *EFI_EVENT;
#define TRUE 1u
#define FALSE 0u
#define STATIC static
#define IN
#define OUT
#define CONST const
#define EFIAPI
#define EFI_SUCCESS 0
#define EFI_NOT_READY (-1)
#define EFI_ABORTED (-2)
#define EFI_TIMEOUT (-3)
#define EFI_DEVICE_ERROR (-4)
#define EFI_INVALID_PARAMETER (-5)
#define EFI_OUT_OF_RESOURCES (-6)
#define EFI_COMPROMISED_DATA (-7)
#define EFI_ERROR(X) ((X)<0)
#define EVT_NOTIFY_SIGNAL 1u
#define TPL_CALLBACK 8u
#define NETCLONE_HEADER_SIZE 12u
#define NETCLONE_SEND_CHUNK_BYTES 1460u
#define NETCLONE_UDP_PORT 9000u
#define NC_STREAM_ZERO_1M_MARKER 0xfffffff0u
#define NC_TX_LEDGER_HOST_TEST
#define Print(...) ((void)0)
#define ZeroMem(D,N) memset((D),0,(N))
#define CopyMem(D,S,N) memcpy((D),(S),(N))
#define AllocateZeroPool(S) calloc(1,(S))
#define FreePool(P) free((P))
typedef struct { UINT8 Addr[4]; } EFI_IPv4_ADDRESS;
typedef struct {
  UINT16 SourcePort,DestinationPort;
  EFI_IPv4_ADDRESS DestinationAddress;
} EFI_UDP4_SESSION_DATA;
typedef struct { UINT32 FragmentLength; VOID *FragmentBuffer; } EFI_UDP4_FRAGMENT_DATA;
typedef struct {
  EFI_UDP4_SESSION_DATA *UdpSessionData;
  UINT32 DataLength,FragmentCount;
  EFI_UDP4_FRAGMENT_DATA FragmentTable[1];
} EFI_UDP4_TRANSMIT_DATA;
typedef struct {
  EFI_EVENT Event;
  EFI_STATUS Status;
  union { EFI_UDP4_TRANSMIT_DATA *TxData; } Packet;
} EFI_UDP4_COMPLETION_TOKEN;
typedef struct { volatile BOOLEAN Done;EFI_UDP4_COMPLETION_TOKEN *Token; } NETCLONE_TX_CONTEXT;
typedef struct MockUdp EFI_UDP4_PROTOCOL;
struct MockUdp {
  EFI_STATUS (*Transmit)(EFI_UDP4_PROTOCOL *,EFI_UDP4_COMPLETION_TOKEN *);
  EFI_STATUS (*Poll)(EFI_UDP4_PROTOCOL *);
  EFI_STATUS (*Cancel)(EFI_UDP4_PROTOCOL *,EFI_UDP4_COMPLETION_TOKEN *);
};
typedef struct {
  EFI_STATUS (*CreateEvent)(UINT32,UINT32,void (*)(EFI_EVENT,VOID *),VOID *,EFI_EVENT *);
  EFI_STATUS (*CloseEvent)(EFI_EVENT);
  VOID (*Stall)(UINTN);
} MOCK_BS;
typedef struct { void (*Cb)(EFI_EVENT,VOID *);VOID *Ctx; } MOCK_EVENT;
static MOCK_BS *gBS;
typedef struct {
  BOOLEAN McastSending;
  UINT64 McastPacketsSent,McastBytesSent,NackRetxFail,NackRetxTx,JobDataRepairs;
  UINT64 HotpathTxCount,HotpathTxWaitUs,HotpathTxPeakUs,HotpathTxNotReady;
  UINT64 TxApiSubmitUs,TxApiSubmitCalls,TxApiSubmitPeakUs,TxApiPollUs,TxApiPollCalls;
} MOCK_STATS;
static MOCK_STATS Stats;
static MOCK_STATS *gServerStats=&Stats;
static UINT64 ClockUs=100;
static EFI_UDP4_COMPLETION_TOKEN *Pending[32];
static UINT32 PendingExpected[32];
static UINT32 Count,PollCount,CancelCount,FailSubmit;
static UINT8 Expected[128][NETCLONE_HEADER_SIZE+NETCLONE_SEND_CHUNK_BYTES];
static UINT32 ExpectedLen[128];
static EFI_IPv4_ADDRESS ExpectedDst[128];
static UINT32 Accepted, BusyOnce, FailComplete, FailPoll;
static UINT32 EventCount, EventFailAfter=1000u;
static BOOLEAN HoldNotify,CompleteOnSubmit;
static UINT32 PollPeriod=3u;
static EFI_UDP4_COMPLETION_TOKEN *DeferredToken;
static EFI_STATUS MockCreate(UINT32 Type,UINT32 Tpl,void(*Fn)(EFI_EVENT,VOID *),
                              VOID *Ctx,EFI_EVENT *Out) {
  MOCK_EVENT *E;
  (void)Type;(void)Tpl;
  if(EventCount>=EventFailAfter)return EFI_OUT_OF_RESOURCES;
  E=(MOCK_EVENT *)calloc(1,sizeof(*E));
  if(!E)return EFI_OUT_OF_RESOURCES;
  E->Cb=Fn;E->Ctx=Ctx;*Out=E;EventCount++;return EFI_SUCCESS;
}
static EFI_STATUS MockClose(EFI_EVENT E){assert(EventCount>0u);EventCount--;free(E);return EFI_SUCCESS;}
static VOID MockStall(UINTN Us){ClockUs+=Us;}
static UINT64 NetCloneGetTimeUs(VOID){return ClockUs;}
static EFI_IPv4_ADDRESS NetCloneStreamDestination(VOID){
  EFI_IPv4_ADDRESS A={{239,1,1,1}};return A;
}
static VOID NetCloneStoreU64Be(UINT8 *P,UINT64 V){
  UINTN I;for(I=0;I<8;I++)P[I]=(UINT8)(V>>(56u-(UINT32)I*8u));
}
static VOID NetCloneStoreU32Be(UINT8 *P,UINT32 V){
  UINTN I;for(I=0;I<4;I++)P[I]=(UINT8)(V>>(24u-(UINT32)I*8u));
}
static VOID EFIAPI NetCloneOnTxComplete(EFI_EVENT Event,VOID *Ctx){
  (void)Event;((NETCLONE_TX_CONTEXT *)Ctx)->Done=TRUE;
}
static EFI_STATUS MockTransmit(EFI_UDP4_PROTOCOL *U,EFI_UDP4_COMPLETION_TOKEN *T){
  UINT32 Length; (void)U;
  if(FailSubmit){FailSubmit--;return EFI_DEVICE_ERROR;}
  if(BusyOnce){BusyOnce--;return EFI_NOT_READY;}
  if(Count>=32)return EFI_NOT_READY;
  Length=T->Packet.TxData->DataLength;
  assert(T->Packet.TxData->FragmentCount==1);
  assert(T->Packet.TxData->FragmentTable[0].FragmentLength==Length);
  assert(Length>=12 && Length<=sizeof(Expected[0]));
  memcpy(Expected[Accepted],T->Packet.TxData->FragmentTable[0].FragmentBuffer,Length);
  ExpectedDst[Accepted]=T->Packet.TxData->UdpSessionData->DestinationAddress;
  ExpectedLen[Accepted]=Length;Accepted++;
  if(CompleteOnSubmit) {
    MOCK_EVENT *Ev=(MOCK_EVENT *)T->Event;
    T->Status=EFI_SUCCESS;
    Ev->Cb(T->Event,Ev->Ctx);
    return EFI_SUCCESS;
  }
  PendingExpected[Count]=Accepted-1;
  Pending[Count++]=T;
  return EFI_SUCCESS;
}
static EFI_STATUS MockPoll(EFI_UDP4_PROTOCOL *U){
  EFI_UDP4_COMPLETION_TOKEN *T; MOCK_EVENT *Ev;
  (void)U;PollCount++;ClockUs+=2;
  if(FailPoll){FailPoll--;return EFI_DEVICE_ERROR;}
  if(Count==0)return EFI_NOT_READY;
  /* Queue completions in reverse order to exercise out-of-order retirement. */
  if((PollCount%PollPeriod)!=0)return EFI_SUCCESS;
  Count--;
  T=Pending[Count];Ev=(MOCK_EVENT *)T->Event;
  assert(T->Packet.TxData->DataLength==ExpectedLen[PendingExpected[Count]]);
  assert(memcmp(&T->Packet.TxData->UdpSessionData->DestinationAddress,
                &ExpectedDst[PendingExpected[Count]],sizeof(EFI_IPv4_ADDRESS))==0);
  assert(memcmp(T->Packet.TxData->FragmentTable[0].FragmentBuffer,
                Expected[PendingExpected[Count]],ExpectedLen[PendingExpected[Count]])==0);
  T->Status=FailComplete?EFI_DEVICE_ERROR:EFI_SUCCESS;
  if(FailComplete)FailComplete--;
  if(HoldNotify)DeferredToken=T;
  else Ev->Cb(T->Event,Ev->Ctx);
  return EFI_SUCCESS;
}
static EFI_STATUS MockCancel(EFI_UDP4_PROTOCOL *U,EFI_UDP4_COMPLETION_TOKEN *T){
  UINT32 I;(void)U;CancelCount++;
  for(I=0;I<Count;I++)if(Pending[I]==T){
    MOCK_EVENT *Ev=(MOCK_EVENT *)T->Event;
    Count--;Pending[I]=Pending[Count];PendingExpected[I]=PendingExpected[Count];
    T->Status=EFI_ABORTED;
    Ev->Cb(T->Event,Ev->Ctx);return EFI_SUCCESS;
  }
  return EFI_DEVICE_ERROR;
}
static EFI_STATUS NetCloneUdp4CancelAndDrain(EFI_UDP4_PROTOCOL *U,
                                              EFI_UDP4_COMPLETION_TOKEN *T) {
  if(T->Status!=EFI_NOT_READY)return T->Status;
  return U->Cancel(U,T);
}
#define NC_BATCH_HOST_TEST
#include "../NetClonePkg/NetCloneBatchRepair.h"
static NC_BATCH_QUEUE RepairQueue;
static NC_BATCH_QUEUE *gNcBatchRepair=&RepairQueue;
#include "../NetClonePkg/NetCloneUdpTxPipeline.h"
static void Reset(void){memset(&Stats,0,sizeof(Stats));Stats.McastSending=TRUE;
  Count=PollCount=CancelCount=FailSubmit=Accepted=BusyOnce=0;
  CompleteOnSubmit=FALSE;PollPeriod=3u;
  HoldNotify=FALSE;DeferredToken=NULL;FailComplete=FailPoll=0u;memset(&RepairQueue,0,sizeof(RepairQueue));}
/* Compare each forward high-water sample to the prior full scan. The
 * synthetic clock charges 2 us per Poll, plus actual requested delays.
 * This is a deterministic firmware model, not a physical NIC benchmark. */
static void CheckRefill(EFI_UDP4_PROTOCOL *U,BOOLEAN Immediate,UINT32 Period) {
  NC_TX_PIPE *Q=NULL;
  UINT8 Payload[1460]={0};
  UINT64 Seq=0u,Peak=0u,Start;
  UINT32 I,J;
  Reset();EventFailAfter=4u;CompleteOnSubmit=Immediate;PollPeriod=Period;
  assert(NcTxPipeOpen(U,&Q)==EFI_SUCCESS && Q->Ledger.Capacity==4u);
  Start=ClockUs;
  for(I=0u;I<100u;I++) {
    UINT64 PendingNow=0u;
    Payload[0]=(UINT8)I;
    assert(NcTxPipeSubmit(Q,&Seq,Payload,sizeof(Payload))==EFI_SUCCESS);
    for(J=0u;J<NC_TX_PIPE_DEPTH;J++)
      if(Q->Slot[J].InFlight && Q->Slot[J].Token.Status==EFI_NOT_READY)
        PendingNow++;
    if(PendingNow>Peak)Peak=PendingNow;
    assert(Peak==Q->MaxInflight);
  }
  assert(Q->BusyPolls==(Immediate?24u:96u*Period));
  assert(Q->RefillReady==(Immediate?24u:96u));
  assert(Q->PeakScans==(Immediate?0u:4u));
  assert(Stats.HotpathTxNotReady==Q->BusyPolls-Q->RefillReady);
  assert(Q->BusyWaitUs==ClockUs-Start);
  assert(Q->BusyWaitUs==Q->BusyPolls*2u+Stats.HotpathTxNotReady*10u);
  printf("TX_REFILL_MODEL immediate=%u pollPeriod=%u polls=%llu waitUs=%llu peak=%llu scans=%llu\n",
         (unsigned)Immediate,Period,(unsigned long long)Q->BusyPolls,
         (unsigned long long)Q->BusyWaitUs,(unsigned long long)Peak,
         (unsigned long long)Q->PeakScans);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS && Count==0u && EventCount==0u);
  assert(Seq==100u && Stats.McastPacketsSent==Seq && Stats.McastBytesSent==Seq*sizeof(Payload));
  EventFailAfter=1000u;
}
int main(void){
  MOCK_BS BS={MockCreate,MockClose,MockStall};
  EFI_UDP4_PROTOCOL U={MockTransmit,MockPoll,MockCancel};
  NC_TX_PIPE *Q=NULL;EFI_STATUS S;
  UINT8 Payload[1460],Byte0;UINT64 Seq=0;UINTN I;
  gBS=&BS;Reset();assert(gNcActiveTxPipe==NULL);memset(Payload,0x5a,sizeof(Payload));
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  assert(Q!=NULL);
  for(I=0;I<40;I++){
    Payload[0]=(UINT8)I;
    S=NcTxPipeSubmit(Q,&Seq,Payload,sizeof(Payload));
    assert(S==EFI_SUCCESS);
    Payload[0]=0xff; /* async TX MUST NOT alias source buffer */
  }
  assert(Seq==40&&Q->Submitted==40);
  assert(Q->MaxInflight>=NC_TX_WINDOW_START &&
         Q->MaxInflight<=Q->Window.Capacity);
  assert(Q->Window.Peak>NC_TX_WINDOW_START);
  assert(Q->Window.Peak<=NC_TX_PIPE_DEPTH);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
  assert(Q==NULL&&Stats.McastPacketsSent==40&&Stats.McastBytesSent==40*1460u);
  assert(Accepted==40&&Count==0);
  assert(Stats.HotpathTxCount==40); /* measured terminal completions */
  assert(ExpectedLen[0]==1472u);
  Byte0=Expected[0][NETCLONE_HEADER_SIZE];assert(Byte0==0u);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  assert(NcTxPipeSubmit(Q,&Seq,NULL,NC_STREAM_ZERO_1M_MARKER)==EFI_SUCCESS);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
  assert(ExpectedLen[0]==NETCLONE_HEADER_SIZE);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  FailSubmit=NC_TX_RETRY_LIMIT;
  assert(NcTxPipeSubmit(Q,&Seq,Payload,sizeof(Payload))==EFI_DEVICE_ERROR);
  assert(Seq==0&&NcTxPipeClose(&Q,TRUE)==EFI_SUCCESS);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  assert(NcTxPipeSubmit(Q,&Seq,Payload,sizeof(Payload))==EFI_SUCCESS);
  assert(NcTxPipeClose(&Q,TRUE)!=EFI_SUCCESS);
  assert(CancelCount>=1);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  BusyOnce=1;
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  assert(BusyOnce==0 && Seq==1 && NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
  Reset();Seq=0;HoldNotify=TRUE;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  (void)NcTxPipePump(Q); (void)NcTxPipePump(Q); (void)NcTxPipePump(Q);
  assert(DeferredToken!=NULL);
  assert(Q->Ledger.Active==1u); /* terminal status alone must NOT free memory */
  {
    MOCK_EVENT *Ev=(MOCK_EVENT *)DeferredToken->Event;
    Ev->Cb(DeferredToken->Event,Ev->Ctx);
  }
  HoldNotify=FALSE;
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
  Reset();Seq=0;EventFailAfter=7u;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  assert(Q->Ledger.Capacity==7u && Q->Window.Capacity==7u);
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS && EventCount==0u);
  EventFailAfter=2u;Q=NULL;
  assert(NcTxPipeOpen(&U,&Q)==EFI_OUT_OF_RESOURCES);
  assert(Q==NULL && EventCount==0u);
  EventFailAfter=1000u;
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  {
    EFI_IPv4_ADDRESS dst={{192,168,10,100}};
    UINT8 Wire[1472];UINT64 RSeq=700ull;UINT32 Key;
    memset(Wire,0x7e,sizeof(Wire));
    NetCloneStoreU64Be(Wire,RSeq);NetCloneStoreU32Be(Wire+8,1460u);
    assert(NcBatchOffer(&RepairQueue,RSeq,1u,10u)==1);
    assert(NcBatchPeek(&RepairQueue,&RSeq,&Key));
    BusyOnce=1;
    assert(NcTxPipeTryRepair(Q,RSeq,Wire,sizeof(Wire),dst)==EFI_NOT_READY);
    assert(Q->Ledger.Active==0u&&RepairQueue.Count==1u);
    assert(NcTxPipeTryRepair(Q,RSeq,Wire,sizeof(Wire),dst)==EFI_SUCCESS);
    assert(NcBatchPop(&RepairQueue,&RSeq,&Key));NcBatchFlight(&RepairQueue,RSeq);
    assert(memcmp(&ExpectedDst[0],&dst,sizeof(dst))==0);
    dst.Addr[3]=101u;
    memset(Wire,0xcc,sizeof(Wire)); /* firmware owns a private copy */
    assert(NcBatchOffer(&RepairQueue,RSeq,2u,11u)==0);
    assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
    assert(Seq==1ull&&Q->Submitted==1ull&&Q->RepairSubmitted==1ull);
    assert(ExpectedDst[1].Addr[0]==239u);
    assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
    assert(Stats.McastBytesSent==16u&&Stats.McastPacketsSent==1u);
    assert(Stats.NackRetxTx==1u&&RepairQueue.InFlight==0u&&RepairQueue.AsyncSent==1u);
    assert(Stats.JobDataRepairs==1u);
    assert(Expected[0][12]==0x7e);
  }
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  {
    UINT8 Wire[12]={0};UINT64 RSeq=701ull;UINT32 Key;
    assert(NcBatchOffer(&RepairQueue,RSeq,1u,10u)==1);
    assert(NcTxPipeTryRepair(Q,RSeq,Wire,sizeof(Wire),NetCloneStreamDestination())==EFI_SUCCESS);
    assert(NcBatchPop(&RepairQueue,&RSeq,&Key));NcBatchFlight(&RepairQueue,RSeq);
    assert(NcTxPipeClose(&Q,TRUE)==EFI_SUCCESS);
    assert(RepairQueue.AsyncFailed==1u&&RepairQueue.InFlight==0u&&Stats.NackRetxFail==1u);
    assert(NcBatchOffer(&RepairQueue,RSeq,1u,20u)==1);
  }
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  FailSubmit=2u;FailComplete=2u;FailPoll=1u;
  memset(Payload,0x3c,sizeof(Payload));
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  memset(Payload,0xab,sizeof(Payload));
  assert(Seq==1u&&Q->Submitted==1u);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
  assert(Accepted==3u&&Count==0u&&EventCount==0u);
  assert(Stats.McastBytesSent==16u&&Stats.McastPacketsSent==1u);
  assert(memcmp(Expected[0],Expected[1],28u)==0&&memcmp(Expected[1],Expected[2],28u)==0);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  FailComplete=NC_TX_RETRY_LIMIT+1u;
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_DEVICE_ERROR);
  assert(Stats.McastPacketsSent==0u&&Count==0u&&EventCount==0u);
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  FailComplete=1u;
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  while(!Q->Slot[0].RetryPending)assert(NcTxPipePump(Q)==EFI_SUCCESS);
  assert(Q->Ledger.Active==1u&&Count==0u);
  assert(NcTxPipeClose(&Q,TRUE)!=EFI_SUCCESS&&Count==0u&&EventCount==0u&&Accepted==1u);
  /* A single driver outage can fail many completed tokens in one
   * iteration. Block new sends until every original is accounted for.
   * The mock checks out-of-order ownership and immutable payloads. */
  Reset();Seq=0;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  Q->Window.Current=16u;PollPeriod=1u;
  for(I=0;I<16u;I++)assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  FailComplete=16;
  for(I=0;I<16u;I++)assert(NcTxPipePump(Q)==EFI_SUCCESS);
  assert(!Count && Accepted==16u && Q->Recovering==16u);
  assert(Q->Window.Current==1u && Q->FaultLogs==1u && Q->FaultEvents==16u);
  assert(NcTxPipeTryRepair(Q,10u,Expected[0],28u,NetCloneStreamDestination())==EFI_NOT_READY);
  assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
  assert(Q->Recovering==0u && Q->Completed==16u && Q->RetryRecovered==16u);
  assert(Q->FaultLogs==1u && Accepted==33u && Seq==17u);
  assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS && Count==0u && EventCount==0u);
  assert(Stats.McastPacketsSent==17u);
  puts("DEVICE_FAULT_BURST_DRAIN_AND_LOG_BUDGET_PASS");
  CheckRefill(&U,TRUE,1u);
  CheckRefill(&U,FALSE,1u);
  CheckRefill(&U,FALSE,3u);
  /* A pending repair must be seen even when the following forward submit
   * completes synchronously. It must not inflate forward byte accounting. */
  Reset();Seq=0u;
  assert(NcTxPipeOpen(&U,&Q)==EFI_SUCCESS);
  {
    UINT8 Wire[12]={0};UINT64 RSeq=702ull;UINT32 Key;
    assert(NcBatchOffer(&RepairQueue,RSeq,1u,10u)==1);
    assert(NcTxPipeTryRepair(Q,RSeq,Wire,sizeof(Wire),NetCloneStreamDestination())==EFI_SUCCESS);
    assert(NcBatchPop(&RepairQueue,&RSeq,&Key));NcBatchFlight(&RepairQueue,RSeq);
    CompleteOnSubmit=TRUE;
    assert(NcTxPipeSubmit(Q,&Seq,Payload,16u)==EFI_SUCCESS);
    assert(Q->MaxInflight==1u && Q->PeakScans==1u);
    assert(NcTxPipeClose(&Q,FALSE)==EFI_SUCCESS);
    assert(Stats.McastBytesSent==16u && Stats.NackRetxTx==1u && EventCount==0u);
    assert(!Stats.JobDataRepairs);
    NetCloneStoreU32Be(Wire+8,NC_STREAM_ZERO_1M_MARKER);
    assert(NcBatchDataRecord(Wire));
  }
  puts("FORWARD_TX_RETRY_IMMUTABLE_EXACT_ACCOUNTING_AND_ABORT_PASS");
  puts("SHARED_TX_REPAIR_OWNERSHIP_BACKPRESSURE_CANCEL_PASS");
  puts("TX pipeline native mock: 40 packets, immutable buffers, OOO, EFI_NOT_READY, deferred callback, cancel PASS");
  return 0;
}
