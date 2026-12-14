CC ?= gcc
CFLAGS = -O3 -std=c11 -Wall -Wextra -Werror
CORE = core/titan.c core/sha256.c
.PHONY: all test clean freestanding
all: build/libtitan.so build/core_test freestanding
build:
	mkdir -p build
build/libtitan.so: $(CORE) core/titan.h | build
	$(CC) $(CFLAGS) -DTN_HOST_ACCEL -fPIC -shared $(CORE) -o $@
build/core_test: tests/core_test.c $(CORE) core/titan.h | build
	$(CC) $(CFLAGS) -DTN_HOST_ACCEL -Icore tests/core_test.c $(CORE) -o $@
freestanding: | build
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone -c core/titan.c -o build/titan.o
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone -c core/sha256.c -o build/sha256.o
	nm -u build/titan.o build/sha256.o
test: all
	./build/core_test
	python3 -m unittest discover -s tests -v
clean:
	rm -rf build
.PHONY: efi
efi: | build
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-red-zone -fpie -c core/titan.c -o build/titan-efi.o
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-red-zone -fpie -c core/sha256.c -o build/sha256-efi.o
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-red-zone -fpie -c uefi/selftest.c -o build/selftest-efi.o
	$(CC) -c uefi/reloc.S -o build/reloc-efi.o
	objcopy --remove-section .comment build/titan-efi.o
	objcopy --remove-section .comment build/sha256-efi.o
	objcopy --remove-section .comment build/selftest-efi.o
	ld -mi386pep --subsystem 10 --entry efi_main --image-base 0x400000 --enable-reloc-section -o build/TITAN_NEXT_DIAGNOSTIC.EFI build/titan-efi.o build/sha256-efi.o build/selftest-efi.o build/reloc-efi.o
	objdump -p build/TITAN_NEXT_DIAGNOSTIC.EFI

.PHONY: capture-efi
capture-efi: efi
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-red-zone -fpie -c uefi/capture.c -o build/capture-efi.o
	objcopy --remove-section .comment build/capture-efi.o
	ld -mi386pep --subsystem 10 --entry efi_main --image-base 0x400000 --enable-reloc-section -o build/TITAN_NEXT_CAPTURE.EFI build/titan-efi.o build/sha256-efi.o build/capture-efi.o build/reloc-efi.o
	objdump -p build/TITAN_NEXT_CAPTURE.EFI


.PHONY: deploy-efi
deploy-efi: capture-efi
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-red-zone -fpie -c uefi/deploy.c -o build/deploy-efi.o
	objcopy --remove-section .comment build/deploy-efi.o
	ld -mi386pep --subsystem 10 --entry efi_main --image-base 0x400000 --enable-reloc-section --no-insert-timestamp -o build/TITAN_NEXT_EXPERIMENTAL.EFI build/titan-efi.o build/sha256-efi.o build/deploy-efi.o build/reloc-efi.o
	objdump -p build/TITAN_NEXT_EXPERIMENTAL.EFI
