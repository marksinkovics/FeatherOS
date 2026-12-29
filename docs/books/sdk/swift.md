title: Swift on FeatherOS: what works
lede: Full Swift runs on the device for console programs. Windows go through the C++ toolkit.
chips: swiftc, FeatherLibC, full Swift, concurrency

## What you get

`swiftc` on the device is FeatherOS's own driver. It runs `swift-frontend -c -wmo` and then `ld.lld` against the SDK. Its options are `[-O] [-embedded] [-c] [-I dir] [-Xcc flag] [-v]`.

- **Full Swift is the default.** The standard library with type metadata: `Mirror`, `dump`, `weak` and `unowned`, casts to protocols, key paths, generics through existentials, `Codable`, upstream's `Regex`, and `async`/`await`, tasks and actors (a worker thread for each CPU).
- **`-embedded`** switches to Embedded Swift: smaller programs, but none of the above. Use it only when size matters.
- **`@main`** works: a source that contains it is compiled with `-parse-as-library` automatically. The host's `swiftc` rejects `@main` in a file named `main.swift`; the device's does not.
- **C library:** `import FeatherLibC` gives the C library of the device (`/opt/swift` holds the module map). Standard C functions with fixed parameters work: `fopen`, `fgets`, `opendir`, `getenv`, `exit`.
- **Arguments:** `CommandLine.arguments`. Input: `readLine()`.

> **Warning** There is no Foundation and no Objective-C interop. `FeatherSupport` (the shared module of the repository's own Swift programs) is not shipped to the device. Swift cannot import variadic C functions: `printf`, `open`, `fcntl` and `ioctl` are not callable, and `errno` is not available as a macro. Use `print`, `fopen`, and the `v` forms (`vsnprintf` with `withVaList`).

## Example

A word counter. The Swift program uses the C library for files and Swift's own collections; the C++ program uses iostreams.

```swift file=wc/main.swift
import FeatherLibC

guard CommandLine.arguments.count > 1 else {
    fputs("usage: wc FILE\n", stderr)
    exit(2)
}
guard let file = fopen(CommandLine.arguments[1], "r") else {
    fputs("cannot open \(CommandLine.arguments[1])\n", stderr)
    exit(1)
}
var counts: [String: Int] = [:]
var line = [CChar](repeating: 0, count: 1024)
while fgets(&line, Int32(line.count), file) != nil {
    for word in String(cString: line).split(whereSeparator: { $0 == " " || $0 == "\n" }) {
        counts[String(word), default: 0] += 1
    }
}
fclose(file)
for (word, n) in counts.sorted(by: { $0.value != $1.value ? $0.value > $1.value : $0.key < $1.key }).prefix(5) {
    print("\(n) \(word)")
}
```

```cpp file=wc/main.cpp
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "usage: wc FILE\n";
        return 2;
    }
    std::ifstream in(argv[1]);
    if (!in)
    {
        std::cerr << "cannot open " << argv[1] << "\n";
        return 1;
    }
    std::map<std::string, int> counts;
    std::string word;
    while (in >> word)
        ++counts[word];
    std::vector<std::pair<std::string, int>> sorted(counts.begin(), counts.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b)
              { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    for (std::size_t i = 0; i < sorted.size() && i < 5; ++i)
        std::cout << sorted[i].second << " " << sorted[i].first << "\n";
    return 0;
}
```

Build and run on the device:

```shell
cd /opt/work
mkdir wc && cd wc
swiftc main.swift -o wc
./wc /etc/passwd
```

```shell
c++ main.cpp -o wc
./wc /etc/passwd
```

Both print the five most frequent words, one per line, as `count word`. Swift compiles in about 30,000 pages and takes much longer than C++: expect a minute or more on QEMU. See [Memory, page limits, files](topic:limits).

## Window programs

`swiftc` cannot import C++, so it cannot see the UI toolkit. A Swift window program compiles with `swift-frontend` directly, using C++ interoperability through the `Toolkit` module, and links with `ld.lld`. The page limit is 98304 pages, the compile takes minutes and the project is a hand-written build file. [Your first window](topic:first-window) shows the whole project, and it is honest about the cost.

> **Note** A native Swift wrapper for the toolkit does not exist. A Swift window program calls a small C++ factory header that you write (`toolkit.h`), and a button action is a C function pointer plus a context pointer; a closure that captures does not work. The x86-64 target is written into the sample's build files.

## Architectures

The device toolchain exists for x86-64 only. A Swift program built on the device runs on an x86-64 machine. The repository's own Swift programs build for both architectures with `./build.sh`; that is the way to an AArch64 program today.

## Typical errors

- `'main' attribute cannot be used in a module that contains top-level code`: you ran the host's `swiftc`. On the device the wrapper decides by looking for `@main`; a file that has both `@main` and top-level code is an error on any compiler.
- A variadic C function such as `printf` or `open` is reported as not found: Swift does not import it. Use `print`, `fopen` or a `v` form.
- `import Foundation` fails: the standard library and `FeatherLibC` are what there is.
- Out of memory while compiling: a large file under the default build. Run the compile with a higher limit, see [Memory, page limits, files](topic:limits).
- A cast to a protocol type fails to link: you are in Embedded mode (`-embedded`). Leave it out.
