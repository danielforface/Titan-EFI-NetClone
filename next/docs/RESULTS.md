# P1 measured results — 2026-12-03

These results are from the Linux test host, **not** the field server, physical 28-station classroom or actual UEFI deployment. Exact tested JSON/logs are under results/.

| Exercise | Observation |
|---|---|
| Native FEC tests | 680 erasure patterns, scalar and AVX2, plus packet, hash, manifest, job and governor checks |
| Python integration | 17 tests, including actual UDP full-image transfer |
| ASan + UBSan | 20,000 malformed decoder/packet/manifest inputs and 500 encoder roundtrips, passed; LeakSanitizer disabled because ptrace environment disallows it |
| Indexed image | 8,388,608 expanded bytes -> 2,106,488 stored payload + 896 manifest bytes; two chunks each RAW, ZERO, SPARSE, LZ4 |
| Local multicast stripes | 28 actual sockets, 32 groups, 2,304 multicast sends, 64,512 receives, 5,376 injected erasures, 4,096 duplicate rejections, 3,292 corrupt rejections, 28 exact streams |
| Local UDP full image | 28 full SHA256-verified files, 27 primary completions, lagging peer 3 of 6 objects then unicast recovery; 240 multicast sends, 6,720 receives, 128 unicast sends, 1,144 injected erasures |
| Fleet model at 28 | 28 exact full-file verifications; 27 healthy peers 8/8 primary, slow 3/8, one simulated reconnect |
| Fleet model at 64 | 64 exact; healthy 63 x 8/8, slow 3/8; one simulated reconnect |
| Fleet model at 128 | 128 exact; healthy 127 x 8/8, slow 3/8; one simulated reconnect |
| EFI diagnostic | PE32+ EFI application built; mapped away from preferred address and executed in mock EFI console, returned success; physical UEFI not tested |

Fixture reduction: payload alone 74.89%; payload+manifest 74.88%; including retained capture header and journal (80 + 8 x 128 bytes) gives 2,108,488 bytes total logical file sizes (74.87% reduction, excluding filesystem allocation overhead). This is a synthetic mixture, not a prediction of the user's Windows image.

Fleet model wire symbol payload: 28 clients 4,431,000 B; 64 clients 4,480,000 B; 128 clients 4,477,200 B. These include source, initial parity, shared parity and unicast payload (not UDP headers or feedback). For this deliberately lossy fixture, growing recipients does not multiply bytes linearly because the primary is multicast. Timing in fleet model reflects host compute and file I/O, not a network clock.

Microbench (decimal MB/s of input/source bytes, one host CPU):
- scalar RS64+8 encode: 309.15
- scalar RS64+16 recover 4 missing: 748.02
- AVX2 RS64+8 encode: 3945.67
- AVX2 RS64+16 recover 4 missing: 5943.37
- scalar SHA256: 291.84

These are isolated microbenchmarks, not pipeline throughput. Scalar SHA-256 is a measured potential bottleneck beyond 1GbE (multiple hashes may be needed). AVX2 acceleration in host only. Pipeline integration and host multicore/accelerated hash profiling are required before projecting 10GbE performance.

All tests deliberately avoid physical disk writes and production network traffic. No claim of compatibility with historical TITAN images or old EFI builds.
