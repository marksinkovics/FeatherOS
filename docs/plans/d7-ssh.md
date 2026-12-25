# D7 SSH: choosing an implementation

Research and design for `git clone/push ssh://` and `git@host:repo`, then an `ssh` command and maybe an sshd. Section 5 of `d7-network-tls-ssh.md` named Dropbear without measuring it; this file measures it and its rivals. Policy: third-party code is accepted when it is pinned in `deps/` (tarball and sha256) with patches in `tools/` (precedent: mbedTLS, LLVM, Ninja, CMake, make).

## 1. Recommendation

**Dropbear 2026.95, client first (`dbclient` installed as `/opt/bin/ssh`, `dropbearkey` beside it), its bundled libtomcrypt and libtommath as crypto.** Reasons: it already builds with an unpatched tree and a hand-made `config.h` on both architectures (S0 spike below, 448 KB and 440 KB stripped); it is the only candidate that is a complete `ssh` command line (git runs a subprocess, so a library would need a client written on top); one source tree gives client, keygen and, later, a server; the licence is MIT-style with public-domain math.

- Pinned: `dropbear-2026.95.tar.bz2`, sha256 `931b8ed5e8f5493951af656bf0e52164e7cc49a073f8942fabb580472680ad36`, 2,388,379 bytes, from `https://matt.ucc.asn.au/dropbear/releases/`. The release has a detached `.asc` signature; it was not checked (no key in the repo).
- Not reusing mbedTLS: Dropbear's crypto is its own bundled libtomcrypt (it has ed25519, curve25519, chacha20-poly1305, AES-CTR, RSA, ECDSA; mbedTLS 3.6 has no Ed25519, so any mbedTLS-based stack still needs a second library for ed25519 keys). Cost: about 400 KB of duplicated primitives, no shared code; acceptable.

## 2. Candidates

Sizes measured on 2026-12-25 from the tarballs in a scratch directory (C lines of the main source directory, not counting tests or bundled crypto).

| | Dropbear 2026.95 | libssh2 1.11.1 | libssh 0.11.1 | OpenSSH portable (V_10_0_P2) | wolfSSH | own client |
|---|---|---|---|---|---|---|
| Licence | MIT-style; libtomcrypt and libtommath public domain or Unlicense | BSD-3 | LGPL-2.1 | BSD/ISC mix | GPL-3 or paid | ours |
| Source | `src/` 32,868 lines, 88 files; bundled libtomcrypt 413 and libtommath 155 `.c` files; tarball 2.4 MB | `src/` 45,271 lines; tarball 1.1 MB | `src/` 67,773 lines; tarball 0.6 MB (xz) | 160 `.c` files, 118,957 lines, plus `openbsd-compat`; GitHub tag archive 1.9 MB | not fetched | 5-8k lines guessed, plus ed25519 |
| Binary | `dbclient` 448,288 B (x86-64), 440,168 B (AArch64), stripped, static PIE; `dropbearkey` 418,848 / 414,832 B | library only: a client program must be written | library only | `ssh` is typically 2 MB or more | library | about 200 KB |
| Crypto | own libtomcrypt (ed25519, x25519, ECDSA, RSA-SHA2, chacha20-poly1305, AES-CTR) | OpenSSL, wolfSSL, libgcrypt, mbedTLS, WinCNG; ed25519 host/user keys are not supported with the mbedTLS backend (unverified, from the 1.11 notes) | OpenSSL, libgcrypt, mbedTLS; own ed25519 (unverified) | OpenSSL or LibreSSL | wolfCrypt | mbedTLS plus ref10 ed25519 |
| Gives `ssh` for git | yes | no | no (`ssh` example only) | yes | no | would be written |
| Server | yes (`dropbear`, same tree) | no | yes, as a library | yes, too large, needs privsep, `fork` everywhere | yes | no |
| Effort | S0 done; client M | M for the library, M-L for a CLI | M plus CLI | L-XL (fork/exec model, ssh-agent, multiplexing, `sshd` privsep) | M, licence blocks | XL, security-sensitive |

Verdicts: libssh2 and libssh fit only if we wanted an in-process transport (a future `git-remote-ssh` helper like `git-remote-https`); git does not need that, and both leave the interactive `ssh` command to us. OpenSSH is too large and fork-bound. wolfSSH is GPL-3. A own client repeats what Dropbear already has, with ed25519 to write.

## 3. What git needs

