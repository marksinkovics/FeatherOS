# Image viewer: the decoder library (Lane V, V1), with outlines of V2 and V3

Written 2026-12-11 for `docs/plans/viewer-usb.md`, Lane V. Nothing is built. Owner decisions so far: a PNG or BMP that would decode above 16 MiB shows "Too large" (no downscaled decode); JPEG (V4) is out of scope here. The open questions are in section 9.

## 0. Facts checked in the tree

- No image reader exists. M49 wrote `src/user/graphics/png.{h,cpp}` (`PngWriter`, `WritePng`, `Crc32`) and `src/user/graphics/deflate.{h,cpp}` (`Deflater`, fixed Huffman only, `Adler32`, `ByteSink`). The tests have a reference inflater for stored and fixed blocks only (`tests/unit/user/graphics/inflate.h`, test code), and an outside oracle: CTest `graphics.png_oracle` runs the host tool `png_dump` under `python3 -I tools/png_check.py`.
- The repo has no `src/user/lib/`. Shared user code lives in topic folders (`graphics/`, `text/`, `ui/`), listed in `featheros_user_support` (`src/user/CMakeLists.txt`) and in `tests/unit/CMakeLists.txt`. Debug builds compile at `-O0`, except the files in `FEATHEROS_DESKTOP_PAINTING_SOURCES`, which get `-O2`.
- Pixels: `Graphics::Surface` owns `uint32_t` pixels (`calloc`, so a failed allocation gives an invalid surface, not an abort), sides 1 to `MaximumDimension` (16384), `PixelFormat::Xrgb` or `PremultipliedArgb`. `Canvas::DrawSurfaceScaled` averages when shrinking and takes the nearest pixel when enlarging.
- A process has at most 16384 pages (64 MiB, `docs/limits.md`).
- Unit tests build with ASan and UBSan by default (`SANITIZE=ON`).
- Documents: Files opens a file only in Notes. `View::Open` calls `Classify(name, head)` (`apps/files/open_with.h`: `Text` or `None`), then `Services::OpenInNotes(path)`, which opens the file `O_RDONLY | O_NOFOLLOW` and calls `Session::AskLaunchWith("notes", true, with, &answer)`. The app gets the descriptor via `UI::LaunchDocuments()` (M44 1.1). Files has no "Open With" menu, although the plan mentions one.
- Registry entries are `initramfs/apps/<id>.app`. `rights=` takes the right names of `security_names.cpp` (identity, elevate, signal, mount, net-admin, net-client, net-server, time, power, seat, service, ipc, ...). No right limits file reads. File reads follow the uid. `role=` is empty, `settings`, `tasks` or `capture`. No app icon shows a picture; the existing icons are blocks, calc, folder, lamp, monitor, note, pulse, shapes, sliders and term.
- The screenshot notice's "Show" (`docs/design/screenshot.md` 5.4) opens Files at a folder. The shell knows the folder, not the file name. `screenshot` has exited when the user presses Show.

## 1. Scope

**In V1:** a pure decoder library and its tests. It does no I/O, no syscalls and keeps no global state. It takes bytes and a set of limits. It returns a premultiplied ARGB `Surface` or an error value.

- **PNG:** all five colour types and all valid bit depths, the five filters, `PLTE`, `tRNS`, and Adam7 (as the last step of V1). The inflater is our own: stored, fixed and dynamic blocks. CRCs and the Adler-32 are checked. Ancillary chunks are skipped after their CRC is checked.
- **BMP:** the `BITMAPINFOHEADER` family (headers of 40, 52, 56, 108 and 124 bytes). Bit counts 1, 4 and 8 with a palette, 16 and 32 with `BI_RGB` or `BI_BITFIELDS`, and 24. Rows bottom-up or top-down.

**Out of V1:** BMP RLE4 and RLE8 (decision D2), the OS/2 headers (12 and 64 bytes), BMP JPEG/PNG payloads, `BI_ALPHABITFIELDS`, bit counts 2 and 64. JPEG, GIF and APNG animation are also out (APNG shows its default image). Gamma, `iCCP`, `sRGB` and `cHRM` are ignored, so pixels are shown as stored. No decode is ever partial: a damaged file shows an error, not half a picture.

## 2. Files and types

The folder is `src/user/image/` and the namespace `FeatherOS::Image`. It follows the `graphics/` and `text/` folders (decision D1). Headers declare and `.cpp` files implement.

| File | Holds |
|---|---|
| `image/image.h`, `image.cpp` | `Format`, `DecodeError`, `Limits`, `Info`, `Probe`, `Decode`, the dispatch by signature |
| `image/reader.h`, `reader.cpp` | `Reader`, the only cursor over the input: every read goes through `Need` |
| `image/inflate.h`, `inflate.cpp` | `Inflater` (RFC 1950 and 1951), with a bounded sink and a work counter |
| `image/png_decode.h`, `png_decode.cpp` | Chunk walk, IHDR/PLTE/tRNS rules, unfilter, rows to pixels, Adam7 |
| `image/bmp_decode.h`, `bmp_decode.cpp` | Headers, palette, bitfields, rows to pixels |
| `image/pixels.h`, `pixels.cpp` | Premultiply, sample scaling (1, 2, 4 and 16 bits to 8), bitfield extraction |

