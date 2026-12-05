# X3: FFNT 2, kerning, marks and equal-width digits (design)

**Scope.** Row X3 of `docs/design/ui-text-accessibility.md` (the parent design), its sections 1.4 and 1.5, tests T9 to T12, and owner answer 2 of 2026-11-30 (kerning at every size, the body size included). The code was read on `feat/text-groundwork` at `e4b6388`. X1 and Y1 are in; X2 is not.

**Goal.** A new font format, FFNT version 2, written by the generator and read by the parser, `ffnt.py` and `gfx_check`, with:
- kerning in whole pixels, taken from Inter's GPOS `kern` feature;
- equal-width digits from GSUB `tnum`;
- 13 combining marks;
- x-height and cap height in the header.

All ten font files and `console_font.c` are made again. Every pinned picture is looked at and re-pinned once.

**Non-goals.**
- Composition and the placement rule for leftover marks (parent 1.5 steps 2 and 6). They need X2's clusters and `Compose`; see section 13, Q1.
- Kerning in monospace files.
- `calt` and ligatures.
- GPOS mark anchors.
- Any control that sets `Style::tabular` (parent question 4 is still open).

**Other lanes.** X3 lands alone, with nothing else in its matrix. M42 A2a, A2b+A4, A5b and A6+A8a wait for it. Nothing under `src/user/desktop/` changes. The only kernel file that changes is the generated `console_font.c`; the kernel already compiles the shared parser `text/font_data.cpp`, so new parser code must not allocate, must not use floats, and must keep a small stack.

## 1. Files

| File | Change |
|---|---|
| `src/user/text/font_data.{h,cpp}` | The version 2 parser and the new queries. The kernel builds it too. |
| `src/user/text/shape.{h,cpp}` | Kerning with a one-cluster lookahead, the tabular substitution, `KerningOf`. |
| `src/user/text/layout.cpp` | The fit test and line ends without kerning; the ellipsis cut. |
| `tools/fonts/ffnt.py` | The version 2 reader and writer; `shape`, `measure` and `render_text` with kerning and `tabular`. |
| `tools/fonts/opentype.py` (new) | Reads `head`, `maxp`, `cmap` (formats 4 and 12), GPOS `kern` (PairPos formats 1 and 2, Extension) and GSUB `tnum` (SingleSubst formats 1 and 2, Extension). |
| `tools/fonts/generate.py` | Version 2: marks, `tnum` glyphs, class matrices, x-height and cap height. |
| `tools/fonts/check.py` | Checks of version 2 data: classes are lossless, the bounds, the marks. |
| `tools/fonts/kerning_reference.py` (new) | Run by a developer with `hb-shape`. It writes `tests/unit/user/data/kerning_reference.txt`. `--all-pairs` is the optional test. |
| `tools/fonts/ffnt_cases.py` (new) | Writes `tests/unit/user/data/ffnt_cases.txt`: mutated files with `ffnt.py`'s verdict for each. |
| `src/user/gfx_check.cpp` | `PlainText` kerns. |
| `src/user/graphics/surface.cpp` | Under `FEATHEROS_HOST_TEST` only: `Checksum()` calls the weak hook `Graphics::OnChecksum(const Surface&, uint32_t)`. |
| `tests/unit/support/picture_dump.cpp` (new) | Defines the hook. It writes `<dir>/<checksum>.ppm` when `FEATHEROS_PICTURE_DUMP` is set. |
| `tools/text/repin.py` (new) | `review` builds the comparison page; `apply` rewrites the pins. |
| `tests/unit/support/font_builder.{h,cpp}` | Writes version 2 files with sections, and version 1 files. |
| Tests | `font_data_tests.cpp`, `text/shape_tests.cpp`, `text/layout_tests.cpp`, `text/flow_tests.cpp`, `ui/fonts_tests.cpp`, `tools/fonts/test_opentype.py`, `tests/unit/CMakeLists.txt` |
| Generated | `initramfs/fonts/*.ffnt` and `SHA256SUMS`, `console_font.c`, `font_reference.txt`, `initramfs/gui/boot.ffbp` and `SHA256SUMS` |

## 2. FFNT version 2 binary layout

