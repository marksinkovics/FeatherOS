# D7 spike: TLS, an HTTP(S) client and SSH

Design and risk spike (2026-12-23), host side only: no kernel, libc or QEMU change. Host experiment: `tools/tls/tls_compile_check.sh <arch> bearssl|mbedtls` (all library sources at `-O2 -ffunction-sections`, SDK GCC, our libc headers, no host headers); config `tools/tls/mbedtls_featheros_config.h`. Pins in `deps/` (gitignored): see "Pins".

## 1. What the device has today

| Area | State | Gap for TLS/SSH |
|---|---|---|
| TCP | Full state machine, IPv4 and IPv6, 64 KiB windows, non-blocking `connect`, `accept4`, `poll`, `shutdown`, `SO_ERROR`, `SO_RCVTIMEO`, `SOCK_NONBLOCK` | no `SO_SNDTIMEO`, `SO_RCVBUF/SNDBUF`, `SO_LINGER`, `SO_BROADCAST`; `MSG_PEEK`, `MSG_WAITALL` rejected (receive flags: `MSG_DONTWAIT` only); `recv` returns at most 1480 bytes per call; `netinet/tcp.h` missing (`TCP_NODELAY` has no Nagle, so a no-op to add); no keep-alive |
| Wait on fds | `poll` | `select` / `pselect` not provided (`sys/select.h` is empty): Dropbear uses `select`; a libc wrapper over `poll` is small |
| DNS | `getaddrinfo`/`getnameinfo` in `src/libc/netdb.cpp` (UDP, A+AAAA, `/etc/hosts`, `resolv.conf`) | no TCP fallback, no EDNS (512-byte answers), no search domains, no `gethostbyname` (ports that call it need a wrapper) |
| DHCP, IPv6 | `dhcp` program with lease renewal, neighbor discovery, ICMPv6 | none |
| Programs | `ping`, `host`, `net`, `dhcp`, `ntp`, `nc`, `fetch` (http only, `src/user/fetch.cpp` + `http_download.cpp`, redirects, chunked), `speedtest`, `httpd`, `echod` | `fetch` has no TLS, no POST/HEAD/headers, no gzip; `Download()` is bound to a plain socket (`tcp_client.h` `Connect`) |
| Wall clock | CMOS RTC / PL031, 1 s, then timer ticks (`CLOCK_REALTIME` 10 ms); `clock_settime` for any process; `ntp` program (SNTP, steps the clock) | nothing sets the clock at boot or on a lease; `ntp` is manual. RTC is assumed UTC (a laptop shared with Windows keeps local time: unverified). Any process may set the clock: TLS expiry checks trust it |
| Entropy | `/dev/random` only (no `/dev/urandom`, no `getrandom`, no `getentropy`); `arc4random_buf` reads it | **blocker.** `src/kernel/random.cpp` is a splitmix64 generator whose state starts at 0 and is stirred with `rdtsc` and RDRAND/RNDR when present: its output reveals its state, so it is predictable, and it says so in its own comment. QEMU gives no RDRAND to the default `qemu64` CPU, and `cortex-a72` has no RNDR, so under QEMU the only input is the cycle counter. TCP initial sequence numbers use it too. No virtio-rng driver exists |
| Pty, termios | `posix_openpt`, `termios` raw mode, `TIOCGWINSZ` | none known for a client; a server needs `login_tty`/session handling (check later) |
| `fork` | `ENOSYS`; `posix_spawn` only | Dropbear and OpenSSH use `fork` (below) |
| Mozilla roots | none | section 3 |

Numbers: 570/571 (speedtest), 572/573 (probe) are the network cases; the harness (`tools/smoke/cases/network/`) already starts host DNS, echo, HTTP, NTP and relay servers and forwards host ports with `hostfwd`.

## 2. TLS library

Measured: every source file of both libraries compiles with `x86_64-elf-gcc` and `aarch64-elf-gcc` against our libc headers, with no error and no shim (`-w` hides warnings; `tools/tls/` log under `build/tls-spike/`).

