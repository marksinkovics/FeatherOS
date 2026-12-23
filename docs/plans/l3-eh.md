# L3 exceptions and RTTI

Status 2026-12-22: built and tested on both architectures (matrix 700/701 host-built, 702/703 compiled on the device).

## Who provides what

| Part | Source | Where |
|---|---|---|
| unwinder (`_Unwind_*`, DWARF) | LLVM libunwind, bare-metal mode | `libfeatheros_eh.a` |
| `__cxa_throw` family, personality routine, `__dynamic_cast`, type_info classes of the ABI, `__cxa_vec_*` | LLVM libc++abi (`cxa_exception`, `cxa_personality`, `private_typeinfo`, `cxa_exception_storage`, `cxa_aux_runtime`, `cxa_vector`, `fallback_malloc`, `abort_message`) | `libfeatheros_eh.a` |
| `std::exception`, `bad_exception`, `terminate`, `uncaught_exceptions` | `src/libcxx/src/exception.cpp`, compiled a second time with `-frtti -DFEATHEROS_EH` | `libfeatheros_eh.a` (and, without RTTI, `libfeatheros_cxx.a`) |
| `std::type_info`, `bad_cast`, `bad_typeid`, `bad_alloc`, `bad_array_new_length`, the `<stdexcept>` classes, `__terminate`, `__unexpected` | `src/libcxx/eh/*.cpp` | `libfeatheros_eh.a` |
| headers `<typeinfo>`, `<stdexcept>`, `exception_ptr` in `<exception>`, `bad_alloc` in `<new>` | `src/libcxx/include` | SDK `include/c++` |
| `cxa_guard`, `cxa_virtual`, `operator new/delete`, `cxa_thread_atexit` | our libc (unchanged) | `libfeatheros_c.a` |

Left out of libc++abi: the handlers (`cxa_handlers`, `cxa_default_handlers`: our `terminate` replaces them), the demangler (about 600 KB) and `stdlib_*`. An uncaught exception prints the mangled type name and aborts.

The LLVM libc++ runtime of L1 (lld, clang) stays as it was: exceptions and RTTI off. `libfeatheros_eh.a` is built by `tools/llvm/build_eh.sh` (a second CMake runtimes build in `build/<arch>/llvm-runtime/eh`, libc++ headers only used for compiling the abi) and shipped by `./build.sh --arch <arch> sdk` when a Swift toolchain's clang is there. Programs link it before `libfeatheros_cxx.a`: its `exception.o` then satisfies `std::terminate`, and the RTTI-less copy in `libfeatheros_cxx.a` is never pulled.

## Unwinding without dl_iterate_phdr

libunwind's bare-metal path reads `__eh_frame_start` and `__eh_frame_end`; `src/user/linker_<arch>.ld` now keeps `.eh_frame` (read-only segment) and defines them. No `.eh_frame_hdr`: the two hdr symbols are 0 and libunwind searches the FDEs linearly. In-tree programs build with `-fno-asynchronous-unwind-tables` so they do not grow. `-fexceptions` code still emits its tables. Frames of code built without them (libc callbacks such as `qsort`'s comparator) cannot be unwound through.

## Use

- SDK (`cmake`): `-DFEATHEROS_EXCEPTIONS=ON` with the SDK toolchain file (adds `-fexceptions -frtti`, links the library). By hand: those flags, `libfeatheros_eh.a` before `libfeatheros_cxx.a`.
- On the device: `clang++ ... -fexceptions -frtti`, then `ld.lld ... /opt/lib/libfeatheros_eh.a /opt/lib/libfeatheros_cxx.a /opt/lib/libfeatheros_c.a` (`create_toolchain_disk.py` copies it to `/opt/lib`).

## Tests

`tests/sdk/eh/main.cpp`: throw and catch of int, `runtime_error`, a derived class by base reference, unwinding through frames with destructors, rethrow, `catch (...)`, `dynamic_cast` (pointer and reference, `bad_cast`), `typeid`, `exception_ptr`. Matrix 700/701 `cxx_eh` (`CXX_EH_TEST=ON`): SDK build with gcc. 702/703 `cxx_eh_device` (`CXX_EH_DEVICE_TEST=ON`): the same file compiled by `clang++ -O0 -fexceptions -frtti` and linked by `ld.lld` on the device.

## Not done

- No `nested_exception`, `throw_with_nested`, `std::current_exception` for foreign exceptions, `<typeindex>`, `std::set_unexpected`.
- libunwind is built without threads: concurrent first-time lookups from several threads are not locked. Per-thread exception state works (`cxa_exception_storage`).
- Our headers still call `LibraryAbort` where the standard throws (`optional::value`, `vector::at`).
- `operator new` still never throws `bad_alloc`.
- Library code from libc++ (L1 runtime) is not exception-enabled; programs mixing it are not supported.