- git runs the program named by `GIT_SSH`, `core.sshCommand` or `ssh` from `PATH` as a subprocess through its `start_command`, which our `git.patch` already maps to `posix_spawn`. It passes `[-p port] [-4|-6] [-o SendEnv=GIT_PROTOCOL] host "git-upload-pack 'path'"`; stdin and stdout are the pack stream.
- A binary named `ssh` is classified as the OpenSSH variant without a probe. Any other name triggers a `-G` probe that `dbclient` does not know, so git falls back to the `simple` variant (no `-p`): install it as `/opt/bin/ssh`, or set `ssh.variant=ssh`.
- `-o SendEnv=GIT_PROTOCOL` for protocol v2: `dbclient` warns "Ignoring unknown configuration option" (`cli-runopts.c`) and goes on; the server then falls back to protocol v1/v0 for that command unless it accepts the env. Check in S2; `-c protocol.version=0` is the fallback.
- Host keys: `dbclient` checks `~/.ssh/known_hosts`, and for an unknown host asks on `/dev/tty` (`_PATH_TTY`, `cli-kex.c`), which git's stdin pack stream cannot use. Pre-fill `known_hosts` (`ssh-keyscan` does not exist: add `-y` to the command, `GIT_SSH_COMMAND="ssh -y"` accepts and saves an unknown key, `-y -y` skips checks; use only for tests).
- Keys: `-i file` or `~/.ssh/id_ed25519` (set in `localoptions.h`; Dropbear's default is `id_dropbear`). Dropbear reads its own format and OpenSSH `BEGIN OPENSSH PRIVATE KEY` files (verify in S1); `dropbearconvert` converts. RSA signs with `rsa-sha2-256`; SHA-1 RSA is off, which GitHub and GitLab accept. No agent, no `ssh-add`: a key with a passphrase asks on `/dev/tty`.

## 4. Port status: S0 spike (built)

`./build.sh --arch <arch> dropbear` fetches and verifies the tarball into `deps/dropbear` (its own git repository, as `deps/make`), applies `tools/dropbear/dropbear.patch` (empty: the tree compiles unpatched) and runs `tools/dropbear/build_dropbear.sh`, which writes `build/<arch>/dbclient` and `build/<arch>/dropbearkey`. Nothing is on the stick or in the matrix.

Files: `tools/dropbear/config.h` (replaces `./configure`), `localoptions.h` (client only; no server, agent forwarding, ProxyCommand, askpass helper, post-quantum KEX, security keys; `DROPBEAR_REEXEC 0`), `compat/featheros_compat.h` (force-included) and `compat/netinet/ip.h`. The script compiles every file under `libtomcrypt/src` and `libtommath` (minus `sober128*`) into one archive and lets the linker drop what is unused.

Measured: `dbclient` text 422,991 B, data 12,968 B, bss 52,696 B (x86-64). Not run: the binaries were never started on the device.

### Gaps found by compiling and linking

The libc and kernel changes the build needed, each worked around in `compat/featheros_compat.h` or `config.h` for now:

| Gap | Where used | Workaround | Proper fix |
|---|---|---|---|
| `sys/types.h` does not give `fd_set`, `FD_ZERO`, `FD_ISSET` (`sys/select.h`) | `dbutil.h`, `netio`, `channel.h`, `listener` | force-include `sys/select.h` | include it from `sys/types.h` as glibc does |
| termios `VQUIT VKILL VSTART VSTOP VEOL ECHOE ECHOK NOFLSH TOSTOP IGNPAR IXANY IXOFF ONLCR PARODD`; `NCCS` is 8 | `termcodes.c` (the pty-request mode list) | flags 0, control characters alias unused slot 6 | add the constants and widen `c_cc` only if the line discipline implements them; otherwise leave unset |
| `netinet/ip.h` (`IPTOS_LOWDELAY`, `IPTOS_THROUGHPUT`) | `includes.h`, `netio.c` | shim header | add a real header (values 0x10, 0x08) |
| `strcasecmp`, `strncasecmp` are only in `strings.h` | `cli-readconf.c`, `cli-runopts.c` | force-include `strings.h` | declare them in `string.h` too (POSIX permits) |
| `u_int`, `u_long`, `gethostbyname`, `gethostbyaddr`, `getservbyname`, `inet_aton`, `inet_ntoa` | `fake-rfc2553.c`, `compat.c` | file not built, `HAVE_GETADDRINFO` and friends set, `HAVE_GETUSERSHELL` set (server only) | none for the client |
| `fork`, `vfork` fail with `ENOSYS` | `dbutil.c spawn_command` (ProxyCommand, server), `cli-authpasswd.c` (askpass helper), `scp.c` | compiled but unreachable with those features off | server needs `posix_spawn` (S3) |

Calls linked without a gap but never run here, to verify at S1: `select` (done in D7 stage 1), `pipe` plus `sigaction` for Dropbear's signal self-pipe, `writev`, `getpwuid` for the current uid (`/etc/passwd` and `HOME` must exist), `tcgetattr`/`tcsetattr`, `ioctl(TIOCGWINSZ)`, `SIGWINCH` delivery, `/dev/urandom`, `getaddrinfo` (UDP-only DNS, 512-byte answers), `fopen("/dev/tty")`, `setsockopt(TCP_NODELAY, SO_KEEPALIVE)` (accepted, no effect), `MSG_` flags (only `MSG_DONTWAIT` exists; Dropbear's reads use none, unverified).

