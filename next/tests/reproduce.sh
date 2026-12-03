#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/evidence
make test 2>&1 | tee build/evidence/test.log
gcc -O1 -g -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -Icore tests/fuzz.c core/titan.c core/sha256.c -o build/fuzz
ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ./build/fuzz 2>&1 | tee build/evidence/fuzz.txt
gcc -O3 -std=c11 -DTN_HOST_ACCEL -Icore tests/bench.c core/titan.c core/sha256.c -o build/bench
./build/bench | tee build/evidence/bench.txt
make efi > build/evidence/efi-build.txt 2>&1
gcc -O2 -std=gnu11 -Wall -Wextra -Werror tests/pe_loader.c -o build/pe_loader
./build/pe_loader build/TITAN_NEXT_DIAGNOSTIC.EFI | tee build/evidence/efi-loader.txt
python3 -m host.udp_lab --clients 28 --groups 32 --output build/evidence/udp28.json
python3 -m host.udp_image --output build/evidence/udp-image28.json
python3 -m host.async_lab --output build/evidence/async28.json
for n in 28 64 128; do
  python3 -m host.fleet --clients "$n" --burst --output "build/evidence/fleet$n.json"
done
