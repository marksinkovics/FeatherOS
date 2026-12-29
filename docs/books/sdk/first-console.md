title: Your first console app
lede: Write, build and run a program that prints to the terminal, in C++ and in Swift, on the device itself.
chips: C++, Swift, console, toolchain disk

You write the program in the Code editor, build it with the compiler on the toolchain disk, and run it in a terminal. Nothing is cross-compiled on a host in this guide.

## What you need

- A development stick or disk: the ext4 volume labelled `FEATHERTOOLS`, which init mounts at `/opt` (see [Memory, page limits, files](topic:limits)). Without it the tools fail with `toolrun: /opt/dev/toolrun.conf: cannot open`.
- The sample projects in `/opt/work`: `hello-cpp` and `hello-swift`. A development stick (`DEV_STICK=1 tools/make_usb_stick.sh`) copies them there.
- The toolchain is built for x86-64. AArch64 images have no development stick.

> **Note** `cc`, `c++`, `swiftc`, `make`, `ninja` and `cmake` are found through `PATH`, which is `/bin:/sbin:/system:/opt/dev:/opt/bin`. The launchers in `/opt/dev` give each tool the page limit it needs.

## The program

Both samples print a line and the sum of the first ten squares.

```swift file=hello-swift/main.swift
@main
struct Hello {
    static func main() {
        let words = ["hello", "from", "FeatherOS", "Swift"]
        print(words.joined(separator: " "))
        let squares = (1...10).map { $0 * $0 }
        print("sum of squares 1..10 = \(squares.reduce(0, +))")
    }
}
```

```cpp file=hello-cpp/main.cpp
#include <iostream>
#include <string>
#include <vector>
static int Square(int v) { return v * v; }
int main()
{
    std::vector<std::string> words = {"hello", "from", "FeatherOS", "C++"};
    std::string line;
    for (const std::string &word : words)
    {
        if (!line.empty())
            line += ' ';
        line += word;
    }
    std::cout << line << std::endl;
    int sum = 0;
    for (int i = 1; i <= 10; i++)
        sum += Square(i);
    std::cout << "sum of squares 1..10 = " << sum << std::endl;
    return 0;
}
```

{{sample hello-cpp}}
{{sample hello-swift}}

## Build and run in Code

1. Open the file: in a terminal, `code /opt/work/hello-cpp/main.cpp`, or File > Open Folder.
2. Press **Build** (Super+B). Code picks the backend from the project folder: `build.ninja`, then `Makefile`, then `CMakeLists.txt` (see [Project layout and building](topic:project)). The output appears in the Build tab of the bottom panel; errors are listed in Problems.
3. Press **Run** (Super+R). It builds first, then starts the program in the project folder and shows its output in the Build tab. The program's standard input is `/dev/null` and its output is a pipe, not a terminal; a program that reads the keyboard needs the terminal (see [Run, debug and test in Code](topic:run)).

## Build and run in a terminal

```shell
cd /opt/work/hello-cpp
make
./build/hello
```

```shell
cd /opt/work/hello-swift
make
./build/hello
```

The first prints `hello from FeatherOS C++`, the second `hello from FeatherOS Swift`; both then print `sum of squares 1..10 = 385`.

> **Warning** The Swift compile takes about a minute under QEMU and needs most of the process's memory budget; the C++ compile takes tens of seconds. The Makefile in the sample runs `swiftc main.swift -o build/hello`; `swiftc` raises the page limit itself.

## Notes

- `swiftc` here is FeatherOS's own wrapper, not the Apple tool. It compiles the whole module with `swift-frontend -c`, then links with `ld.lld`. A source that contains `@main` is compiled with `-parse-as-library` automatically; without `@main`, top-level code is the program.
- Swift compiles as full Swift by default; `-embedded` selects Embedded Swift. See [Swift on FeatherOS: what works](topic:swift).
- `c++` defaults to C++20 with exceptions and RTTI on, and uses FeatherOS's own C++ library, not libc++ from LLVM.

## Typical errors

- `toolrun: /opt/dev/toolrun.conf: cannot open`: the tools disk is not mounted. Mount it by hand with `mount -t ext4 LABEL=FEATHERTOOLS /opt` if init gave up after 600 s.
- A compile that ends with `Out of memory` or `cannot open ... Out of memory` from `ld.lld`: the process hit its page limit. Run the tool through `withpages` (see [Memory, page limits, files](topic:limits)).
- `Run` says `no run target: create .code/run`: Code found no built program; see [Run, debug and test in Code](topic:run).
