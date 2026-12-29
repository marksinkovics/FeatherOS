title: Arguments, environment, exit codes
lede: main receives the command line and the environment, and its return value is the exit status.
chips: argv, getopt, getenv, exit

A FeatherOS program starts at `main`; the C library's startup code builds `argc`, `argv` and the environment from what the parent passed to `posix_spawn`, calls `exit(main(argc, argv))` and flushes the stdio streams. Swift programs read the same words through `CommandLine.arguments`.

## Example

`greet` takes an option `-v`, an option `-n NAME` and one or more words, and prints them under a name that defaults to the `USER` variable.

```swift file=greet/main.swift
import FeatherLibC

var name = getenv("USER").map { String(cString: $0) } ?? "nobody"
var verbose = false
var words: [String] = []
var arguments = CommandLine.arguments.dropFirst()
while let argument = arguments.popFirst() {
    switch argument {
    case "-v":
        verbose = true
    case "-n":
        guard let value = arguments.popFirst() else { exit(2) }
        name = value
    default:
        words.append(argument)
    }
}
if words.isEmpty {
    fputs("usage: greet [-v] [-n NAME] WORD...\n", stderr)
    exit(2)
}
if verbose {
    print("\(words.count) words")
}
print("\(name): " + words.joined(separator: " "))
```

```cpp file=greet/main.cpp
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    const char* name = getenv("USER");
    bool verbose = false;
    int option;
    while ((option = getopt(argc, argv, "vn:")) != -1)
    {
        if (option == 'v')
            verbose = true;
        else if (option == 'n')
            name = optarg;
        else
            return 2;
    }
    if (optind >= argc)
    {
        fprintf(stderr, "usage: greet [-v] [-n NAME] WORD...\n");
        return 2;
    }
    if (verbose)
        printf("%d words\n", argc - optind);
    printf("%s:", name != nullptr ? name : "nobody");
    for (int i = optind; i < argc; ++i)
        printf(" %s", argv[i]);
    printf("\n");
    return 0;
}
```

Build and run (Swift: `swiftc main.swift -o greet`; C++: `c++ main.cpp -o greet`):

```shell
./greet -v -n ada hello world
echo $?
./greet
echo $?
```

```text
2 words
ada: hello world
0
usage: greet [-v] [-n NAME] WORD...
2
```

## Notes

- **Exit status:** the value returned from `main`, or passed to `exit`, loses all but the low 8 bits. `abort` raises `SIGABRT`. By convention 0 is success, 1 a failure, 2 a usage error; the shell shows it in `$?`.
- **Limits:** the command line is at most 16383 characters in 128 words; the environment at most 16 KiB in 128 variables. A longer one makes `posix_spawn` fail.
- **getopt:** `getopt` and its globals `optarg`, `optind`, `opterr` and `optopt` are in `<unistd.h>`; `optind = 0` restarts the scan. There is no `getopt_long` and no GNU permutation: an option after the first non-option word is treated as a word. Swift has no `getopt` that is easy to call (it needs the C globals), so the Swift example parses by hand.
- **Environment:** `getenv`, `setenv`, `unsetenv` and `environ` work as on POSIX. A child gets a copy of the environment unless `posix_spawn` is given another one.
- **Stdin:** a program started from Code's Run button has `/dev/null` as its standard input; see [Run, debug and test in Code](topic:run).
- **Swift:** `import FeatherLibC` is needed for `getenv`, `exit` and `fputs`. `readLine()` reads standard input.

## Typical errors

- A program that returns `256` exits with status 0 (the low 8 bits).
- In Swift, `getenv` returns `UnsafeMutablePointer<CChar>?`; use `String(cString:)` after the nil check.
- `E2BIG` from `posix_spawn`: a limit above was exceeded.
