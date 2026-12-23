// zlib on the device (D4): checked by tools/smoke/cases/zlib.py. Built by tools/zlib/build_zlib.sh
// against the SDK, not part of FEATHEROS_PROGRAMS (needs libz.a).
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include <zlib.h>

namespace
{

int failures = 0;

void Report(const char* name, bool ok)
{
    printf("ztest: %s %s\n", name, ok ? "ok" : "FAIL");
    if (!ok)
    {
        ++failures;
    }
}

std::vector<unsigned char> Pattern(size_t size)
{
    std::vector<unsigned char> data(size);
    uint32_t state = 12345;
    for (size_t i = 0; i < size; ++i)
    {
        state = state * 1664525U + 1013904223U;
        // Runs of a few symbols so deflate has matches to find.
        data[i] = static_cast<unsigned char>('a' + ((state >> 24) & 3) + ((i >> 6) & 7));
    }
    return data;
}

void Vectors()
{
    const auto* text = reinterpret_cast<const Bytef*>("123456789");
    Report("crc32 check value", crc32(crc32(0, nullptr, 0), text, 9) == 0xCBF43926UL);
    Report("crc32 empty", crc32(0, nullptr, 0) == 0);
    Report("adler32 check value", adler32(adler32(0, nullptr, 0), text, 9) == 0x091E01DEUL);
    const auto* wiki = reinterpret_cast<const Bytef*>("Wikipedia");
    Report("adler32 Wikipedia", adler32(1, wiki, 9) == 0x11E60398UL);
    uLong whole = crc32(0, text, 9);
    uLong split = crc32(crc32(0, text, 4), text + 4, 5);
    Report("crc32 incremental", whole == split);
}

void CompressRoundtrip()
{
    std::vector<unsigned char> input = Pattern(70000);
    uLongf packedSize = compressBound(input.size());
    std::vector<unsigned char> packed(packedSize);
    int status = compress2(packed.data(), &packedSize, input.data(), input.size(), 6);
    Report("compress2", status == Z_OK && packedSize < input.size());
    std::vector<unsigned char> output(input.size());
    uLongf outputSize = output.size();
    status = uncompress(output.data(), &outputSize, packed.data(), packedSize);
    Report("uncompress", status == Z_OK && outputSize == input.size() && output == input);
    packed[packedSize / 2] ^= 0x5A;
    outputSize = output.size();
    status = uncompress(output.data(), &outputSize, packed.data(), packedSize);
    Report("corrupt input rejected", status != Z_OK);
}

void GzipHeader()
{
    const char* message = "gzip header roundtrip through deflateInit2";
    z_stream deflater;
    memset(&deflater, 0, sizeof(deflater));
    int status = deflateInit2(&deflater, 9, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY);
    unsigned char packed[256];
    deflater.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(message));
    deflater.avail_in = static_cast<uInt>(strlen(message));
    deflater.next_out = packed;
    deflater.avail_out = sizeof(packed);
    status |= deflate(&deflater, Z_FINISH) == Z_STREAM_END ? 0 : -1;
    size_t packedSize = sizeof(packed) - deflater.avail_out;
    deflateEnd(&deflater);
    Report("gzip magic", status == 0 && packedSize > 18 && packed[0] == 0x1F && packed[1] == 0x8B);

    z_stream inflater;
    memset(&inflater, 0, sizeof(inflater));
    status = inflateInit2(&inflater, 15 + 32);
    unsigned char output[128] = {};
    inflater.next_in = packed;
    inflater.avail_in = static_cast<uInt>(packedSize);
    inflater.next_out = output;
    inflater.avail_out = sizeof(output) - 1;
    status |= inflate(&inflater, Z_FINISH) == Z_STREAM_END ? 0 : -1;
    inflateEnd(&inflater);
    Report("gzip inflate", status == 0 && strcmp(reinterpret_cast<char*>(output), message) == 0);
}

void GzFile(const char* path)
{
    std::vector<unsigned char> input = Pattern(30000);
    gzFile out = gzopen(path, "wb");
    bool wrote =
        out != nullptr && gzwrite(out, input.data(), static_cast<unsigned>(input.size())) ==
                              static_cast<int>(input.size());
    if (out != nullptr)
    {
        wrote = gzclose(out) == Z_OK && wrote;
    }
    Report("gzwrite", wrote);
    std::vector<unsigned char> output(input.size());
    gzFile in = gzopen(path, "rb");
    bool read = in != nullptr && gzread(in, output.data(), static_cast<unsigned>(output.size())) ==
                                     static_cast<int>(output.size());
    if (in != nullptr)
    {
        gzclose(in);
    }
    Report("gzread", read && output == input);
}

void LargeBuffer()
{
    const size_t size = 1U << 20;
    std::vector<unsigned char> input = Pattern(size);
    z_stream deflater;
    memset(&deflater, 0, sizeof(deflater));
    int status = deflateInit(&deflater, Z_DEFAULT_COMPRESSION);
    std::vector<unsigned char> packed(deflateBound(&deflater, size));
    deflater.next_in = input.data();
    deflater.avail_in = static_cast<uInt>(size);
    deflater.next_out = packed.data();
    deflater.avail_out = static_cast<uInt>(packed.size());
    status |= deflate(&deflater, Z_FINISH) == Z_STREAM_END ? 0 : -1;
    size_t packedSize = packed.size() - deflater.avail_out;
    deflateEnd(&deflater);
    Report("deflate 1 MiB", status == 0 && packedSize > 0 && packedSize < size);
    printf("ztest: 1 MiB packs to %u bytes\n", static_cast<unsigned>(packedSize));

    std::vector<unsigned char> output(size);
    z_stream inflater;
    memset(&inflater, 0, sizeof(inflater));
    status = inflateInit(&inflater);
    inflater.next_in = packed.data();
    inflater.avail_in = static_cast<uInt>(packedSize);
    inflater.next_out = output.data();
    inflater.avail_out = static_cast<uInt>(size);
    bool done = true;
    while (true)
    {
        int step = inflate(&inflater, Z_NO_FLUSH);
        if (step == Z_STREAM_END)
        {
            break;
        }
        if (step != Z_OK)
        {
            done = false;
            break;
        }
    }
    inflateEnd(&inflater);
    Report("inflate 1 MiB", status == Z_OK && done && output == input);
}

} // namespace

int main(int argc, char** argv)
{
    printf("ztest: zlib %s\n", zlibVersion());
    Vectors();
    CompressRoundtrip();
    GzipHeader();
    GzFile(argc > 1 ? argv[1] : "/opt/work/tmp/ztest.gz");
    LargeBuffer();
    printf(failures == 0 ? "ztest-done\n" : "ztest-failed\n");
    return failures == 0 ? 0 : 1;
}
