# L4 stages 1 and 2: Embedded Swift compiled, linked and run on the device

Matrix 712/713 `swift_emb` (hello), 714/715 `swift_emb_big` (130-line file), 716/717 `swift_full` (full Swift hello, experiment). Both architectures. Smoke cases `swiftemb`, `swiftembbig`, `swiftfull` in `tools/smoke/cases/swiftemb.py`; toggles `SWIFT_EMBEDDED_TEST`, `SWIFT_EMBEDDED_BIG_TEST`, `SWIFT_FULL_TEST`.

## Invocation (response file, first token `-frontend`; the frontend expands `@file` itself)

```
-frontend -c hello.swift -o hello.o -target <triple> -enable-experimental-feature Embedded -wmo
-parse-as-library -module-name hello -Onone -disable-stack-protector
-resource-dir /opt/lib/swift -I /opt/swift -I /opt/lib/swift/embedded
-Xcc -I/opt/include -Xcc -ffreestanding -module-cache-path /opt/work/mc
```

Triples `x86_64-unknown-none-elf`, `aarch64-none-none-elf`. Link: `ld.lld @link.rsp` with `--mmap-output-file -pie --no-dynamic-linker -z text -T linker.ld -e _start`, `crt0.o hello.o libswiftUnicodeDataTables.a libfeatheros_c.a`. The Embedded object holds the stdlib parts: no stdlib archive.

## File set (`create_toolchain_disk.py --swift-embedded-module --swift-toolchain --swift-triple [--swift-full-dir]`)

- `lib/swift/embedded/Swift.swiftmodule/<triple>.swiftmodule` (21.8 MB; swiftdoc and sourceinfo not needed)
- `lib/swift/shims/` (toolchain, 0.2 MB) and `lib/swift/clang/include/` (freestanding clang headers): under `-resource-dir`; without them "missing required module 'SwiftShims'" or `stdint.h` not found
- `swift/module.modulemap` and `include/`: the module map uses `../include`, so both sit under `/opt`
- `lib/libswiftUnicodeDataTables.a` (0.8 MB), `crt0.o`, `linker.ld`, `libfeatheros_c.a` (already there)

Embedded SDK 22.9 MB per arch. Full Swift (`--swift-full-dir`): modules `Swift`, `SwiftOnoneSupport`, `_Concurrency`, `_StringProcessing`, `_RegexParser` plus `Swift.o`, `SwiftOnoneSupport.o`, `SwiftRT`, runtime, concurrency and string-processing archives: 75.7 MB x86-64, 75.2 MB AArch64. The toolchain disk still autosizes.

## Measured (QEMU, `withpages`, other lane running)

| | x86-64 | AArch64 |
|---|---|---|
| hello compile, lowest pass | 39,000 | 37,000 |
| hello link | 16,000 | 14,500 |
| 130-line compile | 44,000 | 42,000 (41,000 fails) |
| 130-line link | 16,000 | not below 14,500 tested ok |
| full hello compile / link | 39,000 / 50,000 (35,000 link: out of memory) | passes at 131,072 only tested |

Times: hello compile 5-14 s, link 3-8 s; 130-line compile 26-55 s, link about 6 s; full hello compile 14 s, link 29-58 s (x86-64), 15 s / 63 s (AArch64, 131,072). Cases use the lowest plus about 5 %; sweep again with `SWIFT_EMB_COMPILE_PAGES` / `SWIFT_EMB_LINK_PAGES` when the tool changes. Near the floor the frontend dies with `operator new: out of memory`, signal 6 or 11, or "unable to load standard library".

## What broke

- The CMake swiftc probe ran the copied-in ELF `swift-frontend` from the build dir and skipped all Swift programs: `WORKING_DIRECTORY` added.
- Embedded `print` takes one string: no interpolation or multi-argument print; the big file uses `putchar` helpers.
- Full Swift also needs `_RegexParser`.
- No stub, libc, patch or kernel change was needed.

## Stage 3 next

AArch64 full-Swift page floors, `swift build`-like driver script, `-O` compile cost, a macro plugin together with a compile, and the link time (full link 30-60 s: `--gc-sections` over 42 MB of archives).
