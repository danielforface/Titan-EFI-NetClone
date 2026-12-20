/** @file
 * TITAN UDP4 bounded transmit pipeline. Include inside NetCloneApp.c after
 * UDP4 cancel/drain helper; no protocol or wire-format change.
 */
#ifndef NETCLONE_UDP_TX_PIPELINE_H
#define NETCLONE_UDP_TX_PIPELINE_H
#include "NetCloneTxLedger.h"
#include "NetCloneTxWindow.h"
#define NC_TX_PIPE_DEPTH 64u
#define NC_TX_PIPE_TIMEOUT_US 3000000ull
#define NC_TX_RETRY_LIMIT 8u
#define NC_TX_PIPE_PACKET_BYTES (NETCLONE_HEADER_SIZE + NETCLONE_SEND_CHUNK_BYTES)
typedef struct {
  EFI_UDP4_COMPLETION_TOKEN Token;
  EFI_UDP4_TRANSMIT_DATA Data;
  EFI_UDP4_SESSION_DATA Session;
  NETCLONE_TX_CONTEXT Callback;
  EFI_EVENT Event;
  UINT8 Packet[NC_TX_PIPE_PACKET_BYTES];
  UINT64 Generation;
  UINT64 Sequence;
  UINT32 DataBytes;
  UINT64 SubmittedUs;
  BOOLEAN InFlight;
  BOOLEAN Repair,RetryPending;
  UINT32 RetryAttempts;
  UINT64 RetrySinceUs,RetryDueUs;
} NC_TX_PIPE_SLOT;
typedef struct {
  NC_TX_LEDGER Ledger;
  NC_TX_WINDOW Window;
  NC_TX_PIPE_SLOT Slot[NC_TX_PIPE_DEPTH];
  EFI_UDP4_PROTOCOL *Udp4;
  EFI_STATUS Error;
  UINT64 Submitted;
  UINT64 Completed;
  UINT32 RepairActive;
  UINT64 RepairSubmitted,RepairCompleted,RepairFailed;
  UINT64 MaxInflight;
  UINT64 PeakScans,RefillReady;
  BOOLEAN PeakDirty;
  UINT64 BusyWaitUs;
  UINT64 BusyPolls;
  UINT64 PumpCalls;
  UINT64 PollFaultSinceUs,PollFaults,RetryAccepted,RetryRecovered,RetryExhausted;
  /* One fault epoch per device queue. No new records or repairs can
   * outrun a failed forward token while the device is under pressure. */
  UINT32 Recovering;
  UINT64 QuietUntilUs,FaultLogUs,FaultEvents,FaultLogs;
  BOOLEAN Aborting;
  VOID (*Service)(VOID *Context);
  VOID *ServiceContext;
} NC_TX_PIPE;
STATIC NC_TX_PIPE *gNcActiveTxPipe = NULL;
STATIC EFI_STATUS NcTxPipeOpen(EFI_UDP4_PROTOCOL *Udp4, NC_TX_PIPE **Out)
{
  NC_TX_PIPE *Q;
  UINTN I;
  EFI_STATUS S;
  if(!Udp4 || !Out) return EFI_INVALID_PARAMETER;
  *Out=NULL;
  Q=AllocateZeroPool(sizeof(*Q));
  if(!Q) return EFI_OUT_OF_RESOURCES;
  Q->Udp4=Udp4; Q->Error=EFI_SUCCESS;
  /* Allocate a safe RESOURCE CAPACITY, not a fixed transmit window.
   * On resource-constrained firmware accept fewer events, down to four;
   * below that, the caller returns to the existing serial path. */
  for(I=0u;I<NC_TX_PIPE_DEPTH;I++)
  {
    S=gBS->CreateEvent(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,
                       NetCloneOnTxComplete,&Q->Slot[I].Callback,&Q->Slot[I].Event);
    if(EFI_ERROR(S))
    {
      if(I>=4u)break;
      while(I>0u)gBS->CloseEvent(Q->Slot[--I].Event);
      FreePool(Q);
      return S;
    }
  }
  NcTxLedgerInit(&Q->Ledger,(UINT32)I);
  NcTxWindowInit(&Q->Window,(UINT32)I);
  *Out=Q;
  return EFI_SUCCESS;
}
/* Device/queue faults are recoverable only with bounded retries and
 * ownership proven retired. Never retry an explicit cancellation. */
