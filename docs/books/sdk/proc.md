title: Processes and pipes
lede: A program starts another with posix_spawn, reads its output through a pipe and collects its exit status with waitpid.
chips: posix_spawn, pipe, waitpid, setpagelimit_np

There is no `fork` and no `exec`: both fail with `ENOSYS`. A process starts another with `posix_spawn` or `posix_spawnp`, which return 0 or an `errno` value (they do not set `errno`). `system` and `popen` exist and run `sh -c`. Swift programs get the same calls through `import FeatherLibC`.

## Run a command and read its output

The parent makes a pipe, asks `posix_spawn` to connect the write end to the child's standard output, and reads until the end of the stream.

```swift file=capture/main.swift
import FeatherLibC

var ends: [Int32] = [0, 0]
guard pipe(&ends) == 0 else {
    perror("pipe")
    exit(1)
}
var actions = posix_spawn_file_actions_t()
posix_spawn_file_actions_init(&actions)
posix_spawn_file_actions_adddup2(&actions, ends[1], 1)
posix_spawn_file_actions_addclose(&actions, ends[0])
posix_spawn_file_actions_addclose(&actions, ends[1])

var arguments: [UnsafeMutablePointer<CChar>?] = [strdup("echo"), strdup("hello"), strdup("pipe"), nil]
var child: pid_t = 0
let error = posix_spawnp(&child, "echo", &actions, nil, &arguments, environ)
posix_spawn_file_actions_destroy(&actions)
close(ends[1])
guard error == 0 else {
    fputs("cannot start echo: \(String(cString: strerror(error)))\n", stderr)
    exit(1)
}

var buffer = [UInt8](repeating: 0, count: 256)
var output = [UInt8]()
while true {
    let count = read(ends[0], &buffer, buffer.count)
    if count <= 0 { break }
    output += buffer[0..<count]
}
close(ends[0])

var status: Int32 = 0
waitpid(child, &status, 0)
let code = (status >> 8) & 0xFF
print("child \(child) exited with \(code), \(output.count) bytes: \(String(decoding: output, as: UTF8.self))", terminator: "")
```

```cpp file=capture/main.cpp
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

int main()
{
    int ends[2];
    if (pipe(ends) != 0)
    {
        perror("pipe");
        return 1;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);

    char* const arguments[] = {const_cast<char*>("echo"), const_cast<char*>("hello"),
                               const_cast<char*>("pipe"), nullptr};
    pid_t child = 0;
    const int error = posix_spawnp(&child, "echo", &actions, nullptr, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error != 0)
    {
        fprintf(stderr, "cannot start echo: %s\n", strerror(error));
        return 1;
    }

    std::string output;
    char buffer[256];
    ssize_t count;
    while ((count = read(ends[0], buffer, sizeof buffer)) > 0)
        output.append(buffer, static_cast<size_t>(count));
    close(ends[0]);

    int status = 0;
    waitpid(child, &status, 0);
    printf("child %d exited with %d, %zu bytes: %s", static_cast<int>(child),
           WIFEXITED(status) ? WEXITSTATUS(status) : -1, output.size(), output.c_str());
    return 0;
}
```

```text
child 12 exited with 0, 11 bytes: hello pipe
```

The process number differs from run to run. Close the write end in the parent before you read, or the read never sees the end of the stream. For a command you only need the text of, `popen("ls /opt", "r")` does the same in one call (`pclose` returns the wait status; at most 32 streams are open at once).

> **Note** Swift cannot use the `WIFEXITED` family: they are function-like macros. Take the exit code from `(status >> 8) & 0xFF`; a process ended by a signal has the signal number in the low 7 bits.

## Rules of posix_spawn

- **Path:** a name without a `/` is looked up in `/system`; `posix_spawnp` searches `PATH` (`/bin:/sbin:/system` when it is unset). `argv[0]` is replaced by the path or the program's name.
- **Descriptors:** the child inherits every descriptor that is not close-on-exec. File actions (`adddup2`, `addopen`, `addclose`, at most 8) run in order, in the caller around the spawn; spawn with file actions from one thread at a time.
- **Scripts:** a file that starts with `#!interpreter` is run by its interpreter. A file that is not a program fails with `ENOEXEC`.
- **Console:** unless you say otherwise, the child takes the console until it exits, and Ctrl+C goes to it. `POSIX_SPAWN_BACKGROUND` with `POSIX_SPAWN_SETPGROUP` starts a background job; `POSIX_SPAWN_SETSID` starts a session.
- **Environment:** pass `environ` to give the child your environment. All together, the arguments and the environment are at most 16 KiB and 128 words; more fails with `E2BIG`. See [Arguments, environment, exit codes](topic:args).
- **Children:** at most 16 live or not-yet-waited children (`RLIMIT_NPROC`); a process with the Identity right may raise it to 128. Wait for every child, or it stays a zombie and counts.

