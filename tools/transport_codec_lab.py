#!/usr/bin/env python3
"""Compare the reference scalar NEXT encoder and one changed CRC inner loop.

Requires trusted research-branch sources as an explicit argument. The checkout
is read-only. A temporary copy gets a 1 KiB table, no packet format changes.
"""
import argparse
from hashlib import sha256
from pathlib import Path
from statistics import median
import subprocess
from tempfile import TemporaryDirectory


def variant(source):
    prefix = "static uint32_t crc_update("
    lines = source.splitlines(keepends=True)
    matches = [line for line in lines if line.startswith(prefix)]
    if len(matches) != 1 or "0xedb88320u" not in matches[0]:
        raise ValueError("Expected the pinned reference's single-line scalar CRC")
    lut = []
    for n in range(256):
        for _ in range(8):
            n = (n >> 1) ^ (0xedb88320 if n & 1 else 0)
        lut.append(hex(n) + "u")
    alternate = """
static uint32_t crc_update(uint32_t crc,const uint8_t *p,size_t n){
 static const uint32_t table[256]={""" + ",".join(lut) + """};
 while(n--)crc=table[(crc^*p++)&255u]^(crc>>8);
 return crc;
}
"""
    return source.replace(matches[0], alternate)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("next_core", type=Path)
    args = parser.parse_args()
    src = (args.next_core / "titan.c").read_text()
    driver = Path(__file__).with_name("transport_codec_probe.c")
    with TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        reference = None
        for name, body in (("reference", src), ("table", variant(src))):
            code = tmp / "titan.c"
            code.write_text(body)
            exe = str(tmp / name)
            subprocess.run(["cc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-ffunction-sections", "-Wl,--gc-sections",
                            "-I", str(args.next_core), str(driver), str(code),
                            "-o", exe], check=True)
            frames = subprocess.check_output([exe, "--fixture"])
            if reference is None:
                reference = frames
            if not frames or frames != reference:
                raise RuntimeError("Packet fixture bytes differ")
            print(name, "1440 frames", len(frames), "bytes", sha256(frames).hexdigest())
            rates = {}
            for line in subprocess.check_output([exe], text=True).splitlines():
                if "Mbit" in line:
                    _, k, r, pack, rate = line.split()
                    rates.setdefault((k, r, pack), []).append(float(rate.split("=")[1]))
            if len(rates) != 5 or any(len(samples) != 5 for samples in rates.values()):
                raise RuntimeError("Incomplete trial results")
            for kind, samples in rates.items():
                print(name, *kind, "Mbit per CPU second", median(samples), samples)


if __name__ == "__main__":
    main()
