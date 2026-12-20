"""Exercise the firmware's RX tank directly with a host UDP4/TPL shim."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1] / "NetClonePkg"


def tank_source():
    app = (ROOT / "NetCloneApp.c").read_text(encoding="utf-8")
    contract = (ROOT / "NetCloneStreamContract.h").read_text(encoding="utf-8")
    names = ("NETCLONE_PACKET_MAX", "NETCLONE_HEADER_SIZE", "NETCLONE_MAX_PAYLOAD",
             "NC_STREAM_ZERO_1M_MARKER", "NC_STREAM_HEAD_MARKER")
    constants = [re.search(rf"^#define {name}\b.*", app + "\n" + contract, re.M)[0]
                 for name in names]
    begin = app.rindex("typedef struct", 0, app.index("} NETCLONE_TANK;"))
    end = app.index("\n", app.index("#define NETCLONE_TANK_REC_TYPE_WRAP", begin))
    functions = app.index("STATIC UINT64 NetCloneAlignUp64(", end)
    stop = app.index("\n}", app.index("STATIC VOID NetCloneTankConsumeCurrent(", functions))
    return "\n".join(constants + [app[begin:end], app[functions:stop + 2]])


SHIM = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define IN
#define OUT
#define NC_MAYBE_UNUSED
#define STATIC static
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
#define CopyMem memcpy
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64, EFI_PHYSICAL_ADDRESS;
typedef size_t UINTN;
typedef int BOOLEAN, EFI_TPL;
typedef struct { UINT8 *FragmentBuffer; UINT32 FragmentLength; } Fragment;
typedef struct { UINT32 FragmentCount; Fragment FragmentTable[4]; } EFI_UDP4_RECEIVE_DATA;
enum { TPL_HIGH_LEVEL = 31 };
static int raised;
static EFI_TPL raise_tpl(EFI_TPL n) { assert(!raised && n == 31); raised = 1; return 4; }
static void restore_tpl(EFI_TPL old) { assert(raised && old == 4); raised = 0; }
static struct { EFI_TPL (*RaiseTPL)(EFI_TPL); void (*RestoreTPL)(EFI_TPL); }
    bs = {raise_tpl, restore_tpl}, *gBS = &bs;
"""

EXERCISE = r"""
static UINT8 arena[4096 + 16], packet[NETCLONE_PACKET_MAX];
static NETCLONE_TANK tank;
static void reset(UINT64 offset) {
    memset(arena, 0xa5, sizeof(arena));
    memset(&tank, 0, sizeof(tank));
    tank.Base = arena;
    tank.Capacity = 4096;
    tank.Head = tank.Tail = offset;
}
static void check_bounds(void) {
    assert(!raised && tank.Head < tank.Capacity && tank.Tail < tank.Capacity);
    for (UINTN i = tank.Capacity; i < sizeof(arena); i++) assert(arena[i] == 0xa5);
}
static int offer(UINT64 seq, UINT32 size, int truncated) {
    UINT32 len = size > NETCLONE_MAX_PAYLOAD ? 0 : size;
    if (!len) return NetCloneTankTryPush(&tank, seq, size, NULL, 12, 0);
    for (UINT32 i = 0; i < len; i++) packet[12 + i] = (UINT8)(seq + i);
    UINT32 n = len / 2;
    EFI_UDP4_RECEIVE_DATA r = {4, {{packet, 5}, {NULL, 0},
        {packet + 5, 7 + n}, {packet + 12 + n, len - n - truncated}}};
    return NetCloneTankTryPush(&tank, seq, size, &r, 12, len);
}
static void take(UINT64 seq, UINT32 size) {
    NETCLONE_TANK_REC_HDR h;
    UINT8 *payload;
    assert(NetCloneTankTryPop(&tank, &h, &payload));
    assert(h.Type == NETCLONE_TANK_REC_TYPE_DATA && h.Seq == seq && h.Size == size);
    if (size <= NETCLONE_MAX_PAYLOAD) {
        assert(payload + size <= arena + tank.Capacity);
        for (UINT32 i = 0; i < size; i++) assert(payload[i] == (UINT8)(seq + i));
    }
    NetCloneTankConsumeCurrent(&tank, &h);
    check_bounds();
}
int main(void) {
    reset(4072);
    assert(offer(0, NC_STREAM_ZERO_1M_MARKER, 0) && tank.Head == 4088);
    assert(offer(1, 7, 0)); /* 8-byte suffix, less than one header */
    check_bounds();
    take(0, NC_STREAM_ZERO_1M_MARKER);
    take(1, 7);
    assert(NetCloneTankUsedBytes(&tank) == 0);
    reset(4000);
    tank.Tail = 64; /* 159 free: 128-byte record fits alone, not with 96 padding */
    assert(!offer(2, 112, 0) && tank.CriticalOverflow == 1);
    assert(tank.Head == 4000 && tank.Tail == 64);
    for (UINTN i = 0; i < sizeof(arena); i++) assert(arena[i] == 0xa5);
    reset(4000);
    assert(!offer(3, 112, 1) && tank.Head == 4000);
    assert(!NetCloneTankTryPush(&tank, 3, 1, NULL, 12, 1));
    assert(!NetCloneTankTryPush(&tank, 3, 1, NULL, 12, 0));
    assert(tank.Head == tank.Tail && tank.CriticalOverflow == 0);
    assert(offer(4, 112, 0) && NetCloneTankUsedBytes(&tank) == 224);
    take(4, 112);
    reset(4080);
    assert(offer(5, 0, 0) && tank.Head == 0); /* EOF, exact end */
    take(5, 0);

    /* Keep an independent FIFO of accepted records during repeated wrap and pressure. */
    UINT32 expected[256], seed = 7331;
    UINT64 read = 0, written = 0;
    reset(0);
    for (UINT32 i = 0; i < 100000; i++) {
        seed = seed * 1664525u + 1013904223u;
        if (written == read || seed % 5 < 3) {
            UINT32 size = (seed >> 16) % (NETCLONE_MAX_PAYLOAD + 1);
            if (seed % 13 == 0) size = NC_STREAM_ZERO_1M_MARKER;
            if (seed % 17 == 0) size = NC_STREAM_HEAD_MARKER;
            UINT64 old = tank.Head;
            if (offer(written, size, 0)) {
                assert(written - read < 256);
                expected[written % 256] = size;
                written++;
            } else assert(tank.Head == old);
        } else {
            take(read, expected[read % 256]);
            read++;
        }
        assert((read == written) == (NetCloneTankUsedBytes(&tank) == 0));
        check_bounds();
    }
    while (read < written) { take(read, expected[read % 256]); read++; }
    assert(written > 30000 && tank.CriticalOverflow && tank.Head == tank.Tail);
    return 0;
}
"""


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("cc"), "Linux cc required")
class TankBounds(unittest.TestCase):
    def test_firmware_tank(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "tank.c"
            source.write_text(SHIM + tank_source() + EXERCISE, encoding="utf-8")
            exe = Path(folder) / "tank"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-pedantic", str(source), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=20)
