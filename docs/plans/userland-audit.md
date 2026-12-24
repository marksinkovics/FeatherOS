# Userland audit: what build scripts and source tarballs need

Status of each item the on-device `./configure` and `make` path uses, checked against `src/user`, the shell notes in `docs/development/shell.md` and the host tests. Columns: before this lane, and now.

## The shell (`sh`)

| Feature | Before | Now |
|---|---|---|
| functions, `case`, `$(( ))`, `${v#pat}` `${v%pat}` `${v:-d}` `${#v}`, here-docs, `eval`, `exec`, `command -v`, `unset`, `shift`, `read`, `test`/`[`, `$@`/`$*`, `wait`, `&`, pipelines, subshells, `2>&1 >/dev/null`, `set -e/-u/-x` | exists | exists |
| `getopts` | missing | see "Open" below |
| `trap` on signals | partial (EXIT only) | partial |
| `umask` | missing | see "Open" below |

## Tools

| Tool | Before | Now |
|---|---|---|
| sed (`s///g`, addresses, `-n -e -f -i -E`, `y///`, `a/i/c`, `N P D`, labels) | missing | exists (no `r w l e`, no case conversion) |
| awk (patterns, fields, `printf`, arrays, functions, `getline`, `-F -v -f`, pipes, `system`) | missing | exists |
| grep | partial (`-E -F -i -v -n -c -o`) | exists (`-e -q -l -r -w -h -H` added; multi `-e` and `-w` go through an ERE) |
| find (`-name -iname -path -type -mtime -mmin -size -newer -exec ; +  -print -print0 -maxdepth -mindepth -depth -prune`, `! ( ) -a -o`) | missing | exists |
| xargs (`-n -I -0 -r`) | missing | exists |
| diff (`-u -U -r -N -q`), cmp (`-s`) | missing | exists (no normal or context format) |
| patch (`-pN -R --dry-run -i -d`, unified, offsets) | missing | exists (exact match within 4096 lines; no fuzz) |
| tar (`c x t z v C f --strip-components`, ustar, pax `x`, GNU `L K`) | missing | exists, archives held in memory |
| gzip, gunzip, zcat | missing | exists (in-tree deflate: fixed Huffman output, reads all block types; not zlib) |
| install (`-m -d`, several sources into a directory) | missing | exists |
| cp | partial (one file) | exists (`-r -R -a -p`, several sources) |
| rm | partial (`-f`) | exists (`-r -R`) |
| mkdir | partial (`-p` first only) | exists (`-p` anywhere, `-m` ignored) |
| ln | partial (`-s`) | exists (`-f`, `-n` not needed) |
| uniq, tr, cut, expr, basename, dirname, tee, uname, which, realpath, mktemp, stat, du, true, false | missing | exists |
| `test` / `[` as programs | missing | not added: `make` runs recipes through `sh`, which has both built in |
| mv, chmod, touch, readlink, wc, cat, date, sleep, env, printf | exists, with the options below | unchanged |

## Open

- Added after the first pass: `sort -k -t -f -b`, `head`/`tail -N`, `ls -a -1 -A` (accepted, no effect), `chmod -R`. Still open: `ls -d`, `wc -m`, `head`/`tail -c`, signal `trap`.
- `getopts`, `umask` and signal `trap` in `sh`.
