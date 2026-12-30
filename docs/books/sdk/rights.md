title: Rights and sandboxing
lede: Every process holds a set of rights for kernel services, and a view of the file tree; a child can only get less than its parent.
chips: rights, view, feather_restrict, Pages, /proc/PID/status

Three facts decide whether a request succeeds. The **identity** (user and group ids) is checked against the owners and modes of files. The **rights** say which kernel services the process may use at all. The **view** says which part of the file tree it may name; no view means all of it. A request passes only if all three allow it, and the refusal is `EPERM` (or `ENOENT` for a path outside the view).

## The rights

A right is one bit of a 64-bit mask; 14 are defined, in this order:

- **Identity** (bit 0): start a child as another user or with other groups; raise the child limit from 16 to 128; ask for a page limit above the default.
- **Elevate** (1): setuid and setgid bits of programs it starts take effect.
- **Signal** (2): signal processes that are not your descendants or your group (the same user).
- **Mount** (3): `mount`, `umount`, `eject`.
- **NetAdmin** (4): change network settings (`net`, `dhcp`).
- **NetClient** (5): `connect` and `sendto` on IP sockets.
- **NetServer** (6): `bind` to a chosen port and `listen`.
- **Time** (7): set the clock.
- **Power** (8): shut down and reboot.
- **Seat** (9): open the framebuffer and the mouse; the compositor's and console sessions' right.
- **Service** (10): bind the reserved `feather-` socket names; the desktop's own parts.
- **Ipc** (11): bind or connect to abstract local sockets other than the reserved ones.
- **Sound** (12): open `/dev/audio` (uid 0 needs no right).
- **Pages** (13): spawn a child with a page limit above 16384 pages; nothing else.

## Pages: who holds it

A process has 16384 pages (64 MiB) unless its parent asks for more with `posix_spawnattr_setpagelimit_np`, up to 262144 (1 GiB). Only Identity or Pages allows the request; otherwise `posix_spawn` returns `EPERM` and starts nothing. Pages is the narrow one: a program that only runs compilers needs a big limit and no power over other users. It is held by init, by root, and by an app whose `.app` entry lists `pages` (the Code editor, whose builds run the tools through `toolrun`). A console login or a desktop session does not hold it, and neither does an ordinary app, so such programs ask for at most 16384 pages. See [Memory, page limits, files](topic:limits).

## What an app holds

A desktop app is started from an entry in `/system/apps/NAME.app`. Its `rights=` line lists the rights by name, comma-separated: `identity`, `elevate`, `signal`, `mount`, `net-admin`, `net-client`, `net-server`, `time`, `power`, `seat`, `service`, `ipc`, `sound`, `pages`, or `all`. The desktop then cuts the list to what an unconfined app may hold: Signal, NetClient, NetServer, Ipc, Power, Elevate and Sound, plus Pages when the entry names it. Identity, Mount, NetAdmin, Time, Seat and Service stay with the desktop's own parts. An entry with `confined=yes` or a `view=` line also loses Elevate and Sound.

A `view=` line is `path:rwx,path:rwx` with absolute paths; a view holds at most 16 entries, the C library's four devices included. A confined app sees its own data folder, `/system` and what the entry lists, and the desktop's portal opens files it chooses for it ([File dialogs and alerts](topic:dialogs), [Clipboard and drag and drop](topic:dnd)). The entries for the apps that ship are in `initramfs/apps/`. There is no way yet to install an app of your own into `/system/apps`; programs you build run from the shell, from Code's Run button or from a terminal, with the rights of that parent ([Run, debug and test in Code](topic:run)).

## What a program holds and how to drop it

The line `Rights:` of `/proc/PID/status` is the process's mask in hex, with `Confined:` and `Uid:`. This program prints its own.

```swift file=myrights/main.swift
import FeatherLibC

let names = ["identity", "elevate", "signal", "mount", "net-admin", "net-client", "net-server",
             "time", "power", "seat", "service", "ipc", "sound", "pages"]
guard let file = fopen("/proc/\(getpid())/status", "r") else {
    perror("status")
    exit(1)
}
var line = [CChar](repeating: 0, count: 128)
while fgets(&line, Int32(line.count), file) != nil {
    let text = String(cString: line)
    guard text.hasPrefix("Rights:") else { continue }
    let digits = text.dropFirst("Rights:\t0x".count).filter { $0 != "\n" }
    let mask = UInt64(digits, radix: 16) ?? 0
    for (bit, name) in names.enumerated() where mask & (1 << UInt64(bit)) != 0 {
        print(name)
    }
}
fclose(file)
```

```cpp file=myrights/main.cpp
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main()
{
    static const char* const names[] = {"identity", "elevate",    "signal",   "mount", "net-admin",
                                        "net-client", "net-server", "time",   "power", "seat",
                                        "service",    "ipc",        "sound",  "pages"};
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/status", static_cast<int>(getpid()));
    FILE* file = fopen(path, "r");
    if (file == nullptr)
    {
        perror(path);
        return 1;
    }
    char line[128];
    while (fgets(line, sizeof line, file) != nullptr)
    {
        if (strncmp(line, "Rights:", 7) != 0)
            continue;
        const uint64_t mask = strtoull(line + 7, nullptr, 16);
        for (unsigned bit = 0; bit < sizeof names / sizeof names[0]; ++bit)
        {
            if ((mask >> bit) & 1)
                puts(names[bit]);
        }
    }
    fclose(file);
    return 0;
}
```

A program can give rights up for good, but never get them back, which is how a program that handles untrusted input limits itself. `feather_restrict(mask)` keeps only the rights that are also in `mask`; the next `socket` and `connect` then fail:

```cpp file=restrict/main.cpp
#include <featheros/security.h>
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main()
{
    feather_restrict(FEATHER_RIGHTS_ALL & ~FEATHER_RIGHT_NET_CLIENT);
    const int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(80);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(descriptor, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
        printf("connect: %s\n", strerror(errno));
    close(descriptor);
    return 0;
}
```

> **Note** No Swift version of `restrict` has been written: `featheros/security.h` is not a module of `FeatherLibC`. It is reachable only through `spawn.h`, and the call was not tried from Swift.

The output:

```text
connect: Operation not permitted
```

`posix_spawnattr_setrights_np(&attributes, mask)` gives one child a subset of your rights at spawn time (`EPERM` for a right you lack), `posix_spawnattr_setview_np` a list of paths, and `feather_credentials(&c)` fills a `struct feather_credentials` with your ids, rights and flags. A child's rights never exceed its parent's. A set-user-id program is the one way to more, and it needs the Elevate right.

## Typical errors

- `EPERM` from `connect` or `sendto`: no NetClient. From `bind` or `listen`: no NetServer. From a local-socket `bind` or `connect`: no Ipc, or a reserved `feather-` name.
- `EPERM` from `posix_spawn` with a page limit: neither Identity nor Pages.
- `EPERM` from `posix_spawn` with `setrights_np`: the mask names a right you do not hold.
- `ENOENT` or `EACCES` for a file that exists: a confined app's view does not list it. Ask through a file dialog.
- `/proc/PID/status` does not list `Rights:`: the process is gone or you may not read it (a process belongs to its owner).
