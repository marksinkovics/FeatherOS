# D1: the `sh` subset (M18 Part 1)

`sh` is a new program (`src/user/sh/`, in `/system`), not an extension of the interactive `shell`, which has no scripting. The parser, expansion and interpreter are a library in `featheros_user_support` with host tests; `main.cpp` is the program.

Layout: `syntax.cpp` (lexer and parser to an AST), `words.cpp` (expansion, patterns, arithmetic), `test_command.cpp` (`test`/`[`), `interpreter.cpp` (execution, redirects, pipelines, spawning through `posix_spawn`), `builtins.cpp`, `main.cpp`.

Supported subset and gaps: `docs/development/shell.md`, "The `sh` program".

Spawn changes (`src/libc/spawn.cpp`): a file the kernel rejects with `ENOEXEC` that starts with `#!` runs through its interpreter; a missing `/bin/<name>` or `/usr/bin/<name>` is retried as `/system/<name>`. Plain text files still return `ENOEXEC`.

Notes:
- Ninja's patch runs `/system/shell -c`; it can move to `/bin/sh` once D2 needs shell syntax.
- A builtin stage in a pipeline runs in the parent, so two builtins in one pipe are limited by the pipe capacity.
- Host tests run builtins only; external commands are covered by the QEMU case.

Tests: `tests/unit/user/sh_syntax_tests.cpp`, `sh_words_tests.cpp`, `sh_interpreter_tests.cpp` (tags `[sh]`, `[syntax]`, `[words]`, `[run]`, `[test]`); QEMU: `SH_TEST=ON`, matrix 730 (x86-64) and 731 (AArch64), `tools/smoke/cases/sh.py`.

Results: 37 host test cases (287 assertions) all pass; the QEMU case passes on x86-64 and AArch64; the `SHELL_TEST` session still passes on x86-64 (plain text files keep `ENOEXEC`). The default-build `sh` is 362 KiB (x86-64) and 379 KiB (AArch64).
