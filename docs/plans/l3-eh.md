# L3 exceptions and RTTI

Status 2026-12-23: built and tested on both architectures (matrix 700/701 host-built, 702/703 compiled on the device at -O0, 704/705 at -O2).

## Who provides what

| Part | Source | Where |
|---|---|---|
| unwinder (`_Unwind_*`, DWARF) | LLVM libunwind, bare-metal mode | `libfeatheros_eh.a` |
| `__cxa_throw` family, personality routine, `__dynamic_cast`, type_info classes of the ABI, `__cxa_vec_*` | LLVM libc++abi (`cxa_exception`, `cxa_personality`, `private_typeinfo`, `cxa_exception_storage`, `cxa_aux_runtime`, `cxa_vector`, `fallback_malloc`, `abort_message`) | `libfeatheros_eh.a` |
| `std::exception`, `bad_exception`, `terminate`, `uncaught_exceptions` | `src/libcxx/src/exception.cpp`, compiled a second time with `-frtti -DFEATHEROS_EH` | `libfeatheros_eh.a` (and, without RTTI, `libfeatheros_cxx.a`) |
| `std::type_info`, `bad_cast`, `bad_typeid`, `bad_alloc`, `bad_array_new_length`, the `<stdexcept>` classes, `__terminate`, `__unexpected`, the throwing `operator new`, the uncaught-exception report (`type_name.cpp` reads simple mangled names) | `src/libcxx/eh/*.cpp` | `libfeatheros_eh.a` |
| headers `<typeinfo>`, `<stdexcept>`, `exception_ptr`, `nested_exception`, `throw_with_nested`, `rethrow_if_nested` in `<exception>`, `bad_alloc` and `new_handler` in `<new>` | `src/libcxx/include` | SDK `include/c++` |
| `cxa_guard`, `cxa_virtual`, `operator delete`, the nothrow `operator new`, `cxa_thread_atexit`, `set_new_handler` | our libc | `libfeatheros_c.a` |
| the throwing `operator new` forms | weak in libc (abort), strong in `libfeatheros_eh.a` (retry through the `new_handler`, then throw `bad_alloc`); the archive comes first on the link line | both |

Left out of libc++abi: the handlers (`cxa_handlers`, `cxa_default_handlers`: our `terminate` replaces them), the demangler (about 600 KB) and `stdlib_*`. An uncaught exception prints the mangled type name and aborts.

The LLVM libc++ runtime of L1 (lld, clang) stays as it was: exceptions and RTTI off. `libfeatheros_eh.a` is built by `tools/llvm/build_eh.sh` (a second CMake runtimes build in `build/<arch>/llvm-runtime/eh`, libc++ headers only used for compiling the abi) and shipped by `./build.sh --arch <arch> sdk` when a Swift toolchain's clang is there. Programs link it before `libfeatheros_cxx.a`: its `exception.o` then satisfies `std::terminate`, and the RTTI-less copy in `libfeatheros_cxx.a` is never pulled.

## Unwinding without dl_iterate_phdr

libunwind's bare-metal path reads `__eh_frame_start` and `__eh_frame_end`; `src/user/linker_<arch>.ld` now keeps `.eh_frame` (read-only segment) and defines them. `.eh_frame_hdr` (the sorted FDE table) sits after it in the same segment, and `__eh_frame_hdr_start/end` bound it. Every link that wants the fast lookup passes `--eh-frame-hdr` (user programs and the Swift link in `src/user/CMakeLists.txt`, the SDK toolchain file, the on-device `clang++.cfg` written by `create_toolchain_disk.py`, `clangxx_eh.py`'s response file). Without the flag the section is empty, start equals end, libunwind skips a zero-length index and searches linearly as before. The symbols are plain assignments inside the section: with a ternary lld makes GOT slots without a load-time relocation and libunwind reads the unrelocated address in a PIE. The other L1 tool links (lld, clang, ...) are built without exceptions and do not pass the flag. In-tree programs build with `-fno-asynchronous-unwind-tables` so they do not grow. `-fexceptions` code still emits its tables. libc is built the same way except `exit.cpp`, `heap_sort.cpp` (`qsort`), `stdlib.cpp` (`bsearch`), `pthread.cpp` and `thread_keys.cpp`, the frames that call back into program code; an exception passes through a `qsort` comparator, a `bsearch` comparator and a thread start (`.eh_frame` of `libfeatheros_c.a` x86-64: 4.4 KB for those five files; 48 KB if the whole library had tables, so the rest stays without; a program grows only by the members it pulls in). Other libc frames have no tables; an exception cannot be unwound through them.

Uncaught: `std::get_terminate()` returns a default handler (`terminate called after throwing an instance of 'T'`, then `  what():  ...` for a `std::exception`, then `abort()`; the shell reports `Aborted`). The same happens when a thread's start routine throws: the whole program aborts.

The LLVM libc++ runtime of lld and clang keeps exceptions off: those programs are C++ built with `-fno-exceptions`, LLVM itself reports errors without throwing, and `-fexceptions` would add tables to about 100 MB of code and link libunwind into tools that never throw. `libc++abi.a` there defines `set_new_handler` too, so libc's two handler functions are weak.

## Use

- SDK (`cmake`): `-DFEATHEROS_EXCEPTIONS=ON` with the SDK toolchain file (adds `-fexceptions -frtti`, links the library). By hand: those flags, `libfeatheros_eh.a` before `libfeatheros_cxx.a`.
- On the device: `clang++ ... -fexceptions -frtti`, then `ld.lld ... /opt/lib/libfeatheros_eh.a /opt/lib/libfeatheros_cxx.a /opt/lib/libfeatheros_c.a` (`create_toolchain_disk.py` copies it to `/opt/lib`).

## Tests

`tests/sdk/eh/main.cpp`: throw and catch of int, `runtime_error`, a derived class by base reference, unwinding through frames with destructors, rethrow, `catch (...)`, `dynamic_cast` (pointer and reference, `bad_cast`), `typeid`, `exception_ptr`, nested exceptions, `bad_alloc` from `new` and the `new_handler`, exceptions through `qsort`, `bsearch` and a thread, and with an argument an uncaught exception in `main` and in a thread (stderr text and `Aborted`). Matrix 700/701 `cxx_eh` (`CXX_EH_TEST=ON`): SDK build with gcc. 702/703 `cxx_eh_device` (`CXX_EH_DEVICE_TEST=ON`): the same file compiled by `clang++ -O0 -fexceptions -frtti` and linked by `ld.lld` on the device; 704/705 the same with `CXX_EH_OPT=-O2`. Host test: `tests/unit/libcxx/eh_type_name_tests.cpp`.

## Not done

- No `std::current_exception` for foreign exceptions, `<typeindex>`, `std::set_unexpected`; the report prints names only for simple (non-template) types, others stay mangled.
- libunwind is built without threads: concurrent first-time lookups from several threads are not locked. Per-thread exception state works (`cxa_exception_storage`).
- Throw cost, `tests/sdk/eh` throwing through 4 frames, x86-64 QEMU (TCG), compiled on the device at -O0 (`cxx_eh_device`): without `.eh_frame_hdr` the first throw took 236 ms and 200 throws 23.0 s (115 ms each); with it 0.34 ms and 56.6 ms (0.28 ms each), about 400 times faster. The SDK build (gcc, `cxx_eh`) was 200 throws in 79 ms before and 96 ms after: there the table is small and the FDE cache already made repeats cheap.
- Our headers still call `LibraryAbort` where the standard throws (`optional::value`, `vector::at`).
- Library code from libc++ (L1 runtime) is not exception-enabled; programs mixing it are not supported.