The names avoid the M49 writer's `graphics/png.h`. The decoder reuses `Graphics::Crc32` and `Graphics::Adler32`. Writer and reader share them, so the Python oracle (T1) is what checks them against an outside implementation.

```cpp
namespace FeatherOS::Image
{

enum class Format : uint8_t
{
    Unknown,
    Png,
    Bmp,
};

enum class DecodeError : uint8_t
{
    None,
    UnknownFormat, // neither the PNG signature nor "BM"
    Truncated,     // the bytes end inside a structure, or IEND is missing
    TooLarge,      // over a Limits field (I1); Info holds the size when it is known
    BadHeader,     // a header field out of its range or an invalid combination
    BadChunk,      // PNG chunk order, repeat, missing chunk, wrong length or a bad type byte
    BadCrc,
    BadZlib,       // zlib header, FDICT, Adler-32, bytes after the zlib stream
    BadDeflate,    // block type 3, bad code lengths, bad symbol, distance too far, LEN != ~NLEN
    BadFilter,     // a PNG filter byte above 4
    DataSize,      // inflate output short of or past the size IHDR implies
    BadPalette,    // missing or wrong palette, an index past the palette's end
    Unsupported,   // a valid file of a kind V1 does not read (unknown critical chunk, RLE, ...)
    OutOfMemory,
};

struct Limits
{
    int32_t max_width = 16384;                 // Graphics::MaximumDimension
    int32_t max_height = 16384;
    size_t max_output_bytes = size_t{16} << 20; // width * height * 4
    size_t max_input_bytes = size_t{16} << 20;  // decision D3
};

struct Info
{
    Format format = Format::Unknown;
    int32_t width = 0; // 0 until a header has been read
    int32_t height = 0;
    bool alpha = false; // the file can hold alpha below 255
};

// Reads the header only. Allocates nothing. TooLarge still fills `info`.
DecodeError Probe(const uint8_t* bytes, size_t count, const Limits& limits, Info* info);

// On None, `out` is a valid PremultipliedArgb surface of info's size. On any error, `out` is left
// unchanged.
DecodeError Decode(const uint8_t* bytes, size_t count, const Limits& limits,
                   Graphics::Surface* out, Info* info);

} // namespace FeatherOS::Image
```

The user-facing sentences belong to the viewer (V2), not to the library.

```cpp
class Reader
{
public:
    Reader(const uint8_t* bytes, size_t count);
    // False when fewer than `count` bytes remain; nothing is consumed then.
    bool Need(size_t count) const;
    bool Skip(size_t count);
    bool U8(uint8_t* value);
    bool U16Le(uint16_t* value);
    bool U32Le(uint32_t* value);
    bool U32Be(uint32_t* value);
    // A pointer to the next `count` bytes, consumed; null when they are not all there.
    const uint8_t* Take(size_t count);
    size_t Offset() const;
    size_t Left() const;
};
```

The inflater pulls its input from an `InflateSource` and pushes its output to an `InflateSink`. PNG's source walks the IDAT chunks, because one zlib stream spans many chunks. BMP does not use the inflater.

```cpp
class InflateSource
{
public:
    virtual ~InflateSource() = default;
    // The next piece of compressed bytes: a non-empty span, an empty span at the end of the data,
    // or false with `error` set (a chunk rule or CRC failed between IDATs).
    virtual bool Next(const uint8_t** bytes, size_t* count, DecodeError* error) = 0;
};

class InflateSink
{
public:
    virtual ~InflateSink() = default;
    // False stops the inflater with the sink's error (DataSize, BadFilter, BadPalette).
    virtual bool Put(const uint8_t* bytes, size_t count, DecodeError* error) = 0;
};

class Inflater
{
public:
    // `limit`: the most bytes the sink accepts in total; one more byte is DataSize (I4).
    Inflater(InflateSource* source, InflateSink* sink, uint64_t limit);
    // A whole zlib stream: header, blocks up to BFINAL, Adler-32.
    DecodeError Run();
    uint64_t Produced() const;
    // Abstract work units (I5): bits read, bytes copied, table entries built.
    uint64_t Work() const;
};
```

The inflater's memory is fixed: a 32 KiB history ring plus a 32 KiB output batch, and code-length, count and symbol tables of at most 320 entries. Symbols are decoded canonically, one bit at a time, at most 15 steps a symbol, as zlib's `puff.c` does. A lookup table comes later only if section 8 measures a need. The image's raw bytes are never held whole. Each pass's rows stream through two row buffers (the previous row and this one), so a 16-bit RGBA image does not need 32 MiB of raw data.

## 3. PNG rules

**Signature and chunks.** The file starts with the 8-byte signature, otherwise UnknownFormat. Each chunk is a length (big-endian, at most 2^31 - 1, else BadChunk), a type, data and a CRC. A length past the bytes left is Truncated. The type bytes must be ASCII letters, else BadChunk. The CRC covers type and data, and a mismatch in any chunk, ancillary or not, is BadCrc. Order rules (all BadChunk unless stated):

