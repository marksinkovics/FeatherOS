# tools/llvm

Builds LLVM's libc++, libc++abi and compiler-rt builtins for FeatherOS user space, from `deps/llvm` (swiftlang/llvm-project at the Swift release tag; `build.sh` fetches it and applies `llvm.patch`). Design: `docs/plans/spike-l1-libs.md`; the build is described in `docs/development/build.md`.

- `build_runtime.sh`, `common.sh`: the three archives in `build/<arch>/llvm-runtime/` (`./build.sh --arch <arch> llvm-runtime`).
- `build_program.sh`: compiles and links one program (`src/user/l1test.cpp`) against them with clang and ld.lld.
- `build_lld.sh`: an ELF-only `ld.lld` (X86 and AArch64 targets, threads on, no zlib or zstd) in `build/<arch>/ld.lld`, stripped (`./build.sh --arch <arch> lld`; `LLD_TEST=ON ... test` runs it from a FEATHERTOOLS disk under a 1 GiB page limit). `cfg-lld.sh` configures it, `config/<arch>/config.h` replaces LLVM's generated `llvm/Config/config.h`, `stubs-inc/` has the few header shims, `ldwrap.py` is the CMake link rule. Not in the initramfs or the default stick.
- `build_tools.sh`, `cfg-tools.sh`: stripped `llvm-ar`, `llvm-mc`, `llvm-nm`, `llvm-objdump`, `llvm-objcopy`, `llvm-size`, `llvm-readobj`, `llvm-symbolizer` and `llvm-cxxfilt` (X86 and AArch64, ELF) in `build/<arch>/` (`./build.sh --arch <arch> llvm-tools`; `LLVM_AR_MC_TEST=ON ... test` runs an archive round trip and an assembly from a FEATHERTOOLS disk). Same recipe as lld, own build folder `llvm-tools/`.
- `build_clang.sh`/`cfg-clang.sh` with `CLANGD=1` (`./build.sh --arch <arch> clangd`) build `clangd` from `clang-tools-extra` in `build/<arch>/clangd` (`CLANGD_TEST=ON`; `docs/plans/lsp.md`).
- `llvm.patch`: the edits to `deps/llvm` (applied by `build.sh`).
