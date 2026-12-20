"""Run the actual EFI redraw policy with a fake clock and two firmware sinks."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from diagnose_bottleneck import analyze

SHIM = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#define STATIC static
#define IN
#define OUT
#define VOID void
#define TRUE 1
#define FALSE 0
#define EFI_ERROR(s) ((s)!=0)
#define Print(...) ((void)0)
typedef int BOOLEAN,EFI_STATUS;
typedef uint64_t UINT64;
typedef uint32_t UINT32;
typedef struct {
  BOOLEAN DashboardEnabled,McastSending;
  UINT32 LastRenderTickMs,ProgressRevision,LastProgressDrawRevision;
  UINT32 DashLastClearTickMs,PaintIntervalMs;
  UINT64 HotpathGuiUs,HotpathCliUs,HotpathGuiFrames,HotpathCliFrames;
} NETCLONE_SERVER_STATS;
static UINT64 Clock,Cost;
static UINT32 gServerTickMs,Calls;
static struct {int Enabled,ReducedMotion,NavAnimating;} gNcGui;
static UINT64 NetCloneGetTimeUs(void){return Clock;}
static EFI_STATUS NcGuiRenderServer(NETCLONE_SERVER_STATS *s)
{(void)s;Calls++;Clock+=Cost;return 0;}
#define NcServerGuiClose(x) ((x)->Enabled=0)
#define NetCloneServerDashboardRender(...) do {Calls++;Clock+=Cost;} while(0)
"""
PROBE = r"""
static void request(NETCLONE_SERVER_STATS *s,UINT64 ms)
{
  Clock=ms*1000u;
  s->ProgressRevision++;
  NetCloneServerMaybeRenderDashboard(s);
}
int main(void)
{
  NETCLONE_SERVER_STATS s={0};
  assert(NcPaintIntervalMs(4500u)==180u);
  assert(NcPaintIntervalMs(4501u)==181u);
  assert(NcPaintIntervalMs(25000u)==1000u);
  assert(NcPaintIntervalMs(UINT64_MAX)==4000u);
  s.McastSending=s.DashboardEnabled=1;
  Cost=25000;
  request(&s,1);
  request(&s,1000);
  assert(Calls==1 && s.HotpathCliUs==25000 && !s.HotpathGuiUs);
  assert(s.LastProgressDrawRevision==1u);
  Cost=1000;
  request(&s,1001);
  assert(s.LastProgressDrawRevision==3u && s.HotpathCliFrames==2);
  request(&s,1180);
  request(&s,1181);
  assert(Calls==3 && s.HotpathCliUs==27000);
  /* Explicit input always repaints, irrespective of the last floor. */
  s.LastRenderTickMs=0;
  gNcGui.Enabled=1;
  Cost=60000;
  request(&s,1200);
  request(&s,5199);
  assert(Calls==4 && s.HotpathGuiUs==60000 && gNcGui.ReducedMotion);
  request(&s,5200);
  assert(Calls==5 && s.HotpathGuiFrames==2);
  s.McastSending=0;
  request(&s,5380);
  assert(Calls==6 && s.HotpathGuiFrames==2);
  gNcGui.Enabled=0;
  s.McastSending=1;
  s.LastRenderTickMs=UINT32_MAX-99u;
  s.PaintIntervalMs=200u;
  request(&s,99);
  request(&s,100);
  assert(Calls==7 && s.HotpathCliFrames==4);
  return 0;
}
"""


class DashboardBudget(unittest.TestCase):
    def test_render_budget_and_input(self):
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            self.skipTest("C compiler unavailable")
        code = (ROOT / "NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")
        start = code.index("STATIC UINT32 NcPaintIntervalMs(")
        end = code.index("/* Explicit, debounced", start)
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "probe.c"
            exe = Path(tmp) / "probe.exe"
            source.write_text(SHIM + code[start:end] + PROBE, encoding="utf-8")
            subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(source), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_raw_zero_and_data_have_a_single_periodic_checkpoint(self):
        code = (ROOT / "NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")
        start = code.index("/* Optional pipeline (RAW + sparse).")
        stream = code[start:code.index("/* Drain ALL async TX", start)]
        paths = stream.split("if (Stats != NULL && (PktCounter % 32ull) == 0)")
        self.assertEqual(len(paths), 4)
        self.assertNotIn("NetCloneServerMaybeRenderDashboard", paths[0])
        for path in paths[1:]:
            checkpoint = path.split("NcFastpathSpreadBudgetUs", 1)[0]
            self.assertEqual(checkpoint.count("NetCloneServerMaybeRenderDashboard(Stats);"), 1)
            self.assertNotIn("gNcGui.Enabled", checkpoint)
        # The 16 MiB ZERO hint can also repaint between periodic checkpoints.
        self.assertIn("if(((PktCounter+1ull) % 32ull)!=0ull)", stream)
        self.assertEqual(stream.count("NetCloneServerMaybeRenderDashboard(Stats);"), 4)

    def test_console_times_optional_and_separate(self):
        sample = ("NET_CAUSAL_5S windowMs=5000 wireKiBs=1000 policyKiBs=4000 "
                  "freshPeers=2 cohort=2 paceWallMs=10 paceStallMs=10 "
                  "paceControlMs=0 pacePollMs=0\nNET_CAUSAL_DETAIL_5S "
                  "burst=16 delayUs=300 sourceReadMs=10 ctrlMs=100 guiMs=0 "
                  "txCompletionSumMs=9000 txSubmitMs=100 txSubmitCalls=50 "
                  "txSubmitPeakUs=500 txQueuePollMs=0 txQueuePollCalls=15")
        legacy = analyze(sample)["samples"][0]["assessment"]
        self.assertIsNone(legacy["cliPaintFractionPct"])
        result = analyze(sample + " cliMs=1500\nSERVER_UI_RESULT cliFrames=9 diagUs=37\n")
        current = result["samples"][0]["assessment"]
        self.assertEqual(current["cliPaintFractionPct"], 30.0)
        self.assertEqual(current["guiPaintFractionPct"], 0.0)
        self.assertIn("CLI_PAINT_COST_SIGNIFICANT", current["observations"])
        self.assertEqual(result["uiTotals"], [{"cliFrames": 9, "diagUs": 37}])