Little-endian. The file is ordered: header, record table, bitmaps, kerning, substitutions, text. Every section offset is 4-aligned.

**Header, 96 bytes.** Bytes 0 to 63 are as in version 1; only the version and the header size change.

| Offset | Type | Field |
|---|---|---|
| 0 | char[4] | `FFNT` |
| 4 | u16 | version = **2** |
| 6 | u16 | header size = **96** |
| 8 | u32 | file size |
| 12 | u32 | flags: bit 0 monospace; the other bits are 0 |
| 16 | u16 | em (px) |
| 18 | u16 | line height |
| 20 | i16 | ascent |
| 22 | i16 | descent |
| 24 | u16 | cell width (0 unless monospace) |
| 26 | u8 | coverage bits = 4 |
| 27 | u8 | 0 |
| 28 | u32 | record count N (at most 65 535) |
| 32, 36 | u32, u32 | table offset and size (size = N × 20) |
| 40, 44 | u32, u32 | bitmaps offset and size |
| 48, 52 | u32, u32 | text offset and size |
| 56 | u64 | FNV-1a 64 of the whole file, with these 8 bytes read as 0 |
| 64 | u16 | x-height (px, the top of the ink of `x`) |
| 66 | u16 | cap height (px, the top of the ink of `H`) |
| 68 | u32 | encoded count E: records 0 to E-1 are sorted by code point; records E to N-1 are unencoded |
| 72, 76 | u32, u32 | kerning offset and size (0, 0 for none) |
| 80, 84 | u32, u32 | substitution offset and size (0, 0 for none) |
| 88 | u8[8] | 0 |

**Glyph record, 20 bytes.**

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | code point; `0xFFFFFFFF` for an unencoded record |
| 4 | u32 | bitmap offset |
| 8, 10 | u16, u16 | width, height |
| 12, 14 | i16, i16 | left, top |
| 16 | u16 | advance |
| 18 | u8 | first class (0 = none) |
| 19 | u8 | second class (0 = none) |

**Kerning section.**

| Offset | Type | Field |
|---|---|---|
| 0 | u8 | rows R, from 1 to 255 |
| 1 | u8 | columns C, from 1 to 255 |
| 2 | u16 | 0 |
| 4 | i8[R×C] | pixels, row by row, then zero padding to a multiple of 4 |

- The size is `align4(4 + R×C)`, at most 65 028 bytes.
- Row 0 and column 0 are all 0.
- The kerning after record a before record b is `m[a.first × C + b.second]`.

**Substitution section.**

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | count S |
| 4 | S × 8 bytes | `u8 feature, u8 0, u16 source, u16 target, u16 0` |

- The size is `4 + 8×S`.
- Records are in strictly ascending order of (feature, source).
- Feature 1 is `tnum`. Features 2 to 5 are reserved for X9 and are refused until then.

**Size limits.**
- A file is at most 4 MiB (unchanged).
- N is at most 65 535, so a record number is always below `NoGlyph` (0xFFFF).
- R and C are at most 255.
- A kerning value is at most `line_height / 2` in magnitude.
- E is at most N.
- A bitmap side is at most 256 (unchanged).

**Order of refusals.** The C++ parser and `ffnt.py` check in exactly this order, and the first defect wins.

1. `size`: the file is over 4 MiB.
2. `short`: the file is under 96 bytes. A version 1 file is tens of KiB, so it still reaches `version`.
3. `magic`
4. `version`: the version is not 2. This is what a version 1 file gets.
5. `header`: the header size is not 96, the coverage bits are not 4, or an unknown flag is set.
6. `reserved`: byte 27 or bytes 88 to 95 are not 0.
7. `length`: the file size field differs from the bytes given.
8. `checksum`
9. `layout`:
   - an offset is not 4-aligned;
   - the table offset is below 96;
   - the table size is not N×20;
   - a present section (size above 0) has offset 0;
   - an absent section (size 0) has an offset other than 0;
   - the chain table ≤ bitmaps ≤ kerning ≤ substitutions ≤ text ≤ file size breaks. Each comparison uses u64 sums of offset and size, and absent sections are skipped.
