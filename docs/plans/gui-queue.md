# Queued GUI items

Owner, 2026-12-12. One worktree each, cut from `main`. Do not start an item until its dependency has merged into `main`. Follow `CLAUDE.md`: lint before QEMU, both arches, matrix cases above 400. Scope for each item is in `docs/deferred.md`.

- [x] 1. (done by the night session, 2026-12-12) Dock auto-hide (`dock.autohide`, shrink when longer than the screen), bar overflow (a "…" menu), CPU and network bar items with the network popover. Scope: `docs/deferred.md` "M42b". Waits for: `feat/shell-customize`, `feat/feather-menu`, `feat/desktop-icons` merged.
- [ ] 2. Settings search, auto theme (`theme.mode=auto`), snapping, wrap and 24-hour rows. Scope: `docs/deferred.md` "M44 Settings". Waits for: `feat/admin-actions` merged.
- [ ] 3. Files Info with the mode's switches, Delete Now, the 2 s refresh. Scope: `docs/deferred.md` "M44 Files". Waits for: `feat/files-usb-ui` merged.