## 5. Stages

| Stage | Content | Size | Cases |
|---|---|---|---|
| S0 | Spike (done): fetch, config, build both arches, sizes | S | none |
| S0b | Land the gaps above in the libc (`fd_set`, `strings`, `netinet/ip.h`, termios decision), drop the shim; put `ssh`, `dbclient`, `dropbearkey` on the toolchain disk next to `git` (`/opt/bin`); `tools/check_toolchain_disk.py` entry; `docs/posix.md` | S | unit tests for the headers |
| S1 | `ssh -i key -p N user@10.0.2.2 cmd` against a host server: harness builds a host Dropbear from the same pinned tarball (`./configure --disable-zlib --disable-pam`, in `build/host-dropbear`, no sshd or Python package needed on any CI host), generates host and user key with `dropbearkey`, runs `dropbear -F -E -s -p 127.0.0.1:<port>` as the invoking user (no root), forwards through the existing network case servers. Checks: command output, exit status 0 and non-zero, stdin to `cat`, wrong host key refused, unknown key refused without `-y`, ed25519, ECDSA and RSA user keys, an OpenSSH-format key file, an interactive pty session (`ssh -t`, window size, Ctrl+C) | M | 582/583 (`NETWORK_PART=ssh`; verify free) |
| S2 | git over ssh: `git clone ssh://user@10.0.2.2:<port>/path` and `user@host:path`, fetch, push, against a bare repo on the host (host git must be on the host server's PATH); `ssh.variant`, `GIT_PROTOCOL` check; update `docs/limits.md` (the line "ssh remotes do not exist") | S-M | 746/747 (`GIT_PART=ssh`; the https cases are 744/745) |
| S3 | `dropbear` server on the device, off by default, keys only: replace the per-connection `fork` (and re-exec) with `posix_spawn` of itself with the socket and state passed on inherited fds; pty with controlling terminal (`setsid`, `TIOCSCTTY` or `POSIX_SPAWN_SETSID`: check `docs/posix.md`); `getpwnam`, shell start, no `setuid`/`setgid` drop, no utmp, no PAM, no password auth; host key generated at first boot (needs the stage 1 CSPRNG, which exists); a service switch, firewall note | L, risky (a network login) | 586/587 |

All stages run over QEMU user networking against host-side servers, as the other network cases do; nothing needs the internet.

## 6. Risks

- Runtime behaviour is untested: the binary has never run. First failures will likely be in the pty path (`termcodes`, `/dev/tty`) and the signal self-pipe.
- Dropbear compiles its own `config.h` assumptions into `sysoptions.h`; a future release adding a required `HAVE_` symbol breaks the hand-made `config.h` at the next version bump. The pin makes this a deliberate change.
- DNS with 512-byte UDP answers and no search list limits host names; not an ssh issue but the first thing a real `github.com` test hits.
- Unknown-host prompts need `/dev/tty`; `GIT_SSH_COMMAND="ssh -y"` is the test path, a pre-filled `known_hosts` the real one. A host-key trust policy (pin GitHub's keys on the image?) is a decision.
- Private keys under `~/.ssh` sit on filesystems that may not enforce modes (FAT-backed homes); check what the device does before advising users to keep keys there.
- The server stage widens the attack surface; keep it off by default and keys-only.

## 7. Questions for the owner

1. Dropbear client as `/opt/bin/ssh`, with the bundled libtomcrypt (not mbedTLS): agreed?
2. Host-key policy for real hosts: prompt on `/dev/tty` only, ship pinned GitHub/GitLab keys in `/system/etc/ssh/known_hosts`, or neither?
3. S3 (sshd) in this milestone or deferred until the account model is decided?
4. Verify the release signature (`.asc`) by adding Matt Johnston's key to the repo, or keep the sha256 pin only (as for make and cmake)?