10. `reserved`:
    - an odd-width row's last nibble is not 0 (as in version 1);
    - the kerning section's u16 or its padding is not 0;
    - a zero byte of a substitution record is not 0.
11. `order`: the encoded records are not strictly ascending.
12. `range`:
    - the metrics are invalid as in version 1, or the x-height or cap height is above the line height;
    - N is above 65 535, or E is above N;
    - a record breaks the version 1 rules;
    - an encoded record's code point is above 0x10FFFF or a surrogate;
    - an unencoded record's code point is not `0xFFFFFFFF`;
    - in a monospace file, an advance is not 0, the cell or twice the cell;
    - record 0 has a class other than 0;
    - a class is nonzero but the file has no kerning section;
    - a first class is not below R, or a second class is not below C;
    - the kerning section is in a monospace file;
    - R or C is 0, or the kerning size is not `align4(4+R×C)`;
    - row 0 or column 0 holds a value other than 0;
    - a kerning value is beyond `line_height/2`;
    - the substitution size is not `4+8S`;
    - a feature is not 1;
    - a source is not below E, or a target is not below N;
    - the substitutions are unsorted or a (feature, source) repeats.
13. `missing`: N is 0, E is 0, or record 0's code point is not 0.
14. `text`

No `FontStatus` value is added, so Swift's `gfxcheck` is unchanged.

**Fallback for a refused file** (parent section 5, "a font file of version 1 after X3"):
- `fontview --check` prints `fontview: font rejected version`.
- `gfxcheck` prints `rejected version`.
- `UI::FontSetOf` uses `Font::Console()`, as `ui/fonts.cpp:118-121` already does.
- The kernel only ever parses its compiled-in `ConsoleFontData`, which is version 2. If it is refused anyway, it logs `Console font rejected, cells draw as missing boxes` (`kernel_runtime.cpp:220`). The tests make that unreachable (I4).

## 3. Types and signatures

```cpp
// font_data.h
enum class Feature : uint8_t { Tabular = 1 };
struct Glyph { char32_t code_point; uint32_t bitmap_offset; uint16_t width, height;
               int16_t left, top; uint16_t advance; uint8_t first_class, second_class; };
class FontView {
public:
    static constexpr size_t HeaderSize = 96;          // was 64
    static constexpr uint16_t FormatVersion = 2;
    static constexpr char32_t Unencoded = 0xFFFFFFFF;
    static constexpr uint32_t MaximumRecords = 65535;
    uint32_t EncodedCount() const;
    uint16_t XHeight() const;
    uint16_t CapHeight() const;
    bool HasKerning() const;
    // Pixels after record `first` before record `second`; 0 with no matrix or a record >= count.
    int32_t Kerning(uint32_t first, uint32_t second) const;
    // The record `feature` turns `record` into; `record` itself when none. Binary search.
    uint32_t Substitute(Feature feature, uint32_t record) const;
    // Locate and Find search records [0, EncodedCount()) only.
};
// shape.h
// The kerning folded into cluster.advance: advance minus the record's advance. 0 for NoGlyph,
// record 0 and Synthetic clusters. (X7: subtract the advances of extending code points too.)
int32_t KerningOf(const FontSet& fonts, const Cluster& cluster);
```

`Shape`'s signature and the 12-byte `Cluster` do not change.

```python
# opentype.py
class OpenTypeError(Exception): ...
@dataclass
class Face: units_per_em: int; glyph_count: int; cmap: dict[int, int]; data: bytes
def load(data: bytes) -> Face
def kerning(face: Face) -> tuple[dict[tuple[int, int], int], list[str]]  # units, report
def substitutions(face: Face, tag: bytes = b"tnum") -> dict[int, int]
def to_pixels(units: int, em64: int, units_per_em: int) -> int  # half away from zero, integers
# ffnt.py
def kern(font, a: int, b: int) -> int
def shape(font, text: str, tabular: bool = False) -> list[tuple[int, int]]  # (record, advance)
def measure(font, text, tabular=False) -> int
def render_text(font, text, background, foreground, margin=4, tabular=False)
```

## 4. Shaping without floats

