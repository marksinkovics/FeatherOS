# Text shaping and accessibility (design)

**Scope.** Two things the core apps (M44) stand on: what a string of text means on the screen (Part 1), what a widget means to a program that is not looking at the screen (Part 2), and where the two meet (Part 3). Checked against `feat/gui-design` at `665ab3a` (M41 A1 to A4 merged); the window server and its client library were read on `feat/compositor-server` at `a289447` while its C2 was being written, so their names may still move. M40, M41 A5 and A6, and M42 to M45 exist only as designs or plans. Revised 2026-11-30 for the owner's answers of 2026-11-29 (East Asian text, typing, the lane of X1 and Y1); for it M41 A5a was read uncommitted on `feat/toolkit-windows` ("the windows lane" below), and the kernel's memory objects on `feat/gui-design`.

**Goals.**
1. Latin, Greek and Cyrillic text that a reader of those scripts calls correct: clusters, words, line breaks, kerning, decomposed letters, equal-width digits where columns need them. Chinese, Korean and Japanese text shown whole (1.4.1), and typed later (1.11).
2. One meaning of "character", "word", "line" and "cell" for the toolkit, the console, the Terminal, the line editor, `vi` and the accessibility tree.
3. Bounded work and memory for any bytes: file names, window titles, network text.
4. Interfaces that take right-to-left text, fallback fonts and uncommitted typed text later without changing a control or moving a protocol number.
5. A semantic tree of every window, readable and operable from another process, and the same tree for tests and scripts.
6. The desktop usable with the keyboard alone, at 2x to 8x zoom, with sticky and slow keys, and narrated without sound.

**Non-goals.** A run-time OpenType engine, a TrueType or CFF reader or a hinter in the system (outlines converted by the generator are drawn by M37's renderer); Indic, Thai and Arabic-Nastaliq shaping; colour emoji; hyphenation; vertical text; squeezed East Asian punctuation; old Hangul; conversion between Simplified and Traditional characters or to Hanja; input methods from third parties, and typing on the text consoles; locale-aware collation; speech; a braille driver; mirroring the interface for right-to-left languages; a magnifier that re-renders (that is M45's interface scale).

**Done when** (per step, section 8): its unit tests, `quality.sh check`, its smoke modes on both architectures; the full matrix after X3, X4, X7a, X7c, X10b and Y2.

## 0. Current state

Each row was read in the code. Font facts come from the pinned sources in `tools/fonts/sources/`, read with a throwaway table reader that is not committed.

| Where | What it does | Consequence |
|---|---|---|
| `src/user/text/utf8.h:59-71` | `DecodeNext`, `CellCount` ("one per sequence"), boundaries "found from its start" | A character is a code point everywhere |
| `src/user/text/font_data.h:30-39`, `docs/design/M34.md:57-75` | Glyph: code point, bitmap, bearings, advance. Header 64 bytes, full. "No kerning in version 1" | Kerning needs a new version |
| `src/user/graphics/font.cpp:21-24,184-213` | `Advance` per code point (0 for C0 and DEL), `MeasureText` sums them | |
| `src/user/graphics/canvas.cpp:498-545,559-610` | `DrawRun`: one glyph per code point, record 0 when missing; the ellipsis cuts at a code point | A decomposed `ő` draws `o` and a box |
| `src/user/ui/text_buffer.h:17`, `text_buffer.cpp:28-39,47-69` | "A character is one code point"; word kinds from hand ranges, "since there is no Unicode table to tell" | |
| `controls/text_field.cpp:177-210` | `PrefixWidth` and `OffsetAt` sum advances from offset 0 | Measuring is written again in each control |
| `controls/text_area.cpp:316-345,366-412,414-449`, `text_area.h:189` | Breaks only after U+0020; `PatchWrap` restarts two lines before the edit; `WidthOf`, `OffsetAtX`; `m_upstream` already tells the two sides of a wrap apart | The affinity bit exists |
| `controls/label.cpp:113-181,221-262` | `WrapParagraph` at spaces; `Lines` computed again in `Measure` and in every `Paint` | No layout is kept |
| `src/user/ui/controls/*.cpp` | About 80 lines in 11 files call `MeasureText`, `DrawText` or `Advance` directly | The retrofit surface |
| `src/user/ui/fonts.cpp:42-65`, `tokens.cpp:304-311` | One font per `TypeRole`, the console font if the file is missing; no scale, no chain | |
| `controls/list_view.cpp:25`, `table_view.cpp:93` | A case fold of its own; sorting by bytes with ASCII lower-casing | |
| `src/kernel/framebuffer/term.h:88-89`, `term.cpp:153-194` | A cell is a 21-bit code point and attributes from bit 24 (bits 21 to 23 free); every code point takes one cell; C1 dropped; no query is answered | |
| `src/kernel/terminal/terminal.cpp:45-46`, `src/user/line_editor.cpp:186-195`, `vi_editor.cpp:431-439` | Erase removes one unit and one cell; columns by `CellCount`; `vi` counts bytes | Three places hold the width rule |
| `src/kernel/CMakeLists.txt:131-132` | The kernel compiles `text/font_data.cpp` and `text/utf8.cpp` | New shared files must not allocate |
| `initramfs/fonts/` | Ten files, 1 199 214 bytes; `sans-16` has 721 glyphs, em 13, ascent 13, descent 3 | |
| `src/user/text/font_data.h:44`, `font_data.cpp:149,174-181,197-251`, `src/user/graphics/font.cpp:85-126` | A font file is at most 4 MiB. `Font::Load` reads it whole into `malloc` memory; `Parse` checksums every byte and walks every record three times; a monospace file refuses any advance but the cell (`font_data.cpp:247`) | A large font would cost each program its size and a full pass at every start; no wide glyph in version 1 |
| `src/libc/include/sys/mman.h:24-33,39-44`, `src/kernel/process.cpp:1446-1463`, `src/kernel/memory/user_mappings.cpp:359-384`, `docs/design/M36.md:20` | A memory object is mapped shared by any holder of its descriptor, writable if it asks; its pages are charged to the process that sized it, not to those that map it; sealing was left out | Sharing exists; nothing stops a receiver from writing |
| `src/user/graphics/outlines.h:22-24,120-129`, `outline_cache.h:25` | `.fvo`: flattened polylines, 8 bytes a point, 8192 points a drawing, 65 536 a file, 4 MiB; a 2 MiB cache per thread | Not a format for 30 000 glyphs |
| `src/kernel/CMakeLists.txt:141`, `src/kernel/filesystem/vfs.cpp:43`, `build.sh:343-354` | The console font is compiled in (`mono-16`, 36 294 bytes of font data); `/system` is the initramfs, which holds the fonts (`initramfs.tar` is 81.9 MB in an x86-64 Debug build) | A font in `/system/fonts` is in RAM from boot |
| Windows lane: `wire/messages.h:13,52,71,84-86`, `wire/messages.cpp:16-50,220-223`, `compositor/server.cpp:845`, `client/connection.cpp:562`; `docs/design/M39.md:59` | `Version` 2; `PlacePopup` 15, `PopupDone` 118; roles 1 to 3; each end accepts only its own version; an unknown opcode is an error | A new message raises `Version` for everyone; there is no older client |
| `src/user/ui/window.cpp:764-858`, `widget.h:121-122`, `host.h:32-40`, `event.h:86-99` | A key goes to the widgets' `OnKey`, then Tab, then shortcuts, then through the key map to `OnText(char32_t)`; a host has no call about text input | Typed text is one code point at a time, made in the client |
| `tools/fonts/generate.py:117-134,186-205` | The repertoire; FreeType light hinting, advances rounded to pixels | FreeType reads no GPOS |
| Inter 4.0 | GPOS `kern` (2 lookups), `mark`, `mkmk`; GSUB `tnum`, `calt`, `ccmp`, **no `liga`**; 66 marks in U+0300-036F; no Hebrew, Arabic, Devanagari, kana or Han. Digits are proportional: 833 to 1323 of 2048 units, in `sans-16` 8, 5, 8, 8, 9, 8, 8, 8, 8, 8 px | A clock or a numeric column jitters |
| JetBrains Mono 2.304 | No `kern`; `calt` with 154 lookups (code ligatures); 23 marks | |
| Kerning, measured | 34 674 pairs among the covered glyphs. At `sans-16` 13 854 round to a pixel or more (-2 to 2 px), at `sans-64` 32 656 (-9 to 7). As a class matrix: 92 x 95 bytes at 16, 113 x 113 at 64 | 8 to 13 KiB a file |
| `src/user/ui/event.h:125-156`, `widget.h:129-134`, `label.h:42` | `Role` (28 values, "for tests and later for accessibility"), `SetRole`, `SetLabel`, `Find(role, label)` | The whole of today's semantics |
| `tabs.h:63`, `segmented.h:57`, `list_view.h:56-60,89-105`, `table_view.h:140-162`, `icon_grid.h:104-131` | Tabs, segments, rows, cells and icons are not widgets; items are named by index | No identity that survives a sort or a removal |
| `window.h:53,85-97`, `root.h:98-99`, `table_view.cpp:730-781` | Shortcuts, focus (tree order), reduce motion; no key sorts a table; nothing in `src/user/ui/` opens a context menu from the keyboard; no protected field | |
| `src/user/desktop/wire/messages.h:16,19,91,131,245,372`, `messages.cpp:134` | Messages of 1024 bytes at most, one fixed string each; titles of 128 bytes, valid UTF-8 with controls allowed; `ThemeFlagReduceMotion`; `Output.scale` in thousandths; `app_id` is what the client says | |
| `docs/design/M40.md:34,159,354` | `SeatHost::TakeKey`; a title "right-to-left, or with control characters: one glyph per code point, the font's missing glyph" | |
| `seat.cpp:74-78` (server branch) | With `--ctrl-alt-super`, Control and Alt together are Super | `Super+Alt+key` cannot be told from `Super+key` on the development host |
| `src/libc/include/sys/socket.h:49-51` | `SO_PEERCRED` gives the peer's process ID | Roles can be tied to a process |
| `src/kernel/`, `docs/ideas.md:92`, `GUI.md:318` | No sound driver; sound is an idea; the Sound pane shows as unavailable | No speech |
| `GUI.md:363`, `gui-plan.md:479` | "A screen reader is out of scope, but the toolkit should keep a role and label"; M45 item 4 | This document widens that |
| `src/user/ls.cpp` | Prints names as they are (no `isatty`, no escaping) | A file name can drive the terminal |

## Decisions

**Owner (standing):** nothing external but Limine and the Swift sources, build inputs pinned; C++; integers only in pixel paths; new desktop behaviour and shortcuts follow macOS with Super as Command.

**Owner, 2026-11-29 (final):**

- **O1. Chinese, Japanese and Korean text are wanted.** Display first. Typing is designed now (1.11) and built after M45: Korean first, then Chinese and Japanese, whose conversion dictionaries bring a licence question.
- **O2. Coverage:** the whole main Han block U+4E00-9FFF (20 992), all 11 172 Hangul syllables, kana, and the punctuation and fullwidth forms such text needs (1.4.1).
- **O3. Simplified Chinese forms ship first.** The fallback list names a language per font, so other regional forms are further font files; a language setting comes later.
- **O4. X1 and Y1 are one lane of their own,** cut after M41 A5b is in `feat/gui` and merged before M41 A6a pins the gallery.

**Text:**

- **D1. A script is supported whole or drawn as boxes.** In scope: Latin, Greek, Cyrillic from X1 to X4; Han, Hangul and kana from X7c (O1, O2). Everything else keeps its clusters, its width and its logical order, and shows one missing box per cluster. Arabic letters unjoined and left to right would be worse than boxes.
- **D2. Unicode's own algorithms, whole:** UAX #29 clusters and words, UAX #14 line breaks, later UAX #9, over tables generated from the pinned Unicode Character Database 18.0.0. A subset cannot be checked against Unicode's test files; the whole costs about 28 KiB of tables (measured: all properties in one three-stage table).
- **D3. No rule looks across a span.** A span is a hard line, or 16 KiB of one, cut at a code point. Every scan, table of clusters and later every bidi run is at most one span.
- **D4. One shaper.** `Text::Shape` turns bytes into positioned clusters; measuring, drawing, hit testing and the caret read its result, so they cannot disagree. `Font::MeasureText`, `Canvas::DrawText` and `Surface::DrawText` call it.
- **D5. Kerning in whole pixels, from GPOS, in the proportional family only.** Pre-rendered bitmaps have one position per pixel. The prototype's browser kerns Inter, so this brings the gallery nearer to it.
- **D6. No ligatures.** Neither source has `liga`; `calt` (Inter's raised colon, JetBrains Mono's code ligatures) is not applied.
- **D7. A combining mark joins its base** into the precomposed glyph when the font has it (200 pairs over 13 marks in today's repertoire); otherwise the mark's own glyph is placed over or under the base by a rule (1.5). At most 8 marks of a cluster are drawn.
- **D8. FFNT version 2,** the only version read once the files are regenerated: kerning classes, substitutions, x-height, glyphs without a code point.
- **D9. Equal-width digits are a style flag** (`tnum` glyphs), for clocks, tables and the Task Manager, instead of switching those to `mono-16` (`GUI.md` section 3).
- **D10. Font fallback is per cluster,** through a chain of at most 4 fonts ordered by the text's language (D37); a cluster no font holds whole is one box. X1 ships one entry, X7c the second.
- **D11. A style names a weight; only Regular exists,** and Bold resolves to it. No smeared bold.
- **D12. Bitmaps up to a 64 px line; larger sizes are drawn at run time from outlines** with M37's renderer (step X6, M45), unhinted, which is fine from 80 px. The alternative, eleven more bitmap sizes for 125% to 400%, is about 5.3 MB (scaled from today's files by area).
- **D13. The layout object is the cache.** A widget keeps its `Layout` until its text, style or width changes. No process-wide run cache until section 7's numbers ask for one.
- **D14. A caret is an offset and an affinity; Left and Right move on the screen.** `TextArea` already has the affinity bit for wraps.
- **D15. Backspace removes the last code point of the cluster before the caret,** the whole cluster when it is CR LF, starts with an emoji or a regional indicator, is a Hangul syllable (composed or in jamo), or ends in a variation selector. Delete removes the whole cluster after the caret.
- **D16. The console's unit is the cell, not the cluster:** a code point of width 1 or 2 with the width-0 code points after it. One function gives the width; the kernel gets no UAX #29.
- **D17. Bidirectional text is designed here and built later** (1.7). Until then no control character can reorder anything, because nothing reorders.
- **D18. Foreign text has a type.** A string from another process, a file system or the network is a `Text::Foreign`; the only way to draw it applies the untrusted policy (1.9). The party that draws decides, never the sender.
- **D19. Programs that print names to a terminal escape them** (`Text::TerminalSafe`), and the shared VT core never answers with text the stream supplied.

**East Asian text and typing** (added 2026-11-30; alternatives in 1.4.1 and 1.11):