STATIC BOOLEAN NcTxPipeRetryable(EFI_STATUS S)
{
  return (BOOLEAN)(S==EFI_DEVICE_ERROR || S==EFI_TIMEOUT ||
                   S==EFI_OUT_OF_RESOURCES || S==EFI_NOT_READY);
}
STATIC UINT64 NcTxPipeRetryDelay(UINT32 N)
{
  return 1000ull << (N>6u?6u:N);
}
/* A burst of asynchronous failures is one device-pressure episode.
 * Serial output and resubmissions must not multiply by queue depth. */
STATIC BOOLEAN NcTxPipePressure(NC_TX_PIPE *Q,UINT64 Now,UINT32 Attempt)
{
  UINT64 Until=Now+NcTxPipeRetryDelay(Attempt);
  if(Until>Q->QuietUntilUs)Q->QuietUntilUs=Until;
  NcTxWindowNotReady(&Q->Window);
  Q->Window.Current=1u;
  Q->FaultEvents++;
  if(Q->FaultLogs!=0ull && Now-Q->FaultLogUs<250000ull)return FALSE;
  Q->FaultLogUs=Now;
  Q->FaultLogs++;
  return TRUE;
}
STATIC VOID NcTxPipeFail(NC_TX_PIPE *Q,EFI_STATUS S)
{
  if(!EFI_ERROR(Q->Error))Q->Error=S;
}
/* No buffer / token is returned to the pool while UEFI owns it. */
STATIC EFI_STATUS NcTxPipePump(NC_TX_PIPE *Q)
{
  UINTN I;
  EFI_STATUS PollStatus;
  if(!Q) return EFI_INVALID_PARAMETER;
  {
    UINT64 Begin=NetCloneGetTimeUs();
    PollStatus=Q->Udp4->Poll(Q->Udp4);
    if(gServerStats && gServerStats->McastSending)
    {
      gServerStats->TxApiPollUs+=NetCloneGetTimeUs()-Begin;
      gServerStats->TxApiPollCalls++;
    }
  }
  Q->PumpCalls++;

  if(PollStatus==EFI_SUCCESS || PollStatus==EFI_NOT_READY)
    Q->PollFaultSinceUs=0ull;
  else if(EFI_ERROR(PollStatus))
  {
    UINT64 Now=NetCloneGetTimeUs();
    Q->PollFaults++;
    if(Q->PollFaultSinceUs==0ull)Q->PollFaultSinceUs=Now;
    if(!NcTxPipeRetryable(PollStatus) ||
       Now-Q->PollFaultSinceUs>=NC_TX_PIPE_TIMEOUT_US)
      NcTxPipeFail(Q,PollStatus);
    else if(Q->PollFaults==1ull)
    {
      NcTxWindowNotReady(&Q->Window);
      Print(L"TX_POLL_RECOVERY status=%r\n",PollStatus);
    }
  }
  for(I=0u;I<Q->Ledger.Capacity;I++)
  {
    NC_TX_PIPE_SLOT *P=&Q->Slot[I];
    EFI_STATUS Done;
    if(!P->InFlight) continue;
    Done=P->Token.Status;
    /* Terminal status alone does not prove EFI event callback has retired.
     * Never recycle packet memory until completion notification executed. */
    if(Done==EFI_NOT_READY || !P->Callback.Done) continue;
    if(!NcTxLedgerComplete(&Q->Ledger,(UINT32)I,P->Generation,
                            (int)!EFI_ERROR(Done)))
    {
      Q->Error=EFI_COMPROMISED_DATA;
      continue;
    }
    /* A forward record already has a sequence assigned. Retain and retry
     * it byte-for-byte before allowing EOF. Repair failures are re-requestable. */
    if(!P->Repair && EFI_ERROR(Done) && !Q->Aborting &&
       !EFI_ERROR(Q->Error) && NcTxPipeRetryable(Done))
    {
      UINT64 Now=NetCloneGetTimeUs();
      if(P->RetryAttempts==0u)P->RetrySinceUs=Now;
      if(P->RetryAttempts<NC_TX_RETRY_LIMIT &&
         Now-P->RetrySinceUs<NC_TX_PIPE_TIMEOUT_US &&
         NcTxLedgerRetry(&Q->Ledger,(UINT32)I,P->Generation))
      {
        if(P->RetryAttempts==0u)Q->Recovering++;
        P->RetryAttempts++;
        P->RetryDueUs=Now+NcTxPipeRetryDelay(P->RetryAttempts);
        P->RetryPending=TRUE;P->InFlight=FALSE;
        if(NcTxPipePressure(Q,Now,P->RetryAttempts))
          Print(L"TX_FORWARD_RETRY seq=%lu attempt=%u status=%r\n",
              P->Sequence,P->RetryAttempts,Done);
        continue;
      }
      Q->RetryExhausted++;
    }
    if(!NcTxLedgerRelease(&Q->Ledger,(UINT32)I,P->Generation))
    {
      Q->Error=EFI_COMPROMISED_DATA;
      continue;
    }
    if(P->Repair)
    {
      Q->RepairActive--;
      if(!EFI_ERROR(Done)){Q->RepairCompleted++;NcTxWindowCompletion(&Q->Window);}
      else {Q->RepairFailed++;if(NcTxPipeRetryable(Done))NcTxWindowNotReady(&Q->Window);}
      if(gNcBatchRepair!=NULL)NcBatchDone(gNcBatchRepair,P->Sequence,(UINT32)(NetCloneGetTimeUs()/1000ull),!EFI_ERROR(Done));
      if(gServerStats && gServerStats->McastSending)
      {
        if(EFI_ERROR(Done))gServerStats->NackRetxFail++;
        else {
          gServerStats->NackRetxTx++;
          if(NcBatchDataRecord(P->Packet))gServerStats->JobDataRepairs++;
        }
      }
      P->InFlight=FALSE;
      continue;
    }
    if(P->RetryAttempts!=0u && Q->Recovering!=0u)Q->Recovering--;
    if(EFI_ERROR(Done) && !EFI_ERROR(Q->Error)) Q->Error=Done;
    if(!EFI_ERROR(Done))
    {
      NcTxWindowCompletion(&Q->Window);
      Q->Completed++;
      if(P->RetryAttempts!=0u)Q->RetryRecovered++;
      if(gServerStats && gServerStats->McastSending)
      {
        UINT64 Latency=NetCloneGetTimeUs()-P->SubmittedUs;
        gServerStats->HotpathTxCount++;
        gServerStats->HotpathTxWaitUs+=Latency;
        if(Latency>gServerStats->HotpathTxPeakUs)
          gServerStats->HotpathTxPeakUs=Latency;
        gServerStats->McastPacketsSent++;
        gServerStats->McastBytesSent+=P->DataBytes;
      }
    }
    P->InFlight=FALSE;
  }
  {
    UINT32 Active=0u;
    for(I=0u;I<Q->Ledger.Capacity;I++)
      if(Q->Slot[I].InFlight)Active++;
    for(I=0u;I<Q->Ledger.Capacity;I++)
    {
      NC_TX_PIPE_SLOT *P=&Q->Slot[I];
      EFI_STATUS S;
      UINT64 Now;
      if(!P->RetryPending)continue;
      Now=NetCloneGetTimeUs();
      if(Q->Aborting || EFI_ERROR(Q->Error) ||
         Now-P->RetrySinceUs>=NC_TX_PIPE_TIMEOUT_US)
      {
        if(!EFI_ERROR(Q->Error))NcTxPipeFail(Q,Q->Aborting?EFI_ABORTED:EFI_TIMEOUT);
        Q->RetryExhausted++;
      }
      else
      {
        if(Now<P->RetryDueUs || Now<Q->QuietUntilUs || Active!=0u)continue;
        P->Callback.Done=FALSE;P->Token.Status=EFI_NOT_READY;
        S=Q->Udp4->Transmit(Q->Udp4,&P->Token);
        if(!EFI_ERROR(S) && S!=EFI_NOT_READY)
        {
          if(!NcTxLedgerSubmit(&Q->Ledger,(UINT32)I,P->Generation,Now))
            for(;;)gBS->Stall(1000000u);
          P->SubmittedUs=Now;P->InFlight=TRUE;P->RetryPending=FALSE;
          Q->RetryAccepted++;Active++;
          Q->PeakDirty=TRUE;
          continue;
        }
        if(NcTxPipeRetryable(S) &&
           (S==EFI_NOT_READY || P->RetryAttempts<NC_TX_RETRY_LIMIT))
        {
          if(S!=EFI_NOT_READY)P->RetryAttempts++;
          P->RetryDueUs=Now+NcTxPipeRetryDelay(P->RetryAttempts);
          (VOID)NcTxPipePressure(Q,Now,P->RetryAttempts);
          continue;
        }
        NcTxPipeFail(Q,S);Q->RetryExhausted++;
      }
      P->RetryPending=FALSE;
      if(Q->Recovering!=0u)Q->Recovering--;
      if(!NcTxLedgerRelease(&Q->Ledger,(UINT32)I,P->Generation))
        Q->Error=EFI_COMPROMISED_DATA;
    }
  }
  if(Q->Service && ((Q->PumpCalls & 63ull)==0ull) && !EFI_ERROR(Q->Error) && !Q->Aborting)
    Q->Service(Q->ServiceContext);
  return Q->Error;
}
STATIC EFI_STATUS NcTxPipeWaitRoom(NC_TX_PIPE *Q)
{
  UINT64 Start=NetCloneGetTimeUs();
  while(Q->Recovering!=0u || Q->Ledger.Active>=Q->Window.Current)
  {
    EFI_STATUS S=NcTxPipePump(Q);
    if(EFI_ERROR(S)) return S;
    if(NetCloneGetTimeUs()-Start>=NC_TX_PIPE_TIMEOUT_US) return EFI_TIMEOUT;
    Q->BusyPolls++;
    /* Poll can retire a whole window, or its service callback can consume
     * newly freed room. Recheck AFTER both, including any window shrink.
     * Only stall and report pressure if we really are still blocked. */
    if(Q->Recovering==0u && Q->Ledger.Active<Q->Window.Current)
    {
      Q->RefillReady++;
      break;
    }
    if(gServerStats && gServerStats->McastSending)gServerStats->HotpathTxNotReady++;
    gBS->Stall(10u);
  }
  Q->BusyWaitUs+=NetCloneGetTimeUs()-Start;
  return Q->Error;
}
STATIC EFI_STATUS NcTxPipeSubmit(NC_TX_PIPE *Q,UINT64 *Seq,
                                 CONST VOID *Payload,UINT32 Bytes)
{
  UINT32 Index;
  UINT64 Gen;
  NC_TX_PIPE_SLOT *P;
  EFI_STATUS S;
  UINT64 Start;
  UINT32 SubmitFaults=0u;
  if(!Q || !Seq ||
     (Bytes>NETCLONE_SEND_CHUNK_BYTES && Bytes!=NC_STREAM_ZERO_1M_MARKER) ||
     (Bytes && Bytes!=NC_STREAM_ZERO_1M_MARKER && !Payload))
    return EFI_INVALID_PARAMETER;
  S=NcTxPipeWaitRoom(Q);
  if(EFI_ERROR(S)) return S;
  if(!NcTxLedgerReserve(&Q->Ledger,*Seq,Bytes,&Index,&Gen)) return EFI_OUT_OF_RESOURCES;
  P=&Q->Slot[Index];
  P->Repair=FALSE;P->RetryPending=FALSE;P->RetryAttempts=0u;
  P->RetrySinceUs=P->RetryDueUs=0ull;
  P->Generation=Gen;P->Sequence=*Seq;P->DataBytes=(Bytes==NC_STREAM_ZERO_1M_MARKER)?0u:Bytes;
  NetCloneStoreU64Be(P->Packet,*Seq);
  NetCloneStoreU32Be(P->Packet+8u,Bytes);
  if(Bytes && Bytes!=NC_STREAM_ZERO_1M_MARKER)
    CopyMem(P->Packet+NETCLONE_HEADER_SIZE,Payload,Bytes);
  ZeroMem(&P->Session,sizeof(P->Session));
  P->Session.SourcePort=NETCLONE_UDP_PORT;
  P->Session.DestinationPort=NETCLONE_UDP_PORT;
  P->Session.DestinationAddress=NetCloneStreamDestination();
  ZeroMem(&P->Data,sizeof(P->Data));
  P->Data.UdpSessionData=&P->Session;
  P->Data.DataLength=NETCLONE_HEADER_SIZE+P->DataBytes;
  P->Data.FragmentCount=1u;
  P->Data.FragmentTable[0].FragmentBuffer=P->Packet;
  P->Data.FragmentTable[0].FragmentLength=NETCLONE_HEADER_SIZE+P->DataBytes;
  ZeroMem(&P->Token,sizeof(P->Token));
  P->Callback.Done=FALSE;P->Callback.Token=&P->Token;
  P->Token.Event=P->Event;
  P->Token.Packet.TxData=&P->Data;
  P->Token.Status=EFI_NOT_READY;
  Start=NetCloneGetTimeUs();
  for(;;)
  {
    {
      UINT64 Begin=NetCloneGetTimeUs();
      S=Q->Udp4->Transmit(Q->Udp4,&P->Token);
      if(gServerStats && gServerStats->McastSending)
      {
        UINT64 Cost=NetCloneGetTimeUs()-Begin;
        gServerStats->TxApiSubmitUs+=Cost;
        gServerStats->TxApiSubmitCalls++;
        if(Cost>gServerStats->TxApiSubmitPeakUs)
          gServerStats->TxApiSubmitPeakUs=Cost;
      }
    }
    if(S==EFI_SUCCESS || !NcTxPipeRetryable(S))break;
    if(S!=EFI_NOT_READY)
    {
      if(++SubmitFaults>=NC_TX_RETRY_LIMIT)break;
      if(NcTxPipePressure(Q,NetCloneGetTimeUs(),SubmitFaults))
        Print(L"TX_SUBMIT_RETRY seq=%lu attempt=%u status=%r\n",*Seq,SubmitFaults,S);
    }
    else NcTxWindowNotReady(&Q->Window);
    if(gServerStats && gServerStats->McastSending)gServerStats->HotpathTxNotReady++;
    if(NetCloneGetTimeUs()-Start>=NC_TX_PIPE_TIMEOUT_US)
    { (VOID)NcTxLedgerRelease(&Q->Ledger,Index,Gen);return EFI_TIMEOUT; }
    S=NcTxPipePump(Q);
    if(EFI_ERROR(S)) { (VOID)NcTxLedgerRelease(&Q->Ledger,Index,Gen);return S; }
    /* The current forward slot is reserved, not submitted. Pump all
     * older faults before retrying it, even if more than one retired. */
    while(Q->Recovering!=0u)
    {
      gBS->Stall(20u);
      S=NcTxPipePump(Q);
      if(EFI_ERROR(S) || NetCloneGetTimeUs()-Start>=NC_TX_PIPE_TIMEOUT_US)
      {
        (VOID)NcTxLedgerRelease(&Q->Ledger,Index,Gen);
        return EFI_ERROR(S)?S:EFI_TIMEOUT;
      }
    }
    gBS->Stall(SubmitFaults?(UINTN)NcTxPipeRetryDelay(SubmitFaults):20u);
    P->Callback.Done=FALSE;P->Token.Status=EFI_NOT_READY;
  }
  if(S==EFI_NOT_READY || EFI_ERROR(S))
  {
    (VOID)NcTxLedgerRelease(&Q->Ledger,Index,Gen);
    return S;
  }
  if(!NcTxLedgerSubmit(&Q->Ledger,Index,Gen,Start))
  {
    /* Firmware accepted submission, so memory must NEVER be freed. */
    for(;;)gBS->Stall(1000000u);
  }
  P->SubmittedUs=Start;
  P->InFlight=TRUE;
  Q->Submitted++; (*Seq)++;
  /* Count only firmware PENDING tokens, not unrecycled terminal slots.
   * An already-completed token still sitting in the ledger is not real
   * concurrent outstanding work and must not inflate the performance proof.
   * Ledger.Active bounds pending tokens, including repairs and retries.
   * Without a new pending submission, prior tokens can only retire. Mark
   * submissions outside this sampling site dirty until the next forward
   * sample. This changes no token ownership or callback requirements. */
  if(Q->Ledger.Active>Q->MaxInflight &&
     (Q->PeakDirty || P->Token.Status==EFI_NOT_READY))
  {
    UINTN J;
    UINT64 Pending=0ull;
    Q->PeakScans++;
    for(J=0u;J<Q->Ledger.Capacity;J++)
      if(Q->Slot[J].InFlight && Q->Slot[J].Token.Status==EFI_NOT_READY)
        Pending++;
    if(Pending>Q->MaxInflight)Q->MaxInflight=Pending;
  }
  Q->PeakDirty=FALSE;
  /* IMPORTANT: never immediately Poll after every accepted Submit.
   * Doing so retires each request before the next is queued and silently
   * turns the otherwise-correct async engine back into a serial sender.
   * Progress comes from bounded queue backpressure, explicit pacing polls,
   * and the mandatory pre-EOF / abort drain. */
  return EFI_SUCCESS;
}
/* Same ledger and independent packet storage. Nonblocking; never recursively
 * pump. At window=1 permit a repair to make progress; otherwise leave room
 * for forward traffic. Terminal repair errors remain retryable. */