Changes to `Shape`:
1. **Pick.** Unchanged.
2. **Substitute.** With `style.tabular`, `record = view.Substitute(Feature::Tabular, record)`.
3. **Kerning with a one-cluster lookahead.** `Shape` carries `next` across loop iterations, so each cluster is decoded and located once. When `count == capacity` it still shapes one more cluster to find the last cluster's kerning, and does not output it. Then `advance += K(cur, next)`, where K is 0 when:
   - the two clusters come from different faces;
   - either is `NoGlyph` (a control) or record 0 (the box);
   - there is no next cluster in the text given;

   otherwise K is `view.Kerning(cur.glyph, next.glyph)`. The sum saturates to `int16`.
4. **Data, not code, keeps spaces and marks out.** The generator gives class 0 to record 0, U+0020, U+00A0, U+FFFD, the synthesised box-drawing glyphs and every advance-0 mark. Monospace files have no matrix.
5. **Integers only.** The parser bounds a value to ±`line/2` and the sum saturates. `gui.no_float` already lints `src/user/text`.

`Layout` (in `NextLineStart` and the cut functions):
- **Fit test.** A cluster fits when `pen + advance - KerningOf(c) <= limit`. A cluster at the end of a line is measured without its kerning.
- **Line ends.** Once a line's clusters are final, the last one gets `advance -= KerningOf(last)`.
- **`CutEnd` and `CutMiddle`.** The candidate prefix width is `used - KerningOf(prefix_last)`. After `Splice`, the prefix's last cluster loses its kerning. The ellipsis is shaped alone, so its own kerning is 0.
- **`Flow`.** `Flow::LineClusters` shapes `text.substr(0, end)`, so its last cluster already has kerning 0. Layout and Flow agree with no change to `flow.cpp`.

**Generator pixels.**
- `em64 = int(round(em*64))`, exactly the value given to FreeType.
- `px = sign(n) * ((2|n| + d) // (2d))`, with `n = units × em64` and `d = upem × 64`.
- Example: `AV` is -140 units; at `sans-16`, em64 = 853, so -0.91 rounds to -1 px.
- `check.py` has its own copy of this formula, so a mutation of one is caught by the other.

**Class numbering is deterministic.**
1. Build the full pixel table over record pairs.
2. Records whose rows are equal share a first class; class 0 is the all-zero row.
3. Classes are numbered in order of each class's first record. Columns are numbered the same way.
4. The generator stops if there are more than 255 classes.