## Wait for a child

`waitpid(pid, &status, options)` uses the Linux encoding (`WIFEXITED`, `WEXITSTATUS`, `WIFSIGNALED`, `WTERMSIG`, `WIFSTOPPED`). `WNOHANG` returns at once, `WUNTRACED` also reports a stopped child. A pid of -1 waits for any child that `posix_spawn` started, polling every 10 ms. A CPU exception such as a bad pointer ends the child with signal 11. `kill(pid, SIGTERM)` works on your own children; a signal to any other process needs the Signal right.

## Give a child more memory

A process has 16384 pages (64 MiB) unless its parent asks for more. The parent sets the limit for one child; the child's own children get the default again.

```swift file=bigchild/main.swift
import FeatherLibC

var attributes = posix_spawnattr_t()
posix_spawnattr_init(&attributes)
posix_spawnattr_setpagelimit_np(&attributes, 65536)

var arguments: [UnsafeMutablePointer<CChar>?] = [strdup("/opt/dev/clang"), strdup("--version"), nil]
var child: pid_t = 0
let error = posix_spawn(&child, "/opt/dev/clang", nil, &attributes, &arguments, environ)
posix_spawnattr_destroy(&attributes)
if error != 0 {
    fputs("spawn failed: \(String(cString: strerror(error)))\n", stderr)
    exit(1)
}
var status: Int32 = 0
waitpid(child, &status, 0)
```

```cpp file=bigchild/main.cpp
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int main()
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setpagelimit_np(&attributes, 65536);

    char* const arguments[] = {const_cast<char*>("/opt/dev/clang"), const_cast<char*>("--version"),
                               nullptr};
    pid_t child = 0;
    const int error = posix_spawn(&child, "/opt/dev/clang", nullptr, &attributes, arguments, environ);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
        fprintf(stderr, "spawn failed: %s\n", strerror(error));
        return 1;
    }
    int status = 0;
    waitpid(child, &status, 0);
    return 0;
}
```

The limit is 4 KiB pages and at most 262144 (1 GiB; `EINVAL` above). Asking for more than 16384 needs the Identity right or the Pages right; without it `posix_spawn` returns `EPERM` and starts nothing. Only init, root and an app whose `.app` entry names `pages` (Code) hold the Pages right; a console or desktop session does not. Who holds what is in [Rights and sandboxing](topic:rights). The tools in `/opt/dev` already do this for you, which is why a compile does not hit the default limit; see [Memory, page limits, files](topic:limits). From the shell, `withpages N command` runs one command under a limit.

## Other FeatherOS attributes

`posix_spawnattr_setdirectory_np` gives the child a working directory, `posix_spawnattr_setdescriptors_np(attr, 3)` passes only the standard descriptors, `posix_spawnattr_setrights_np` gives the child a subset of your rights (`EPERM` for one you lack), `posix_spawnattr_setcredentials_np` another user (needs the Identity right) and `posix_spawnattr_setview_np` a list of paths it may name. Rights and views are described in [Rights and sandboxing](topic:rights).

## Typical errors

- `ENOENT` from `posix_spawn`: no such program. A bare name is looked up in `/system`, not the current directory; write `./tool`.
- `ENOEXEC`: the file is not an executable of this system (a host binary, a text file without `#!`).
- `ECHILD` from `waitpid`: the process is not your child, or you waited for it already.
- `EAGAIN` from `posix_spawn`: the child cap (16) is full of live or not-yet-waited children.
- `E2BIG`: arguments plus environment over the limits.
- A child that waits for input: Code's Run gives your program `/dev/null` as standard input; a child started from it gets what you connect.
- `fork`: `ENOSYS`. Replace it with `posix_spawn`.

> **Warning** `exec*` fails with `ENOSYS` as well, so a program cannot replace itself. Spawn the other program, wait, and return its status.