STATIC EFI_STATUS NcTxPipeTryRepair(NC_TX_PIPE *Q,UINT64 Seq,
                                    CONST UINT8 *Packet,UINT32 Len,EFI_IPv4_ADDRESS Dst)
{
  UINT32 Index;UINT64 Gen,Begin;
  NC_TX_PIPE_SLOT *P;EFI_STATUS S;
  if(!Q || !Packet || Len<NETCLONE_HEADER_SIZE || Len>NC_TX_PIPE_PACKET_BYTES)
    return EFI_INVALID_PARAMETER;
  if(EFI_ERROR(Q->Error))return Q->Error;
  if(Q->Recovering!=0u || Q->Ledger.Active>=Q->Window.Current ||
     (Q->Window.Current>1u && Q->Ledger.Active+1u>=Q->Window.Current))
    return EFI_NOT_READY;
  if(!NcTxLedgerReserve(&Q->Ledger,Seq,0u,&Index,&Gen))return EFI_NOT_READY;
  P=&Q->Slot[Index];
  P->Repair=TRUE;P->RetryPending=FALSE;P->RetryAttempts=0u;
  P->Generation=Gen;P->Sequence=Seq;P->DataBytes=0u;
  CopyMem(P->Packet,Packet,Len);
  ZeroMem(&P->Session,sizeof(P->Session));
  P->Session.SourcePort=NETCLONE_UDP_PORT;
  P->Session.DestinationPort=NETCLONE_UDP_PORT;
  /* Destination is slot-owned just like the immutable packet bytes. */
  P->Session.DestinationAddress=Dst;
  ZeroMem(&P->Data,sizeof(P->Data));
  P->Data.UdpSessionData=&P->Session;P->Data.DataLength=Len;
  P->Data.FragmentCount=1u;P->Data.FragmentTable[0].FragmentBuffer=P->Packet;
  P->Data.FragmentTable[0].FragmentLength=Len;
  ZeroMem(&P->Token,sizeof(P->Token));
  P->Callback.Done=FALSE;P->Callback.Token=&P->Token;
  P->Token.Event=P->Event;P->Token.Packet.TxData=&P->Data;P->Token.Status=EFI_NOT_READY;
  Begin=NetCloneGetTimeUs();
  S=Q->Udp4->Transmit(Q->Udp4,&P->Token);
  if(gServerStats && gServerStats->McastSending)
  {
    UINT64 Cost=NetCloneGetTimeUs()-Begin;
    gServerStats->TxApiSubmitUs+=Cost;gServerStats->TxApiSubmitCalls++;
    if(Cost>gServerStats->TxApiSubmitPeakUs)gServerStats->TxApiSubmitPeakUs=Cost;
  }
  if(S==EFI_NOT_READY || EFI_ERROR(S))
  {
    (VOID)NcTxLedgerRelease(&Q->Ledger,Index,Gen);
    if(S==EFI_NOT_READY)NcTxWindowNotReady(&Q->Window);
    return S;
  }
  if(!NcTxLedgerSubmit(&Q->Ledger,Index,Gen,Begin))
    for(;;)gBS->Stall(1000000u);
  P->SubmittedUs=Begin;P->InFlight=TRUE;
  Q->PeakDirty=TRUE;
  Q->RepairActive++;Q->RepairSubmitted++;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS NcTxPipeDrain(NC_TX_PIPE *Q,BOOLEAN Abort)
{
  UINT64 Start;
  UINTN I;
  if(!Q) return EFI_SUCCESS;
  Start=NetCloneGetTimeUs();
  Q->Aborting=Abort;
  if(Abort)
    for(I=0u;I<NC_TX_PIPE_DEPTH;I++)
      if(Q->Slot[I].InFlight && Q->Slot[I].Token.Status==EFI_NOT_READY)
      {
        (VOID)NcTxLedgerCancelRequested(&Q->Ledger,(UINT32)I,Q->Slot[I].Generation);
        (VOID)Q->Udp4->Cancel(Q->Udp4,&Q->Slot[I].Token);
      }
  while(!NcTxLedgerDrained(&Q->Ledger))
  {
    (VOID)NcTxPipePump(Q);
    if(NetCloneGetTimeUs()-Start>=NC_TX_PIPE_TIMEOUT_US)
    {
      for(I=0u;I<NC_TX_PIPE_DEPTH;I++)
        if(Q->Slot[I].InFlight && Q->Slot[I].Token.Status==EFI_NOT_READY)
          (VOID)NetCloneUdp4CancelAndDrain(Q->Udp4,&Q->Slot[I].Token);
      Q->Aborting=TRUE;
      (VOID)NcTxPipePump(Q);
      if(!NcTxLedgerDrained(&Q->Ledger))
      {
        Print(L"FATAL_TX_PIPE_UNDRAINED: firmware retains packet ownership\n");
        for(;;)gBS->Stall(1000000u);
      }
      return EFI_TIMEOUT;
    }
    gBS->Stall(25u);
  }
  return Q->Error;
}
STATIC EFI_STATUS NcTxPipeClose(NC_TX_PIPE **Ptr,BOOLEAN Abort)
{
  EFI_STATUS S;
  UINTN I;
  NC_TX_PIPE *Q;
  if(!Ptr || !*Ptr) return EFI_SUCCESS;
  Q=*Ptr;
  Q->Service=NULL; /* no fresh repair submissions during terminal drain */
  S=NcTxPipeDrain(Q,Abort);
  if(!EFI_ERROR(S) && (Q->RepairActive!=0u || Q->RepairSubmitted!=Q->RepairCompleted+Q->RepairFailed))S=EFI_DEVICE_ERROR;
  Print(L"TX_PRESSURE_RESULT events=%lu printed=%lu remaining=%u\n",Q->FaultEvents,Q->FaultLogs,Q->Recovering);
  Print(L"TX_RETRY_RESULT accepted=%lu recovered=%lu exhausted=%lu pollFaults=%lu\n",
        Q->RetryAccepted,Q->RetryRecovered,Q->RetryExhausted,Q->PollFaults);
  Print(L"TX_REPAIR_PIPE_RESULT submitted=%lu completed=%lu failed=%lu\n",Q->RepairSubmitted,Q->RepairCompleted,Q->RepairFailed);
  Print(L"TX_REFILL_RESULT polls=%lu ready=%lu stillFull=%lu peakScans=%lu submissions=%lu\n",
        Q->BusyPolls,Q->RefillReady,Q->BusyPolls-Q->RefillReady,Q->PeakScans,Q->Submitted);
  if(!EFI_ERROR(S) && Q->Submitted!=Q->Completed) S=EFI_DEVICE_ERROR;
  Print(L"TX_PIPE_RESULT submitted=%lu completed=%lu maxActive=%lu backpressureUs=%lu polls=%lu windowPeak=%u windowFinal=%u backoffs=%u capacity=%u status=%r\n",
        Q->Submitted,Q->Completed,Q->MaxInflight,Q->BusyWaitUs,Q->BusyPolls,
        Q->Window.Peak,Q->Window.Current,Q->Window.Backoffs,Q->Ledger.Capacity,S);
  for(I=0u;I<Q->Ledger.Capacity;I++)gBS->CloseEvent(Q->Slot[I].Event);
  FreePool(Q);*Ptr=NULL;
  return S;
}
#endif
