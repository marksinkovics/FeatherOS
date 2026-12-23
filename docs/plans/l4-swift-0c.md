# L4 stage 0c: link swift-frontend

`./build.sh --arch <arch> swift-frontend` builds `build/<arch>/swift-frontend` (stripped) and `swift-frontend.unstripped`. Pipeline:

1. `swift-in-swift` with `SWIFT_OPT=-O`: `libswiftCompilerModules.a` (10.2 MB).
2. `tools/swift/build_swift_cxx.sh`: 36 `lib/*` libraries plus `tools/driver` and `tools/swift/stubs` compiled to objects at `-Os` (`SWIFT_CXX_OPT`), one archive each in `build/<arch>/swift-compiler-cxx/` (142 MB of archives), plus `libcmark-gfm.a`. Compile flags: `-DPURE_BRIDGING_MODE -DNDEBUG`, the demangling defines, the gyb-generated `UnicodeExtendedGraphemeClusters.cpp`. Compile time at `-Os`, 6 jobs: about 20 min per architecture. Objects newer than their source are skipped; `REBUILD=1` forces.
3. `tools/swift/link_swift_frontend.sh`: `ld.lld`, same flags as clang (`-pie`, `linker_<arch>.ld`, `--gc-sections`). Inputs: crt0, `SwiftRT`, `Swift.o`, `SwiftOnoneSupport.o`, one group of the compiler modules, the C++ archives, `libLLVM*`/`libclang*` from `clang-work`, the Swift runtime support, libc++, libc++abi, our libc, builtins; `libfeatheros_cxx.a` last (its `std::string` is needed by the Swift runtime; earlier it clashes with libc++abi).

`libImmediate.a` is left out: it needs LLVM's ORC JIT, which `clang-work` does not build.

## Result

| | x86-64 | aarch64 |
|---|---|---|
| Stripped | 127.7 MB | 118.8 MB |
| Unstripped | 179.6 MB | 177.3 MB |
| Link time | 1 s | 2 s |
| `llvm-nm -u` | only `__tls_get_addr` (clang has the same) | empty |

Pages on the device (x86-64, QEMU, `withpages N /opt/bin/swift-frontend -version`): passes at 32000 (aarch64 too), fails ("Out of memory") at 30000. `-version` prints `Swift version 6.4.2 (swift-6.4.2-RELEASE)`. The smoke case `swiftfrontend` (`SWIFT_FRONTEND_TEST=ON`, matrix 710/711) uses 131072; `SWIFT_FRONTEND_PAGES` overrides. The 32k floor is inside the 28-34k host estimate.

## Stubs (`tools/swift/stubs/swift_frontend_stubs.cpp`)

| Tag | Symbol | Why | Effort |
|---|---|---|---|
| `shim` | `main` | `-ffreestanding` mangles `main` in `tools/driver/driver.cpp` | none (permanent) |
| `libc-gap` | `clock` | missing in our libc | S: add to libc (`l4-libc-gaps.md`); the stub then drops |
| `no-swift-syntax` | `swift_Basic_createStaticBuildConfiguration`, `swift_Basic_freeStaticBuildConfiguration` | called only from ASTGen/swift-syntax Swift code, not built | M: build swift-syntax (`build_swift_syntax.sh`) and ASTGen |
| `no-jit` | `swift::RunImmediately`, `swift::RunImmediatelyFromAST` | `-interpret`/REPL need ORC JIT | L: build the OrcJIT libs; not wanted on the device |

## Not verified

Only `-version` ran on the device. No Swift file has been compiled: the SDK is not on the disk, and code paths that reach unlinked-but-gc'd features (macros, ASTGen, the interpreter) are untested.

## Next

Stage 1: Embedded Swift SDK (`Swift.swiftmodule`, resource dir) on `FEATHERTOOLS`, `swift-frontend -frontend -c` of one Embedded file, record pages and time; then drop the `clock` stub with the libc lane.
