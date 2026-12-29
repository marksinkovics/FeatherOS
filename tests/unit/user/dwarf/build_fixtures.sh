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
# The formatter fixture needs our libcxx headers; undefined library symbols are left unresolved.
root=../../../..
x86_64-elf-g++ -std=gnu++23 -g -O0 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -fno-use-cxa-atexit -nostdinc++ \
    -isystem $root/src/libcxx/include -isystem $root/src/libc/include -c formatters.cpp -o /tmp/formatters_x86_64.o
x86_64-elf-ld -z max-page-size=0x1000 -e main --unresolved-symbols=ignore-all -o formatters_gcc_x86_64.fixture /tmp/formatters_x86_64.o
# The Swift fixture needs a swift.org toolchain with the repo's resource directory; see the
# swiftc command of a full Swift program (ninja -t commands) for the flags. Regenerate with:
#   swiftc -target x86_64-unknown-none-elf <full flags> -Onone -g -parse-as-library -module-name swiftfx \
#       -c swift_formatters.swift -o /tmp/swiftfx.o
#   x86_64-elf-as stdlib_stub.s -o /tmp/stub.o
#   x86_64-elf-ld -z max-page-size=0x1000 -e touch --unresolved-symbols=ignore-all \
#       -o swift_formatters_x86_64.fixture /tmp/swiftfx.o /tmp/stub.o
# stdlib_stub.s defines the descriptor of Int8, which the reflection data references indirectly.