**Pair resolution (HarfBuzz's rule).**
- Lookups of the `kern` feature are applied in order, and their values add up.
- Within a lookup, the first subtable whose coverage holds the first glyph decides:
  - format 1: if the pair is not listed, move on to the next subtable;
  - format 2: the subtable decides even when the value is 0 (class 0 is the default).
- Only the first glyph's XAdvance is used. Every other value field is reported and ignored.
- The generator stops if the lookup lists for `DFLT`, `latn`, `grek` and `cyrl` (default language system) differ.

**Marks in X3.**
- The 13 marks U+0300-0304, 0306-0308, 030A-030C, 0327 and 0328 get advance 0 and class 0.
- Their `left` is set to `-((ref + width) // 2)`, where ref is the advance of `o` in a sans file and the cell in a mono file. Drawn at the pen, the ink then sits over the letter before it.
- `top` is FreeType's.
- The console clip (`clip_to_cell`) skips advance-0 glyphs, so `mono-16` keeps their ink for the toolkit. The kernel's `drawGlyph` clips to the cell, so the console shows a blank cell.
- Until X2, a mark is a cluster of its own, with zero width, as a control is.

**Equal-width digits.**
- Single substitutions of `tnum` whose source is encoded. A target that is not yet a record becomes an unencoded record, rendered by glyph index.
- The generator stops unless all ten digit targets have the same advance in pixels.
- Sans files only.

## 5. Invariants

- **I1.** For any bytes, once `Parse` returns `ok`, every `FontView` query reads only inside the buffer. **This is the riskiest:** the kernel and every program parse with this code.
- **I2.** Every malformed version 2 file is refused with the status of section 2, and the first defect wins. The C++ parser and `ffnt.py` give the same status for the same bytes.
- **I3.** A version 1 file is refused with `version`. The toolkit then draws with the console font and `fontview` prints `rejected version`.
- **I4.** `console_font.c` equals `mono-16.ffnt` byte for byte and parses `ok` in the kernel. No boot logs `Console font rejected`.
- **I5.** Generation is deterministic: `generate.py --check`, `ffnt_cases.py --check` and `opentype.py` give the same bytes on every run.
- **I6.** `opentype.py`'s kerning in units equals HarfBuzz's for every reference string and pair. Pixels follow section 4's formula, and every value is within ±`line/2`.
- **I7.** Classes are lossless: for every record pair (a, b), `m[a.first×C + b.second]` equals that pair's pixel value.
- **I8.** `advance = record advance + K(cur, next)` under section 4's rule. The result does not depend on capacity or batch boundaries: the clusters of a smaller capacity are a prefix of those of a larger one.
- **I9.** Measuring equals drawing (parent I3), and a patched Flow equals a rebuilt one (parent I4), with kerning. The last cluster of every line, and the cluster before an ellipsis, carry no kerning.
- **I10.** `ffnt.py`'s rendering, `gfx_check`'s `PlainText` and `Surface`/`Canvas` agree pixel for pixel on the reference strings, kerned and tabular.
- **I11.** With `tabular`, the ten digits have one advance in each sans file. Without it, the clusters are those of a shaper with no substitution.
- **I12.** Monospace files have no kerning and no substitution section, and every advance is 0, the cell or twice the cell. No picture made only of mono text or console text changes in X3, except where U+0300-0328 appear.
- **I13.** The 13 marks are in all ten files with advance 0, class 0 and ink. U+0020 and U+00A0 have class 0. x-height and cap height are at most the line height.
- **I14.** Every pinned picture that changed was looked at before and after and re-pinned in one commit, and no failure other than a pin was accepted.

## 6. Edge cases

| Case | Result |
|---|---|
| A version 1 or version 3 file | `version`; the console font is used |
| 64 to 95 bytes | `short` |
| A file that grew since `fstat` | `length` (unchanged) |
| A class of 255 with C = 255 | `range` |
| A size of `4 + R×C` without padding | `range` |
| A kerning section with offset 0 and size 8 | `layout` |
| Sections in the wrong order or overlapping, or an offset near 2^32 | `layout` (u64 sums) |
| A kerning value of `line/2 + 1` | `range` |
| A kerning section in a mono file | `range` |
| N = 65 536 | `range` |
| E = 0 | `missing` |
| E > N | `range` |
| An unencoded record with code point 0x41 | `range` |
| A substitution to record N, a source at or above E, feature 2, or a repeated source | `range` |
| A nonzero zero field in a substitution record | `reserved` |
| `Kerning(65535, 0)` at run time | 0 |
| `Substitute` with no substitution | the record itself |
| `A` then a control then `V` | no kerning |
| `A` from the first face, `V` from a fallback | no kerning |
| `A` then a box | no kerning |
| `T.` cut by an ellipsis | the kerning towards the ellipsis is 0 |
| A word wider than the line, broken inside | the kerning at the break is removed |
| Text that fits only without its last cluster's kerning | it fits |
| Capacity full exactly before a kerned pair | the advance is the same as with a larger capacity |
| `e` with U+0301 (X3, before X2) | `e`, then a zero-width mark cluster drawn over `e`; two caret stops at one x, as a control gives |
| `o` with U+030B | a box (Inter has no U+030B) |
| A lone U+0301 on the console | a blank cell (box before X3; X4 composes or drops it) |
| A GPOS value with YPlacement or a second-glyph value | reported and ignored |
| The `kern` lookup lists differ between scripts | the generator stops |
| More than 255 classes; a kerning value beyond `line/2`; `tnum` digits of unequal advance | the generator stops |
| `cmap` (ours) differs from FreeType's `get_char_index` | the generator stops |
| `A`, U+0301, `V` (the IgnoreMarks lookup flag) | no kerning; accepted, HarfBuzz would kern |

## 7. Acceptance tests

Unit tests run on the host under ASan and UBSan. The CTest names are in brackets.

- **T1 (I2).** Each refusal of section 2 is checked on a file built by `font_builder`, in C++. In addition, `ffnt_cases.txt` holds 2 000 seeded mutations of `sans-16`, `mono-16` and a builder file with every section: byte patches, checksum resealed, truncations, section lies. Each carries `ffnt.py`'s status; the C++ parser must give the same (`[font]`, `fonts.cases`). The second parser is the oracle.
- **T2 (I1).** 200 000 seeded mutations: 1 to 4 bytes flipped, then the checksum resealed so that the deep checks run. For every accepted file, call `GlyphAt`, `Coverage` over each bitmap, `Locate`, `Kerning` for 10 000 record pairs and `Substitute` for each record (`[font]`).
- **T3 (I3).** A builder version 1 file gives `version` in C++ and in `ffnt.py`. `ui fonts` with a folder holding a version 1 `sans-16.ffnt`: `FontSetOf` gives the console font's view.
- **T4 (I4).** `check.py` and `font_data_tests` compare `console_font.c` with `mono-16.ffnt`. `framebuffer_tests` parses it `ok`. Smoke `FONTS` and `SHELL`: the boot log has no `Console font rejected`.
- **T5 (I5).** `fonts.reproducible` (regenerate, compare bytes), and `fonts.cases --check`.
- **T6 (I6).** `fonts.kerning` (`test_opentype.py`, needs no freetype-py): `opentype.py` against `kerning_reference.txt`, which holds:
  - `hb-shape --features=-liga,-calt,-ccmp` units for 200 Latin, Greek and Cyrillic strings;
  - all 95×95 printable ASCII pairs;
  - the `tnum` glyphs of `0123456789`;
  - pinned `to_pixels` cases at ±0.5 px.

  The file's header records the HarfBuzz version. The optional `fonts.kerning_hb` runs `hb-shape` over every pair of the repertoire and skips with 77 when `hb-shape` is absent. Outside oracle: HarfBuzz.
- **T7 (I7, I12, I13).** `fonts.files` (`check.py`):
  - every matrix entry against a pixel table that `check.py` rebuilds from `opentype.py` with its own rounding;
  - the bounds of section 2;
  - mono files have no sections;
  - the marks and space classes;
  - x-height and cap height.
- **T8 (I8).** `text shape` on a builder font with a known matrix:
  - `AV` gives `A.adv + k`;
  - no kerning across faces, boxes, controls, the end of the text or a mono set;
  - every capacity from 1 to n, and every starting offset, give the same clusters;
  - `Policy::Untrusted`.
- **T9 (I9).** `text layout`, `text flow`:
  - 10 000 random strings and widths over the kerning font: the width equals the pen's travel and equals `Shape` of each line's substring;
  - `KerningOf` of each line's last cluster after the strip is 0;
  - both ellipses;
  - 100 000 random Flow edits against a rebuild (parent T13).
- **T10 (I10).** `font_reference.txt` gains `AVATAR To LT T. Wo`, a Greek and a Cyrillic kerned line, and `sans-N:tnum` lines with `0123456789 11:11`. The C++ checksums must match. `GRAPHICS` (`gfxcheck`) compares `PlainText` with `Surface::DrawText`.
- **T11 (I11).** On each committed sans file, `Substitute(Tabular, '0'..'9')` gives one advance. With `tabular=false`, the clusters equal those of a run with substitution compiled out.
- **T12 (I14).** The re-pin record of section 8: every failing assertion is a pin; every changed pin has a before and after picture; the counts go into the plan's run log.

The parent's T9 to T12 map onto these as T1-T4, T5-T7 and T10, T8 and T11, and T9.

## 8. What pictures change, and the one re-pin (X3e)

**Changes:** every picture with proportional text.
- The sheets of `ui/controls`, `dialog`, `menu`, `list`, `table`, `scroll`, `text_field`, `text_area` and `gallery`.
- `desktop/decoration`, `switcher`, `overview`, `scene`, `desk` and `transport`.
- `card_tests` (the `uicard` pages).
- The text pins of `canvas_tests`, `graphics_tests`, `font_tests`, `text/{shape,layout,flow}_tests` and `ui/fonts_tests`.
- `initramfs/gui/boot.ffbp` (`sans-32` and `sans-16` text; written again with `tools/gui/boot.py`).
- `font_reference.txt` (regenerated).

**Unchanged:** art, outlines, tiles, nine-slice, region, cursor, `wickdeep` art, mono-only pictures, and the console.

**No pin, the reference follows:** `PIXELS`, `ELEMENTS` and `COMPOSITOR` compare with `guirender`; `FONTS`, `GRAPHICS`, `dungeon` and `splash` with `ffnt.py`; `gfxcheck` with `gfx_check.cpp`. The `.tree` goldens hold no bounds.

**Procedure.** Do it once, in X3e. The hook arrives pixel-neutral in X3d.

1. At X3d's tip: `FEATHEROS_PICTURE_DUMP=build/pins/before featheros_unit_tests`. The run is green and dumps every checksummed picture by its checksum.
2. Add kerning (`generate.py`), then `tools/gui/boot.py` to write `boot.ffbp` again.
3. `FEATHEROS_PICTURE_DUMP=build/pins/after featheros_unit_tests -r compact > build/pins/run.txt`.
4. `tools/text/repin.py review build/pins/run.txt build/pins/before build/pins/after` writes `build/pins/index.html`:
   - each failing pin: file and line, test, old and new checksum, before, after, a difference mask and the count of changed pixels;
   - then every unchanged picture.

   It exits nonzero on any failure that is not a pin, and that stops the step.
5. Look at every picture. A changed one may only move proportional text horizontally, by whole pixels, with ellipses moving accordingly. A mono-only or text-free picture that changed means stop and report.
6. `repin.py apply build/pins/run.txt` replaces the old literal with the new one at each reported line, and refuses a line where the old literal does not occur exactly once. Rerun: green.
7. Record in `docs/plans/text.md`: how many pins changed and how many stayed, the files, and who looked.

## 9. Steps

Each step is about 8 files written by hand; generated files are not counted.

**X3a: format version 2, no data** (risky: the parser, the kernel's font).
- Files: `font_data.{h,cpp}`, `ffnt.py` (reader and writer), `generate.py` (writes version 2: x-height and cap height, no sections, classes 0), `check.py`, `font_builder.{h,cpp}`, `font_data_tests.cpp`, `ui/fonts_tests.cpp`. Regenerated: the ten files, `SHA256SUMS`, `console_font.c`. No pixel changes.
- Tests: T1 (builder part), T2, T3, T4, T5.
- Smoke: `FONTS GRAPHICS SHELL PIXELS` on both architectures.
- Mutations:
  1. Drop the `second_class < C` check: T2 (ASan) and T1 fail.
  2. Leave `console_font.c` with the version 1 bytes: T4 and `framebuffer_tests` fail.

**X3b: the oracles** (host only).
- Files: `opentype.py`, `test_opentype.py`, `kerning_reference.py`, `kerning_reference.txt`, `ffnt_cases.py`, `ffnt_cases.txt`, `font_data_tests.cpp` (reads the cases), `tests/unit/CMakeLists.txt` (`fonts.kerning`, `fonts.kerning_hb`, `fonts.cases`).
- Tests: T6, T1 (cross-check).
- Smoke: none.
- Mutation: format 2 falls through to the next subtable on a zero value; T6 fails.

**X3c: the shaper, driven by data** (the committed files have no matrix yet, so no pixel changes).
- Files: `shape.{h,cpp}`, `layout.cpp`, `ffnt.py` (`shape`, `measure`, `render_text` with kerning and `tabular`), `gfx_check.cpp`, `text/shape_tests.cpp`, `text/layout_tests.cpp`, `text/flow_tests.cpp` (and `text_support.cpp`'s kerning font).
- Tests: T8, T9, T10 (builder-font part).
- Smoke: `PIXELS FONTS GRAPHICS` on both architectures.
- Mutations:
  1. Kerning kept on the last cluster of a line: T9 fails.
  2. Measuring without kerning: T9 and T10 fail.

**X3d: marks, `tnum`, the picture hook** (pixel-neutral; the console font changes again).
- Files: `generate.py` (marks, bearings, clip exemption, unencoded `tnum` records, the substitution section, the `:tnum` reference lines), `check.py`, `font_data_tests.cpp`, `text/shape_tests.cpp`, `surface.cpp` (the hook), `picture_dump.cpp`, `tests/unit/CMakeLists.txt`, `tools/text/repin.py`. Regenerated: the fonts, `console_font.c`, `font_reference.txt`.
- Tests: T7 (marks part), T10, T11, T4.
- Smoke: `FONTS PIXELS GRAPHICS SHELL` on both architectures.
- Mutation: the console clip applied to marks; T7 fails.

**X3e: kerning matrices and the re-pin** (risky: every picture).
- Files: `generate.py` (matrices), `check.py` (the lossless check, its own rounding), `font_data_tests.cpp` (spot values: `sans-16` `AV` = -1), docs (`docs/development/gui.md` Fonts and Text library, `docs/limits.md` "no kerning", `docs/plans/text.md`). Mechanical pin edits in about 25 test files through `repin.py`. Regenerated: the six sans files, `SHA256SUMS`, `font_reference.txt`, `boot.ffbp`.
- Tests: T6, T7, T12, the whole suite.
- Smoke: `FONTS PIXELS GRAPHICS ELEMENTS COMPOSITOR SPLASH` on both architectures, then the full matrix.
- Mutations:
  1. Class compression merges two rows that differ in one cell: T7 fails.
  2. The generator rounds half to even: T6 and T7 fail.

## 10. Size

- Each file gains a 32-byte header.
- Each sans file gains 13 mark records and about 10 `tnum` records, under 3 KiB.
- The kerning matrices are about 63 KiB over the six sans files (8 to 13 KiB each, from the measured 92×95 to 113×113).
- `console_font.c` grows by 32 bytes plus the 13 marks.
- The measured numbers go into parent section 7 at X3e.

## 11. Accepted limits (added)

- No kerning across a mark, a control, two faces or a line end.
- Kerning comes from `DFLT` only, and mixed-script pairs use one matrix.
- Until X2: a decomposed letter is two clusters, and the mark is drawn by its bearing, not by the rule.
- Until X4: a lone mark on the console is a blank cell.

## 12. Not changed

- `Graphics::Font::Advance(code_point)` gives the advance of one code point without kerning; `fontview`'s grid is its only user.
- `FontStatus`, `Cluster` and `Shape`'s signature stay as they are.
- Nothing under `src/user/desktop/` changes.

## 13. Not settled: for the owner

- **Q1. X2 comes after X3.** Composition and the mark rule (parent 1.5 steps 2 and 6) need X2's UAX #29 clusters and `Compose`, and the composition data, which is X2's with T7's oracle. *Recommendation:* X3 ships the mark glyphs, x-height and the interim drawing; steps 2 and 6, with `ffnt.py`'s matching part, move to X2. *Alternative:* X3 waits for X2, which delays M42 A2.
- **Q2. Console between X3 and X4.** A lone combining mark changes from a box to a blank cell. Is that acceptable?
- **Q3. Parent question 4 (equal-width digits as a style) is open.** X3 builds the data and honours `Style::tabular`, but no control sets it, so no picture shows it.
- **Q4. HarfBuzz as a tool.** `kerning_reference.txt` is made once with a developer's `hb-shape` (11.4.3 here), and the optional `fonts.kerning_hb` uses whatever `hb-shape` is installed. Should it skip when the installed version differs from the one in the file's header? *Recommendation:* yes.
- **Q5. Who looks at the re-pin pictures in X3e:** the owner or the coordinator? The plan says "looked at", not by whom.
- **Q6.** The parent's status names are kept: unsorted substitutions and section-size mismatches give `range`, not `order` or `layout`. Confirm, or change the parent's 1.4.

### Critical files for implementation
- /Users/marksinkovics/workspace/workspace_os/FeatherOS-text/src/user/text/font_data.cpp
- /Users/marksinkovics/workspace/workspace_os/FeatherOS-text/src/user/text/shape.cpp
- /Users/marksinkovics/workspace/workspace_os/FeatherOS-text/src/user/text/layout.cpp
- /Users/marksinkovics/workspace/workspace_os/FeatherOS-text/tools/fonts/generate.py
- /Users/marksinkovics/workspace/workspace_os/FeatherOS-text/tools/fonts/ffnt.py
