"""Run firmware RX wake and catchup functions with a deterministic TPL shim."""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

APP = (pathlib.Path(__file__).resolve().parents[1] / "NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")


def firmware(name):
    start = APP.index(name)
    return APP[start:APP.index("\n}", start) + 2] + "\n"


SHIM = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
typedef int BOOLEAN,EFI_TPL;
typedef size_t UINTN;
#define NETCLONE_RX_RING 64u
typedef uint64_t UINT64;
typedef void *EFI_EVENT;
#define STATIC static
#define VOID void
#define IN
#define EFIAPI
#define TRUE 1
#define FALSE 0
#define TPL_CALLBACK 8
typedef struct { volatile BOOLEAN Done;UINTN Index; } NETCLONE_RX_CONTEXT;
typedef struct Udp EFI_UDP4_PROTOCOL;
struct Udp { int (*Poll)(EFI_UDP4_PROTOCOL *); };
typedef struct {
    EFI_UDP4_PROTOCOL *Udp4;
    UINT64 *Tank;
    BOOLEAN IngressActive;
    UINT64 LastAppDrainUs,AppDrains,IngressFloor,WakeDrains,CatchupPolls;
    UINT64 DrainGapUs,ActiveDrains,LastFullDrainUs,SingleDrains;
    UINTN RxRingCount;BOOLEAN WakeHarvest;
} NETCLONE_PUMP_CONTEXT;
static NETCLONE_PUMP_CONTEXT Pump,*gNcActiveRxPump=&Pump;
static NETCLONE_RX_CONTEXT Rx;
static UINT64 Now,Polls,Tank;
static EFI_TPL Tpl;
static UINT64 NetCloneGetTimeUs(void){return Now;}
static UINT64 NetCloneTankUsedBytes(UINT64 *T){return *T;}
static EFI_TPL raise_tpl(EFI_TPL New){
    assert(New==TPL_CALLBACK && Tpl==0);
    Tpl=New;
    return 0;
}
static void restore(EFI_TPL Old){
    assert(Old==0 && Tpl==TPL_CALLBACK);
    Tpl=Old;
}
static struct Services {EFI_TPL (*RaiseTPL)(EFI_TPL);void (*RestoreTPL)(EFI_TPL);}
    Bs={raise_tpl,restore},*gBS=&Bs;