| | BearSSL (`deps/bearssl`) | mbedTLS 3.6.8 LTS (`deps/mbedtls`) |
|---|---|---|
| Licence | MIT | Apache-2.0 OR GPL-2.0-or-later (take Apache) |
| Files compiled | 294 of 294 | 109 of 109 (default config minus files, net, threading, timing, AES-NI, platform entropy) |
| All objects, text (x86-64 / AArch64) | 358 KB / 258 KB | 767 KB / 648 KB |
| Client linked with `--gc-sections` (text+data, x86-64 / AArch64) | 135 KB / 93 KB (`br_ssl_client_init_full`, all suites) | 548 KB / 470 KB (default config, TLS 1.2+1.3, all curves). A trimmed config (no legacy suites, curves, DTLS, server) should halve it: not measured |
| libc symbols needed | `memcmp memcpy memmove memset strlen` only | the same plus `calloc free printf snprintf vsnprintf strchr strstr strcmp strncmp strncpy inet_pton rand time __udivti3` (all exist in our libc; `__udivti3` is in `compiler_runtime.cpp`; `rand` is only a self-test path); `MBEDTLS_PLATFORM_MS_TIME_ALT` needs one function from us |
| TLS versions | 1.0-1.2; **no TLS 1.3**, none planned | 1.2 and 1.3 |
| Memory | engine buffers `BR_SSL_BUFSIZE_BIDI` about 33 KB, contexts a few KB; trust anchors are small | two 16 KiB record buffers (shrinkable with max fragment length), handshake heap about 60 KB; parsing about 140 roots as X.509 costs several hundred KB of heap (estimate: parse once into a cache, or match by issuer first) |
| Entropy | caller fills a seed; the PRNG reseeds from the caller | `mbedtls_entropy_add_source` with our `/dev/urandom`; `MBEDTLS_NO_PLATFORM_ENTROPY` |
| Time | `br_x509_minimal_set_time(days, seconds)`: the caller passes it | `MBEDTLS_HAVE_TIME_DATE` needs `gmtime_r`; my config left it off, so a final config must keep it on or the expiry check is skipped (a finding: do not copy the spike config) |
| Constant-time, audits | designed for it, one author, last release 0.6 (2018), master moves slowly | large team, regular security releases, 3.6 is an LTS (supported to about March 2027; 4.x is the current line and splits out TF-PSA-Crypto) |
| Fit for libcurl | **no**: curl removed its BearSSL backend in 8.15.0 (`docs/DEPRECATE.md`) | yes: `lib/vtls/mbedtls.c` is a supported backend |
| Fit for git | `git-remote-http` links libcurl | via libcurl |

wolfSSL: GPL-3.0 or commercial: out. Writing our own: rejected (constant-time and parsing bugs, no benefit).

Speed: user programs build at `-O0 -g` by default (`BUILD_TYPE`); the TLS library must be built `-O2` like `tools/zlib/build_zlib.sh` does, or a handshake in QEMU TCG takes seconds. Handshake time is not measured.

**Recommendation: mbedTLS 3.6 LTS**, built `-O2` with a trimmed config as a static `libmbedtls.a`/`libmbedx509.a`/`libmbedcrypto.a` in the SDK (like `libz.a`). Reasons: TLS 1.3 (some hosts will drop 1.2), it is the only one libcurl can use, so one library serves `fetch`, a later libcurl, and (if wanted) Dropbear's crypto stays separate. BearSSL is 4 times smaller and fine for a `fetch`-only world; pick it only if the owner rules out libcurl and TLS 1.3 forever (decision 2).

## 3. Trust roots

- Mozilla bundle as curl publishes it (`https://curl.se/ca/cacert.pem`, MPL-2.0 data): 189,475 bytes, 113 certificates, 109 KB gzipped, dated 2026-12-03; `deps/cacert.pem` sha256 `e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12`, which matches the sha256 curl.se publishes.
- Ship it as `/system/etc/ssl/cert.pem` in the initramfs or system disk (the same place as `/etc/hosts`); the build copies the pinned file and checks the hash. Update: a script `tools/tls/update_ca.sh` fetches, shows the diff in the certificate list and the new hash; the owner commits the pin. A release carries the bundle current at its build: about monthly drift, so a device image older than a year will reject renewed roots. An on-device refresh would have to be verified against something already trusted (itself): leave out.
- Verification: mbedTLS `mbedtls_x509_crt_parse` of the file once per process (cost above), or on demand by issuer; hostname through `mbedtls_ssl_set_hostname`; fail closed: no file, no connection (an `-k`/`--insecure` flag exists, loud). Clock gate: refuse (or warn with `-k`) when the clock is before the build date of the program, since an unset RTC would otherwise fail every certificate with a confusing error.
- The bundle does not carry Mozilla's distrust-after dates; curl's one does not either. Accept.
- Pinning alternative: pin the SPKI sha256 of the host's leaf or issuer for a short list (github.com, codeload, our own mirror) in `/system/etc/ssl/pins`. It breaks at every certificate rotation unless the issuer is pinned; use only as a bootstrap or for a private server. Not recommended as the primary path.

