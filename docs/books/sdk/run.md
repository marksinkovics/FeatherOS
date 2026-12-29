title: Run, debug and test in Code
lede: Build, run, step through and check a program without leaving the editor.
chips: Build, Run, Debug, fdb, Problems

Code's bottom panel has four tabs: Build, Terminal, Problems and Debug. Super+J shows or hides it. The shortcuts below take Super (the Command key of the Apple-style layout) or Control.

## Build and run

- **Build** (Super+B) saves the open files, then runs the project's build; output streams into the Build tab, and a click on an error line jumps to the source.
- **Run** (Super+R) builds, then starts the program. The program runs in the project folder; its standard input is `/dev/null` and its standard output and error go, merged, into the Build tab (at most 1 MiB, then `[output truncated]`).
- **Stop** (Super+.) kills the build or the program. **Clean Build Folder** (Super+Shift+K) removes the build folder (CMake) or runs `ninja -t clean` or `make clean`.

Which program Run starts is described in [Project layout and building](topic:project).

> **Warning** A program that reads the keyboard gets end of file from Run. Run it in a terminal (`./build/hello` in the Terminal tab or the Terminal app), or give it its input from a file in `.code/run`; a shell redirection is not available there since the line is split into words, not given to `sh`.

## Problems

The compiler's `file:line:col: error:` and `warning:` lines (from clang, swift-frontend and `ld.lld`) are listed in the Problems tab, marked in the gutter, and counted in the status bar. A click on a problem jumps to the line.

**Check on save** (a checkbox in the editor) runs the compiler's syntax check on a saved C or C++ file with the project's flags and lists the result in Problems. If `/opt/bin/clangd` exists, Code uses it instead. A check starts a compiler process, which is slow under QEMU, so it runs on save and not on each key.

## Debug

The Debug menu starts the on-device debugger `fdb` inside the editor. Build with `-g -O0` (the sample build files do; CMake's Debug configuration does the same) or lines and locals are missing.

- **Start / Continue**: F5. It builds first if needed, then starts the program stopped at the first breakpoint.
- **Toggle Breakpoint**: F9, or a click in the gutter. Breakpoints are saved in `.code/breakpoints`; one set while the program runs shows hollow until it is applied.
- **Step Over** F10, **Step Into** F11, **Step Out** Shift+F11, **Run to Cursor**, **Restart**, **Stop** (Shift+F5).
- The Debug tab shows the stack, locals and a Watch column. A watch is an expression such as `sum`, `*p`, `a[i]`, `s.f` or `p->f`; watches are saved in `.code/watches`. Structures and arrays expand. Values that changed since the last stop are marked. Hovering a word over a stopped program shows its value.

```shell
fdb ./build/hello
```

`fdb [-p pid] [-x commands] <program> [args]` is the command line debugger behind it (`break file:line`, `next`, `step`, `finish`, `bt`, `print`, `info locals`); **Debug in Terminal** opens it in a terminal with your breakpoints.

> **Note** Not supported: casts and function calls in expressions, location lists (an optimized program loses variables), split DWARF and compressed sections. `finish` does not print the return value. The debugger works on x86-64; on AArch64 it is built and tested in QEMU only.

## Test

Code has no test runner and no test panel. Make a test program part of the build and let Run start it. In a Makefile a `run` target is what Run starts (`make run`):

```text file=Makefile
CXX = c++

build/tests: tests.cpp
	mkdir -p build
	$(CXX) -g -O0 tests.cpp -o build/tests

run: build/tests
	./build/tests

.PHONY: run
```

The test program prints its result and returns non-zero on failure; Run shows both in the Build tab. The same works for CMake projects with a `.code/run` line such as `./build/tests`.

The repository's own tests (`./build.sh unit-test`, the QEMU matrix) run on a host, not on the device.

## Typical errors

- `Debug not started: the build did not succeed`: the build failed; fix the Problems first.
- `no run target: create .code/run`: see [Project layout and building](topic:project).
- A hung program: press Stop. A program that ignores Stop can be ended from Task Manager.
- The editor refuses a file: files above 4 MiB, files that are not UTF-8 and files with NUL bytes do not open.