"""

PUMP = r"""
static void NetClonePumpTimerHandler(EFI_EVENT E,NETCLONE_PUMP_CONTEXT *P){
    assert(!E && P==&Pump && Tpl==TPL_CALLBACK);
    UINTN Limit,First=NcRxWakeRange(P,&Limit);
    if(gNcRxWake)assert(First<=Rx.Index && Rx.Index<Limit);
    if(!P->WakeHarvest)assert(First==0u && Limit==NETCLONE_RX_RING);
    gNcRxWake=FALSE;
    if(Rx.Done){Rx.Done=FALSE;(*P->Tank)++;}
}
static int poll(EFI_UDP4_PROTOCOL *U){
    assert(U==Pump.Udp4 && !Tpl);
    Polls++;
    NetCloneOnRxComplete(NULL,&Rx);
    return 0;
}
"""

CASE = r"""
int main(void){
    EFI_UDP4_PROTOCOL U={poll},Other={poll};
    Pump.Udp4=&U;Pump.Tank=&Tank;
    UINTN Limit;
    Pump.RxRingCount=NETCLONE_RX_RING;Rx.Index=63;
    Now=100;
    NcClientRxDrainAfterPoll(&U);
    assert(Pump.AppDrains==1 && !gNcRxWake);
    Now=101;
    NetCloneOnRxComplete(NULL,&Rx);
    NcClientRxDrainAfterPoll(&U);
    assert(Rx.Done && gNcRxWake && Tank==0);
    NcRxPublishFloor(&Pump,1);
    NcClientRxDrainAfterPoll(&Other);
    assert(Rx.Done && gNcRxWake && !Tank);
    NcClientRxDrainAfterPoll(&U);
    assert(!gNcRxWake && Tank==1 && Pump.WakeDrains==1);
    NetCloneOnRxComplete(NULL,&Rx);
    NcClientRxDrainAfterPoll(&U);
    assert(gNcRxWake && Tank==1 && Pump.AppDrains==2);
    Tank=0;
    assert(Pump.SingleDrains==1 && Pump.LastFullDrainUs==100);
    NetCloneOnRxComplete(NULL,&Rx);
    assert(gNcRxSingle==NETCLONE_RX_RING);
    NcClientRxDrainAfterPoll(&U);
    assert(!gNcRxWake && Tank==1 && Pump.WakeDrains==2);
    assert(Pump.SingleDrains==1 && !Pump.WakeHarvest);
    Tank=0;
    NcClientRxDrainAfterPoll(&U);
    assert(Pump.AppDrains==3);
    Now=200;NcRxPollCatchup(&Pump,2,Now);
    assert(Polls==0 && Pump.IngressFloor==1);
    Now=201;NcRxPollCatchup(&Pump,1,Now);
    assert(Polls==0);
    NcRxPollCatchup(&Pump,2,Now);
    assert(Polls==1 && Pump.IngressFloor==2 && Tank==1 && !Tpl);
    /* A contiguous backlog of 4,096 records with 10 us work per record.
     * The old loop had no application polls until the next disk slice. */
    for(UINT64 n=1;n<=4096;n++){
        Now+=10;
        NcRxPollCatchup(&Pump,2+n,Now);
        assert(Now-Pump.LastAppDrainUs<100 && Pump.IngressFloor<=2+n);
    }
    assert(Polls==410 && Tank==410 && Pump.CatchupPolls==410);
    assert(!Tpl && !Rx.Done && !gNcRxWake);
    Pump.WakeHarvest=TRUE;
    for(UINTN i=0;i<NETCLONE_RX_RING;i++){
        Rx.Index=i;
        NetCloneOnRxComplete(NULL,&Rx);
        assert(NcRxWakeRange(&Pump,&Limit)==i && Limit==i+1);
        NetCloneOnRxComplete(NULL,&Rx);
        assert(NcRxWakeRange(&Pump,&Limit)==0u && Limit==NETCLONE_RX_RING);
        gNcRxWake=FALSE;
    }
    Pump.WakeHarvest=FALSE;
    gNcActiveRxPump=NULL;
    NetCloneOnRxComplete(NULL,&Rx);
    NcClientRxDrainAfterPoll(&U);
    assert(gNcRxWake && Rx.Done && Tank==410);
    return 0;
}
"""


def program():
    return (SHIM + firmware("STATIC volatile BOOLEAN gNcRxWake=")
            + firmware("STATIC UINTN NcRxWakeRange(") + PUMP
            + firmware("STATIC VOID NcRxPublishFloor(")
            + firmware("STATIC VOID NcClientRxDrainAfterPoll(EFI_UDP4_PROTOCOL *Udp4)\n{")
            + firmware("STATIC VOID NcRxPollCatchup(") + CASE)


class RxWake(unittest.TestCase):
    def test_worker_contract(self):
        timer = firmware("STATIC VOID EFIAPI NetClonePumpTimerHandler(IN EFI_EVENT Event, IN VOID *Context)\n{")
        self.assertLess(timer.index("gNcRxWake=FALSE;"), timer.index("if (!Slot->Ctx.Done)"))
        self.assertNotIn("P->Udp4->Poll(", timer)
        self.assertIn("NcRxPollCatchup(&Pump,ExpectedSeq,LastRealProgressUs);", APP)
        self.assertIn("gNcRxWake || NetCloneTankUsedBytes(&Tank)!=0ull", APP)
        self.assertIn("CLIENT_WAKE_RESULT", APP)

    @unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("cc"), "Linux cc required")
    def test_admission_and_catchup(self):
        with tempfile.TemporaryDirectory() as folder:
            path = pathlib.Path(folder) / "wake.c"
            path.write_text(program(), encoding="utf-8")
            exe = path.with_suffix("")
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-pedantic", str(path), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=20)
