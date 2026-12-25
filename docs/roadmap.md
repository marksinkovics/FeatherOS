# FeatherOS Roadmap

## Goal

Grow FeatherOS from a Limine-booted kernel into a small operating system that supports both x86-64 and AArch64. The kernel should share architecture-neutral services where practical while keeping CPU entry, exceptions, interrupts, page tables, context switching, and userspace ABI code in separate architecture backends.

This file lists the milestones that are planned or complete. Directions that are not scheduled yet are collected in [ideas.md](ideas.md). An idea moves here, with the next milestone number, when work on it is planned.

## Current Foundation

- Limine boot protocol and x86-64/AArch64 kernel entry
- Freestanding C and C++ builds for x86-64 and AArch64
- Framebuffer drawing, text terminal, and screen logger
- COM1/PL011 serial logging, panic/assert helpers, and QEMU smoke tests for both architectures

## Milestones

One file per milestone, with its plan and completion record.

- 1. [Multi-Architecture Build And Debugging](milestones/M1.md): Complete
- 2. [CPU Exceptions And Interrupts](milestones/M2.md): Complete
- 3. [Physical And Virtual Memory](milestones/M3.md): Complete
- 4. [Timers And Input](milestones/M4.md): Complete
- 5. [Storage, VFS, And Filesystem](milestones/M5.md): Complete
- 6. [ELF64 And User Mode](milestones/M6.md): Complete
- 7. [Processes, Scheduling, And Shell](milestones/M7.md): Complete
- 8. [SMP And Concurrency](milestones/M8.md): Complete
- 9. [Persistent Storage](milestones/M9.md): Complete
- 10. [Networking](milestones/M10.md): Complete
- 11. [System Services And Compatibility](milestones/M11.md): Complete
- 12. [Security And Hardening](milestones/M12.md): Complete
- 13. [Memory Management And Process Scalability](milestones/M13.md): Complete
- 14. [USB Host And HID Input](milestones/M14.md): Complete
- 15. [Terminal Layout And Status Bar](milestones/M15.md): Complete
- 16. [Physical Storage Drivers](milestones/M16.md): Complete
- 17. [Native Toolchain](milestones/M17.md): Planned
- 18. [Scripting Languages](milestones/M18.md): Planned
- 19. [Removable Drives And Foreign Filesystems](milestones/M19.md): Part 2 complete, Part 1 read-only FAT32 and exFAT done (NTFS, writes planned)
- 20. [C++23 And Sanitizers](milestones/M20.md): Complete
- 21. [Embedded Swift For User Programs](milestones/M21.md): Complete
- 22. [Mount Table, FAT And ext2/ext3/ext4](milestones/M22.md): Complete
- 23. [Pseudo-Terminals And Virtual Consoles](milestones/M23.md): Complete
- 24. [Stopping Jobs With Ctrl+Z](milestones/M24.md): Complete
- 25. [Swift Beyond The Embedded Defaults](milestones/M25.md): Complete
- 26. [A C++ Standard Library Of Our Own](milestones/M26.md): Complete
- 27. [Full Swift With Runtime Type Information](milestones/M27.md): Complete
- 28. [A Smaller Smoke Test And A Parallel Matrix](milestones/M28.md): Complete, Part 3 optional
- 29. [The Root As A System Disk](milestones/M29.md): Complete
- 30. [Storage And System Services](milestones/M30.md): Complete
- 31. [FeatherFS And The Feather Disk Split](milestones/M31.md): Planned, Not Started
- 32. [Graphics For User Programs And A Falling-Block Puzzle](milestones/M32.md): Complete
- 33. [Wickdeep, A Turn-Based Dungeon Crawler](milestones/M33.md): Complete
- 34. [Better Fonts](milestones/M34.md): Complete
- 35. [Screen And Input Foundations](milestones/M35.md): Complete
- 36. [Shared Memory And Local Sockets](milestones/M36.md): Complete
- 37. [Pixels, Design Tokens And Artwork](milestones/M37.md): Complete
- 38. [Boot Splash](milestones/M38.md): Complete
- 39. [Compositor And Window Protocol](milestones/M39.md): Complete
- 40. [Window Management](milestones/M40.md): Complete
- 41. [Toolkit And UI Elements](milestones/M41.md): Complete
- 42. [Desktop Shell](milestones/M42.md): Complete; P4 (idle CPU) is met
- 43. [Session: Login, Lock, Power](milestones/M43.md): Complete; reduced scope, open items in its file
- 44. [Core Apps](milestones/M44.md): Complete; reduced scope; the Task Manager, the games in windows and the administrator's actions (`docs/design/admin-ui.md`) are on `main`
- 45. [Polish, Scaling And Real Hardware](milestones/M45.md): In progress; reduced scope, built except the rest of the owner's laptop run; M45b postponed, apart from the parts since built (keyboard layouts, time zones, drag and drop, 125% and 150%)
- 46. [GPU Tier](milestones/M46.md): Planned, Not Started
- 47. [Games That Fill The Screen](milestones/M47.md): Deferred
- 48. [UI Testing](milestones/M48.md): Complete, merged into `main` 2026-12-09; host scene harness, compositor time, guest `uitest`; shell and Calculator in the harness (T8, T9) merged 2026-12-10; guest screenshots and input (S7) done in M49
- 49. [Screenshots And Input Injection](milestones/M49.md): Complete, merged into `main` 2026-12-11; PNG writer, capture request, user screenshots, `uitest screenshot`, input injection in test builds
- 50. Frame Pacing: Idea, design only (`docs/ideas.md`)
- 51. Desktop Completion: Complete, on `main` 2026-12-13 (`docs/plans/m51-m54.md`)
- 52. Type And Scales: Complete, on `main` 2026-12-13 (same plan)
- 53. Sound: In progress (same plan); virtio-sound, `beep`, `play` and the Sound pane on `main` 2026-12-15; Intel HDA open
- 54. Power And Network Hardware: In progress (same plan); ACPI tables, power button, T480 battery reader and Intel I219 Ethernet on `main`; AML, S3 and Wi-Fi open
- L1. On-Device LLVM Tools: Complete, on `main` 2026-12-22 (`docs/plans/l1-lld.md`); `ld.lld`, `llvm-ar`, `llvm-mc` run in QEMU
- L2. On-Device clang (C): Complete on `feat/on-device-dev` 2026-12-23 (`docs/plans/l2-clang.md`)
- L3. On-Device clang++: Complete on `feat/on-device-dev` (`docs/plans/l3-clangxx.md`, exceptions and RTTI `docs/plans/l3-eh.md`)
- L4. On-Device Swift: Stages 0-4 on `feat/on-device-dev` (`docs/plans/l4-swift.md`, `l4-swift-s1.md`, `l4-swift-s3.md`, `l4-swift-s4.md`, `l4-plugin.md`, `l4-swift-gaps.md`): Embedded and full Swift, macros, C++ interop, a window app, regex literals, implicit concurrency, multi-file builds; open: bisected floors for `-O` and the macro limits
- D. On-device tools: `sh` (`docs/plans/d1-sh.md`), Ninja (`d2-ninja.md`), zlib and git (`d4-git.md`; git runs built-in commands on the device, G1-G4 done), ninja builds on the device including a toolkit app (`d5-ondevice-build.md`), backtraces (`d8-backtraces.md`), dev-ux launchers (`dev-ux.md`), compile speed (`ondevice-perf.md`), C++ library gaps (`cxx-gaps.md`), GNU make (B1, `d3-editor.md`); H2/H3 host SDK built, H1 design only (`h1-installable-apps.md`); R4 libc gaps (`l4-libc-gaps.md`, `r4-filesystem-audit.md`) and file times (syscalls 95/96). CMake 3.31 (B2), LLVM binary tools, userland audit tools (`userland-audit.md`), D7 stages 1-2 (entropy, mbedTLS, `fetch` https; `d7-network-tls-ssh.md`), lazy ELF loading (`lazy-elf.md`), parallel builds, D7 stage 3 (git over https, `git-remote-https`), the dev stick (`DEV_STICK=1`, `hardware-test.md` section 9). Open: D7 SSH, debugging (debugger/ptrace), `clangd`, git over ssh
- E. Code editor `code`: E0 (audit) and E1 (document model, lexers, `CodeView`, the app; 800/801) done on `feat/on-device-dev` (`docs/plans/d3-editor.md`); E1b (layout), E2 (build panel, ninja and make backends, the `Pages` right; 802/803) and E4/E5 (check on save, Search, Bookmarks, Git panels; 808/809) done; Open Folder and project root done; E3 (`feather.build` generator) is a stub

## Architecture Boundaries

- Keep framebuffer terminal, logging API, panic/assert API, VFS, syscall definitions, and scheduler policy architecture-neutral when possible.
- Keep port I/O, UART drivers, exception entry, interrupt controllers, page-table manipulation, context switching, and syscall entry under the matching `arch` backend.
- Do not share x86 GDT/TSS/IDT structures with AArch64; AArch64 uses exception levels, vector tables, and the GIC instead.
- Avoid fixed physical addresses. Obtain usable memory from Limine's memory map and use explicit 64-bit address types.
- Keep early logging independent of dynamic allocation so it remains usable during allocator failures.