- **D34. One font file per regional form, holding an outline of every glyph and one hinted bitmap strike for the 16 px line.** Body and Mono text is drawn from the strike, every other size from the outlines by M37's renderer through a glyph cache in each process. Measured on stand-ins: 15.8 MB, against 85.2 MB for bitmaps at six sizes.
- **D35. One read-only copy in memory.** A font service, `fontd`, reads the file into a memory object, seals it and hands the descriptor to whoever asks. Sealing is a kernel addition (X7a): today every holder of a descriptor can map it writable.
- **D36. A large font is checked whole once, by the service, and again per glyph by every reader.** A reader's memory safety rests on its own bounds checks, never on the service or the seal.
- **D37. The language of a string chooses the Han font, not its content.** A style's language if set, else the system's. With one file there is nothing to choose; the rule for unlabelled text is fixed now (1.4.1).
- **D38. Line and word rules without a dictionary.** Kinsoku is UAX #14's own (CJ as NS). Hangul breaks at spaces, not between syllables. Word commands treat a run of Han, or of Hiragana, as one unit.
- **D39. The kernel's console shows a wide box for Han, Hangul and kana.** The toolkit and the Terminal get the full fallback.
- **D40. Typing goes through the compositor to one input-method process.** The method owns the composition, the field a display copy, the server neither. A composition that ends any other way than by a commit leaves what was on the screen in the text.
- **D41. A field asks for the input method; nothing gets it by default.** A protected field never asks. The role needs `Service`. The method cannot make a key.
- **D42. The protocol numbers and the toolkit's hooks for typing are fixed now** (1.11) and built in X10.

**Shared:**

- **D20. Every offset is a UTF-8 byte offset on a cluster boundary:** buffer, layout, wire, tree. A receiver floors what it is given.
- **D21. What is named is what is drawn:** a node's name is the string its widget lays out, after the same policy, whole even where the picture is cut by an ellipsis.

**Accessibility:**

- **D22. The tree is pulled, not pushed.** A reader asks for a node, a range of children, a piece of text. The client sends only small change events. Neither side ever holds a tree it did not ask for.
- **D23. It goes through the compositor,** on the window connection, as new messages. The compositor knows the windows, the focus and who was started by whom; an app never learns who asks and needs no second socket.
- **D24. A node's identity is (widget id, sub id).** The widget id comes from a process-wide counter at construction; the sub id is the control's own key for an item.
- **D25. A collection shows a window of its set.** A list of 100 000 rows lists the rows on the screen and the selected one, with the set's size and each row's place.
- **D26. An action runs the keyboard path's code.** There is one `Activate` per control.
- **D27. A protected value never leaves its process:** the toolkit has no code path that serializes it.
- **D28. The compositor owns** the desktop and window nodes, the decorations' nodes, the focus, privilege, the highlight ring, zoom and the key filter. **A client owns** the tree below its surface.
- **D29. Zoom is an output transform by a whole factor,** 2 to 8. Input is untouched.
- **D30. Sticky and slow keys are a filter in front of the seat,** so they hold on the lock screen and need nothing from a client.
- **D31. There is no sound path, so the narrator writes:** a strip on the screen and lines on standard output. Braille and speech would be further outputs of the same utterance stream.
- **D32. Tests and scripts use the same tree** (`uitest`, `DumpTree`), so the tree is exercised on every run, not only when someone needs it.
- **D33. High contrast stays a theme and reduce motion a theme flag** (2.6): no second switch.

**Alternatives weighed:**

