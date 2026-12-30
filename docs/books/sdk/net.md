title: Sockets and HTTP
lede: BSD sockets over IPv4 and IPv6, DNS through getaddrinfo, and fetch for HTTP and HTTPS.
chips: socket, getaddrinfo, connect, poll, fetch

Sockets are descriptors: `read`, `write`, `close`, `poll` and inheritance work on them. TCP, UDP, `AF_UNIX` stream sockets and unprivileged ping sockets exist. Swift programs use the same functions through `import FeatherLibC`.

## A TCP client

This program resolves a host name, connects to port 80, sends a request and prints the reply.

```swift file=webget/main.swift
import FeatherLibC

guard CommandLine.arguments.count > 1 else {
    fputs("usage: webget HOST\n", stderr)
    exit(2)
}
let host = CommandLine.arguments[1]

var hints = addrinfo()
hints.ai_socktype = SOCK_STREAM
var found: UnsafeMutablePointer<addrinfo>? = nil
let lookup = getaddrinfo(host, "80", &hints, &found)
guard lookup == 0, var entry = found else {
    fputs("\(host): \(String(cString: gai_strerror(lookup)))\n", stderr)
    exit(1)
}

var descriptor: Int32 = -1
while true {
    descriptor = socket(entry.pointee.ai_family, entry.pointee.ai_socktype, entry.pointee.ai_protocol)
    if descriptor >= 0 && connect(descriptor, entry.pointee.ai_addr, entry.pointee.ai_addrlen) == 0 {
        break
    }
    if descriptor >= 0 { close(descriptor) }
    descriptor = -1
    guard let next = entry.pointee.ai_next else { break }
    entry = next
}
freeaddrinfo(found)
guard descriptor >= 0 else {
    perror(host)
    exit(1)
}

let request = "GET / HTTP/1.0\r\nHost: \(host)\r\nConnection: close\r\n\r\n"
_ = request.withCString { send(descriptor, $0, strlen($0), Int32(MSG_NOSIGNAL)) }
var buffer = [CChar](repeating: 0, count: 1024)
while true {
    let count = read(descriptor, &buffer, buffer.count - 1)
    if count <= 0 { break }
    buffer[count] = 0
    fputs(buffer, stdout)
}
close(descriptor)
```

```cpp file=webget/main.cpp
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fputs("usage: webget HOST\n", stderr);
        return 2;
    }
    const std::string host = argv[1];

    addrinfo hints = {};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    const int lookup = getaddrinfo(host.c_str(), "80", &hints, &found);
    if (lookup != 0)
    {
        fprintf(stderr, "%s: %s\n", host.c_str(), gai_strerror(lookup));
        return 1;
    }

    int descriptor = -1;
    for (const addrinfo* entry = found; entry != nullptr; entry = entry->ai_next)
    {
        descriptor = socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
        if (descriptor >= 0 && connect(descriptor, entry->ai_addr, entry->ai_addrlen) == 0)
            break;
        if (descriptor >= 0)
            close(descriptor);
        descriptor = -1;
    }
    freeaddrinfo(found);
    if (descriptor < 0)
    {
        perror(host.c_str());
        return 1;
    }

    const std::string request =
        "GET / HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
    send(descriptor, request.data(), request.size(), MSG_NOSIGNAL);
    char buffer[1024];
    ssize_t count;
    while ((count = read(descriptor, buffer, sizeof buffer)) > 0)
        fwrite(buffer, 1, static_cast<size_t>(count), stdout);
    close(descriptor);
    return 0;
}
```

Run it as `webget example.com`. The output is the status line, the headers and the page.

## What to know

