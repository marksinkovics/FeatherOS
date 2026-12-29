title: Project layout and building
lede: A project is a folder. Code builds it with ninja, make or CMake, whichever file it finds first.
chips: make, ninja, CMake, .code/run

There are no project files of Code's own. A project is a directory with sources and one build file, and the build tool is chosen from what is in it.

## Which backend Code uses

Code looks in the project folder (the folder you opened, or the folder of the file) and takes the first of these:

1. `build.ninja`: runs `ninja -C <folder>`.
2. `Makefile`: runs `make -C <folder>`.
3. `feather.build`: not available. Code says `feather.build generator not available yet`.
4. `CMakeLists.txt`: runs `cmake -G Ninja -S <folder> -B <folder>/build` when the build folder is missing or older than `CMakeLists.txt`, then `ninja -C <folder>/build`.

So a folder with both `build.ninja` and a `Makefile` builds with ninja. Delete `build.ninja` to use the Makefile; the samples say so in their README.

> **Note** `feather.build` and "New project" templates are planned (`docs/plans/d3-editor.md`) and do not exist. Start a project by copying a sample from `/opt/work`.

## A Makefile project

`hello-cpp` is the smallest one:

```text file=hello-cpp/Makefile
CXX = c++

build/hello: main.cpp
	mkdir -p build
	$(CXX) -g -O0 main.cpp -o build/hello

clean:
	rm -rf build/hello

.PHONY: clean
```

```text file=hello-cpp/build.ninja
rule cxx
  command = mkdir -p build && c++ -g -O0 $in -o $out

build build/hello: cxx main.cpp
```

{{sample hello-cpp}}

make is GNU make 4.4.1. `make -jN` and `ninja -jN` run N jobs at once (nine C files at `-O0`: 28 s with `-j1`, 16 s with `-j4` in QEMU). There is no jobserver, and `-l` has no effect.

> **Warning** A recipe that contains a double quote is handed to `sh` as a temporary script in `/tmp`, which is 4 MiB. A nested `sh -c '... "$X" ...'` or a `-DX=\"a\"` flag in a recipe fails with `EINVAL`. Put such commands in a script file instead.

## A CMake project

`hello-cmake` has a static library and an executable that links it:

```text file=hello-cmake/CMakeLists.txt
cmake_minimum_required(VERSION 3.20)
project(hello_cmake CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(shapes STATIC shapes/shapes.cpp shapes/stats.cpp)
target_include_directories(shapes PUBLIC shapes)

add_executable(hello_cmake app/main.cpp)
target_link_libraries(hello_cmake PRIVATE shapes)
```

Its folders are `app/main.cpp` and `shapes/{shapes,stats}.{h,cpp}`.

{{sample hello-cmake}}

From a terminal:

```shell
cd /opt/work/hello-cmake
cmake -G Ninja -S . -B build
ninja -C build
./build/hello_cmake
```

CMake is 3.31 and runs on the device. The first configure runs compiler checks, each a compile and a link, so it takes minutes under QEMU. Code picks the executable to run from `build/build.ninja`: the first executable target.

## Debug and Release

Code has a configuration setting (Debug by default), stored per project in `.code/config` as `debug` or `release`. It only changes CMake projects: Debug builds in `build/` with `-O0 -g -fno-omit-frame-pointer`, Release in `build-release/` with `-O2 -DNDEBUG`. A ninja or make project builds as its own file says; Code shows `ninja builds as build.ninja says` instead. The device's compiler defaults to `-O1`, which drops lines and folds locals away, so give your own build file `-g -O0` if you want to debug (the samples do).

## What Run starts

After a successful build, Run picks the program in this order:

1. The first line of `.code/run` in the project: a command line, run from the project folder. A first word with a `/` that is not absolute is made relative to the project.
2. `.code/target`: the name of a file in the project.
3. The first executable target of `build/build.ninja`.
4. The `Makefile`: `make run` if it has a `run` target, else the dependency of `all` (or the first target) that exists as a file.
5. `build.ninja`: the last output that exists as a file.
6. A file called `hello` in the project folder.

If none applies, Code says `no run target: create .code/run`. Create it with a line such as `./build/hello`.

## Typical errors

- `nothing to build in <folder>`: no `build.ninja`, `Makefile` or `CMakeLists.txt` in the folder you opened. Open the project folder with File > Open Folder.
- A build ends in `ld.lld: error` or `LLVM ERROR`: look at the first error line; Problems lists `file:line:col: error:` lines and a click jumps to the line.
- Work in `/opt/work`: `/tmp` has 4 MiB and the module cache of `swiftc` is `/opt/work/.swift-module-cache`.

## Building on a host instead

The SDK (`./build.sh --arch x86_64 sdk`) lets a host cross-compile with CMake. `tools/feather new NAME --template c|cpp|gui` writes a project, `feather build` builds it, `feather run` and `feather test` run it in QEMU. See the "Host SDK" section of `docs/development/build.md`.