| Alternative | Why not |
|---|---|
| HarfBuzz, ICU, FreeType at run time | External code |
| A run-time GSUB and GPOS engine of our own | The only way to Devanagari; an estimated 4 000 to 6 000 lines plus a syllable shaper, and bitmaps for every unencoded glyph. Not for three scripts that need none of it |
| Hand ranges, extended (today's way) | No outside oracle; each new block is a new guess |
| A cluster is a code point | Decomposed names from other systems break; a caret lands inside an emoji |
| Kerning as a sorted pair list | 69 KiB at `sans-16` to 163 KiB at `sans-64`, against 8 to 13 KiB as a matrix |
| Sub-pixel glyph positions | Four bitmaps per glyph |
| Compose text to NFC when it enters | Changes file names and saved files; composition is for display only |
| Pushing the whole tree to the reader | Unbounded for a hostile client, wasted for an idle reader |
| A reader that connects to each app | A second listener and a trust decision in every program |
| The compositor keeping a copy of every tree | Memory a client controls, inside the one process that must not die |
| Zoom by asking clients to redraw larger | That is the interface scale; zoom must work with a client that hangs |
| Forced cluster ends after 30 marks | Not decidable when scanning back; the span and the drawing cap bound the same cost |

## Part 1. Text

### 1.1 Scope by script

| Script | State after X1 to X4 | A reader would say | To finish |
|---|---|---|---|
| Latin as far as Latin Extended-A (Hungarian included), monotonic Greek, Cyrillic | Clusters, words, line breaks, kerning, decomposed letters, equal-width digits | Correct. Wrong: lists are not in dictionary order (1.10), no hyphenation, `ő` cannot be typed before M45's layouts | – |
| Vietnamese, Latin Extended-B and Additional, polytonic Greek | Boxes | Not supported | A line in the repertoire: Inter has 462 glyphs in the two Latin blocks, about +0.6 MB (estimate) |
| Chinese in Simplified forms, Korean, Japanese kana (after X7c; before it, wide boxes in the right cells) | The repertoire of 1.4.1, 2 cells wide, kinsoku, Hangul broken at spaces, decomposed Hangul composed | A reader of Simplified Chinese: correct. Korean: Hangul correct, Hanja in mainland shapes. Japanese: kana correct, kanji in mainland shapes (直, 骨, 海 look foreign), readable, "a Chinese font". Traditional Chinese: every character is there, drawn to the mainland standard, not Taiwan's or Hong Kong's. For all: punctuation is not squeezed, lists are in code point order, nothing can be typed, the text consoles show boxes | Regional files X7d; typing X10 to X12 |
| Hebrew | Boxes in logical order | Unreadable, not garbled | X8 |
| Arabic, Persian | Boxes | Unreadable, not garbled | X9; Nastaliq never |
| Devanagari and other Indic scripts, Thai, Khmer | Boxes; clusters right, so editing is safe; Thai breaks only at spaces | Not supported | Not planned (the engine above; Thai also needs a dictionary) |
| Emoji | One wide box per sequence, one caret stop | No emoji | Not planned: 4-bit coverage has no colour |

### 1.2 Unicode data and segmentation (X2)

- **Data.** `tools/text/unicode.py` reads the pinned files and writes `src/user/text/unicode_tables.cpp` (committed, as `tokens.cpp` is): a three-stage table (2176 two-byte entries, 32-entry middle blocks, 16-entry leaves) to a `uint32_t` record per distinct value: grapheme class with `Extended_Pictographic` and `InCB`, word class, line class, width, bidi class, joining type, and a script of five values (Han, Hiragana, Katakana, Hangul, other). Measured: 25 KiB without bidi class and joining type, 28 KiB with; the script field is not in that trial and is measured at X2 against section 7's 32 KiB. The kernel gets `text/console_tables.cpp` instead: 508 width ranges (4 KiB) and the 200 composition pairs (2 KiB); X7b adds the 58 kana pairs with U+3099 and 309A. Hangul needs no table (1.4.1).
- **Licence and the house rule.** The files are data under the Unicode License v3 (use, copy, modify and distribute, with the notice kept in the copy or its documentation). They stand where the font sources stand: not code, pinned by SHA-256 in `tools/text/sources.txt`, credited in `docs/licenses/unicode.txt` and in the generated file's header. The algorithms are ours. Committed (under 1 MB): the licence, `GraphemeBreakTest.txt` (137 KB), `WordBreakTest.txt` (322 KB). Fetched by `build.sh` into `deps/ucd-18.0.0/`, as the Swift sources are: the property files (4.7 MB), `LineBreakTest.txt` (3.2 MB), `NormalizationTest.txt` (2.9 MB), `emoji-test.txt` (0.7 MB), and with X8 `BidiTest.txt` and `BidiCharacterTest.txt` (14.8 MB). A test whose file is absent exits 77 and `check.sh` prints the skip. Question 3.

```cpp
namespace FeatherOS::Text
{
// No allocation. `text` need not be valid: each maximal invalid subpart counts as U+FFFD.
constexpr size_t SpanLimit = 16 * 1024;
size_t SpanStart(std::string_view text, size_t offset);   // after the last '\n', then in SpanLimit steps
size_t NextCluster(std::string_view span, size_t offset);
size_t PreviousCluster(std::string_view span, size_t offset);
size_t NextWord(std::string_view span, size_t offset);     // UAX #29 boundaries
size_t PreviousWord(std::string_view span, size_t offset);
bool IsWordLike(std::string_view span, size_t begin, size_t end);  // holds a letter or a digit
enum class Break : uint8_t { None, Allowed, Mandatory };
class LineBreaker                                          // UAX #14, forward over one span
{
public:
    // keep_hangul_words: H2, H3, JL, JV and JT count as AL (UAX #14's Korean tailoring). False is
    // the default algorithm, which T3 checks.
    explicit LineBreaker(std::string_view span, bool keep_hangul_words = true);
    bool Next(size_t* offset, Break* kind);                // every cluster boundary, in order
};
uint8_t CellWidth(char32_t code_point);                    // 0, 1 or 2; kernel too
char32_t Compose(char32_t base, char32_t mark);            // 0 when there is no pair; Hangul L+V and
                                                           // LV+T by arithmetic; kernel too
}
```

- **Clusters:** UAX #29 extended, rules GB1 to GB13 with GB9c. `PreviousCluster` looks back at most 64 code points for a sure boundary (a control, or an ordinary letter that follows anything but a `Prepend`), else starts at the span's start, and walks forward.
- **Words:** `Ctrl+Left` and `Ctrl+Right` go to the next boundary that ends or starts a word-like segment (the end of a word going right, as today). A double click selects the segment under it. `a.b` becomes one word and `can't` too (WB6, WB7); `text_buffer.h:85-88` says three today. This is the behaviour of other desktops.
- **Words without a dictionary (D38).** UAX #29 makes every Han character and every Hiragana letter a segment of its own, a Katakana run one segment, and a Hangul run between spaces one segment. The boundaries stay Unicode's, so T2 stays whole. The commands add one rule: `NextWord`, `PreviousWord` and a double click take a maximal run of segments of script Han as one unit, and likewise a run of Hiragana; iteration marks and U+30FC stay with the run before them. In Japanese that stops at each change between kanji and kana; in Chinese at punctuation. *Not taken:* one character per unit (the default; then `Ctrl+Right` equals Right), a dictionary (megabytes, and a licence).
- **Line breaks:** the default algorithm with LB1's resolution (AI, SG, XX and SA to AL; CJ to NS). Only boundaries that are also cluster boundaries count. That is kinsoku in its strict form: a break is allowed between two ideographs or kana, but no line starts with a closing bracket, a stop, a small kana, U+30FC or an iteration mark, and none ends with an opening bracket (LB13 to LB16, LB21). **Hangul breaks at spaces** (`keep_hangul_words`): a label broken inside a Korean word reads worse than a ragged edge, and a word wider than the line still breaks at a cluster (1.6). *Not taken:* the default, a break between any two syllables, which is right for justified book text; it is one flag away.
- **Width:** 0 for general categories Mn, Me and Cf (but U+00AD) and Hangul medials and finals; 2 for East Asian Wide and Fullwidth; 1 otherwise, ambiguous and unassigned included.

### 1.3 Bounds for hostile text

| Input | Bound |
|---|---|
| Any scan back, any table of clusters, any bidi run | One span, 16 KiB |
| A cluster of 100 000 marks | One caret stop; 8 marks drawn; its advance is the base's |
| A line of 256 KiB without a newline | 16 spans; a cluster or a kerning pair across a span boundary is split there |
| Invalid UTF-8 | U+FFFD per maximal subpart, as M34 D12 |
| A string for a title, a name, a tooltip | Cut at a cluster boundary to the caller's cap before shaping |
| A cluster longer than 65 535 bytes | Cannot exist: a span is smaller |
| Layout memory | 12 bytes per cluster of the spans in use (1.6) |

### 1.4 Fonts (X3, X6, X7)

**FFNT version 2,** little-endian. The first 64 bytes are version 1's with version 2 and header size 96, then:

| Bytes | Field |
|---|---|
| 2, 2 | x-height and cap height in pixels |
| 4 | Encoded count: records below it are sorted by code point as before; records from it on have code point `0xFFFFFFFF` and are reached only by a substitution |
| 8, 8 | Offset and size of the kerning section, and of the substitution section (0, 0 for none) |
| 8 | Reserved, zero |

- **Glyph record,** still 20 bytes: the reserved `u16` becomes `u8` first-class and `u8` second-class for kerning, 0 for none.
- **Kerning section:** `u8` rows R, `u8` columns C, `u16` zero, then R x C `i8` pixels by row, padded to 4. Row 0 and column 0 are zero. The adjustment after glyph *a* before glyph *b* is `matrix[a.first * C + b.second]`.
- **Substitution section:** `u32` count, then 8-byte records sorted by feature and source: `u8` feature (1 tabular; 2 to 5 reserved for isolated, initial, medial and final forms), `u8` zero, `u16` source record, `u16` target record, `u16` zero.
- **Flags:** bit 0 monospace as before; then every advance is 0, the cell or twice the cell.
- **New refusals:** `version` for 1; `layout` for the new sections as for the old; `range` for a class not below R or C, a section whose size is not its counts', a record index not below the glyph count, an unknown feature, unsorted substitutions, a kerning value beyond half the line height, a kerning section in a monospace file, an unencoded record with another code point than `0xFFFFFFFF`.
- **Generator.** New `tools/fonts/opentype.py`, ours, about 350 lines: the GPOS `kern` feature of the default language system (pair adjustments, formats 1 and 2, extension lookups; only the first glyph's advance change, anything else is reported), and GSUB single substitutions for `tnum`. Pixels are the units times the file's em over the units per em, rounded half away from zero. Rows and columns with equal contents share a class. The 13 marks U+0300-0304, 0306-0308, 030A-030C, 0327 and 0328 join the repertoire with advance 0; Inter has no U+030B of its own (its `ő` and `ű` are whole letters), so a double acute on any other base is a box, and the generator reports it as it reports M34's gaps. `ffnt.py`'s reference renderer applies kerning, composition and substitution the same way, in Python.
- **Size.** The six sans files gain 63 KiB of kerning together (the measured matrices) and under 3 KiB of marks and digits each; the mono files only the header and their marks. `console_font.c` grows by the header's 32 bytes and its 13 marks.
- **Styles.** `struct Style { Family family; uint16_t line_px; Weight weight; bool tabular; LanguageId language; }` (`language` 0: the system's). `UI::StyleOf(TypeRole, scale)` replaces `FontOf(TypeRole)`: the role's line height times the scale in thousandths, then the nearest size not above it that exists. A `Root` holds its scale (1000 until M45), so no control names a font.
- **Chain.** `Text::FontSet` holds `Text::Face`s: the style's FFNT file, read into the process as today (the ten files are 35 to 407 KiB), and up to three fallbacks from `/system/fonts/fallback.conf`, a line each: `sans mono: cjk-sc zh-Hans` (the families it serves, the file, the language whose forms it draws). A fallback is asked for on the first cluster the first font lacks and skipped when it cannot be had. Its glyphs sit on the first font's baseline at the first font's em; the generator proves that their ink stays inside the first font's line box at every size (I26), so nothing is clipped. In a monospace set a fallback glyph's advance is `CellWidth` times the cell and its ink is centred in it.
- **Scale (M45).** Body and Mono have a file at every scale but Mono at 300% and 400% (`mono-48`, `mono-64`: about 0.65 MB). Larger roles take sizes above 64 from `sans.fvo`, an outline file per family in M37's format (flattened curves; an estimated 45 000 points and 0.4 MB, under that format's 65 536 points but not by much), drawn by `OutlineRenderer` and cached per glyph and size; kerning there is scaled from units, not from a matrix. East Asian text at a scale above 100% needs no new file: its outlines serve every size.

#### 1.4.1 East Asian fonts (X7a to X7d)

**Repertoire** (O2): 32 752 code points in one file per regional form. Counts are Python's `unicodedata` (Unicode 17.0.0) over each block; X2's tables count them again for the pinned version.

| Block | Count | Beyond "a wide glyph" |
|---|---|---|
| CJK Unified Ideographs U+4E00-9FFF | 20 992 | Class ID: a break on either side unless kinsoku forbids it |
| Hangul Syllables U+AC00-D7A3 | 11 172 | D38 |
| Hiragana, Katakana, Katakana Phonetic Extensions | 93, 96, 16 | U+3099 and 309A join their base through 58 composition pairs |
| CJK Symbols and Punctuation U+3000-303F | 64 | Kinsoku (1.2) |
| Halfwidth and Fullwidth Forms U+FF00-FFEF | 225 | Fullwidth is 2 cells, halfwidth 1 |
| Hangul Compatibility Jamo U+3131-318E | 94 | What a Korean keyboard shows before a syllable is complete (1.11) |

- **Conjoining jamo (U+1100-11FF)** have no glyphs of their own. A cluster of modern jamo, L V or L V T (UAX #29 makes it one cluster), is composed by arithmetic, `0xAC00 + (L * 21 + V) * 28 + T`, and drawn as that syllable: a file name stored decomposed, as macOS stores it, reads right, is one caret stop and 2 cells. A lone modern jamo is drawn with its compatibility glyph through a table of 67 entries (19 L, 21 V, 27 T). Old Hangul, and any cluster that does not compose, is one box (D1).
- **U+3000** is a 2-cell advance without ink. Its class is BA: a line may end after it. It does not hang at a line's end as U+0020 does, is never trimmed and is not word-like. `Untrusted` leaves it as it is.
- **Halfwidth kana (U+FF61-FF9F)** have 1-cell glyphs. U+FF9E and FF9F extend the cluster before them but have an advance: an extending code point with an advance is drawn after its base, not over it, and the cluster's advance is the sum; on the console it takes its own cell (D16). Nothing folds halfwidth to fullwidth, in display, search or `CompareNames`.
- **Iteration marks** (U+3005, 303B, 309D, 309E, 30FD, 30FE) and U+30FC are letters with glyphs and class NS: no line starts with one. **Variation selectors** (U+FE00-FE0F, E0100-E01EF) stay in their cluster, have no width and choose nothing: the base glyph is drawn. Regional forms are chosen by language, never by a selector.
- **Ambiguous-width characters** (`…`, `—`, `“`) stay narrow and come from the first font. **Punctuation is not squeezed:** `。」` is two full cells.

**Storage, measured.** No source font is in the repo and nothing was downloaded, so two fonts installed on the development machine stood in, read where they are and copied nowhere: Hiragino Sans GB W3 (all 20 992 Han, kana, punctuation) and Apple SD Gothic Neo Regular (Hangul); 32 584 glyphs. A throwaway C program, not committed, rendered them as `generate.py:186-205,594-598` renders Inter (em 5/6 of the line, FreeType light hinting, 4 bits, cropped). MB are 10^6 bytes.

| Storage, MB per line height | 16 | 20 | 24 | 32 | 48 | 64 | Sum |
|---|---|---|---|---|---|---|---|
| FFNT records and 4-bit bitmaps | 3.48 | 4.81 | 6.51 | 10.44 | 22.09 | 37.87 | 85.2 |
| The same, deflated in blocks of 256 glyphs | 2.41 | 3.04 | 3.73 | 5.06 | 7.81 | 10.61 | 32.7 |
| 2-bit coverage | 2.21 | 2.85 | 3.67 | 5.86 | 11.78 | 19.66 | 46.0 |
| Runs of equal nibbles, a byte a run | 4.37 | 5.69 | 7.04 | 9.97 | 15.87 | 21.58 | 64.5 |
| Outlines, every size: 4 621 771 points in 201 126 contours (142 a glyph, at most 649), as deltas of one or three bytes in font units with two tag bits a point | | | | | | | 12.31 |
| Outlines as `.fvo` has them (flattened to 1/4096, 8 bytes a point) | | | | | | | 92.3, and 11.28 million points against the file's 65 536 |

Hinting, the same run, over the Han block: the share of ink pixels with a coverage of 12 of 15 or more is 16.4% with FreeType's light hinting (what a strike holds) and 11.9% unhinted (what drawing an outline gives) at the 16 px line; 36.6% and 23.0% at 20; 38.8% and 30.5% at 24; 42.9% and 40.1% at 32. Looked at enlarged: at the 16 px line unhinted strokes are grey and common characters still read; from 24 the two are close; the densest characters (鬱, 龘) are blots at 16 either way.

**D34, the file.** `/system/fonts/cjk-sc.ffnc`, format `FFNC` version 1, little-endian, about 15.8 MB (3.48 for the strike and 12.31 for the outlines, both measured above).

| Alternative | Why not |
|---|---|
| Bitmaps at all six sizes | 85.2 MB; five of the six files pass the 4 MiB limit; M45's scales would add more |
| Deflated or 2-bit bitmaps | Still 32.7 or 46.0 MB; an inflater of ours in every program, or coarser edges |
| Outlines only | 12.3 MB, 3.5 less; but Body and Mono, where nearly all text is, would be the unhinted figures above |
| Strikes at 16 and 20 | 20.6 MB; headings gain most from hinting (36.6% against 23.0%) but are a few words. Question 10 |
| `.fvo` as it is | Two orders of magnitude over its point limit; flattening costs 7.5 times the bytes |

- **Header,** 64 bytes: magic `FFNC`, version, file size, units per em, glyph count (at most 65 535, so `Cluster::glyph` holds it), a language tag of 8 bytes, the five sections' offsets and sizes in a table that follows, an FNV-1a checksum as FFNT has.
- **Ranges:** records of 8 bytes sorted by code point (first code point, count, first glyph). Han and Hangul are one range each, so a lookup is a binary search over a few dozen records.
- **Outline index and data:** 8 bytes a glyph (offset, advance in font units); per glyph the contours' point counts, the tag bits (on the curve, quadratic or cubic control) and the deltas. Curves are kept, not flattened.
- **Strikes:** at most 4, each a line height, an em in 1/64 px, and 8 bytes a glyph (bitmap offset, width, height, left, top) over 4-bit rows as in FFNT. Version 1 has one, for the 16 px line.
- **Limits:** 32 MiB a file, 1024 points and 64 contours a glyph (the largest measured has 649 points), 4096 ranges.
- **Drawing.** At the 16 px line a glyph is its strike bitmap, read in place. At any other size its curves are flattened in fixed point to 1/8 px, at most `MaximumDrawingPoints` (`outlines.h:128`), filled by `RenderOutlineMask` and kept in `Text::GlyphCache`: one per process, 4-bit masks keyed by file checksum, glyph and em, least recently used out at 512 KiB (about 4 000 glyphs at the 20 px line, 1 700 at 32).
- **D36, checking.** `fontd` checks the whole file once: size, checksum, sections, every record. A reader checks the header and the section table (constant work) and then each glyph when it draws it: the range, the index entry and the strike or outline record are copied, compared with their section's size, and only then followed. A glyph that fails is the box. `Parse`'s pass over every byte in every program (`font_data.cpp:174-181`) is not repeated.

**D35, one copy.** With `Font::Load` as it is, every program that shows one Han character would hold 15.8 MB of its 64 MiB, pass over all of it at each start, and keep that heap for good (only the top of the heap goes back to the kernel).

| Who holds the bytes | Verdict |
|---|---|
| Each program | The cost above |
| The compositor, handing the descriptor to its clients | Charged to the one process whose 64 MiB also hold the screen and zoom's 7.9 MiB; programs on `/dev/fb0` and the console get nothing |
| A font service, `fontd` | Chosen |
| The kernel, mapping the initramfs file's own pages | No second copy in RAM; needs page-aligned files in the archive and a new kind of mapping. Deferred (9) |

- **The gap.** `MemoryMapSyscall` gives a writable mapping to any holder of the descriptor that asks (`process.cpp:1446-1463`, `user_mappings.cpp:359-384`), so the first hostile client could redraw every program's text. *Weighed:* a seal on the object (chosen: nobody can write again, and a receiver can ask whether it holds); a read-only kind of descriptor (the service could still change the bytes under its readers, and a reader cannot tell which kind it got); a private copy per client (not sharing).
- **X7a, the kernel.** `Memory::Object` gains a sealed flag and a count of its writable mappings. The next free syscall number at its merge (83 to 86 are taken by the rights lane), `MemoryObjectSeal(descriptor)`: `EBUSY` while a writable mapping of the object exists in any process, else the flag is set for ever. `MapObject` with write on a sealed object is `EPERM`. In libc `fcntl(descriptor, F_ADD_SEALS, F_SEAL_WRITE)` and `F_GET_SEALS`, Linux's names. Reading, passing and unmapping are unchanged. Number 83 was free in `syscall_abi.h` on this branch and on the three lanes when read.
- **`fontd`.** Started by init (`init.conf`), it listens on the abstract name `feather-fonts`, which `docs/design/security.md` D11 reserves for holders of `Service`; before that design is built the name is first come, as `feather-desktop` is. A client connects, sends 16 bytes (magic, version, a file name of 8 bytes, which must be one the directory lists), gets 8 bytes (status, size) with the descriptor (`SCM_RIGHTS`), and the connection ends. On a file's first request `fontd` makes the object, maps it writable, reads the file straight into the mapping, checks it, unmaps, seals, and keeps the descriptor. At most 8 connections, each given 200 ms.
- **A reader** (`Text::SharedFace`) connects, which fails at once when nobody listens; waits 200 ms at most for the answer; refuses an object that is not sealed or is over 32 MiB; maps it read-only; checks the header. No `fontd`, no file or a refusal: the fallback is skipped and the cluster is a box. It asks once per file in its life.
- **What it costs.** The object's 3 856 pages are charged to `fontd`, of its 16 384 (`mman.h:42-44`). A reader pays none of its page limit (`mman.h:31-32`) and one of its 256 mappings. The bytes are in RAM twice while `fontd` runs, in the initramfs and in the object: 31.6 MB of the test machine's 2 GiB. Four regional files would come to about 53 MB (estimate: Han is 82% of the measured points), so `fontd` holds at most three until the per-process limit is raised.

**D37, languages** (O3). For a string of language L the chain is: the style's file; the fallback whose language matches L (`zh-Hant-HK` matches `zh-Hant`); the other fallbacks in the file's order; at most 4. L is the style's language when the program set one, else the system language, which a later Settings pane writes; until it exists, the file's order decides, so `cjk-sc` draws all Han. Nothing guesses from content while one file exists. When a second file ships (X7d), text without a language gets one rule: a span that holds kana is `ja`, one that holds Hangul is `ko`. It is decided per span (D3), never per character, so one word never mixes two fonts' Han. *Not taken:* a font per character by which national standard lists it (mixes forms inside a word); one file with every form and OpenType `locl` (needs a GSUB reader at run time, and passes 65 535 glyphs).

**Source and licence.** Proposed: Source Han Sans, the Simplified Chinese language-specific OpenType file, Regular (Adobe; the same glyphs are released as Noto Sans CJK SC), under the SIL Open Font License 1.1, as Inter and JetBrains Mono are. Its default glyphs are the mainland forms and it also holds every Hangul syllable and the kana, so no GSUB is read. **Not checked in this session** (no downloads): the release to pin, its size (about 16 MB, from memory), that its `cmap` reaches U+9FFF, and the exact Reserved Font Name line (from memory, "Source"). The generator reports every code point of the repertoire the source lacks, as M34's does.
- **Pipeline.** A line in `tools/fonts/sources/sources.txt` (path, SHA-256, version, URL, as its four lines have now); `build.sh` fetches the file into `deps/fonts/` and checks the hash, as it clones Limine (`build.sh:296-299`), the same on Linux and macOS. The licence text is committed and shipped beside the font, as `LICENSE-Inter.txt` is. `tools/fonts/cjk.py` reads outlines and renders the strike through `freetype-py`, the package M34 D5 already pins (FreeType reads CFF, so no parser of ours), and writes the file; `ffnt.py` gains the reference reader.
- **The output is not committed** (question 12): it is made once per source and generator hash into the build folder, and its SHA-256 is committed in `initramfs/fonts/SHA256SUMS`, which `fonts.reproducible` compares. That makes `freetype-py` an input of every image build, where M34 D5 needed it only to regenerate.
- **The reserved name.** The licence forbids a modified version to carry a Reserved Font Name. Our file is a converted subset, so it is named `cjk-sc`, as M34 named `sans-N` and `mono-N` (`generate.py:659-662`), and its notice says where it comes from. The house rule holds: font data under this licence is what M34 ships, and no code enters.

**D39, the kernel's console.** Its font is compiled in, 36 294 bytes. The strike alone is 3.48 MB, 96 times that, in a kernel whose x86-64 Debug file is 5.5 MB, and early logging and panics must not depend on a file or a service. So the console shows the wide box in the right cells (1.8), and `ls` of Chinese names stays aligned. The Terminal (M44 A2) is a toolkit program and draws them through a monospace set. *Deferred:* `Term` reading the strike in place from the initramfs, which needs no copy and no allocation (9).

### 1.5 Shaping (X1 trivial, X3 complete)

```cpp
struct Cluster                // 12 bytes
{
    uint32_t offset;          // in the span
    uint16_t length;          // bytes
    int16_t advance;          // pixels, the kerning towards the next cluster included
    uint16_t glyph;           // record or glyph number in its face: the base, or the composed letter; 0 the box
    uint8_t level;            // bidi embedding level, 0 until X8
    uint8_t flags;            // font index (2 bits), break after (2), space, word start, has marks left over
};
// Shapes clusters from `offset` until `capacity` is used or the span ends; returns the count.
size_t Shape(std::string_view span, size_t offset, const FontSet& fonts, const Style& style,
             Cluster* out, size_t capacity);
```

1. Decode, find clusters, drop nothing: a control is a cluster of advance 0.
2. Compose: base and marks pairwise by `Compose` while the result has a glyph in the font being tried.
3. Font: the first of the chain (in the order D37 gives for the style's language) that has the composed base and every mark left over; else glyph 0 of the first font, once for the cluster, twice as wide when the cluster's `CellWidth` is 2.
4. Substitute: with `tabular`, each glyph through feature 1.
5. Advance: the base's, plus that of every extending code point that has one (1.4.1); in a monospace set, the cluster's cells times the cell. Kerning: the matrix value between this cluster's glyph and the next's, when both come from the same font and neither is a box, a space-only cluster or across a span.
6. **Marks left over** (no precomposed glyph): drawn with the mark's own bitmap, its ink centred on the base's ink. A mark above (combining class 230) is raised by the base's ink height above the x-height, and by the height of each mark already above plus 1 px. A mark below (220, 202) is lowered by the marks already below. Attached marks (cedilla, ogonek) on a base without a precomposed form are therefore approximate: accepted.

### 1.6 Layout, caret, selection, hit testing (X1, X2)

```cpp
struct Caret { uint32_t offset; bool upstream; };   // upstream: drawn at the end of what is before it
class Layout                                         // one span, or one cut string
{
public:
    struct Options { int32_t width = Unbounded; bool wrap = false;
                     Overflow overflow = Overflow::Clip;   // Clip, EllipsisEnd, EllipsisMiddle
                     Policy policy = Policy::Own; bool protect = false;
                     Decoration decorations[2]; };          // begin, end, kind: None, Preedit (a 1 px
                                                            // underline), Segment (2 px); unused before X10
    void Set(std::string_view text, const FontSet& fonts, const Style& style, const Options&);
    void Set(const Foreign& text, const FontSet& fonts, const Style& style, const Options&);
    Size Extent() const;
    size_t LineCount() const;
    Caret HitTest(Point point) const;
    Rectangle CaretRectangle(Caret caret) const;
    size_t SelectionRectangles(size_t begin, size_t end, Rectangle* out, size_t capacity) const;
    Caret Move(Caret from, Motion motion, int32_t* goal_x) const;  // Left, Right, WordLeft, WordRight,
                                                                   // LineStart, LineEnd, Up, Down
    size_t Range(size_t offset, Unit unit, size_t* end) const;     // Cluster, Word, Line
    void Draw(Graphics::Canvas& canvas, Point origin, Graphics::Color color) const;
};
class Flow        // many spans: TextArea's index, moved here
{
public:
    void SetText(const std::string& text, ...);
    void Apply(const std::string& text, const Edit& edit);   // TextBuffer::LastEdit's shape
    // and Layout's queries, with lines numbered through the whole text
};
```

- **Line breaking with shaped widths.** Per span: the `LineBreaker` runs from the span's start (classes need the context); shaping runs line by line. A line takes clusters while the pen plus the cluster's advance, less its kerning towards the next, fits. Spaces at the end hang and never start a line (today's rule). On overflow the line ends at its last `Allowed` boundary, else at the last cluster that fits; a line holds at least one cluster. A line's width leaves out the kerning after its last cluster, and no kerning crosses a break, so a line shaped alone equals the same line shaped in its paragraph.
- **U+00AD** has advance 0; where a line ends after it, a `-` is drawn and counted in the fit.
- **Incremental relayout.** `Flow` keeps the line starts (as `TextArea::Wrap` does) and the shaped clusters of the lines last drawn or touched, at most 128 lines. An edit runs the `LineBreaker` again from its span's start, shapes from two lines before the edit (a break depends on the word that overflowed, which may lie in the next line), and stops at the first new line start that equals an old one shifted, as `PatchWrap` does today. Cost: one span of class lookups and the lines that changed.
- **Caret stops** are cluster boundaries. `CaretRectangle`: with `upstream`, the trailing edge of the cluster that ends at the offset; otherwise the leading edge of the cluster that starts there. The two differ at a soft wrap (today) and at a change of direction (1.7).
- **Hit test:** the line by y, the cluster by x, the nearer edge by `2x < 2 pen + advance`, as today, per cluster.
- **Selection:** one rectangle per line and visual run, edges at cluster pens; at most 8 are reported, then the bounding box.
- **Ellipsis:** `EllipsisEnd` cuts at a cluster boundary; `EllipsisMiddle` keeps the last 8 clusters (a file name's extension).
- **Protected** (`protect`): one U+2022 per cluster; hit tests and carets work in the real text; nothing copies it.
- **`TextBuffer`** keeps bytes, caret and anchor; its boundaries become `Text::NextCluster` and `PreviousCluster` over the caret's span, `KindOf` and its ranges go, D15 replaces the old Backspace. `Steps()` stays the tests' count of work. It also gains the display view of 1.11, which every control lays out from X1 on.
- **Wide text** needs nothing else here: a caret stop is a cluster, a selection edge a cluster pen, an ellipsis cut a cluster boundary (the `…` comes from the first font), a table column's width a `Layout` extent.

### 1.7 Bidirectional and cursive text (designed; X8, X9)

Not built before M44. What is fixed now so that building it changes no control:

- `Cluster::level`, `Caret::upstream`, `SelectionRectangles` returning several rectangles, `Move` taking screen directions, and `Policy` (1.9) exist from X1.
- **X8, UAX #9 whole:** explicit levels and isolates (depth 125), W1 to W7, bracket pairs (N0, a stack of 63), N1, N2, I1, I2, L1, L2; mirrored glyphs by code point (L4). Per span, on code points: one byte of level each, at most 16 KiB. A paragraph's direction is its first strong character's (P2, P3). Lines are broken in logical order (1.6 does not change), then each line's clusters are put in visual order by level (L2).
- **Caret in bidi.** A line's visual runs are maximal runs of one level. `Move(Right)`: find the cluster whose leading or trailing edge is at the caret's x on the side that `upstream` names; take the cluster visually to its right; the new caret is that cluster's far edge: for a left-to-right cluster its end offset with `upstream` true, for a right-to-left cluster its start offset with `upstream` false. At a line's visual end, go to the next line's visual start. Typing sets `upstream` true, so the caret stays with what was typed. `LineStart` and `LineEnd` are the paragraph direction's sides. Each caret stop is visited once (I13).
- **Cost of X8:** about 1 200 lines and the 14.8 MB of test files; a Hebrew font (about 100 glyphs and points, which need 1.5's rule made exact with GPOS anchors).
- **X9, Arabic:** joining types from `ArabicShaping.txt` choose a form per letter, through transparent marks; forms and the lam-alef ligatures are unencoded glyphs the generator takes from GSUB (`isol`, `init`, `medi`, `fina`, `rlig`), reached through features 2 to 5 and a ligature list (a version 3 section). Forms never change at a line break. Without GPOS mark anchors vowel marks would sit wrong, so anchors are part of X9. The result is plain and correct, not calligraphic. About 500 lines beside the font work.

### 1.8 Console, Terminal, line editor, vi (X4, X5)

- **One function,** `Text::CellWidth`, and one walker, `Text::CellLayout(text, columns)`, which yields each unit's row and column. `Term`, canonical erase, `LineEditor`, `vi` and M44's Terminal use them and nothing else.
- **`Term`:** bit 21 of a cell marks the right half of a wide character. A wide character that does not fit the row's last cell wraps whole and leaves that cell blank. Writing over either half blanks the other. A width-0 code point is composed into the cell before the cursor by `Compose` when the console font has the result, else dropped. The cursor never rests on a right half. A wide character without a glyph is the missing box stretched over both cells; on the kernel's console that is every Han, Hangul and kana character (D39). Decomposed Hangul composes into one wide cell, by `Compose`'s arithmetic.
- **Canonical erase:** one unit, and `erase_character` once per cell it took.
- **`LineEditor`:** moves and erases by unit; columns and row ends from `CellLayout`, which knows the skipped cell.
- **`vi` (X5):** lines stay bytes; the cursor column is a byte offset at a unit's start; `h`, `l`, `x`, `i`, `a` and the display column go by unit and width. It removes the limit "a byte above 0x7F is drawn as `?`".
- **The shared VT core (M44 A1)** takes these rules with it, so X4 comes before the extraction. The Terminal draws its cells through a monospace `FontSet`, so from X7c it shows the East Asian repertoire the console cannot. It answers no query with text the stream supplied: no title report, no echo of a setting string; a cursor position report is numbers. A title set by OSC 0 or 2 is a `Foreign` of 127 bytes at most.
- **Where the console differs from the toolkit:** an emoji joined by U+200D is several wide cells on the console and one cluster in a field. Each matches what it draws.
- **`Text::TerminalSafe(text, out, capacity)`** writes `?` for every C0, DEL, C1 and Cf code point. `ls`, the shell's prompt, `ps` and `top` use it when standard output is a terminal, and print bytes as they are into a pipe.

### 1.9 Untrusted text: escapes and bidi spoofing

| Code points | `Own` (the program's strings), `Document` (the user's text) | `Untrusted` (`Foreign`) |
|---|---|---|
| C0, DEL, C1 | Never in a `TextBuffer` (`Sanitize`); advance 0 elsewhere | U+FFFD each |
| Newline, tab | Act in a `Document` and a wrapping label | U+FFFD |
| Embeddings, overrides, isolates (U+202A-202E, 2066-2069) | The missing box until X8, then they act | The missing box, always; they never act |
| U+200E, 200F, 061C, 200B, 2060, 00AD, FEFF, 2028, 2029, other Cf | No width; break controls act | The missing box |
| U+200D, 200C, variation selectors | Part of their cluster | Kept inside a cluster that UAX #29 forms with a base before them, else the box |
| Unassigned, private use, noncharacters | The missing box | The missing box |
| Length | The widget's limit | The caller's cap, at a cluster boundary |
| Direction (from X8) | The paragraph's | An isolate: its own first strong character decides inside, and nothing outside moves |

- `class Foreign` holds bytes and converts to nothing. `Layout::Set(const Foreign&)` uses `Untrusted`; `Bytes()` is for uses that are not display (opening the file). Sources that return it: a window's title and `app_id` in the compositor and the shell, exported menus and notification text (M42 A1, A6), directory entries (Files), anything from a socket, every string of the accessibility protocol (2.3), an OSC title.
- A file name inside a sentence of a dialog is laid out as its own `Foreign` run with `EllipsisMiddle`, so its end stays visible and (from X8) its direction cannot reach the words around it.
- **Today no bidi spoof can be drawn,** because nothing is reordered; the rule exists so that X8 cannot add one. `photo<U+202E>gpj.exe` shows a box where the override is, now and then.
- Not covered: look-alike letters across scripts. The identity shown beside a title is the compositor's; that `app_id` is the client's claim (`messages.h:131`) is a question for `docs/design/security.md`, not for this document.

### 1.10 Order and search

`table_view.cpp:93` sorts by bytes. Files (M44 B1) needs `Text::CompareNames`: case folded, accents folded to their base through the composition table, digit runs by value, then code points. Small, with X2. It is not a dictionary order: Hungarian `cs`, `dz`, `gy` are not letters to it. `list_view.cpp:25`'s fold moves into it. East Asian names sort by code point: for Hangul syllables that is the Korean alphabet's order; for kana nearly the fifty-sound order, hiragana before katakana; for Han the radical and stroke order of the block, which is neither pinyin nor any reading. Composed and decomposed Hangul sort alike, through `Compose`.

### 1.11 Typing East Asian text (designed; X10 to X12, after M45)

An input method is one process, `ime`, a client of the compositor that holds the input-method role. While a field that asked for it has the keyboard, the compositor shows it the typing keys and it answers with text. Its engines are Korean (X10), then Chinese (X11) and Japanese (X12); their dictionaries are in that one process.

| Alternative | Why not |
|---|---|
| An engine in the toolkit, in every process | Korean alone would need no protocol. But on and off would be per program, X11's and X12's dictionaries would be in every process (the font problem again), and the Terminal and clients without the toolkit would be on their own. The Korean engine is still a library, so tests run it without a compositor |
| The method takes the keyboard and sends keys on (Wayland's input-method grab) | It gives a process the right to make keys |
| The compositor keeps the uncommitted text | Memory per field in the one process that must stay small; the end rule below needs no copy |
| The text around the caret sent to the method | Document text would leave its process; Korean and phrase conversion do without. Left out; numbers 55 and 150 are kept for it |

**Who owns what (D40).** The method owns the composition: what the keys so far mean. The field holds a display copy, the *preedit*: at most 255 bytes, a cursor, one highlighted segment. The server holds one bit (composing) and the activation's number. A commit from the method replaces the preedit by text. A composition that ends any other way (the field loses the focus, is disabled or removed, its window is unmapped or loses the keys, the session locks, the method dies, hangs or is switched off, a key with Control, Alt or Super arrives) ends in the field: **it inserts its preedit as it stands.** What was on the screen stays, no syllable is lost, and nothing has to cross a connection at a moment when the other end may be gone.

**Messages.** Requests 48 to 55 and events 148 to 155 are kept for typing; A5a ends at 15 and 118, and the access protocol and M42 take the next free below 48 and 148. Layouts as M39 section 1 has them: 4-byte fields, at most one fixed string, a size that is a multiple of 4 and at most 1016, a `static_assert` on size and offsets, and a row in `Layouts` (`messages.cpp:16-50` on the windows lane).

| No. | Message | From, to | Object | Body | Bytes |
|---|---|---|---|---|---|
| 48 | `TextInputEnable` | client, server | surface | purpose, flags (0), the caret's x, y, width, height | 24 |
| 49 | `TextInputDisable` | client, server | surface | – | 0 |
| 50 | `TextInputCaret` | client, server | surface | x, y, width, height | 16 |
| 51 | `InputMethodAttach` | method, server | 0 | flags (0) | 4 |
| 52 | `InputMethodPreedit` | method, server | 0 | activation, cursor begin, cursor end, segment begin, segment end, `text[256]` | 276 |
| 53 | `InputMethodCommit` | method, server | 0 | activation, `text[256]` | 260 |
| 54 | `InputMethodKeyDone` | method, server | 0 | serial, handled | 8 |
| 148 | `TextInputPreedit` | server, client | surface | cursor begin, cursor end, segment begin, segment end, flags (1 `End`), `text[256]` | 276 |
| 149 | `TextInputCommit` | server, client | surface | `text[256]` | 256 |
| 151 | `InputMethodActivate` | server, method | 0 | activation, purpose, flags (0) | 12 |
| 152 | `InputMethodDeactivate` | server, method | 0 | activation | 4 |
| 153 | `InputMethodKey` | server, method | 0 | serial, code, kind, modifiers, time | 20 |
| 154 | `InputMethodSwitch` | server, method | 0 | engine (0: off) | 4 |

Also fixed now: `RoleInputPopup = 16` for `CreateSurface` (A5a's `ValidRole` takes 1 to 3, `messages.cpp:220-223`); `ErrorCode::NotPermitted = 8`, which the access protocol's refusal shares; purposes 0 `Normal`, 1 `Digits`, 2 `Terminal`. Offsets are bytes into the string. What fixing does not do: `Version` still rises when X10b lands, as for any new opcode, and every client is rebuilt with the server (section 0). It keeps numbers and shapes from moving under M42 to M45.

**Rules.**
1. `InputMethodAttach` succeeds only for a peer that holds `Service` (`docs/design/security.md` 5.10: a request that sees other clients' input), which `desktop` starts from the registry. Before that design is built: the process the compositor started with `--start-input-method "ime"`, by `SO_PEERCRED`, as the assistive role (2.3). One method. Otherwise `NotPermitted` and the connection ends.
2. A text input is **active** when its surface has the keyboard, its client sent `TextInputEnable`, a method is attached and switched on, and the session is not locked. The server then sends `InputMethodActivate` with a new activation number. When any of the four stops holding it sends `InputMethodDeactivate`, and `TextInputPreedit` with `End` to the client if the composing bit is set.
3. **Key order:** the key filter (2.8), M40's `TakeKey` (desktop shortcuts, the lock), the switch keys, the method, the client. The method gets presses and repeats without Control, Alt or Super: the printing keys and Space, and while composing also Backspace, Enter, Esc, Tab, the arrows, Home, End, Page Up and Page Down. Every other key goes to the client; one with Control, Alt or Super ends the composition first, so `Ctrl+S` saves what is seen.
4. The server keeps each key it showed until `InputMethodKeyDone`: handled drops it, not handled passes the server's own copy on. Keys behind it wait in a ring of 32, so the order holds. No answer within 200 ms: the key is passed on. A second timeout within 10 s, or a full ring: the method is switched off, compositions end, keys go straight to clients. A release goes where its press went.
5. A preedit or commit passes only with the live activation number; a stale one is dropped. The server checks the size, the string (`ValidString`), that it holds no C0, DEL or C1, and that offsets are not past its end. More than 64 messages in 20 ms from the method: disconnected.
6. **The candidate window** is the method's one surface of role `RoleInputPopup`, at most 640x400. The server places it with A5a's function (`placement.h:41`) below the caret rectangle the client last sent, clamped to the client's surface, above it when there is no room. It is shown only during an activation, gets pointer events, never the keyboard and no grab. The method never learns which program it types into or where that is on the screen.
7. **Protected fields never send `TextInputEnable`** (D27, D41): their keys cannot reach the method. A client that never asks is never shown to it. Under the lock rule 2 fails for every surface.
8. A hostile client: its messages count in M39's 16 KiB per wake; its caret rectangle is clamped; only the focused surface's text input counts. It cannot read another client's preedit or the candidate window.
9. A hostile or broken method is trusted with the text typed into fields that asked, and no more: it sees only rule 3's keys, cannot make a key, cannot send a control character (so not Enter into a terminal), and cannot choose where its text goes. Its registry entry gives it no `NetClient`, so what it sees stays on the machine.

**The toolkit's side,** interfaces in X1, behaviour in X10:

```cpp
struct Preedit { std::string_view text; uint32_t cursor_begin, cursor_end, segment_begin, segment_end; };
struct TextInputInfo { uint32_t purpose; Rectangle caret; };
// TextBuffer:
bool SetPreedit(const Preedit& preedit);   // at the caret; a selection is deleted first; false when
                                           // text and preedit together pass the limit
bool CommitPreedit();                      // the preedit becomes text: one Edit
void ClearPreedit();
bool Composing() const;
std::string_view DisplayText() const;      // Text() with the preedit at the caret
size_t ToDisplay(size_t offset) const;
size_t FromDisplay(size_t offset) const;   // inside the preedit: the caret
void Decorations(Decoration out[2]) const; // for Layout::Options; none unless composing
// Widget, each with a default: OnText per code point; false; false (no text input here).
virtual bool OnCommit(std::string_view text);
virtual bool OnPreedit(const Preedit& preedit);
virtual bool TextInput(TextInputInfo* info) const;
// Host, default nothing; null turns it off. HostEventKind gains Preedit and Commit at the end.
virtual void SetTextInput(const TextInputInfo* info);
```

- The preedit is never in `Text()`, `Size()`, `LastEdit`, `Selected()`, the clipboard, a saved file or a `Text` event of the tree; the node has the state `Composing`. A caret key or a press in the field while composing commits the preedit first.
- Controls lay out `DisplayText()` with the buffer's decorations from X1, where the one always equals `Text()` and the other is empty. So X10 changes `TextBuffer`, `Window` and `WindowHost`, and no control.
- `Window` asks the focused widget's `TextInput` after a focus change and a caret move and tells the host. On lost keys, `End`, or `TextInput` turning false it calls `CommitPreedit`.
- The Terminal asks with purpose `Terminal`: a commit's bytes go to the pseudo-terminal, the preedit is drawn at the cursor's cells.
- **The switch.** `Ctrl+Space`, macOS's key for the previous input source, and the Hangul key (code 122) where a keyboard has one; `Super+Space` is Quill's (`GUI.md:369`). The state is one for the session, as on macOS by default. A terminal program that wants `Ctrl+Space` loses it while a method is installed: accepted.

**Korean (X10).** The two-set layout: 26 keys give 33 compatibility jamo (14 consonants and 5 doubled ones with Shift, 12 vowels and 2 with Shift). No dictionary and no candidates. The composer is a state machine over the syllable's parts, initial L, vowel V, final T; 7 pairs of vowels form a compound vowel and 11 pairs of consonants a compound final.

| State | A consonant *c* | A vowel *v* |
|---|---|---|
| Empty | L = *c* | V = *v*, alone |
| L | Commit; L = *c* | LV |
| V alone | Commit; L = *c* | A compound if the pair forms one, else commit; V = *v* |
| LV | LVT if *c* can be a final (ㄸ, ㅃ, ㅉ cannot: commit; L = *c*) | A compound if the pair forms one, else commit; V = *v* |
| LVT | A compound final if the pair forms one, else commit; L = *c* | The last consonant of the final leaves the syllable: commit what is left; that consonant is L; LV |

The preedit is the syllable `0xAC00 + (L * 21 + V) * 28 + T` from the indexes of 19 initials, 21 vowels and 27 finals (0: none), or the compatibility jamo while there is only an L or a V. Backspace undoes the last key (at most 5 are kept: L, two of V, two of T) and is not handled when nothing is composed. Any other key commits and is not handled. `Text::Hangul::Composer` in `src/user/text/hangul.{h,cpp}` is pure and has three tables (33, 7 and 11 entries).

**Chinese and Japanese (X11, X12)** need what the protocol already carries: candidates (the popup), a highlighted clause (the segment), commits of several characters. They also need dictionaries, and with them the licence question O1 names; it is answered when X11 is designed. From memory, not checked: the Unicode Han database, under the licence the pinned Unicode files already have, gives a reading per character but no words; the common word lists are under copyleft or share-alike terms.

**Stays out:** the text around the caret and reconversion; several methods or third-party ones; state per window; three-set Korean layouts and the Hanja key; an on-screen keyboard, handwriting, voice; prediction; typing on the text consoles, whose line discipline is in the kernel.

## Part 2. Accessibility

### 2.1 The semantic tree

- **Node:** identity, parent, role, name, value, description, shortcut, states, actions, rectangle, range (value, minimum, maximum, step), place in a set (size, index), text (length, caret, anchor), one relation.
- **Roles** have stable numbers on the wire, as pointer shapes do. Today's 28, and: `Window`, `Pane`, `Heading`, `Image`, `Separator`, `MenuBar`, `ColumnHeader`, `Row`, `Cell`, `Terminal`, `Canvas`. A reader treats an unknown number as `Generic`.
- **Names:** a control's visible text (`SetLabel` today); an image's given name; a field's `LabelledBy` relation or placeholder. Never empty on a focusable node (I14).
- **Values:** a slider's and a progress bar's number; a field's text (empty when protected); a tab list's or a segmented control's selected item; a switch's state is a state, not a value.

| States (bits) | |
|---|---|
| `Enabled`, `Visible`, `Focusable`, `Focused`, `Pressed`, `Checked`, `Mixed`, `Selected`, `Expanded`, `HasPopup`, `ReadOnly`, `Invalid`, `Busy`, `Modal`, `Multiline`, `Protected`, `Default`, `SortedUp`, `SortedDown`, `Clipped`, `Composing` | `Clipped`: scrolled out of its viewport. `Composing`: the field shows uncommitted text (1.11). `Invalid`: a field with an error message. `Busy`: an indeterminate bar |

| Actions (bits) | Keyboard path it shares |
|---|---|
| `Press` | Enter or Space on a button, a row, a tab |
| `Toggle` | Space on a check, a radio, a switch |
| `Increment`, `Decrement`, `SetValue` | Arrows, Home, End on a slider |
| `SetText`, `SetSelection` | Typing and the caret keys, through `TextBuffer` and its limits |
| `Select` | Arrows in a list, a table, a grid, tabs, segments |
| `Sort` | Space on the current column (2.5) |
| `ShowMenu` | `Shift+F10` and the Menu key (2.5) |
| `Dismiss` | Esc on a dialog, a menu, a toast |
| `Focus`, `Reveal` | Tab; `Widget::Reveal` |

- **Relations:** `LabelledBy`, `Controls` (a tab and its panel), `PopupOf` (a menu and its anchor), `ErrorMessage` (a field and its message).
- **Events:** `Focus` (with the rectangle), `Caret` (offset, anchor, the caret's rectangle), `Value`, `State` (changed bits, new bits), `Text` (begin, removed, inserted: `TextBuffer::Edit`), `Selection`, `Children`, `Reset`, and `Announce` (a sentence, polite or urgent).
- **Reading order** is the tree's order, which is the layouts' child order and the Tab order (M41 1.3); the Tab sequence is a subsequence of it (I25). A table reads by rows, a grid by rows. A modal layer is the window's last child with `Modal`; a reader stays inside it. A menu or a tooltip (its own surface) is the last child of its window's root with `PopupOf`. From X8 the order stays logical.

### 2.2 The toolkit's side (Y1)

```cpp
struct NodeId { uint32_t widget; uint32_t sub; };   // sub 0 is the widget
struct SemanticNode;                                // the fields of 2.1; strings are views valid in the call
class Widget
{
public:
    uint32_t Id() const;                                            // never 0, never reused
    virtual bool Describe(uint32_t sub, SemanticNode* node) const;  // false: no such item
    virtual size_t SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                    size_t* total) const;           // default: visible child widgets
    virtual bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text);
    virtual void OnContextMenu(Point point, bool from_keyboard);
protected:
    void Notify(SemanticEvent event, uint32_t sub = 0);             // nothing unless someone listens
};
std::string DumpTree(const Window& window);   // a line per node: indent, role, "name", value, {states}, x,y wxh
```

- **Identity.** `Widget::Id` is a `uint32_t` from a process-wide counter. A control with items gives each a key from a counter of its own when the item is added (`AddItem`, `AddRow`, `AddTab` keep returning the index; `KeyAt(index)` and `IndexOf(key)` are new); a sort or a removal keeps keys. A table's row is `key << 8`, its cell `key << 8 | (column + 1)`: 255 columns, and after 2^24 rows the control renumbers and sends `Children`. A removed widget's id answers `NoSuchNode` for ever.
- **Defaults.** `Describe` fills role, label, the five flags and the bounds for any widget, so a custom widget in an app is at worst a named box. M41's controls override it.
- **Collections** list their visible items and the selected one; `set_size` and `set_index` say the rest. `Reveal` on a key scrolls it in.
- **Cost when nobody listens:** `Notify` tests one flag of the window. No strings are built (I21).
- **Finding a node** by id is a walk of the tree; an index only if section 7 asks.

### 2.3 The protocol (Y2)

Beside the window protocol, on the same connection, same framing (8-byte header, 4-byte fields, one fixed string, 1024 bytes). Numbers are the next free when it lands (M41 A5a takes 15 and 118, M42 A1 more; 48 to 55 and 148 to 155 are typing's, 1.11); it raises `Version`. Each end accepts only its own version (section 0), so every client is built with these messages; one without a provider answers `Refused` through the client library.

| Message | From, to | Body |
|---|---|---|
| `AccessAttach` | reader to server | flags: 1 tree, 2 highlight, 4 reader keys |
| `AccessQuery` | reader to server; server to app (object: surface) | serial, window, node widget, node sub, kind, a, b, c |
| `AccessAction` | reader to server; server to app | serial, window, node widget, node sub, action, value, `text[256]` |
| `AccessHighlight` | reader to server | window, x, y, width, height in surface pixels; width 0 clears |
| `AccessNode` | app to server; server to reader | below |
| `AccessChildren` | same | serial, status, first, count, total, 64 x (widget, sub) |
| `AccessString` | same | serial, status, kind (name, value, description, shortcut), offset, total, `text[256]` |
| `AccessRange` | same | serial, status, begin, end, count, 8 x (x, y, width, height) |
| `AccessDone` | same | serial, status |
| `AccessEvent` | same | window, node widget, node sub, kind, a, b, c, x, y, width, height |
| `AccessAnnounce` | same | window, urgency, `text[256]` |
| `AccessState` | server to app | flags: 1 queries may come, 2 send focus and caret events |
| `AccessKey` | server to reader | code, kind, modifiers: only keys pressed with the reader's modifier held |

```cpp
struct AccessNode                 // 104 bytes
{
    uint32_t serial;
    uint32_t status;              // 0 Ok, 1 NoSuchNode, 2 Refused, 3 Timeout, 4 Gone, 5 Busy
    uint32_t widget, sub;
    uint32_t parent_widget, parent_sub;   // 0, 0 for a root
    uint32_t role, states, actions;
    int32_t x, y, width, height;  // surface pixels
    uint32_t child_count, set_size, set_index;
    int32_t value, minimum, maximum, step;
    uint32_t text_length, caret, anchor;  // bytes; 0xFFFFFFFF for none
    uint32_t relation, relation_widget, relation_sub;
};
```

Query kinds: 1 node; 2 children from `a`, at most 64; 3 string of kind `a` from offset `b`; 4 the rectangles of text from `a` to `b`; 5 the node at point `a`, `b`; 6 the range of unit `a` (cluster, word, line) around offset `b`. Window 0 is the compositor's own tree.

**Rules:**
1. `AccessAttach` succeeds only on a connection whose peer (`SO_PEERCRED`) is a process the compositor started as assistive (`--start-assistive "program args"`; from M43 the session names it). Otherwise `Error` with the new code `NotPermitted`, and the connection ends. At most 2 readers.
2. With the first reader, and whenever zoom starts to follow the focus, every client gets `AccessState`; with the last gone, again with 0.
3. The server answers window 0 itself: the desktop, its windows in stacking order (role `Window`, the title as name, focused, minimized, bounds on the screen, `Focus`, `Dismiss`), each with the decoration's buttons and one child that stands for the client's root. Queries for another window go to that surface's client with a serial of the server's.
4. Pending queries: 32 per reader, 8 forwarded to one app at a time, each for 500 ms, then `Timeout`. A reply nobody waits for is dropped; the 17th from one client is `BadMessage`. When a client goes, every query waiting for it is answered `Gone`.
5. The server checks a reply's size, its string, its counts against the limits, and clamps rectangles to the surface. It does not read meaning.
6. Events are passed on from mapped surfaces only, 32 per client and 20 ms; beyond that one `Reset` for the surface and nothing more until the next 20 ms. `Focus` and `Caret` from the focused surface also steer zoom.
7. `AccessAnnounce` passes only from the client that has the keyboard, 4 per second.
8. Actions go to mapped windows only; under the session lock (M43) only to the lock's surface, and window 0 lists nothing else.
9. `AccessHighlight` draws a 2 px ring in `focus` (`ContrastBorderWidth` more in high contrast) in the overlay, clipped to the window, moving with it, gone with it or the reader.
10. Access messages count in M39's 16 KiB per wake and 64 KiB of queued output, so they cannot starve a frame.
11. Capture and injection are not access messages and pass no reader's check; their own rules are in `docs/design/screenshot.md` section 3 and 7. A reader holds neither role by being a reader.

**Limits:**

| Limit | Value |
|---|---|
| Readers | 2 |
| Pending queries per reader; forwarded to one app at a time | 32; 8 |
| Time to answer | 500 ms |
| Children per reply; rectangles per reply | 64; 8 |
| A string per message; a name, description or shortcut in all; a value in all | 255 bytes; 255 bytes; the widget's limit (256 KiB), read in pieces |
| Events passed on per client | 32 per 20 ms, then one `Reset` |
| Announcements | 4 per second, 255 bytes |
| Unmatched replies before `BadMessage` | 16 |
| A reader's walk (in `uitest` and `narrator`) | 4096 nodes and depth 64 per window |

**Untrusted both ways.**
- A hostile app can lie about its own window only: names, a cycle, a million children, silence, a flood. The reader walks with a budget (4096 nodes and depth 64 per window, each id once), every string is a `Foreign`, timeouts end waits, and the app's name always comes from window 0, never from the app's tree.
- A reader is trusted to act as the user, no further: an action is refused unless the node exists, is enabled and lists it; values pass the widget's own clamps and `TextBuffer`'s limits; no access message reads keys, pixels or a protected value. Pixels leave the compositor only through `Capture` (`docs/design/screenshot.md`), into a buffer of the asking client, for a process granted `Capture` for a launch the user made, or for `Tester` in a test build; never while the screen is closed, never of a curtain or a lock surface, and protected content only as drawn. Input enters the seat from a program only through `InjectKey` and `InjectPointer`, compiled only into test builds and only for `Tester`; no message reads keys.
- Neither can make the compositor allocate without bound: its tables are fixed (2 readers, 32 and 8 pending, one ring each).

### 2.4 Clients without the toolkit

- **Nothing done:** the window node from the compositor (title, state, close) with a child of role `Canvas` and no name. The reader says so; the keyboard still works.
- **The client library** (`Desktop::AccessProvider` in `client/`): `Node`, `Children`, `String`, `Range`, `Action` as virtual functions over the program's own model, and `Event`, `Announce` to send. `UI::WindowHost` is one implementation, over the widget tree.
- **`Desktop::StaticTree`:** a helper for a handful of fixed nodes (a game: a canvas, a score, `Announce("Level 3")`).
- **The Terminal** (M44 A2) provides one `Terminal` node: the screen's rows as text, the cursor as caret, `Text` events per changed row.

### 2.5 Keyboard access and focus order

Focus order is tree order and stays so. Gaps found in the code and the designs, each with its fix:

| Gap | Fix | Step |
|---|---|---|
| No key sorts a table (`table_view.cpp:730-781`) | Left and Right move a current column, underlined when focus came by keyboard; Space sorts by it | Y1 |
| No context menu from the keyboard | `Shift+F10` and the Menu key (code 127) call the focused widget's `OnContextMenu` at its caret or centre; a right click calls the same | Y1, used by A5d |
| A tooltip needs a pointer | Shown 500 ms after keyboard focus too; its text is the node's description | A5d |
| A window can be snapped by keys, not moved or sized freely (M40) | `Move` and `Size` in the window menu: arrows by 16 px, Shift by 1, Enter keeps, Esc restores | M40 follow-up |
| Title-bar buttons take no focus (M40 leaves it out) | Enough: `Super+M`, `Super+W`, the window menu (`Super+F5`), and their nodes in window 0 | – |
| Panes of one window (Files: places, path, view) | `F6` and `Shift+F6` go to the next widget marked as a pane | M44 B1 |
| Menu bar and dock | `Super+F2` (planned) and `Super+F3` | M42 |
| Dragging (M45) | Every drag has a menu or key that does the same | M45 |

### 2.6 High contrast and reduce motion

Already designed: connect them.
- High contrast is the theme family `HighContrast` (`tokens.h:29`), sent by the `Theme` event; reduce motion is its flag (`messages.h:91`), `Window::SetReduceMotion`, and it already keeps the caret from blinking (M41 A2b). The accessibility panel and the Settings pane (Y6) write the same settings M44 C1's Appearance pane writes.
- New drawing follows them: the highlight ring and the sticky-keys pill use tokens; zoom jumps instead of gliding under reduce motion; the selection in a `Layout` (`accent_soft` under `text`) joins `contrast_tests.cpp`.

### 2.7 Zoom (Y4)

- State: a factor 1 to 8 and a viewport, the output's size over the factor (rounded up, so the last column or row may be cut), inside the output. Composition is unchanged; with a factor above 1 each damaged rectangle, cut to the viewport, is copied pixel by pixel times the factor into a second output-sized surface, which is presented. That surface (7.9 MiB at 1920x1080) exists only while zoom is on.
- The pointer is drawn into the zoomed surface at its mapped place and factor times its size, from the outlines, so it stays sharp.
- The viewport follows the last of the pointer, the focus and the caret that moved: it moves the least that keeps the pointer, or the event's rectangle, inside its inner 80%. At most one move per frame.
- Seat coordinates stay the output's, so no hit test changes. With an absolute pointer (QEMU's tablet) the drawn pointer is not under the host's: accepted.
- Text is enlarged, not sharpened. Sharp large text is the interface scale.

### 2.8 Sticky and slow keys (Y3)

`Desktop::KeyFilter` (pure, `compositor/key_filter.{h,cpp}`): `Feed(code, kind, modifiers, time)` gives 0 to 2 key events; `NextDeadline()` joins the loop's `poll`. It sits between `/dev/fb0` and `Seat::KeyEvent`, before M40's `TakeKey`, so desktop shortcuts see filtered keys too, and so does an input method, which comes after both (1.11, rule 3).
- **Sticky:** a modifier pressed and released alone is latched for the next other key, pressed twice locked until pressed again. Latched bits are added to the modifiers of the keys and pointer buttons passed on. A pill at the bottom left names what is held.
- **Slow:** a press is passed on when it has been held for the delay (250 ms; 100 to 1000), repeats before that are dropped, a release before that drops the key.
- Off, the filter is the identity. Settings come from M42 A8's file; before it, `--sticky-keys` and `--slow-keys MS`. The text consoles have neither: accepted.

### 2.9 The narrator (Y5)

No sound driver exists, so nothing can speak. `narrator` is an assistive client:
- It follows `Focus`, `Value`, `State`, `Text` and `Announce`, asks for the node, and builds an utterance: name, role, value, states, place ("3 of 12"), shortcut. English only. An invisible code point in read text is named ("right-to-left override") from a table of about 20.
- Outputs: a one-line strip in `sans-20` above the dock (a layer surface of M42 A1), the ring through `AccessHighlight`, and `narrator: say "..."` on standard output, which is what tests read.
- Its own cursor moves with the reader's modifier and the arrows (sibling, child, parent), Space presses; these reach it as `AccessKey` and never reach an app.
- Later outputs, same stream: a USB HID braille display (usage page 0x41; QEMU's needs a host daemon, so it cannot run in the matrix), speech once a sound driver and a synthesizer exist.

### 2.10 Tests and scripts (Y1, Y2)

- `UI::DumpTree` off screen, and `uitest dump` through the protocol, print the same lines. A golden tree per program lives in `tests/unit/user/data/` (`elements.tree`).
- `uitest`: `dump [--window APP]`, `wait ROLE "NAME" [STATE] [--timeout MS]`, `do ROLE "NAME" ACTION [VALUE]`, `focus`, `text ROLE "NAME"`; a path `Window "UI Elements"/Group "Buttons"/Button "Primary"` picks among equals. Exit 0, 1 (not found, timed out) or 2 (refused).
- M42 to M44's QEMU cases can then wait for a state and act by name instead of pinning coordinates and log lines.

## Part 3. Where the two meet: what a text run means

1. **One string.** UTF-8 in logical order; offsets are bytes on cluster boundaries (D20). `TextBuffer::Edit` (`text_buffer.h:102-108`) is the `Text` event's body unchanged.
2. **One policy.** The name a node carries is the string its widget gave to `Layout`, after the same policy (D21). What crosses the wire is a `Foreign` again on the other side.
3. **One geometry.** A reader's questions about text (the rectangles of a range, the offset at a point, the line around an offset) are answered by the `Layout` or `Flow` that drew it. The ring, the zoom's caret and the picture cannot disagree.
4. **One segmentation.** "Next word" in the narrator and `Ctrl+Right` in a field call `Text::NextWord`. A reader may segment text it fetched by itself; only lines need the client.
5. **The picture may be cut, the name is not:** an ellipsis, a clipped cell and a scrolled field change pixels only.
6. **Protected text** is bullets in the picture, and in the tree a `Protected` state, an empty value and a length in clusters.
7. **Direction** (X8): the tree stays logical; a node gets a right-to-left state; rectangles come back in visual order.
8. **Invisible characters:** a box in an untrusted picture, a name in the narrator.
9. **Uncommitted text** is in the picture only: underlined in the field, absent from the node's value, its length and its `Text` events until it is committed; the node says `Composing`. The candidate window is the method's own surface with its own tree.

## 4. Invariants

Each names the test that fails when it is broken.

**Text**
- **I1.** Cluster, word and line boundaries equal Unicode's test files for the pinned version. T1, T2, T3, T4.
- **I2.** Every caret, anchor, line start, ellipsis cut, cap and wire offset is on a cluster boundary of valid UTF-8. T8, T14.
- **I3.** Measuring equals drawing: a layout's width is the pen's travel, and no ink falls outside its extent grown by one line height. T11.
- **I4.** A patched `Flow` equals one built from the same text. T13.
- **I5.** `HitTest(CaretRectangle(c)) == c` for every caret stop, and selection rectangles cover exactly the selected clusters. T12.
- **I6.** No operation's work exceeds a constant times one span plus the lines it changes. **Riskiest of the text part.** T8, T13.
- **I7.** `Term`, canonical erase, `LineEditor`, `vi` and the Terminal give every string the same cells. T17.
- **I8.** The console's cursor never rests on a right half, and no half of a wide character survives alone. T17.
- **I9.** No control and no acting bidi control from a `Foreign` reaches `DrawRun`, and its drawing stays inside the rectangle it was given. T16.
- **I10.** No `float` or `double` in `src/user/text/`. CTest `gui.no_float`, widened.
- **I11.** A malformed version 2 font is refused, wherever the fault is. T9.
- **I12.** The committed tables equal a regeneration from the pinned files. T5.
- **I13.** (X8) Levels and order equal Unicode's bidi tests; walking Right from a line's visual start reaches its visual end through every caret stop once. T18.
- **I26.** No glyph of a fallback file has ink outside the line box of the font it falls back for, at any size that font has. T33.
- **I27.** A reader of a shared font never reads outside its mapping, whatever the bytes are, and a glyph it cannot check is the box. T33.
- **I28.** Once sealed, a memory object's bytes never change: no process, the one that made it included, gets a writable mapping. **Riskiest of the East Asian part:** every program's text rests on it. T34.
- **I29.** With `fontd` absent, slow or hostile, a program still starts and draws, with boxes, and waits for it at most once and at most 200 ms. T35.
- **I30.** A preedit is never in a buffer's text, an edit, the clipboard, a file or the tree, and a composition that ends without a commit leaves exactly the preedit in the text. T38.
- **I31.** Every key the seat accepts ends at exactly one of: the filter, a desktop shortcut, the method, the client; keys reach the client in the order they were pressed, method or not. T39.
- **I32.** The method is shown a key only during an activation, never one with Control, Alt or Super, never one typed into a field that did not ask, and nothing it sends becomes a key or a control character. T39.

**Accessibility**
- **I14.** Every focusable node has a role other than `Generic` and a name. T19.
- **I15.** An id names one widget or item for that one's whole life, and nothing else, ever. T20.
- **I16.** A node's description equals the widget's state, exactly one node is `Focused` and it is `Window::Focus()`, and each change sends its event. T20.
- **I17.** An action has the effect of its keyboard path, and none on a disabled, hidden or removed node. T21.
- **I18.** No message ever holds a byte sequence of a protected value. T22.
- **I19.** The server passes access messages only for a reader that holds the role; every query ends within 500 ms; its tables never grow; no access traffic delays a frame. **Riskiest of the accessibility part.** T24, T31.
- **I20.** A rectangle the server passes on lies inside the surface it came from; ring and zoom never leave that window for it. T24, T27.
- **I21.** With no reader and no zoom, the toolkit builds no event and no string. T25.
- **I22.** Every press the filter passes gets its release; a latch clears after one other key; nothing held shorter than the delay passes; off is the identity. T26.
- **I23.** The pointer is inside the viewport, and the zoomed picture equals scaling the whole composed frame. T27.
- **I24.** Under the lock a reader sees and reaches the lock's surface only. T24, T32.
- **I25.** The Tab sequence is a subsequence of the tree's order. T19, T30.

## 5. Edge cases

| Case | Result |
|---|---|
| A decomposed `ő` (o, U+030B) in a file name | Drawn as `ő`, one caret stop, stored as it came; Backspace after it leaves `o` |
| `x` with U+0302 (no precomposed letter) | The mark's glyph centred over `x` |
| A base with 100 000 marks | 1.3 |
| `A` then `V` in two fonts of a chain, or across a line break | No kerning |
| A label that ends in `T.` at an ellipsis | Cut before the cluster that does not fit; the kerning towards the ellipsis is 0 |
| Digits in a `tabular` style | Equal advances; `1` is centred in its cell by the font |
| A word wider than the line | Broken at the last cluster that fits |
| U+00A0, U+2011 between words | No break |
| A Japanese sentence before X7c, with `fontd` gone, or on the kernel's console | Wide boxes, kinsoku breaks, 2 cells each |
| A Korean file name stored as jamo | Drawn as syllables; one caret stop and 2 cells each; the bytes are not changed |
| A lone U+1100; an old Hangul sequence; `ｶ` then U+FF9E; a Han character then U+E0100 | The compatibility glyph; one box; one cluster of two glyphs and 2 cells; the base glyph, and Backspace removes both |
| A line of Chinese without spaces in a narrow label | Broken between characters, never before `。` or after `「` |
| `Ctrl+Right` in 東京都に住む | Stops after 東京都, に, 住, む |
| A client maps the font writable | `EPERM`; the font is unchanged |
| `fontd` dies while programs draw | Their mappings stay; new programs show boxes until init restarts it |
| A font file with one damaged glyph record | `fontd` refuses the file; a reader handed it anyway draws that glyph as the box |
| ㅎ ㅏ ㄴ ㄱ ㅡ ㄹ typed | Preedit ㅎ, 하, 한; at ㄱ, 한 is committed; then ㄱ, 그, 글 |
| The focus leaves a field while its preedit is 그 | 그 is inserted there; the method gets `InputMethodDeactivate` |
| The method hangs with a key in hand | After 200 ms the key goes to the client; after the second time the method is off |
| A protected field has the keyboard; `Ctrl+C` while composing | No activation, every key goes to the client; the preedit is inserted, then the client gets `Ctrl+C` |
| A wide character at the console's last column | 1.8 |
| A wide character under a `vi` cursor | The cursor covers both cells |
| A file named with ESC `[2J` | `ls` prints `?[2J` to a terminal; Files shows U+FFFD |
| A title of 127 bytes of U+202E | 42 boxes, cut with an ellipsis, inside the title's rectangle |
| A dialog "Move “NAME” to the Trash?" with a hostile NAME | NAME is its own run, middle ellipsis, boxes for controls |
| A click between two halves of a cluster | The nearer cluster edge |
| A selection over three wrapped lines | Three rectangles |
| A 16 KiB span boundary inside an emoji sequence | Two clusters there: accepted |
| A font file of version 1 after X3 | `rejected version`; the console font instead |
| Paste of 300 KiB into an area | Refused whole, as today |
| A widget removed while a query for it is on the way | `NoSuchNode` |
| A list sorted while the reader stands on a row | The row keeps its id; `set_index` changes; one `Children` event |
| An app that never answers | `Timeout` after 500 ms; the reader says the window does not answer; its window node still works |
| An app whose tree has a cycle or a million children | The reader stops at 4096 nodes or depth 64 |
| An event flood | One `Reset` per 20 ms |
| `AccessAttach` from a program nobody started as assistive | `NotPermitted`, disconnected |
| An action on a disabled button, or `SetText` beyond a field's limit | `Refused`; nothing changes |
| A password field focused | "Password, protected text field, 8 characters" |
| A reader that dies | Its ring goes, `AccessState` 0 if it was the last |
| Zoom 8x and the focus moves to the other side | The viewport jumps once, next frame |
| Zoom while a client hangs | Works: nothing is asked of clients |
| Shift latched, then a click | The click carries Shift and clears the latch |
| Slow keys and a key held 100 ms | Nothing |
| The session locks while the narrator runs | It reads the lock screen only |
| A client without a provider | Its window node and an unnamed canvas |

## 6. Tests

Outside oracles are named. Unit tests run on the host under ASan and UBSan in `tests/unit/user/text/`, `ui/` and `desktop/`.

- **T1** clusters: every case of `GraphemeBreakTest.txt` (Unicode 18.0.0), forward, and backward from every offset.
- **T2** words: every case of `WordBreakTest.txt`.
- **T3** line breaks: every case of `LineBreakTest.txt`.
- **T4** emoji: every fully-qualified sequence of `emoji-test.txt` is one cluster.
- **T5** tables: `tools/text/check.py` reads the raw property files with a second, plain reader and compares all 1 114 112 code points with a dump of the C++ tables (CTest `text.tables`); `unicode.py --check` regenerates and compares bytes (`text.reproducible`).
- **T6** width: part of T5 against `EastAsianWidth.txt` and `DerivedGeneralCategory.txt`; 40 pinned strings (kana, Han, Hangul jamo, marks, flags).
- **T7** composition: every line of `NormalizationTest.txt` whose NFC form lies in the repertoire: composing its NFD form gives it.
- **T8** bounds: 256 KiB of marks on one base, of regional indicators, of U+200D chains, of text without a newline: `Steps` and `LayoutWork` per operation stay under twice a span; at most 8 marks drawn; 200 000 random byte strings through `Layout` keep I2.
- **T9** FFNT 2: each refusal of 1.4, a flipped byte in each section, a truncation; every committed file parses; kerning and substitution lookups against values the test wrote; `console_font.c` equals `mono-16.ffnt`.
- **T10** generator: `font_reference.txt` gains kerned, composed and tabular strings, so `ffnt.py` and the C++ agree on checksums; `kerning_reference.txt` holds the advances in font units of 200 strings from a developer's `hb-shape` run on the pinned Inter (a tool for making the file, as Playwright is for M41's review page, not a build input), which `opentype.py` must reproduce; `fonts.reproducible` as before.
- **T11** shaping: I3 on 100 000 random strings; no kerning across fonts, boxes or lines; tabular advances equal; one box per unknown cluster; a two-font chain built by the test.
- **T12** layout: I5 at every stop of 10 000 random strings and widths; both ellipses; wrapping against a plain breaker written in the test over T3's `LineBreaker`; hanging spaces; U+00AD.
- **T13** flow: 100 000 random edits against a rebuild (I4), work counted (I6).
- **T14** text buffer: M41's T8 again on clusters; D15's cases; pinned word moves (`a.b`, `foo_bar`, `l'été`, Cyrillic, `1,5`).
- **T15** X1 only: every pinned sheet of M41 and M40 is unchanged. It is the step's whole proof.
- **T16** untrusted: each row of 1.9; 200 000 random titles through the decoration painter: I9 by a counter in `DrawRun` and by pixels outside the title rectangle.
- **T17** console: wide at the margin, a half overwritten, compose and drop, scroll, the alternate screen; `CellLayout` against `Term` for 10 000 random strings; canonical erase and `LineEditor` over marks and wide characters; `TerminalSafe`.
- **T18** (X8) every case of `BidiTest.txt` and `BidiCharacterTest.txt`; I13's walk on their lines.
- **T19** describe: each control in each state against a table; I14 over the gallery and, later, each app; `elements.tree`; I25.
- **T20** identity: 100 000 random tree and item changes against a model (I15, I16): the events sent equal the difference of two dumps.
- **T21** actions: each against its key path: the same callbacks and the same `elements:` lines (I17).
- **T22** protected: 100 000 random queries around a protected field; the secret is searched for in every encoded message (I18).
- **T23** wire: round trips, sizes, 200 000 random bodies through the decoder.
- **T24** relay over the fake transport: each rule of 2.3; a fake clock for timeouts; 100 000 random access messages from 2 readers and 4 apps, one hostile, keep the model and M39's invariants (I19, I20, I24).
- **T25** I21: counters stay 0 through M41's event tests with no reader.
- **T26** key filter: 100 000 random key streams against a model (I22).
- **T27** zoom: geometry at every factor and corner; 1 000 random damages against scaling the whole frame (I23).
- **T28** narrator: nodes to utterances, pinned; the names of invisible characters.
- **T33** FFNC: every refusal of the whole-file check; 200 000 files with flipped bytes through the reader under ASan (I27); every code point of the repertoire has a glyph or is in the generator's report; I26 for each of the ten FFNT files; the strike of 500 pinned glyphs equals `ffnt.py`'s reading, and outline glyphs at 20, 24, 32 and 64 equal pinned checksums on the host and both guests.
- **T34** sealing, kernel unit tests and `IPC`: a writable mapping after the seal is `EPERM`; a seal under a live writable mapping, in this or another process, is `EBUSY`; read mappings and a descriptor passed by `SCM_RIGHTS` keep working; a second seal is 0.
- **T35** `fontd` over real sockets on the host: a client that connects and says nothing, one that sends garbage, 300 connections at once; a reader refuses an unsealed object and one over 32 MiB; with nobody listening a layout is boxes and no wait (I29).
- **T36** East Asian layout: all 11 172 syllables as jamo draw the glyph of their composed form; the cases of 1.4.1 (lone jamo, U+3000, halfwidth kana, selectors); pinned kinsoku lines against the breaker; `keep_hangul_words` on and off; word moves over mixed Japanese; a monospace set gives 2 cells; `CompareNames` over Hangul in both forms.
- **T37** Korean: each of the 11 172 syllables typed by the keys of its jamo gives it; pinned sequences (a final that moves, a compound final that splits, doubled consonants); Backspace after every prefix; 100 000 random key streams against a model that composes whole strings.
- **T38** preedit: 100 000 random operations on a buffer with random preedits against a model (I30); the limit; `ToDisplay` and `FromDisplay` round trips; a protected field's `TextInput` is false.
- **T39** typing relay over the fake transport: each rule of 1.11; a fake clock for the 200 ms; 100 000 random streams from a client, a method and the seat, each hostile in turn, keep I31, I32 and M39's invariants; T23 covers the new layouts.

**QEMU,** both architectures:
- **T29** `FONTS`: the sample gains a decomposed Hungarian line, wide placeholders and a typed and erased mark, compared with `ffnt.py`'s cells; `ls` of a name with ESC and U+202E.
- **T30** `ELEMENTS`: `uitest dump` equals the host's `elements.tree`; the keyboard walk's focus events are the tree's order; `uitest do Button "Show dialog" Press` prints the click's line.
- **T31** new mode `ACCESS_TEST`: a plain client's `AccessAttach` is refused; `wintest --hostile-tree` (a cycle, 10^6 children, silence, a flood) leaves `uitest dump` finished within 5 s and the frame log unchanged; zoom 2x equals `guirender desktop --zoom 2`; taps of Shift then `a` put `A` in a field; `narrator --log` lines for the walk; the strip in `hcl`.
- **T32** in M43's `SESSION_TEST`: locked, `uitest dump` shows the lock's window only.
- **T40** `FONTS` and `ELEMENTS` after X7c: a sample of Chinese, Korean (composed and as jamo) and kana in `sans-16`, `sans-24` and `mono-16` against the host's rendering; the same with `fontd` stopped (boxes); `shmtest` tries to write the font. New mode `INPUT_METHOD_TEST` after X10b: 한국어 typed by keys into a field of `elements`, compared by pixels and by `uitest text`; the method killed inside a syllable; a plain client's `InputMethodAttach` refused.

**Mutation checks** (each must fail the named test, then be reverted): GB11 dropped (T1, T4); WB7 dropped (T2); LB25 dropped (T3); a wide range off by one (T5); kerning added to the last cluster of a line (T11, T12); measuring without kerning (T11); a flow patch that stops one line early (T13); Backspace taking a whole decomposed letter (T14); U+202E let through for a `Foreign` (T16); the right half of a wide cell kept (T17); an id reused after removal (T20); `Perform` on a disabled node (T21); the protected value put into `AccessString` (T22); a reply passed on without the clamp (T24); the role check removed (T24, T31); a latch that survives two keys (T26); damage mapped without the viewport's offset (T27); the sealed check taken out of `MapObject` (T34); a strike offset followed without its bound (T33); a final index off by one in `Compose` (T36); a break allowed inside a Korean word (T36); the moving final dropped (T37); a preedit left in `Text()` (T38); a key passed on before its `InputMethodKeyDone` (T39); the activation number not compared (T39); the role check taken out of `InputMethodAttach` (T39, T40).

## 7. Performance targets and how to measure

`textbench` (host and QEMU, `--quick` in the SHELL mode as `fbbench` is) prints one line per row; the unit tests count work, not time. Idle host, Debug and Release, both architectures. Budgets are set from M41's "a frame that redraws one control under 20 ms" in Debug; the cells are filled at X2, X3, X7b, X7c, X10b and Y2. No guest was run for this design, so every East Asian time is a budget; the one reference is the host, where FreeType draws an unhinted Han glyph in about 10 µs at these sizes. If X7b measures an outline glyph above its budget in Release, a strike for the 24 px line (6.5 MB) is the fallback.

| Measure | Budget (x86-64, QEMU, Debug) | Measured |
|---|---|---|
| Shape and draw a 40-cluster label | 0.3 ms | |
| A table of 30 rows by 6 columns repainted whole | 5 ms of text work; else D13's run cache | |
| A key in a `TextArea` inside a 16 KiB span | 2 ms of layout | |
| First layout of 256 KiB at 600 px | 150 ms | |
| Tables in a program, in the kernel | 32 KiB, 8 KiB | 28, 6 (a trial generation, not built code) |
| Font bytes added by version 2 | 100 KiB | 94.8 KiB (97 120 bytes over the ten files: 61.6 KiB of matrices, 92x95 at `sans-16` to 113x113 at `sans-64`, the rest headers, 13 marks and the `tnum` records; X3e) |
| The East Asian font in the image; in RAM while `fontd` runs | 16 MB; 32 MB | 15.8; 31.6 (stand-in fonts, 1.4.1) |
| Per program for East Asian text | 0 pages of its limit for the font; 512 KiB of glyph cache | by construction |
| `fontd` ready after its start (read, check, seal); the first layout that needs the fallback (connect, map 3 856 pages) | 1 s; 20 ms | not measured |
| A strike glyph; an outline glyph the first time at the 24 px line; a key through the method and back | as an FFNT glyph; 1 ms; 5 ms | not measured |
| A `Node` query answered by the toolkit | 1 ms | |
| `uitest dump` of the gallery | 500 ms | |
| Toolkit cost with no reader | 0 events, 0 strings | |
| Compositor time per wake on access messages | under 1 ms, never past a frame deadline | |
| Zoom 2x, full-screen change at 1920x1080, Release | 8 ms | |

## 8. Steps

Each leaves a working system. Sizes as in the plan (S, M, L).

| Step | Delivers | Size | Risky | When | Tests |
|---|---|---|---|---|---|
| **X1** | `Text::Style`, `FontSet`, `Shape`, `Layout`, `Flow`, `Foreign` with today's behaviour (a cluster is a code point, no kerning); `StyleOf(role, scale)`; every control, `Canvas`, `Surface` and `Font::MeasureText` on them. For 1.4.1 and 1.11, as interfaces nothing uses yet: `Style::language`, `Text::Face` under `FontSet` and its order by language, `Layout`'s decorations, `TextBuffer`'s display view and preedit, `Widget::OnCommit`, `OnPreedit`, `TextInput`, `Host::SetTextInput`, the two host events. **No pixel changes** | M | no | Its own lane with Y1, after M41 A5b is in `feat/gui`, merged before A6a (O4) | T15, T11, T12, T13, T38 |
| **Y1** | `Widget::Id`, `Describe`, `SemanticChildren`, `Perform`, `OnContextMenu`, `Notify`; item keys; one `Activate` per control; the table's sort key; `TextField::SetProtected`; `DumpTree`, `elements.tree` | M | no | The same lane, after X1 | T19 to T22, T25 |
| **X2** | UCD pinned, `unicode.py`, tables, segmentation, `CellWidth`, `Compose`, the policies, `CompareNames`; `TextBuffer` on clusters; UAX #14 wrapping in `Layout` and `Flow`; the script field, Hangul composition, `keep_hangul_words`, word runs; wide boxes in the toolkit | M to L | no | Before M44 B1 and E1 | T1 to T8, T14, T16, T36 without its glyphs |
| **X3** | FFNT 2: `opentype.py`, the generator, `ffnt.py`, the parser; kerning, marks, tabular digits in `Shape`; all ten files and `console_font.c` regenerated; every pinned sheet looked at and re-pinned once; `gfx_check`'s reference | M to L | yes: the kernel's font, every picture | Before M42 A2; at the latest before M44 | T9 to T12, `FONTS PIXELS GRAPHICS ELEMENTS COMPOSITOR`, the matrix |
| **X4** | Console cells: `CellLayout`, `Term`, canonical erase, `LineEditor`, `TerminalSafe` in `ls`, the prompt, `ps`, `top` | M | yes: kernel console | Before M44 A1 | T17, T29, `SHELL FONTS`, the matrix |
| **Y2** | The access messages, the relay and the role in the server, `AccessProvider` and `StaticTree` in the client library, `WindowHost`'s provider, `uitest`, `ACCESS_TEST` | L | yes: untrusted input | With M42 A1, which builds privileged roles anyway | T23, T24, T30, T31, the matrix |
| **Y3** | `KeyFilter`, the pill, the options | S to M | no | After M40 A1d | T26, T31 |
| **X5** | `vi` by units | M | no | Any time after X4 | `vi` unit tests, `SHELL` |
| **Y4** | Zoom | M | no | M45; after M39 D1 settles the present path | T27, T31 |
| **Y5** | `narrator`, the strip, the ring, reader keys | M | no | M45, after M42 A1 | T28, T31 |
| **Y6** | The Accessibility pane and panel | S | no | M44 C2 or M45 | Settings model |
| **X6** | Sizes for 125% to 400%: `mono-48`, `mono-64`, `sans.fvo` and large sizes from outlines | M | no | M45 item 5 | Pictures at each scale |
| **X7a** | Kernel: sealed memory objects, a new syscall (next free number), `fcntl` seals, `docs/posix.md` | S | yes: the syscall ABI | Any time; before X7c | T34, `IPC`, the matrix |
| **X7b** | The source pinned and fetched; `cjk.py`, FFNC in `ffnt.py`; the C++ reader with its checks; outline glyphs through `OutlineRenderer`, `GlyphCache`; `textbench` rows and the decision on a 24 px strike | M to L | no | After X3, whose generator and reader it extends; beside M42 | T33, T10 |
| **X7c** | `fontd` as an init service, `SharedFace`, `fallback.conf`, fallback glyphs in proportional and monospace sets, the build generating the file, pictures | M | yes: a service at boot, the image, the build | After X7a, X7b, X2 and X4; before M44 A2 and B1 are tested, so that they are tested with such names. It changes no pinned picture: it only replaces boxes | T35, T36, T40, `FONTS ELEMENTS`, the matrix |
| **X7d** | Further regional files (`cjk-ja`, `cjk-ko`, `cjk-tc`), the span rule, the language setting in Settings | S each | no | M44 C1 or later | T36 per language |
| **X10a** | `Text::Hangul`; the preedit drawn and committed by `TextBuffer` and `Window`, driven through `OffscreenHost` | S to M | no | After M45; needs no protocol | T37, T38 |
| **X10b** | Messages 48 to 54 and 148 to 154, the role, the relay and the key ring in the server, `RoleInputPopup`, `WindowHost`, the program `ime` with Korean, the switch keys, `INPUT_METHOD_TEST` | L | yes: untrusted input, the key path | After M45, X7c and the security design's S7 | T39, T40, the matrix |
| **X11**, **X12** | Chinese by pinyin with candidates; Japanese by romaji, kana and conversion | L each | no | After X10b; the dictionaries' licence first | Their own design |
| **X8** | UAX #9, visual carets, Hebrew | L | no | After M45 | T18 |
| **X9** | Arabic joining, anchors, a font | L | no | After X8 | Pictures judged by a reader |

**Before M44, because retrofitting is dear:** X1, Y1, X2, X3, X4. X7a to X7c are not a retrofit, since they only fill boxes, but Files and the Terminal are where East Asian names show first, so they belong before M44's tests too. Y2 before M42's and M44's QEMU cases are written, since it changes how they are written.

**What changes in the toolkit that is being built now:**

| Interface | Today | Becomes | Why now |
|---|---|---|---|
| Measuring and drawing text in controls | `FontOf(role)` plus `MeasureText`, `DrawText`, `Advance`, in about 80 places | A `Layout` the control keeps, or `Canvas::DrawText` with a `Style` | M42 to M44 will write several times as many such places |
| `FontOf(TypeRole)` | A process-wide font per role | `StyleOf(role, root scale)` | M45's scale would touch every control again |
| `TextBuffer` boundaries and word kinds | Code points, hand ranges | `Text::` clusters and words | Notes, Files' rename field and the Terminal's selection build on it |
| `TextArea`'s line index and `PatchWrap` | In the control | `Text::Flow` | A second long-text view (Terminal scrollback, a log view) would copy it |
| `Label::Lines`, `TextField::PrefixWidth`, `OffsetAt`, `TextArea::WidthOf`, `OffsetAtX` | Hand sums | `Layout` queries | They are where right-to-left would otherwise have to be written three times |
| `Widget` role and label | Two fields and `Find` | `Id`, `Describe`, `Perform`, `Notify` beside them | Every custom widget an app adds should have them from its first day |
| Items of lists, tables, grids, tabs, segments, and A5d's `MenuModel` | Indexes | A key per item beside the index | Apps keep what `AddItem` returns |
| Activation | Inside each `OnKey` and `OnPointer` | One `Activate` both call | So `Perform` cannot drift from the keys |
| Typed text | `Widget::OnText(char32_t)`, made in the client from a key | `OnCommit(string)` beside it, `OnPreedit`, `TextInput`, `Host::SetTextInput`, a display view in `TextBuffer` | Every field written from M42 on would otherwise be edited again for X10 |
| The font of a cluster | One file per role | A `Text::Face` chosen per cluster by the style's language | The fallback of X7c then touches no control |
| Context menus (A5d) | Not yet written | `Widget::OnContextMenu(point, from_keyboard)` | One entry for the right click, `Shift+F10` and `ShowMenu` |
| `Host::SetTitle(const char*)`, titles in the server | Bytes drawn as they are | Unchanged for the sender; the compositor draws a `Foreign` | M40 is drawing titles now |

**Other lanes** (O4). X1 and Y1 are one lane, cut from `feat/gui` once M41 A5b is in it and merged before A6a pins the gallery.
- **Checked on the windows lane:** A5a, uncommitted there, changes `src/user/desktop/` (`client`, `compositor`, `scene`, `wire`, the new `placement`), its unit tests, the two `CMakeLists.txt` and `docs/development.md`, and nothing under `src/user/ui/`, `graphics/` or `text/`. A5b is `Desktop::Popup` and `wintest` (`docs/plans/m41.md:42`). So the lane starts from a tree whose toolkit is as this document read it.
- **Where the lanes meet.** X1 and Y1 edit `ui/controls/*`, `ui/fonts`, `ui/text_buffer`, `graphics/canvas`, `graphics/font`, new files in `src/user/text/`, and add members to `ui/widget.h`, `ui/host.h`, `ui/event.h` and `ui/window.{h,cpp}`. A5c to A5e run meanwhile and edit `window`, `root`, the new menu, dialog and gallery files, and `host.h` for popups (`host.h:31`). Both lanes therefore add to `widget.h`, `host.h`, `event.h`, `window.cpp` and the two `CMakeLists.txt`. The rule: this lane only adds there (virtual functions with defaults, enumerators at the end), and takes `feat/gui` in after each A5 task lands.
- **Not touched:** `src/user/desktop/`. The numbers of 1.11 are fixed by this document; the lane that next edits `wire/messages.h` after the merge writes them there as a comment. M40 edits `desktop/` only.
- X3 changes every picture with proportional text, so it lands alone, with nothing else in its matrix. X7a is kernel work and meets no GUI lane.

## 9. Deferred

- X7d, X8, X9, X10 to X12, and the scripts 1.1 marks "not planned".
- The kernel mapping a font's pages straight from the initramfs (saves the second copy), and `Term` drawing East Asian cells from the strike in place.
- Squeezed punctuation, vertical text, old Hangul, forms chosen by variation selectors, a second East Asian weight.
- Hyphenation; locale-aware collation; search that ignores accents beyond `CompareNames`.
- A second weight; Inter's contextual alternates (a raised colon between digits).
- GPOS mark anchors (with X8 or X9).
- Braille, speech, bounce keys, mouse keys, colour filters.
- A reader for the text consoles.
- Reading order hints for layouts that are not in visual order (none exist).

## 10. Questions for the owner

**Answered on 2026-11-29:** question 1 as far as East Asian text goes (O1 to O3), and the X1 and Y1 half of question 7 (O4). Answered on 2026-11-30: 2, 3, 7, 10, 11 and 12. Questions 4 to 6, 8 and 9 and the rest of 1 are open.

1. **Which further scripts?** *Recommendation:* decide after M44. *Costs:* Vietnamese and the rest of Latin are a repertoire line and about 0.6 MB; Hebrew is X8 (L); Arabic X8 and X9 (two L). Saying no keeps boxes there, honestly.
2. **Kerning at every size, the body size included?** **Yes (owner, 2026-11-30).** *Recommendation:* yes. *Cost of yes:* every pinned picture with text is looked at and re-pinned once (X3), and 63 KiB of font data; done after M42 it would be several times as many pictures. *Cost of no:* `To`, `AV`, `LT` stay 1 to 5 px too wide and the gallery differs from the prototype in every line.
3. **Unicode's files: commit or fetch?** **Commit all (owner, 2026-11-30).** *Recommendation:* commit the licence and the two small test files, fetch the rest pinned by SHA-256 into `deps/`. *Costs:* all committed is 12 MB now and 27 MB with the bidi tests; all fetched lets the cluster and word tests be skipped on a machine without network.
4. **Equal-width digits as a style** (D9)? *Recommendation:* yes; the lock screen's clock and M44's tables use it. *Cost of no:* those places use `mono-16`, or digits jitter.
5. **The console's cell rules** (wide is 2, marks join, 1.8)? *Recommendation:* yes, before M44 A1 extracts the VT core. *Cost of yes:* X4 and a matrix. *Cost of later:* the same change in two users of the core, and Terminal tests pinned to the old rule.
6. **Accessibility through the compositor** (D23), not reader to app? *Recommendation:* through it. *Cost:* about 600 lines in the one process that must stay small, bounded by rule 10. *The other way:* a listener and a trust decision in every program, and no way to describe the decorations.
7. **When is Y2 built?** **With M42 A1 (owner, 2026-11-30).** *Recommendation:* with M42 A1, the rest in M45 as planned. *Cost:* a lane of L before M42's cases, repaid in every later QEMU case. *Leaving it to M45* means M42 to M44 pin coordinates and log lines.
8. **Keys.** macOS uses Command+F5 for VoiceOver; `Super+F5` is M40's window menu. *Recommendation:* `Super+Alt+F5` opens an accessibility panel (zoom, narration, sticky and slow keys, high contrast, reduce motion), `Super+Alt+8`, `=` and `-` zoom as on macOS, Super with the wheel zooms too, five presses of Shift toggle sticky keys, and the reader's modifier is Caps Lock (VoiceOver allows it) while narration is on. *Caveat, checked in `seat.cpp`:* with `--ctrl-alt-super` on the development host, `Super+Alt+key` is `Super+key`, so there these are reached by Quill, the panel and the wheel only. *Alternative:* `Super+Shift+F5` and `Super+Shift+Z`, typeable everywhere, not macOS's.
9. **Sizes above 64 px from outlines at run time** (D12)? *Recommendation:* yes, decided now, built in M45. *Cost of no:* eleven more bitmap files, about 5.3 MB, and still no clock at 300% and 400%, whose files would pass the 4 MiB font limit. D34 already draws East Asian glyphs from outlines at run time, so a no here would no longer save the code, only keep Latin on bitmaps.
10. **How much of the East Asian font is bitmaps?** **The 16 px strike plus outlines (owner, 2026-11-30).** *Recommendation:* a hinted strike for the 16 px line and outlines for everything else, 15.8 MB. *Outlines only:* 12.3 MB, and Body and Mono text is visibly softer (11.9% of ink pixels near full coverage against 16.4%). *Strikes at 16 and 20:* 20.6 MB, and headings sharpen. Each regional file later costs about the same again. The sizes are measured on stand-in fonts and move with the real source.
11. **A kernel change and a service for fonts** (X7a, `fontd`)? **Yes (owner, 2026-11-30).** *Recommendation:* yes. *Cost:* a syscall (the risky class), a matrix, a service that must be up before the first Han character, and the font in RAM twice (31.6 MB). *Cost of no:* every program that shows such text reads 15.8 MB into its 64 MiB and checks it at each start, or the font stays under 4 MiB, which is the 16 px strike without Hangul and no other size.
12. **Is the generated font committed?** **No, generated at build (owner, 2026-11-30).** *Recommendation:* no: fetch the pinned source into `deps/`, generate once per build folder, commit only the SHA-256. *Cost:* every image build needs Python with the pinned `freetype-py` and one fetch of about 16 MB; a host without network cannot make the file and builds an image with boxes. *Cost of committing:* 15.8 MB in the repository, and again in its history at every regeneration.

## 11. Accepted limits

- Only Latin as far as Extended-A, monotonic Greek and Cyrillic, and from X7c the repertoire of 1.4.1, have glyphs; everything else is a box per cluster (1.1).
- Han characters are drawn in mainland China's forms for every reader until further regional files exist; the choice is by language, never by character or variation selector.
- East Asian text is hinted only at the 16 px line; elsewhere it is drawn from outlines, unhinted. Punctuation is not squeezed. There is no vertical text and no old Hangul. The kernel's console shows wide boxes; only the toolkit and the Terminal draw it.
- Hangul breaks at spaces; kinsoku is strict; a word command takes a run of Han or of Hiragana as one word, since there is no dictionary.
- Without `fontd`, or on a build made without the source font, East Asian text is boxes. `fontd` holds at most three regional files, and the font's bytes are in RAM twice.
- Nothing East Asian can be typed before X10; then one input method, one state for the session, Korean in the two-set layout only. An input method sees what is typed into every field that asks for it.
- Kerning and mark placement are in whole pixels; leftover marks are placed by a rule, not by the font's anchors.
- No ligatures, no contextual alternates, one weight, no hyphenation.
- A cluster, a kerning pair and a line-break context end at a 16 KiB span boundary inside a longer line.
- At most 8 marks of a cluster are drawn.
- The console's unit is the cell: a joined emoji is several cells there; U+FE0F does not widen; ambiguous-width characters are narrow.
- A mark on the console that has no precomposed glyph in `mono-16` is dropped.
- Word boundaries are Unicode's defaults: `a.b` is one word; Thai, Lao and Khmer have none inside a phrase.
- Lists sort by `CompareNames`, not by any language's dictionary: Han by code point, not by reading; halfwidth and fullwidth forms are different letters.
- Look-alike letters of different scripts are not flagged.
- The ten FFNT files are still read into each process that uses them.
- The narrator is English, writes instead of speaking, and reads only what a client describes; a client without a provider is an unnamed canvas.
- Zoom enlarges pixels by whole factors and does not sharpen them; with an absolute pointer the host's cursor and the drawn one differ.
- Sticky and slow keys do not exist on the text consoles.
- After 2^32 widgets in one process an id could repeat; after 2^24 rows a table renumbers.
- A reader holds a privileged role and can act as the user in every window; who gets the role is a compositor option until M43's session exists.