- **Rights:** `connect` and `sendto` on IP sockets need the NetClient right; `bind` to a port of your choosing and `listen` need NetServer. An app's `.app` entry names the rights it gets ([Rights and sandboxing](topic:rights)). A refused call fails with `EPERM`.
- **Blocking:** `connect` waits until the connection opens or fails (`ECONNREFUSED`, `ETIMEDOUT` after about a minute, `ENETUNREACH`); Ctrl+C ends it with `EINTR`. Non-blocking sockets (`SOCK_NONBLOCK`, `O_NONBLOCK`, `MSG_DONTWAIT`) give `EAGAIN`, and `connect` gives `EINPROGRESS`; `poll` reports `POLLOUT` when it is done and `getsockopt(SO_ERROR)` tells whether it worked.
- **Sizes:** one `read` or `recv` on TCP returns at most 1480 bytes; loop until it returns 0. A UDP socket queues 8 datagrams of at most 1480 bytes. `listen` keeps at most 16 pending connections.
- **Wait for several sockets:** `poll` (at most as many descriptors as `RLIMIT_NOFILE`, 256 by default) or `select` below 64. There is no `epoll`.
- **Timeouts:** `SO_RCVTIMEO` works; `SO_SNDTIMEO`, `SO_KEEPALIVE`, `SO_REUSEADDR` and `TCP_NODELAY` are accepted and do nothing (ports are always reusable).
- **Closed peers:** a write to a closed connection raises `SIGPIPE`, unless you pass `MSG_NOSIGNAL` to `send`. Then it fails with `EPIPE`.
- **Names:** `getaddrinfo` reads `/etc/hosts`, answers `localhost`, then asks the name servers over UDP (2 seconds a try, TCP for a truncated answer) for A and AAAA records. `/etc/resolv.conf` can name up to three servers; DHCP sets the defaults. There are no service names (`"http"` is `EAI_SERVICE`; write `"80"`), no search domains and no `gethostbyname`.
- **IPv6:** an `AF_INET6` socket is IPv6-only. Loop over the `getaddrinfo` result, as the example does, and it works with both.
- **Local sockets:** `AF_UNIX` is stream-only and names are abstract (first byte 0, no files); binding or connecting a name needs the Ipc right.

## A server in a few lines

`socket`, `bind` (to `INADDR_ANY` and a port, with `htons`), `listen(fd, 16)` and `accept` work as on Linux. `accept4` takes `SOCK_CLOEXEC` and `SOCK_NONBLOCK`. The shell's `nc -l` and `httpd` are built this way; their sources are `src/user/nc.cpp` and `src/user/httpd.cpp` in the FeatherOS repository.

## HTTP and HTTPS

There is no HTTP or TLS library in the SDK: the HTTP client lives inside the system programs. The program `fetch` is the client for scripts and apps:

```shell
fetch https://example.com/ -o page.html
fetch -4 http://example.com/
```

It speaks HTTP/1.1, follows up to 5 redirects (never from HTTPS to HTTP), fails on a status outside 2xx, and writes the body to standard output or to `-o FILE`. An HTTPS certificate must chain to a root in `/system/etc/ssl/cert.pem` (or the file `--cacert` names), match the host and be valid on the clock's date; `-k` accepts anything. To use it from a program, spawn it and read its output through a pipe as in [Processes and pipes](topic:proc), then check the exit status. To speak plain HTTP yourself, send a request over a socket as above; HTTPS from your own code needs a TLS library of your own.

## Typical errors

- `EAI_NONAME` from `getaddrinfo`: the name does not exist, or it is all digits and dots but not an address.
- `EAI_AGAIN`: no name server answered. Check `net` (it prints the settings) and `ping`.
- `ECONNREFUSED`: nothing listens on that port. `ETIMEDOUT`: the host did not answer.
- `EPERM` from `connect` or `bind`: the process lacks the NetClient or NetServer right.
- `EADDRINUSE` from `bind`: another socket of yours or a service holds the port.
- `EPIPE` or `SIGPIPE`: the peer closed; use `MSG_NOSIGNAL` and check the result.
- The first byte comes late: a plain `read` waits for data. Use `poll` with a timeout.