- `IHDR` is the first chunk, exactly once, 13 bytes long.
- `PLTE`: at most once, before the first `IDAT`. Its length is a multiple of 3, with 1 to 256 entries. For colour type 3 it is required (else BadPalette) and holds at most 2^depth entries (else BadPalette). It is forbidden for types 0 and 4. For types 2 and 6 it is checked and ignored.
- `tRNS`: at most once, after `PLTE` and before `IDAT`. Forbidden for types 4 and 6. Its length is 2 for type 0 and 6 for type 2. For type 3 it holds 1 up to the palette's count of entries (more is BadPalette).
- `IDAT`: one or more, all consecutive. Another chunk between two `IDAT`s is BadChunk. An empty `IDAT` is allowed.
- `IEND`: 0 bytes long, after the `IDAT`s. A file without it is Truncated. Bytes after `IEND` are ignored (decision D4).
- An unknown critical chunk (upper-case first letter, for example `CgBI`) is Unsupported. Unknown ancillary chunks are skipped after the CRC check. That includes `zTXt` and `iCCP`, which are never inflated.

**IHDR.** Width and height are 1 to 2^31 - 1, else BadHeader. Above `Limits` they are TooLarge, and so is `width * height * 4 > max_output_bytes` (64-bit arithmetic). Compression method 0, filter method 0 and interlace 0 or 1, else BadHeader. Allowed colour types and depths: type 0 with 1, 2, 4, 8 or 16; type 2 with 8 or 16; type 3 with 1, 2, 4 or 8; types 4 and 6 with 8 or 16. Any other pair is BadHeader.

