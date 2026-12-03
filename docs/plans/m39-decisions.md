# M39 D1: what the measurements decide

Numbers: `docs/design/M39.md` section 8, "Measured" (2026-11-30). The rules are section 8's; the owner decides nothing here by default (2026-11-29), but may revisit every row.

| Question | Numbers | Rule | Decided | To undo | Look at again |
|---|---|---|---|---|---|
| `FB_MAP` (M36 Part D) | Present is 2.0 to 2.5 ms of a 10 ms frame in Release | Only above half of the median Release frame | **No** | Nothing was built; M36 D1 stays in the plan | If drags cover far more pixels, or a screen above 1920x1080 is used |
| Finer `poll` timeouts | 27 to 63 of about 100 frames slip on x86-64 in Release, 29 to 34 on AArch64, with 8 to 11 ms of work; the wake is late by a median of 3 to 10 ms | Frames slip although painting and presenting take under 15 ms | **Yes.** New kernel work beyond `FB_MAP`, so the owner was asked: finer kernel timers now (2026-11-30), as **K2** | K2 is reverted by its commits; the periodic tick stays underneath | K2a alone (the compositor's rounding, no kernel change) brought slipped frames to 0 to 4 of 105 to 193; the kernel steps K2b to K2e come after M40 (owner, 2026-11-30). K3, the frame gap (measured 2026-11-30): x86-64 Debug 105 and 116 frames to 195 and 194; AArch64 158 to 160 down to 145 to 150 with fewer skipped ticks, not explained |
| Desktop binaries always `-O2` | Debug median frame 12.3 to 14.1 ms, Release 10.0 to 10.3 | Debug over 20 ms and Release under | **No** | Build flags only | After K2: Debug and Release differ little, since most of the frame is blending in the same code |
| The painting files at `-O2` in Debug (M40 A1f, 2026-11-30) | x86-64 Debug with M40's decorations: 68 of 200 frames, paint 39 ms, against 201 frames and 8.6 ms in Release; after the change 194 to 196 frames, paint 7.6 to 7.7 ms (Release 6.3) | Debug over 20 ms and Release under | **Yes, the painting files only** (scene, decoration, stage, Graphics), and libc's `memcpy` copies words (a byte loop cost most of the Debug frame, also in Release and every program) | Build flags, one function | On AArch64: not measured before the change |
| M46 Part A (virtio-gpu 2D, run-time modes) | x86-64 1920x1080 Release: median 10.0, p95 14.9, max 23.3 ms | That drag misses 20 ms with the above applied, or the owner wants run-time resolution | **No, not now** (owner, 2026-11-30): no speed reason; `SCREEN=WxH` picks the size at boot | Nothing was built; the roadmap's M46 Part A stays | Before M45's display settings |

**What it costs to leave it.** Without K2 a drag runs at about half the intended rate and the pointer-to-screen delay is 33 to 54 ms in the median.

**Not measured.** Real hardware; several windows with alpha; a busy machine; the compositor under hostile clients (`COMPOSITOR_HOSTILE` has bounds instead).
