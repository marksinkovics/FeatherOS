title: Files and directories
lede: Standard C and POSIX file calls work as on any Unix, over ext4, FAT and a RAM file system.
chips: fopen, opendir, stat, /opt/work

The C library offers stdio (`fopen`, `fgets`, `fprintf`), the POSIX descriptor calls (`open`, `read`, `write`, `lseek`, `close`) and directories (`opendir`, `readdir`, `mkdir`, `rmdir`, `unlink`, `rename`, `stat`). C++ programs also have `<fstream>`. Swift programs use the same C functions through `import FeatherLibC`.

## Write and read a file

```swift file=save/main.swift
import FeatherLibC

guard let out = fopen("notes.txt", "w") else {
    perror("notes.txt")
    exit(1)
}
fputs("first line\n", out)
fputs("answer \(42)\n", out)
if fclose(out) != 0 {
    perror("close")
    exit(1)
}
if let input = fopen("notes.txt", "r") {
    var line = [CChar](repeating: 0, count: 128)
    while fgets(&line, Int32(line.count), input) != nil {
        fputs(line, stdout)
    }
    fclose(input)
}
```

```cpp file=save/main.cpp
#include <stdio.h>

int main()
{
    FILE* out = fopen("notes.txt", "w");
    if (out == nullptr)
    {
        perror("notes.txt");
        return 1;
    }
    fputs("first line\n", out);
    fprintf(out, "answer %d\n", 42);
    if (fclose(out) != 0)
    {
        perror("close");
        return 1;
    }
    FILE* in = fopen("notes.txt", "r");
    char line[128];
    while (in != nullptr && fgets(line, sizeof line, in) != nullptr)
        fputs(line, stdout);
    if (in != nullptr)
        fclose(in);
    return 0;
}
```

```text
first line
answer 42
```

Run it in a folder you can write to (`/opt/work/save`, or your home folder). The file `notes.txt` appears in the program's current directory.

## List a folder

```swift file=ls/main.swift
import FeatherLibC

let folder = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
guard let directory = opendir(folder) else {
    perror(folder)
    exit(1)
}
while let entry = readdir(directory) {
    let name = withUnsafePointer(to: &entry.pointee.d_name) {
        $0.withMemoryRebound(to: CChar.self, capacity: 256) { String(cString: $0) }
    }
    var info = stat()
    guard stat(folder + "/" + name, &info) == 0 else { continue }
    let isDirectory = (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFDIR)
    print("\(isDirectory ? "d" : "-") \(info.st_size) \(name)")
}
closedir(directory)
```

```cpp file=ls/main.cpp
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

#include <string>

int main(int argc, char** argv)
{
    const std::string folder = argc > 1 ? argv[1] : ".";
    DIR* directory = opendir(folder.c_str());
    if (directory == nullptr)
    {
        perror(folder.c_str());
        return 1;
    }
    while (const dirent* entry = readdir(directory))
    {
        struct stat info;
        const std::string path = folder + "/" + entry->d_name;
        if (stat(path.c_str(), &info) != 0)
            continue;
        printf("%c %lld %s\n", S_ISDIR(info.st_mode) ? 'd' : '-',
               static_cast<long long>(info.st_size), entry->d_name);
    }
    closedir(directory);
    return 0;
}
```

The output is one line for each entry: `d` or `-`, the size in bytes and the name, for example `d 4096 src`. The order is the file system's; sort it yourself.

## Notes

- **Where to write:** `/tmp` is a 4 MiB RAM file system. Your home folder and `/opt/work` are on disk. FAT32 and exFAT volumes are read-only for now.
- **Paths:** at most 1023 characters, names 255. There is a current directory (`getcwd`, `chdir`); Code runs your program in the project folder.
- **No holes:** a seek beyond the end of a file fails with `EINVAL`.
- **Permissions:** `chmod`, `chown` and `access` exist and `stat` reports owners and mode bits; `docs/posix.md` says which checks the kernel applies. What a confined program may touch is decided by its rights ([Rights and sandboxing](topic:rights)).
- **Descriptors:** at most 256 open by default; `open` takes `O_CREAT`, `O_EXCL`, `O_TRUNC`, `O_APPEND`, `O_CLOEXEC`, `O_NONBLOCK`. Directories cannot be opened with `open`; use `opendir`.
- **Symbolic links:** `stat` follows them, `lstat` describes the link; `symlink`, `readlink` and `link` exist.
- **Swift:** `open`, `fcntl` and `ioctl` are variadic and cannot be called. Use `fopen`; `FeatherSupport` has fixed-parameter forms, but the device does not ship it. `d_name` is a fixed array that Swift shows as a tuple, hence the rebound pointer.

> **Warning** There is no `rm -r`, and `mmap` cannot map a file. Delete a tree by walking it with `readdir`, `unlink` and `rmdir`.

## Typical errors

- `ENOENT` on `fopen(..., "w")`: the folder does not exist. `mkdir` does not create parents.
- `ENOSPC` in `/tmp`: it has 4 MiB only.
- `EROFS`: the volume is read-only (FAT32, exFAT) or mounted so.
- `EMFILE`: more than 256 descriptors; close what you open.
