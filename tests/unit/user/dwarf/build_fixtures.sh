#!/bin/sh
# Regenerates the checked-in fixture ELF files from fixture.c. Needs clang and the x86_64-elf and
# aarch64-elf binutils and gcc cross toolchains.
set -eu
cd "$(dirname "$0")"
common="-g -O0 -ffreestanding -fno-pic -fno-pie -fno-omit-frame-pointer -funwind-tables -nostdlib -static -fno-stack-protector"
clang --target=x86_64-linux-gnu $common -c fixture.c -o /tmp/fixture_clang_x86_64.o
x86_64-elf-ld -z max-page-size=0x1000 -e _start -o fixture_clang_x86_64.fixture /tmp/fixture_clang_x86_64.o
clang --target=aarch64-linux-gnu $common -c fixture.c -o /tmp/fixture_clang_aarch64.o
aarch64-elf-ld -z max-page-size=0x1000 -e _start -o fixture_clang_aarch64.fixture /tmp/fixture_clang_aarch64.o
x86_64-elf-gcc $common -Wl,-e,_start -Wl,-z,max-page-size=0x1000 fixture.c -o fixture_gcc_x86_64.fixture
aarch64-elf-gcc $common -Wl,-e,_start -Wl,-z,max-page-size=0x1000 fixture.c -o fixture_gcc_aarch64.fixture
