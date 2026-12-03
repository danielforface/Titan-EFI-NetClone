# TITAN NEXT — P2 / independent engine prototype

**2026-12-03 | Experimental | Not a production replacement**

A standalone clean-room prototype alongside the working TITAN engine. No official repository or existing field installation is modified. It operates on regular disk-image files only. The optional unsigned EFI app is a read-only core diagnostic, not a deployment application.

## Quick start (Linux x86-64)

Requirements: GCC, GNU make/binutils, Python 3.11+, local UDP multicast support. liblz4 is optional for independent interoperability tests; the native encoder/decoder itself needs no external compression library.

```sh
make test
python3 -m host.async_lab
python3 -m host.udp_image
python3 -m host.udp_lab --clients 28 --groups 32
python3 -m host.fleet --clients 28 --burst
python3 -m host.fleet --clients 64 --burst
python3 -m host.fleet --clients 128 --burst
```

Capture, inspect, verify and restore a **regular file** (destination must not exist):

```sh
python3 -m host.image capture sample.disk sample.tix --sector 512 --workers 4
python3 -m host.image info sample.tix
python3 -m host.image verify sample.tix
python3 -m host.image restore sample.tix restored.disk
sha256sum sample.disk restored.disk
# Create a durable file-only job; after interruption omit --create to resume.
python3 -m host.receiver sample.tix durable-job --create
python3 -m host.receiver sample.tix durable-job
```

Image bundles are directories; keep the manifest and all part files together. Capture may be resumed with the identical command and unchanged original source. An image is not eligible for restore until its final manifest exists and validates. Do not use the kit on real disks, device nodes, the current production server or a classroom deployment. Physical geometry changes are intentionally forbidden by the C job state gate.

## Contents
- `core/` portable freestanding C11: exact compression, SHA-256, CRC32, indexed manifest, systematic Cauchy RS GF(256), datagram validation, block receiver, job commit gate, rate-budget controller.
- `host/` Linux reference adapter, indexed capture/restore, deterministic fleet simulator, real local UDP experiments.
- `uefi/` read-only EFI diagnostic source; scalar code, no disk or network protocol access.
- `tests/` native tests, Python integration, malformed-input test, microbenchmark, mock PE loader.
- The optional diagnostic is built locally with `make efi`; not an installer or BOOTX64 replacement. Unsigned; physical firmware validation not performed.
- `docs/` architectural contracts, roadmap, measured results.
- `results/` saved actual outputs, not projected throughput.

Run `make efi` to rebuild diagnostic; use a dedicated test environment only (not a deployed station).
See [P2 design and results](docs/P2.md). No built EFI or physical disk images are committed.

## Reproducibility

```sh
bash tests/reproduce.sh
```

Generated reports go to ignored `build/evidence/`, preserving historical evidence in `results/`. This runs temporary-file tests only, and may allocate >1 GiB of temporary disk space during the 128-client experiment. It may need multicast permission in restricted environments. Do not interpret localhost timings as classroom bandwidth. See docs/ARCHITECTURE.md and docs/RESULTS.md.