**Raw size.** `RawSize` = the sum over passes (one pass, or Adam7's seven) of `pass_height * (1 + ceil(pass_width * bits_per_pixel / 8))`. A pass with zero width or zero height adds nothing and has no filter bytes. The sum is computed in 64 bits. It is the inflater's `limit`.

**Zlib.** CM is 8 and CINFO at most 7; `(CMF * 256 + FLG) % 31 == 0`; FDICT is clear. Otherwise the error is BadZlib. Then come the blocks:

- Type 0 (stored): skip to the byte boundary. `LEN == ~NLEN`, else BadDeflate. LEN bytes past the input are Truncated.
- Type 1 (fixed) and type 2 (dynamic). Type 3 is BadDeflate.
- Dynamic headers: HLIT at most 286 and HDIST at most 30, else BadDeflate. A code-length code 16 with no previous length is BadDeflate, and so is a repeat past HLIT + HDIST. Code length 0 for symbol 256 is BadDeflate. An over-subscribed code is BadDeflate. An incomplete code is BadDeflate, except a distance code with a single length-1 code.
- Symbols 286 and 287 and distance codes 30 and 31 are BadDeflate. A distance beyond the bytes produced so far is BadDeflate (there is no preset dictionary).
- After the BFINAL block, the Adler-32 follows (4 bytes, big-endian, which may span IDATs). A mismatch is BadZlib.
- Compressed bytes left in the IDATs after the Adler-32 are BadZlib. The input ending before BFINAL is Truncated.
- Produced bytes beyond `RawSize` are DataSize, raised the moment the limit is passed. A stream that ends short of `RawSize` is DataSize.

**Rows.** Each row of each pass starts with its filter byte (0 to 4, else BadFilter). It is unfiltered with `bpp = max(1, bits_per_pixel / 8)`. The previous row is all zeros for the first row of each pass. Paeth follows the PNG specification, with ties going to a, then b, then c. Then each pixel becomes premultiplied ARGB:

- **Samples:** depths 1, 2 and 4 scale by 255, 85 and 17. 16-bit samples keep their high byte (as libpng's `strip_16`).
- **Grey and RGB:** with a `tRNS` value, a pixel whose samples all equal it at the file's depth (16-bit compared whole) gets alpha 0; every other pixel gets 255.
- **Palette:** an index at or past `PLTE`'s count is BadPalette. Alpha comes from `tRNS[index]`, or is 255 past the end of `tRNS`.
- **Premultiply:** `c' = (c * a + 127) / 255`, per channel.
- **Row ends:** bits past the row's end in its last byte are ignored.

**Adam7.** Passes use the standard origins and steps: (0,0,8,8), (4,0,8,8), (0,4,4,8), (2,0,4,4), (0,2,2,4), (1,0,2,2), (0,1,1,2), as x0, y0, dx, dy. Pixel `i` of pass row `j` goes to `(x0 + i * dx, y0 + j * dy)`. Its pass size is `ceil((W - x0) / dx)` by `ceil((H - y0) / dy)`, or 0. Only the final image is shown; there is no progressive display.

## 4. BMP rules

- **File header:** 14 bytes. `"BM"` (else UnknownFormat), then `bfSize`, which is ignored because it is often wrong, two reserved words (ignored) and `bfOffBits`.
- **DIB header:** `biSize` is 40, 52, 56, 108 or 124. 12 and 64 (OS/2) are Unsupported. Any other value is BadHeader. A header past the end of the file is Truncated.
- **Size:** width 1 to `max_width` (0 or negative is BadHeader). Height non-zero: negative means top-down, positive bottom-up. `INT32_MIN` is BadHeader. `|height|` and `width * |height| * 4` are checked against `Limits` (TooLarge). Planes must be 1 (else BadHeader).
- **Bit count and compression** (`biCompression`):
  - 1, 4 or 8 bits with 0 (`BI_RGB`): a palette.
  - 16 or 32 bits with 0 or 3 (`BI_BITFIELDS`).
  - 24 bits with 0.
  - Compression 1 or 2 (RLE8, RLE4) is Unsupported (D2), and so are 4 (JPEG), 5 (PNG) and 6.
  - Bit counts 0, 2 and 64 are Unsupported. Any other bit count, or another pairing of the values above, is BadHeader.
- **Masks:** with `BI_BITFIELDS` and a 40-byte header, 12 bytes of masks follow the header. Headers of 52 bytes or more hold them, and the alpha mask from 56 bytes. Each non-zero mask is one run of contiguous ones within the bit count. R, G and B are non-zero and no two masks overlap, else BadHeader. `BI_RGB` 16-bit means 0x7C00, 0x03E0 and 0x001F. `BI_RGB` 32-bit means 0x00FF0000, 0x0000FF00 and 0x000000FF, with no alpha (decision D5). An `n`-bit field `v` scales to `(v * 255 + (2^n - 1) / 2) / (2^n - 1)`, in 64 bits, for n from 1 to 32. With no alpha mask, alpha is 255. With one, alpha is straight and gets premultiplied.
- **Palette:** it follows the header and masks. Its count is `biClrUsed`, or 2^bits when that is 0. A count above 2^bits is BadPalette. Entries are 4 bytes, B G R and a byte that is ignored. A palette that runs past `bfOffBits` or the file's end is BadHeader or Truncated. An index at or past the count is BadPalette.
- **Pixels:** `bfOffBits` must be at or past the end of the header, masks and palette (else BadHeader). The stride is `((width * bits + 31) / 32) * 4`, in 64 bits. `stride * |height|` must fit in `count - bfOffBits`, else Truncated. Bottom-up row `y` is at `bfOffBits + (|height| - 1 - y) * stride`. Padding is ignored. `biSizeImage`, the resolution, the colour space and the V5 profile are ignored.

## 5. Invariants

Each names the tests that fail when it breaks.

- **I1. Caps before memory.** Width and height are at most `Limits::max_width` and `max_height`, `width * height * 4 <= max_output_bytes` and `count <= max_input_bytes`. All of this is checked from the header, in 64-bit arithmetic, before any allocation. A breach gives TooLarge with `Info` filled. T7, T13.
- **I2. No allocation sized by the file.** `Decode` allocates only the output `Surface` (after I1) and fixed state: the inflater's 64 KiB, two row buffers of at most `1 + max_width * 8` bytes each, the tables and the palette of 256 entries. The total is at most `width * height * 4 + 400 KiB`, whatever the file says. A failed allocation is OutOfMemory. T11.
- **I3. Every length is checked before use.** Input is read only through `Reader`. `Need(n)` compares `n <= count - offset`, never `offset + n`. Every file-derived offset (`bfOffBits`, chunk lengths, `LEN`, the palette's end) is checked against the bytes left before it is used. T5, T8, T9, T10. *(Mutation M1.)*
- **I4. Inflate is bounded by the declared size.** The sink takes at most `RawSize` bytes. The first byte past it stops decoding with DataSize, and nothing is stored past the limit. A zip bomb costs at most `RawSize` output bytes of work. T6. *(Mutation M2.)*
- **I5. Bounded work.** `Work() <= 400 * input_bytes + 8 * RawSize + 4096`. No loop runs a count read from the file unless that count is bounded by input already consumed, by output under I4, or by a constant: 286 + 30 code lengths, 256 palette entries, 7 passes. BMP work is linear in `width * height`. T12, T9.
- **I6. Writes stay inside.** Each pixel write is at `y * width + x` with `x < width` and `y < height`, from the row loop or Adam7's fixed table. Row buffers are written only up to their computed length. T1, T8, T9 (ASan).
- **I7. All or nothing.** None is returned only after every CRC, the Adler-32, the chunk rules and `IEND` (PNG), or every row (BMP), have passed. On any error the new surface is freed and `*out` is untouched. T5, T10.
- **I8. Pixels are right.** For every supported kind, the output equals what an independent Python decoder computes from the same file under the rules of sections 3 and 4. T1, T2, T3.
- **I9. Pure.** No syscall, no file, no global or static mutable state. The fixed Huffman tables are built per stream or are `constexpr`. The same input gives the same output and error. T1 (a run twice gives equal results).
- **I10. Errors are values.** No input reaches an `assert`, `abort`, exception or UB. Any byte string returns some `DecodeError` within I5's work. T8, T9 under ASan and UBSan.

## 6. Tests

Files:
- `tests/unit/user/image/{inflate_tests,png_decode_tests,bmp_decode_tests,hostile_tests}.cpp`, tag `[image]`.
- `tests/unit/user/image/builder.h`, a test-only PNG and BMP builder: chunks with correct CRCs, zlib streams from stored blocks or `Graphics::Deflater`.
- `tests/unit/tools/image_decode.cpp`, a host tool that decodes each file in a directory into `<name>.raw` or `<name>.error`.
- `tools/image_corpus.py` (stdlib only: `zlib`, `struct`, `random`), run by CTest `image.oracle`.
- The counting allocator `tests/unit/user/graphics/allocation_count.h` is reused.

- **T1** (I6, I8, I9; **outside oracle**). CTest `image.oracle`: `python3 -I tools/image_corpus.py IMAGE_DECODE DIR`.
  - Python writes PNGs with `zlib.compress` at levels 0, 1, 6 and 9 (stored, fixed and dynamic blocks) and with `zlib.compressobj(wbits=15)` plus `Z_SYNC_FLUSH` per row (empty stored blocks).
  - Every colour type with every depth (15 pairs). Each filter type forced on every row, and a seeded random mix. Python applies the filters itself.
  - Sizes 1x1, 1x64, 64x1, 3x5, 17x13, 33x1 and 7x9 (sub-byte row ends).
  - `tRNS` for types 0, 2 and 3, with a tRNS shorter than the palette. A palette shorter than 2^depth.
  - 16-bit samples where the high byte and rounding differ (0x00FF, 0x7F80).
  - IDATs split at every byte, empty IDATs, a 1-byte IDAT carrying the Adler-32's last byte. `tEXt`, `gAMA` and an unknown ancillary `vpAg` before and between the critical chunks. Bytes after `IEND`.
  - Adam7 for every colour type, at sizes 1x1 to 9x9 (passes with no pixels) and 33x17.
  - Python computes the expected premultiplied ARGB by its own unfiltering and conversion. The tool's `.raw` must match byte for byte. Each file is decoded twice and the results must agree.
- **T2** (I8; outside oracle). The same CTest makes BMPs with `struct`:
  - 1, 4 and 8 bit with full and short palettes and `biClrUsed`.
  - 16-bit 555 (`BI_RGB`) and 565 (`BI_BITFIELDS`). 24-bit. 32-bit `BI_RGB`, `BI_BITFIELDS` with and without alpha, 2-10-10-10 masks.
  - Headers of 40, 108 and 124 bytes. Bottom-up and top-down. Widths 1 to 9 (every padding). A gap between the palette and `bfOffBits`.
- **T3** (I8). `png_decode_tests`: the M49 writer round trip. Random XRGB images and premultiplied ARGB images at alpha 0, 255 and random, at sizes 1x1, 1x16384, 16384x1 and 333x77, go through `WritePng` and then `Decode`.
  - Opaque and alpha 0 or 255: equal exactly.
  - Other alphas: each channel within 1. A second `WritePng` and `Decode` of the result gives the same pixels.
- **T4** (I4, I8). `inflate_tests`: zlib vectors recorded from Python in the test (stored; fixed; dynamic; a distance of 32768; length 258; a match across a 32 KiB ring wrap; a stream split into 1-byte pieces). Also the `Deflater`'s output for random data, and the stream "" and "a" times 1000.
- **T5** (I3, I7). `hostile_tests`, PNG, each with its expected error (section 7): truncated at each structure, a bad CRC in IHDR, IDAT and an ancillary chunk, filter byte 5, two IHDRs, IHDR not first, no IDAT, no IEND, IDATs not consecutive, PLTE after IDAT, PLTE for type 0, PLTE of 0, 257 or 3n+1 entries, type 3 without PLTE, palette index past the end, tRNS for type 6, a tRNS longer than the palette, a chunk length of 0x80000000 and one past the end, an IHDR of length 12, an invalid type/depth pair, interlace 2, FDICT set, a bad Adler-32, bytes after the zlib end, block type 3, an over-subscribed code, a distance too far, LEN != ~NLEN, and an unknown critical chunk. After each, `out` is still invalid.
- **T6** (I4). Zip bomb: a 1x1 grey 8-bit PNG (`RawSize` 2) whose IDAT is `zlib.compress(bytes(1 << 30), 9)` (about 1 MiB, made in Python, stored under `tests/unit/data/` or built at test time). Expected: DataSize; `Produced()` at most `RawSize + 1`; `Work()` under 10^5; the same allocation count as a 1x1 file.
- **T7** (I1). IHDR and BMP headers of 16385x1, 1x16385, 2049x2048 (output 16 MiB + 8 KiB), 2048x2048 (exactly 16 MiB: accepted), 0x1, 2^31-1 square, a BMP height of `INT32_MIN`, and input of `max_input_bytes + 1`. Expected: TooLarge or BadHeader, with zero allocations (counting allocator).
- **T8** (I3, I6, I10). Truncation sweep: every prefix of six corpus files (PNG fixed, dynamic and Adam7; BMP 4, 24 and 32 bit) is decoded. Each prefix gives an error, never None, and none is an ASan or UBSan finding.
- **T9** (I3, I5, I10). Seeded mutation fuzz, 20,000 cases: byte flips, chunk length changes, and copied or removed chunks. Half the cases recompute the CRCs so the parser reaches inflate and the rows. Each case returns within I5's bound under ASan and UBSan.
- **T10** (I3, I7). `hostile_tests`, BMP:
  - Headers: `biSize` 12, 64 and 41; planes 2; bit count 2, 7 and 64.
  - Compression: RLE8 and RLE4; `BI_BITFIELDS` with 24 bits; overlapping masks, a zero R mask, a non-contiguous mask, a mask above the bit count.
  - Palette: `biClrUsed` 257 at 8 bits; an index past `biClrUsed`.
  - Offsets: `bfOffBits` inside the header, past the end, and past the end minus one row.
- **T11** (I2). Counting allocator: the peak during `Decode` minus the output equals the same value for 64x64 and 2048x2048 16-bit RGBA, and is at most 400 KiB.
- **T12** (I5). A 16 MiB input of minimal dynamic blocks with no symbols, and one of empty stored blocks, after a valid IHDR: `Work()` within the bound, the result DataSize or Truncated. A 2048x2048 RGBA PNG made at level 0: `Work()` within the bound.
- **T13** (I1). `Probe` on each T1 file gives the same `Info` as `Decode` and allocates nothing. On T7's files it gives TooLarge with width and height filled.

**Mutations (V1, at most two):**
- **M1.** `Reader::Need` lets `count - offset` pass by one, or the PNG chunk walk skips the length check. Expected to be caught by T8 (ASan) and T5.
- **M2.** The inflater's limit is removed, so the sink grows. Expected to be caught by T6 (Produced, Work and allocations) and by T12.

## 7. Edge cases

| Case | Result |
|---|---|
| 0 bytes; 7 bytes of the PNG signature; `"B"` | UnknownFormat; Truncated; UnknownFormat |
| PNG signature, then nothing | Truncated |
| IHDR length 12 or 14 | BadChunk |
| IHDR width 0 | BadHeader |
| 2049x2048 RGBA (16 MiB + 8 KiB output) | TooLarge, `Info` 2049x2048 |
| 1x1 file whose IDAT inflates to 1 GiB | DataSize at the third byte of output |
| Stream ends one byte short of `RawSize` | DataSize |
| IDAT split in the zlib header or the Adler-32 | None (valid) |
| Two IDAT runs with a `tEXt` between | BadChunk |
| Filter 4 on the first row (no row above) | None: the row above counts as zeros |
| Filter byte 5 | BadFilter |
| Type 3, 1-bit, a palette of 1 entry, a pixel with index 1 | BadPalette |
| Type 3 with tRNS longer than PLTE | BadPalette |
| tRNS for grey, 16-bit, value 0x0100 vs a pixel 0x01FF | Not transparent (compared at 16 bits) |
| Adam7 1x1 (passes 2 to 7 empty) | None; `RawSize` 2 for 8-bit grey |
| Adam7 with a filter byte in an empty pass's place | DataSize or BadFilter, never a write |
| Unknown critical chunk `CgBI` | Unsupported |
| Bad CRC in `tEXt` | BadCrc |
| Garbage after `IEND` | None |
| BMP 1-bit width 33 (padding 3 bytes 7 bits) | None |
| BMP 24-bit with `bfSize` 0 and `biSizeImage` 0 | None (both ignored) |
| BMP height -1 (top-down, 1 row) | None |
| BMP RLE8 | Unsupported |
| BMP 32-bit `BI_RGB` with alpha bytes 0 | None, opaque (D5) |
| BMP `bfOffBits` 0 | BadHeader |
| BMP pixel data one byte short | Truncated |
| Input above `max_input_bytes` | TooLarge before parsing |
| Allocation of the output fails | OutOfMemory, `out` untouched |

## 8. Steps of V1 (about eight files each)

Every step adds its sources to `featheros_user_support` and to `FEATHEROS_DESKTOP_PAINTING_SOURCES` (`-O2` in Debug, so a 16 MiB decode does not run at `-O0`), and to `tests/unit/CMakeLists.txt`. Each step ends with `featheros_unit_tests "[image]"`, the unit tests and `quality.sh check`. No smoke test covers V1, because nothing in the guest calls the library yet.

- **V1a, Reader and inflate** (risky: untrusted input, mutation M2). Files: `image/image.h`, `image/reader.{h,cpp}`, `image/inflate.{h,cpp}`, `tests/unit/user/image/inflate_tests.cpp`, and both CMake lists. Tests: T4, and T6's inflate half (a sink with a limit).
- **V1b, non-interlaced PNG** (risky, mutation M1). Files: `image/image.cpp`, `image/png_decode.{h,cpp}`, `image/pixels.{h,cpp}`, `tests/unit/user/image/{builder.h,png_decode_tests.cpp,hostile_tests.cpp}`. Tests: T3, T5, T6, T7 (PNG), T11, T13.
- **V1c, Adam7 and the outside oracle.** Files: `image/png_decode.cpp`, `tools/image_corpus.py`, `tests/unit/tools/image_decode.cpp`, `tests/unit/CMakeLists.txt` (tool and CTest), `png_decode_tests.cpp`. Tests: T1, T8 (PNG), T12.
- **V1d, BMP and the fuzz.** Files: `image/bmp_decode.{h,cpp}`, `image/image.cpp` (dispatch), `tests/unit/user/image/bmp_decode_tests.cpp`, `hostile_tests.cpp`, `tools/image_corpus.py` (BMP part). Tests: T2, T7 (BMP), T8 (BMP), T9, T10.

At the end of V1, the docs pass adds `docs/limits.md` (the caps, what is unsupported) and replaces "PNG: written only (no reader)" there.

## 9. V2 outline: the `viewer` program

- **Files:** `src/user/viewer.cpp` (`main`), `src/user/apps/viewer/{model,view}.{h,cpp}`, `initramfs/apps/viewer.app`, and an entry in `FEATHEROS_PROGRAMS` (the `add-program` skill).
- **Model** (pure, host-tested): fit or actual size, zoom steps (fit, 25 % to 800 %), zoom about a point, a pan clamp, and the neighbours in the folder (the `.png` and `.bmp` names, sorted as Files sorts them).
- **Open:** `UI::LaunchDocuments()`; otherwise the first argument is a path. The program reads the descriptor up to `max_input_bytes + 1`, so a larger file is "Too large" without a full read. Then it decodes, frees the file bytes, and only then creates the window buffer. That keeps the peak near 32 MiB plus the window, under the 64 MiB process limit.
- **Errors:** shown in the window as one line ("This picture is too large to show (W x H)", "This file is damaged", "This kind of picture is not supported"). There is no dialog.
- **Window:** the title is the name and `W x H`. Keys: `+`, `-`, `0` (actual size), `F` (fit), the arrows or PageUp and PageDown (next and previous), Escape (close). The wheel zooms about the pointer and a drag pans. Drawing uses `Canvas::DrawSurfaceScaled` into the visible rectangle only.
- **Registry:** `viewer.app` with `name=Viewer`, `category=Accessories`, `rights=ipc` (no `net-client`), and an empty role. The icon is decision D7.
- **Files:** `OpenKind::Image` for `.png` and `.bmp` in any case, whose head must start with the PNG signature or `"BM"`. `Services::OpenInNotes` becomes `OpenIn(app, path)`. Files' description becomes "Browse folders and open files". (D8 overrides the outline: there is an Open With choice, see "As built".)
- **Tests:** model unit tests; host UI pictures of the viewer (fit, 200 %, the error line) through the scene harness; an `APPS_TEST` addition that opens a PNG from `/home` through Files and checks the title and the pixels with `uitest`, on both architectures.

**As built (V2).** The files are as outlined, plus `load.{h,cpp}` (read, decode, free, one-line sentences), `app.{h,cpp}` and `host_source.{h,cpp}`. Differences:

- Files has an "Open With" choice (D8), as flat items "Open With Notes" and "Open With Viewer" in the File and context menus, because the toolkit has no submenus.
- Fit never enlarges a picture past 100 %. Zoom is integer permille, steps 250 to 8000. The title is `name - W x H`.
- `UI::LaunchDocuments` and `DocumentFactory::FromDescriptor` take an optional read limit (default `DocumentReadLimit`, 4 MiB). The Viewer passes the 16 MiB input cap. A path-backed document reads up to the limit when asked; only a descriptor-only document is cut at creation, so the limit matters there. The program connects to the compositor before it reads the documents, because the connection passes the gate that carries them.
- The smoke part is `APPS_PART=viewer` (matrix 256 and 257). `create_test_disk.py --apps-picture` puts a 64 x 48 PNG of four coloured quadrants in `/home/feather`; the check reads the window's screenshot back with `debugfs` and tests each quadrant's colour and place.

## 10. V3 outline: the screenshot notice

- "Show" opens the viewer with the saved file and falls back to the folder in Files when the file is gone or is not a regular file.
- The shell needs the file's name, and the notice has none today (D9). The recommended way: `screenshot` puts the base name in the `Notify` text it already sends, under a new flag `NoticeShowFile`. The server clears that flag except for `RoleCapture` (as `NoticeShowFolder`). The shell takes the name only if it matches the screenshot name pattern with no `/`, joins it with the folder it already knows, opens it `O_RDONLY | O_NOFOLLOW` and calls `LaunchWith("viewer", document)`.
- **Tests:** shell unit tests (flag rules, name check, fallback); the `SCREENSHOT` smoke presses Show and waits for the viewer's title, on both architectures. The full matrix runs at the end of Lane V, because V3 touches the wire.

**As built (V3).**

- Wire Version 10: `NoticeShowFile = 4` in `shell_messages.h`, accepted by `ValidNotify` (any other bit is still a bad message). `screenshot` sets `NoticeShowFolder | NoticeShowFile` on success. `Server::OnNotify` clears both unless the sender is a `RoleCapture` holder, a permitted capture client or the Tester.
- The name is the notice text after its first line. `Screenshot::IsScreenshotName` (`note.cpp`) accepts only `Screenshot YYYY-MM-DD at HH.MM.SS[ (2..99)].png`, ASCII digits only, so a `/`, `..`, a control byte or any other byte fails. `ScreenshotShowFile(folder, text)` (`settings.cpp`) joins it with the folder the shell knows; any failure keeps the old `ShowScreenshots` action on the folder.
- `NoticeAction::ShowScreenshot`: target is the file's path. `ShellApp::ShowScreenshot` opens it `O_RDONLY | O_NOFOLLOW`, requires `S_ISREG` on the descriptor, and launches `viewer` with that one document. Any failure launches Files on the folder (the path up to the last `/`).
- Departure: with documents the shell asks for a new instance (as Files' Open With does), because a viewer that is already open would answer "already running" and drop the picture. Only the production path does this; the test double ignores the flag.
- The `SCREENSHOT` smoke presses Show and waits for a window titled `Screenshot ... .png - W x H`; the window the later steps pick is that one.

## 11. Open decisions for the owner

- **D1. Folder.** `src/user/image/` (recommended: it matches `graphics/` and `text/`) or the plan's `src/user/lib/image/` (a new `lib/` level with nothing else in it).
- **D2. BMP RLE4 and RLE8.** Out of V1, Unsupported (recommended: rare today, and its delta and escape codes add a second untrusted parser) or in V1d (about 120 lines plus their own hostile cases).
- **D3. Input cap.** 16 MiB on the file, as on the output (recommended). The decode then peaks near 32 MiB plus 400 KiB, and the open window adds its buffers, all within the 64 MiB process limit. The other option is a streaming source so the file is never held whole: more code, and only worth it if 16 MiB files must open.
- **D4. Strict or lenient PNG.** Strict everywhere except bytes after `IEND`, which are ignored (recommended: a viewer of untrusted files gains little from accepting broken ones). Lenient would accept a missing `IEND`, extra zlib bytes and a too-long `tRNS`, as libpng does with warnings.
- **D5. BMP 32-bit `BI_RGB` alpha.** Always opaque (recommended: many writers leave that byte 0), or use the byte when any pixel has a non-zero one, as Firefox does.
- **D6. 16-bit to 8-bit.** The high byte (recommended: libpng's `strip_16`, simple and exact to test) or rounding `(v * 255 + 32895) / 65535`.
- **D7. Icon.** A new picture icon (recommended; it needs an outline drawn and added to the icon set) or `monitor` for now.
- **D8. Open With.** Files has no such menu. Recommended: Open picks the app by kind in V2, and "Open With" is a later item. The other option is to add it in V2 with Notes and Viewer.
- **D9. How Show learns the file** (V3). A base name in the notice under a new flag that only `RoleCapture` may set (recommended). The other option: the shell opens the newest PNG in the folder, which needs no wire change but can pick the wrong file.
- **D10. "Read access to the shown file only".** No right limits file reads today; reads follow the uid. The plan's wish is either a new kernel feature (a sandbox, outside this lane) or dropped. Recommended: `rights=ipc` now, and next and previous read the folder by path, which a file-only sandbox would forbid. Say so if next and previous should go instead.
- **D11. The cap and screenshots.** At 16 MiB a screenshot of 2560x1600 (16,384,000 bytes) opens, but one of 3840x2160 (M49 captures sides up to 4096) shows "Too large". Accept that (recommended, per the owner's rule) or raise the cap to 36 MiB. The higher cap needs D3's streaming source to stay under 64 MiB.

### Owner decisions (2026-12-11)

D1 to D7 and D9 to D11 as recommended: `src/user/image/`; BMP RLE out (Unsupported); 16 MiB file cap, file held whole; strict PNG, bytes after `IEND` ignored; 32-bit `BI_RGB` BMP opaque; 16-bit keeps the high byte; a new picture icon; the screenshot notice carries a base name under a `RoleCapture`-only flag; `rights=ipc` with next and previous reading the folder by path; 16 MiB output cap, a 3840x2160 picture shows "Too large".

D8 differs: V2 adds an Open With menu to Files (offering Notes and Viewer), instead of picking the app by kind only.

## 12. V4: baseline JPEG (as built)

`image/jpeg_decode.{h,cpp}`, own code, untrusted input under the same rules as section 5.

- **Read:** SOF0 and SOF1, 8 bits, grey or three components (YCbCr; RGB by the Adobe marker or the component names), sampling factors that divide the largest one, restart intervals, one scan with all components. Chroma is upsampled by the nearest sample. EXIF orientation is ignored.
- **Refused:** progressive and arithmetic coding have their own errors and sentences. Lossless, hierarchical, 12 bits, CMYK, a height given by DNL and several scans are Unsupported.
- **Cap:** a picture over 16 MiB decoded is decoded at 1/2, 1/4 or 1/8 by a shorter inverse DCT; `Info` then holds the decoded size, which the title shows. Too large at 1/8, or a side over 16384, is TooLarge.
- **Memory (I2):** the surface, one row of units for each component (at most about 1.3 MiB, from the frame's width) and fixed tables. Coefficients are never stored.
- **Strict (I7):** EOI is required, the pixels of a damaged file are discarded, bytes after EOI are ignored.
- **Tests:** `jpeg_decode_tests.cpp` (hostile set, fuzz) and `image.oracle` (`tools/jpeg_encode.py`, within 2 per channel). Smoke `APPS_PART=viewer-jpeg`, matrix 430 and 431.
