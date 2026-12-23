# L4 macro plugin on the device

Macros run as separate plugin executables that `swift-frontend` spawns (`-load-plugin-executable <path>#<module>`) and talks to over standard input and output. No `dlopen`. Result (2026-12-22): a plugin built from swift-syntax 6.4.2 for FeatherOS runs on both architectures and answers the plugin protocol.

## Approach

- `tools/swift/build_swift_syntax.sh <arch> <swiftc> build/<arch> [Onone|O]` (action `./build.sh --arch <arch> swift-syntax`, `SWIFT_SYNTAX_OPT=Onone|O`) compiles twelve modules with the full-Swift flags of `src/user/swift_runtime` (our `Swift.swiftmodule`, resource directory, `FeatherLibC`, `-wmo`, `-swift-version 5`, `-package-name swift-syntax`, `-disable-objc-interop`): SwiftSyntax, SwiftDiagnostics, SwiftParser, SwiftBasicFormat, SwiftParserDiagnostics, SwiftSyntaxBuilder, SwiftOperators, SwiftIfConfig, SwiftSyntaxMacros, SwiftSyntaxMacroExpansion, SwiftCompilerPluginMessageHandling, SwiftCompilerPlugin. Output: `build/<arch>/swift-syntax/<opt>/{module,lib,obj}`, one archive per module plus `lib_SwiftSyntaxCShims.a` (the platform mutex, from clang). `-Xfrontend -import-module -Xfrontend FeatherLibC` gives the message handler `read`, `write`, `dup`, `dup2`, `close`, `strerror_r` without patching its `canImport(Glibc)` imports. `InternalImportsByDefault` is not needed (the 0a spike's flag broke SwiftIfConfig). SwiftLexicalLookup is not built (nothing in the plugin needs it). No source change to swift-syntax.
- `src/user/macroplugin.swift` (full-Swift program, `FEATHEROS_SWIFT_PLUGIN_PROGRAMS`, linked with `featheros_add_full_swift_program(... SYNTAX)`, built only when the stamp of `build/<arch>/swift-syntax/<opt>/` exists): `StringifyMacro` (expression), `AddDescriptionMacro` (member), `CompilerPlugin.main()` at top level. The module name is the program name, so the host passes `macroplugin` as `moduleName`.
- Test: matrix cases 690 (x86_64) and 691 (aarch64), `SWIFT_PLUGIN_TEST=ON` (`tools/smoke/cases/swiftplugin.py`). The FEATHERTOOLS disk holds `/bin/macroplugin` and `/work/in.bin` (length-prefixed JSON: `getCapability`, N times `expandFreestandingMacro` `#stringify(width + 2)`, `expandAttachedMacro` member on `struct Widget`, an unknown macro). The shell runs `withpages N /opt/bin/macroplugin < in.bin > out.bin 2> err.txt` and prints the replies. Checks: capability reply (protocol 8), `(width + 2, "width + 2")`, the added `macroDescription` member, the "could not be found" diagnostic. `SWIFT_PLUGIN_PAGES` and `SWIFT_PLUGIN_MESSAGES` are for measuring.

## Sizes and measurements (QEMU, TCG, other builds running)

| | -Onone | -O (size not set, default) |
|---|---|---|
| module objects, 12 modules | 43 MB | 30.8 MB (SwiftSyntax 20.8 MB) |
| compile time, x86_64 | about 1 min | 4 min (SwiftSyntax 190 s) |
| plugin ELF (with `-g`) | 41.5 MB x86_64, 41.9 MB aarch64 | 34.5 MB x86_64 |
| loaded segments (PT_LOAD memsz) | 18.6 MB, 4554 pages | 12.8 MB, 3122 pages |
| smallest passing page limit (x86_64) | 4650 (4600 fails) | 3200 (3100 fails) |

- The page limit that passes is the image plus about 30 to 80 pages: a 2000-message run also passes at 3200, so the heap stays small for small inputs. A large source file in a message will raise it; not measured.
- Time per message: about 10 to 12 ms on x86_64 TCG (2000 expansions in 21 s, 500 in 8 s, start-up and image load about 1.5 s with the 12 MB image; `-O`). aarch64 TCG: the four-message run takes about 4 s in total.
- The plugin links with the programs' existing registration object and `--gc-sections`; reflection (`String(reflecting:)` for the macro type name) works.

## What swift-frontend must pass

- `-load-plugin-executable <path>#<module>[,<module>]` for each module whose macros the plugin provides (`#macroplugin` here). The frontend spawns the path with `posix_spawn`, standard input and output as pipes, and writes the handshake first. It needs no environment variable; the plugin reads none.
- The plugin duplicates fd 0 and 1 for the protocol, closes 0 and points 1 at 2, so its prints go to the frontend's standard error. The frontend must keep fd 2 open.
- A page limit of at least the image (3200 pages -O, 4700 -Onone) plus the expansion's heap; the compiler's own limit decides (`withpages`).
- The expansion needs the module name the macro types are declared in to be the plugin's module name; for a user package, the plugin is the package's macro target built the same way (module name = target name, linked against the archives).

## Gaps

- The plugin is the only consumer so far; macro targets of a user package need a build rule (`swift build` is not on the device; this is the D-lane's job). The program is linked by CMake only.
- `-O` builds were not run on aarch64; `-Osize` was not tried. Stripping debug info (no `-g` for the plugin) would cut the ELF, not the loaded pages.
- Large messages (a whole source file) and timing on real hardware not measured.
- The swift-syntax checkout is `deps/swift-syntax` (action fetches the tag when missing); other lanes' trees need their own clone.