## 4. HTTP(S) client and git over https

`fetch` grows (same program name, `src/user/fetch.cpp`; extend `http_download.cpp`, add `src/user/tls_stream.cpp/.h` over a `Stream` interface with a plain and a TLS implementation, and `http_message` for POST/headers):

- GET, POST (`-d`, `-d @file`), HEAD (`-I`), `-H`, `-o`, `-L` (kept: 5 redirects, cross-scheme https to http refused), chunked and content-length (exist), `Content-Encoding: gzip` through `libz.a` (send `Accept-Encoding: gzip` only when `-z`/`--compressed`; the git and sources downloads are already compressed archives), progress to stderr (`speedtest` has the rate code), `--cacert`, `-k`, no proxy. HTTP/1.1 only, `Connection: close`, no HTTP/2, no cookies. A tool named `curl` would be a subset shim; call it `fetch` (decision 5).
- Size: about 600 lines plus the TLS glue, M.

Git over https (D4's git is built with `NO_CURL`):

| Option | Size | Notes |
|---|---|---|
| libcurl with mbedTLS (curl 8.19.0 `lib/` is about 100k lines in 180 files; one would build a minimal config: http/https only, no ldap/ftp/ssh/ipv6 optional) | L; plus git's `http.c`, `remote-curl.c` and `git-remote-http` | curl needs `select`/`poll`, `getaddrinfo`, `socketpair`-free paths; threaded resolver off. Largest and best-tested |
| Own smart-HTTP helper (`git-remote-https` that speaks `info/refs?service=` and `git-upload-pack`/`git-receive-pack` POSTs over `fetch`'s code, driving `git fetch-pack`/`send-pack` through the stdio remote-helper protocol) | M-L | Protocol v2 only, no auth except a token header (`http.extraHeader`), no redirects beyond 3xx on info/refs; fragile at edges |
| SSH only first | S once the ssh client exists (section 5) | GitHub, GitLab and most hosts accept ssh keys for clone, fetch and push; no TLS needed. **Recommended first** |

Recommendation: ssh first, then libcurl (mbedTLS backend) once `fetch` over https is stable. An own helper is the fallback if libcurl's size or porting cost is bad.

## 5. SSH

Superseded by `d7-ssh.md` (measured comparison, S0 spike, staged plan).

| | Dropbear 2026.95 (`deps/dropbear`) | OpenSSH `ssh` | libssh2 |
|---|---|---|---|
| Licence | MIT-style (libtomcrypt/libtommath public domain or Unlicense) | BSD, needs a crypto library (OpenSSL/LibreSSL) | BSD, needs mbedTLS or similar |
| Size | `src/` 88 files, 32,868 lines; `libtomcrypt` 8.4 MB and `libtommath` 0.9 MB in the tree, built partly; a client-only build of this kind is usually a few hundred KB (not measured) | bigger; heavy `fork`/`ssh-agent`/multiplexing code | a library: needs a `ssh` binary on top for `GIT_SSH` |
| Keys | ed25519, ecdsa, rsa; curve25519-sha256; chacha20-poly1305 and AES | all | all |
| `fork` | client: `dbutil.c spawn_command` (`ProxyCommand`, `-J`), `cli-authpasswd.c` (askpass helper), `scp.c` (child ssh); replace with `posix_spawn` or drop the features | many | none |
| Needs | `select` (add the libc wrapper), termios raw, `TIOCGWINSZ`, `SIGWINCH`, `getaddrinfo`, `/dev/urandom` (not yet), `getpwuid` | similar | sockets only |

Dropbear's own `config.h` is from `./configure`: a hand-written one for our libc is needed; the spike did not compile it (open risk). Not measured. Known: `dbclient` reads `~/.ssh/known_hosts` (its own format, asks on first contact and needs a tty), `-i` for a key, no agent (acceptable), `dropbearkey` makes keys, `dbclient` is `scp`'s transport (`scp` itself is in-tree).

`git` over ssh: set `GIT_SSH=dbclient` or `core.sshCommand`; git passes `-o SendEnv=GIT_PROTOCOL` for protocol v2 to a program it believes is OpenSSH, which `dbclient` may reject: use `-c protocol.version=0` or `ssh.variant` and check in the ssh stage (unverified).

Server later (`dropbear`): the attack surface is a network login: password auth off, keys only, a root-equivalent user model (check `docs/` for the account database), needs `fork` (a per-connection `posix_spawn` of itself instead), pty allocation with a controlling terminal (`login_tty` semantic, `setsid`), `utmp`/`wtmp` off, privilege separation off (no unprivileged uid yet), host key generation at first boot needing real entropy. Decide after the client works; it ships off by default.

## 6. Stages, sizes, tests

Matrix numbers: 850-869 is mostly taken already (850, 852, 854 power; 860-870 screens, wm and panic cases). Free there: 851, 853, 855-859. Recommendation: use **580-589** (verify free at schedule time; the network cases are 570-573), as `NETWORK_TEST=ON NETWORK_PART=<part>`.

| Stage | Content | Size | Cases |
|---|---|---|---|
| T1 | Entropy: virtio-rng driver (`virtio-rng-pci` on x86-64, `virtio-rng-device` on aarch64; the T480 has RDRAND), a real CSPRNG in `random.cpp` (ChaCha20 reseeded from the pool, blocks until seeded), `/dev/urandom`, `getrandom`, `getentropy`; TCP ISN and `arc4random` use it. Hardware needs a review: this is a security change | M, risky | 580/581 unit + QEMU: reads differ and have no repeats; reads block until seeded |
| T2 | Sockets and libc gaps: `select`/`pselect` over `poll`, `SO_SNDTIMEO`, `SO_RCVBUF`, `TCP_NODELAY`/`netinet/tcp.h`, `MSG_PEEK`, `MSG_WAITALL`, `gethostbyname` wrapper; boot clock sync (run `ntp` after DHCP, or `dhcp` option 42); a clock-validity gate | M | 582/583 |
| T3 | Port mbedTLS (`tools/tls/build_mbedtls.sh`, `./build.sh mbedtls` into the SDK as `libz.a` is built), `tlstest` program: SHA-256/AES-GCM/ChaCha vectors, X25519/P-256, parse the bundle, a TLS 1.3 and a 1.2 loopback handshake | M | 584/585 (`TLS_TEST=ON`) |
| T4 | `fetch` over https: `Stream` abstraction, POST/HEAD/headers, gzip, `--cacert`. Test: harness starts a host `https` server (Python `ssl`) with a CA the harness generates per run, reached through `hostfwd`/slirp 10.0.2.2; cases: good chain, wrong host, expired, untrusted root, clock before build date, `-k` | M | 586/587 |
| T5 | Dropbear `dbclient` (and `dropbearkey`, `scp`) with a hand-made config; test against a host `sshd`/Dropbear on a high port (`sshd -D -p` with a generated host and user key, or Python `asyncssh` if no sshd): command run, exit status, pty shell, wrong host key refused, ed25519 key | M-L | 588/589 |
| T6 | git over ssh from the T5 client against a host-side bare repo; then git over https via libcurl (own matrix range, say 590-593) | M, then L | later block |

All tests use host servers over QEMU user networking; nothing needs the internet. One online smoke by hand (github.com over ssh and https) belongs to the owner's checklist, not the matrix.

## Risks

1. Entropy and clock are the real blockers, not the library (T1, T2): without them TLS gives a false sense of security.
2. A user could set the clock back (`clock_settime` for any process): certificate expiry then does not protect against a rogue local process; fine on a single-user system, wrong once a server exists.
3. mbedTLS trimmed config and heap use at parse of all roots are estimates; measure in T3.
4. mbedTLS 3.6 LTS ends about March 2027: a 4.x move (PSA, new config split) is then a second port.
5. Dropbear's configure assumptions (`fork`, `utmp`, `openpty`, `select`) are unverified; the first compile pass may expose more libc gaps.
6. Debug builds (`-O0`) of crypto are slow; build the libraries `-O2`.
7. Mozilla's roots age: a device without an update path stops trusting renewed hosts.
8. Both architectures get the same matrix cases; QEMU slirp's DNS and port forwarding is the only network seen so far, real-network behaviour (MTU, IPv6-only, captive portals) is not tested.

## Pins

| What | Pin |
|---|---|
| BearSSL | master `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f` (2026-04-06), shallow clone, no tags exist; comparison only |
| mbedTLS | tag v3.6.8, commit `82e69999f91126589a28b70dd75b69fbcabe2711` (submodule `framework` `ced31491c5ec907a6be533512f19dc1779230ac1`, tests only) |
| Dropbear | tag DROPBEAR_2026.95, commit `c83774d6d8271172def0d430af521b4605133e0d` |
| cacert.pem | sha256 `e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12` (2026-12-03 bundle) |
| curl (read only, not in `deps/`) | tag curl-8_19_0, commit `8c908d2d0a6d32abdedda2c52e90bd56ec76c24d` |

## Decisions for the owner

1. TLS entropy first: approve T1 (virtio-rng driver plus a real CSPRNG, `/dev/urandom`, `getrandom`) before any TLS code. Recommendation: yes; it also hardens TCP sequence numbers.
2. Library: mbedTLS 3.6 LTS (recommended) or BearSSL (4x smaller, no TLS 1.3, no libcurl).
3. Git remotes: ssh first, libcurl-with-mbedTLS later (recommended), or an own smart-HTTP helper.
4. SSH client: Dropbear `dbclient` (recommended); server deferred, off by default, keys only.
5. Name and scope of the https client: extend `fetch` (recommended) and not ship a `curl` clone.
6. Clock: sync at boot with `ntp` after DHCP (recommended), and refuse certificates when the clock is before the build date; restrict `clock_settime` to the Identity right? (recommended once a server exists, not before).
7. CA bundle: ship the pinned Mozilla bundle in the image, updated by a release build script (recommended), no pinning of single hosts.
8. Matrix numbers: use 580-589 for D7 instead of the 850-869 range, which is mostly taken (free there: 851, 853, 855-859).

## Stage 1 result

Matrix 580 (x86-64) and 581 (aarch64), `NETWORK_TEST=ON NETWORK_PART=entropy`: `entropytest` (getrandom, `/dev/urandom`, `/dev/random`, `arc4random`, monobit and byte-distribution checks, `/proc/entropy` sources, two boots differ) and `socktest` (`select`, `MSG_PEEK`, `TCP_NODELAY`, `SO_SNDTIMEO`, `SO_ERROR`, `getsockname`, `shutdown`, `getpeername`). Numbers 582-589 are free.

- Entropy: ChaCha20 CSPRNG, BLAKE2s pool, virtio-rng, never blocking; see `docs/development/kernel.md`.
- Clock: `clock_settime` was already gated by `RightTime` (the "any process" note above is outdated); the existing `ntp` program and the harness NTP server cover SNTP, so no `sntp` program was added. `/proc/clock` added; the x86-64 RTC is read as UTC.
- Sockets: `select`, `pselect`, `MSG_WAITALL`, `SO_SNDTIMEO` (accepted), `<netinet/tcp.h>` added; `MSG_PEEK` is still missing in the kernel (stage 2).

## Stage 2 as built (T3 and T4 in one)

- mbedTLS v3.6.8 (commit pinned in `build.sh`, unpatched, shallow clone into `deps/mbedtls`) is compiled by `src/user/CMakeLists.txt` as `featheros_mbedtls` at `-O2` with the config `tools/tls/mbedtls_featheros_config.h`, now a real client-only config (no server, DTLS, tickets, legacy ciphers, RSA/PSK key exchanges or small curves; `HAVE_TIME_DATE` stays on; entropy through `mbedtls_hardware_poll` over `getrandom`, time through `mbedtls_ms_time`). All objects 504 KB against 767 KB for the default config. No separate `tools/tls/build_mbedtls.sh` or `tlstest` program: the library links into `featheros_user_support`, so only programs that call `Http::Download` carry it (`fetch`, `speedtest`: about 680 KB stripped each, from about 200 KB).
- CA bundle: `deps/cacert.pem` fetched by `build.sh`, sha256 `CACERT_SHA256` checked, copied to `/system/etc/ssl/cert.pem` in the initramfs. `tools/tls/update_ca.sh` was not written.
- Library: `src/user/tls/tls_client.{h,cpp}` (`Tls::Session`: handshake with SNI, verification against the bundle parsed in full at each connection, hostname check by mbedTLS, clock gate `ClockIsPlausible` at 2026-01-01), `tls_unavailable.cpp` when `deps/mbedtls` is missing. `Http::Download` takes `Tls::Settings`; `fetch` gained `-k` and `--cacert`; `ParseUrl` accepts `https` (`Url::secure`, port 443); a redirect from https to http fails.
- Not done from section 4: POST, HEAD, `-H`, gzip. Matrix 590/591 (`NETWORK_PART=tls`, `tools/smoke/cases/tls.py`, `tools/smoke/hosts/tls.py`) cover TLS 1.3 and 1.2, a 200000-byte body, an unknown root (the system bundle and a rogue CA), a wrong host name, a downgrade redirect, a missing bundle and `-k`. Not tested: an expired certificate, a clock before the build date in QEMU (unit test only).
