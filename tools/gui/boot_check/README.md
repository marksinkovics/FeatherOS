# Boot splash against headless Chrome (M38 T14, by hand)

Not part of the build, the tests or the matrix. Needs Node 22 or later and a Chromium-based
browser; nothing is installed or downloaded, and the page is a local file with every other request
blocked.

```sh
./build.sh unit-test          # builds build/unit-tests-ninja/guirender
node tools/gui/boot_check/boot_check.mjs --out /some/scratch/dir
```

- Browser: `$BROWSER_BIN` or `--browser PATH`; the default is the first of Brave and Chrome found
  at their usual place on macOS, Linux and Windows. It starts with a fresh profile inside `--out`
  and the script stops it by its own process when it ends.
- Other options: `--guirender`, `--ffbp`, `--samples`, `--art`, `--ffmpeg`, `--supersample N` (default 8, 0 skips: 24 samples of the fall box rendered at that device scale and box-filtered to 1x, compared with `guirender` and with the browser's own 1x), `--layers on` (keep the
  prototype's `will-change`; the default `off` is the same on this browser).
- The page is built from `docs/design/gui/prototype.html` (its `#boot` rules, keyframes and markup),
  with the column's top on a whole pixel as `guirender` has it.
- For each of the 116 samples the animations are paused at the sample's time. The three computed
  matrices (`.bdrop`, `.bfeather`, `.brot`), the opacities and the shadow are compared with
  `boot_samples.txt`, and the quill tip and the feather's centre are traced through the composed
  transform (origin from `art/boot.json`). The script exits 1 if a matrix or a trace differs by
  more than 0.01.
- The 1024x768 screenshot is compared with `guirender boot`. Edge pixel: one of the 3x3 pixels
  around it differs from it in either picture. Text rows (wordmark, stage line) are reported apart.
- Output in `--out`: `summary.txt`, `matrices.csv`, `trace.csv`, `contact_sheet.png` (browser left,
  `guirender` right) and, with `ffmpeg`, `side_by_side.mp4`.
