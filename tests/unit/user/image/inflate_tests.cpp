#include "user/graphics/allocation_count.h"
#include "user/graphics/deflate.h"
#include "user/graphics/inflate.h"
#include "user/image/inflate.h"
#include "user/image/reader.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace
{

using FeatherOS::Image::DecodeError;
using FeatherOS::Image::InflateSink;
using FeatherOS::Image::InflateSource;
using FeatherOS::Image::Inflater;
using FeatherOS::Image::Reader;
using FeatherOS::TestSupport::ReferenceAdler32;
using FeatherOS::TestSupport::StartCountingAllocations;
using FeatherOS::TestSupport::StopCountingAllocations;
using Bytes = std::vector<uint8_t>;

// Made with python3's zlib from Text(n) below: Empty "", Single "a", Run "a" * 1000 (level 9),
// Stored Text(5) (level 0), Fixed Text(6), Dynamic Text(60) (level 6), Flushed Text(1..4) with
// Z_SYNC_FLUSH after each.
const uint8_t Empty[] = {
    0x78, 0x9c, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01,
};

const uint8_t Single[] = {
    0x78, 0x9c, 0x4b, 0x04, 0x00, 0x00, 0x62, 0x00, 0x62,
};

const uint8_t Run[] = {
    0x78, 0xda, 0x4b, 0x4c, 0x1c, 0x05, 0xa3, 0x60, 0x14, 0x0c, 0x77, 0x00, 0x00, 0xf9, 0xd8,
    0x7a, 0xf8,
};

const uint8_t Stored[] = {
    0x78, 0x01, 0x01, 0x87, 0x00, 0x78, 0xff, 0x72, 0x6f, 0x77, 0x20, 0x30, 0x3a, 0x20, 0x74,
    0x68, 0x65, 0x20, 0x71, 0x75, 0x69, 0x63, 0x6b, 0x20, 0x62, 0x72, 0x6f, 0x77, 0x6e, 0x20,
    0x66, 0x6f, 0x78, 0x0a, 0x72, 0x6f, 0x77, 0x20, 0x31, 0x3a, 0x20, 0x74, 0x68, 0x65, 0x20,
    0x71, 0x75, 0x69, 0x63, 0x6b, 0x20, 0x62, 0x72, 0x6f, 0x77, 0x6e, 0x20, 0x66, 0x6f, 0x78,
    0x0a, 0x72, 0x6f, 0x77, 0x20, 0x32, 0x3a, 0x20, 0x74, 0x68, 0x65, 0x20, 0x71, 0x75, 0x69,
    0x63, 0x6b, 0x20, 0x62, 0x72, 0x6f, 0x77, 0x6e, 0x20, 0x66, 0x6f, 0x78, 0x0a, 0x72, 0x6f,
    0x77, 0x20, 0x33, 0x3a, 0x20, 0x74, 0x68, 0x65, 0x20, 0x71, 0x75, 0x69, 0x63, 0x6b, 0x20,
    0x62, 0x72, 0x6f, 0x77, 0x6e, 0x20, 0x66, 0x6f, 0x78, 0x0a, 0x72, 0x6f, 0x77, 0x20, 0x34,
    0x3a, 0x20, 0x74, 0x68, 0x65, 0x20, 0x71, 0x75, 0x69, 0x63, 0x6b, 0x20, 0x62, 0x72, 0x6f,
    0x77, 0x6e, 0x20, 0x66, 0x6f, 0x78, 0x0a, 0x46, 0x6c, 0x2e, 0x46,
};

const uint8_t Dynamic[] = {
    0x78, 0x9c, 0x7d, 0xd4, 0x4b, 0x0a, 0x02, 0x41, 0x0c, 0x45, 0xd1, 0xb9, 0xab, 0xc8, 0x12,
    0xcc, 0xe7, 0xf9, 0xe9, 0xe5, 0x28, 0x2d, 0x8a, 0x60, 0x61, 0xa3, 0x74, 0x2f, 0x5f, 0x37,
    0x90, 0x3b, 0x0b, 0xdc, 0x51, 0x0e, 0x55, 0x59, 0xc6, 0x6a, 0xfb, 0xc9, 0x3e, 0xf7, 0xd9,
    0xde, 0xdf, 0xc7, 0xf5, 0x69, 0x97, 0x65, 0xac, 0x2f, 0xbb, 0x8d, 0x6d, 0xf7, 0x1f, 0xcc,
    0xfb, 0x14, 0x7d, 0xca, 0x3e, 0x55, 0x9f, 0xd4, 0xa7, 0x43, 0x9f, 0x8e, 0x7d, 0x3a, 0xf5,
    0xe9, 0x0c, 0x2b, 0x13, 0x07, 0x78, 0x38, 0x80, 0x38, 0x88, 0x38, 0x90, 0x38, 0x98, 0x38,
    0xa0, 0x38, 0xa8, 0x38, 0xb0, 0x38, 0xb8, 0x04, 0xb8, 0x04, 0xbd, 0x13, 0x70, 0x09, 0x70,
    0x09, 0x70, 0x09, 0x70, 0x09, 0x70, 0x09, 0x70, 0x09, 0x70, 0x09, 0x70, 0x49, 0x70, 0x49,
    0x70, 0x49, 0xfa, 0x40, 0xe0, 0x92, 0xe0, 0x92, 0xe0, 0x92, 0xe0, 0x92, 0xe0, 0x92, 0xe0,
    0x92, 0xe0, 0x52, 0xe0, 0x52, 0xe0, 0x52, 0xe0, 0x52, 0x74, 0x59, 0xc0, 0xa5, 0xc0, 0xa5,
    0xc0, 0xa5, 0xc0, 0xa5, 0xc0, 0xa5, 0xc0, 0x45, 0xe0, 0x22, 0x70, 0x11, 0xb8, 0x08, 0x5c,
    0x44, 0x27, 0x17, 0x5c, 0x04, 0x2e, 0x02, 0x17, 0x81, 0x8b, 0x1a, 0x97, 0x1f, 0xb5, 0xdc,
    0x35, 0xe7,
};

const uint8_t Fixed[] = {
    0x78, 0x9c, 0x2b, 0xca, 0x2f, 0x57, 0x30, 0xb0, 0x52, 0x28, 0xc9, 0x48, 0x55, 0x28, 0x2c,
    0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a, 0xca, 0x2f, 0xcf, 0x53, 0x48, 0xcb, 0xaf, 0xe0, 0x02,
    0x32, 0x14, 0x0c, 0x71, 0x4b, 0x19, 0xe1, 0x96, 0x32, 0xc6, 0x2d, 0x65, 0x82, 0x5b, 0xca,
    0x14, 0xbb, 0x14, 0x00, 0xa9, 0x1b, 0x37, 0x8a,
};

const uint8_t Flushed[] = {
    0x78, 0x9c, 0x2a, 0xca, 0x2f, 0x57, 0x30, 0xb0, 0x52, 0x28, 0xc9, 0x48, 0x55, 0x28, 0x2c,
    0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a, 0xca, 0x2f, 0xcf, 0x53, 0x48, 0xcb, 0xaf, 0xe0, 0x02,
    0x00, 0x00, 0x00, 0xff, 0xff, 0x2a, 0xc2, 0x2f, 0x65, 0x88, 0x5d, 0x0a, 0x00, 0x00, 0x00,
    0xff, 0xff, 0x22, 0x5f, 0x97, 0x11, 0x76, 0x29, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xa2,
    0x89, 0x81, 0xc6, 0xd8, 0xa5, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x03, 0x00, 0xee, 0xe3,
    0x5c, 0x81,
};

Bytes Text(int rows)
{
    std::string text;
    for (int i = 0; i < rows; ++i)
    {
        char line[64];
        snprintf(line, sizeof(line), "row %d: the quick brown fox\n", i);
        text += line;
    }
    return Bytes(text.begin(), text.end());
}

Bytes Cat(Bytes a, const Bytes& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

class Pieces final : public InflateSource
{
public:
    Pieces(const Bytes& bytes, size_t piece) : m_bytes(bytes), m_piece(std::max<size_t>(piece, 1))
    {
    }

    // The source fails after this many pieces.
    void FailAfter(size_t pieces, DecodeError error)
    {
        m_failAfter = pieces;
        m_failure = error;
    }

    bool Next(const uint8_t** bytes, size_t* count, DecodeError* error) override
    {
        if (m_served == m_failAfter)
        {
            *error = m_failure;
            return false;
        }
        ++m_served;
        *count = std::min(m_piece, m_bytes.size() - m_offset);
        *bytes = m_bytes.data() + m_offset;
        m_offset += *count;
        return true;
    }

private:
    const Bytes& m_bytes;
    size_t m_piece;
    size_t m_offset = 0;
    size_t m_served = 0;
    size_t m_failAfter = SIZE_MAX;
    DecodeError m_failure = DecodeError::None;
};

class Collect final : public InflateSink
{
public:
    bool Put(const uint8_t* bytes, size_t count, DecodeError* error) override
    {
        total += count;
        if (total > failOver)
        {
            *error = DecodeError::BadFilter;
            return false;
        }
        if (keep)
        {
            data.insert(data.end(), bytes, bytes + count);
        }
        return true;
    }

    Bytes data;
    uint64_t total = 0;
    uint64_t failOver = UINT64_MAX;
    bool keep = true;
};

struct Outcome
{
    DecodeError error = DecodeError::None;
    Bytes data;
    uint64_t total = 0;
    uint64_t produced = 0;
    uint64_t work = 0;
};

Outcome Inflate(const Bytes& stream, uint64_t limit, size_t piece = SIZE_MAX)
{
    Pieces source(stream, piece);
    Collect sink;
    Inflater inflater(&source, &sink, limit);
    Outcome outcome;
    outcome.error = inflater.Run();
    outcome.data = std::move(sink.data);
    outcome.total = sink.total;
    outcome.produced = inflater.Produced();
    outcome.work = inflater.Work();
    return outcome;
}

DecodeError Error(const Bytes& stream, uint64_t limit = 1 << 20, size_t piece = SIZE_MAX)
{
    return Inflate(stream, limit, piece).error;
}

bool WithinWork(const Outcome& outcome, size_t input, uint64_t limit)
{
    return outcome.work <= 400 * input + 8 * limit + 4096;
}

void CheckDecodes(const Bytes& stream, const Bytes& expected)
{
    for (const size_t piece : {SIZE_MAX, size_t{1}, size_t{3}, size_t{4096}})
    {
        const Outcome outcome = Inflate(stream, expected.size(), piece);
        REQUIRE(outcome.error == DecodeError::None);
        REQUIRE(outcome.data == expected);
        REQUIRE(outcome.produced == expected.size());
        REQUIRE(WithinWork(outcome, stream.size(), expected.size()));
    }
}

// An encoder written from RFC 1951, sharing nothing with the decoder under test.
class BitWriter
{
public:
    void Bits(uint32_t value, uint32_t count)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            m_current |= ((value >> i) & 1) << m_used;
            if (++m_used == 8)
            {
                m_bytes.push_back(static_cast<uint8_t>(m_current));
                m_current = 0;
                m_used = 0;
            }
        }
    }

    // Huffman codes go out most significant bit first.
    void Code(uint32_t code, uint32_t length)
    {
        for (uint32_t i = length; i > 0; --i)
        {
            Bits((code >> (i - 1)) & 1, 1);
        }
    }

    void Align()
    {
        if (m_used != 0)
        {
            m_bytes.push_back(static_cast<uint8_t>(m_current));
            m_current = 0;
            m_used = 0;
        }
    }

    Bytes Finish()
    {
        Align();
        return m_bytes;
    }

private:
    Bytes m_bytes;
    uint32_t m_current = 0;
    uint32_t m_used = 0;
};

struct Table
{
    std::vector<uint8_t> lengths;
    std::vector<uint32_t> codes;

    void Put(BitWriter& writer, uint32_t symbol) const
    {
        writer.Code(codes.at(symbol), lengths.at(symbol));
    }
};

Table MakeTable(const std::vector<uint8_t>& lengths)
{
    Table table;
    table.lengths = lengths;
    table.codes.assign(lengths.size(), 0);
    std::vector<uint32_t> count(16, 0);
    for (const uint8_t length : lengths)
    {
        ++count[length];
    }
    count[0] = 0;
    std::vector<uint32_t> next(16, 0);
    uint32_t code = 0;
    for (uint32_t bits = 1; bits < 16; ++bits)
    {
        code = (code + count[bits - 1]) << 1;
        next[bits] = code;
    }
    for (size_t symbol = 0; symbol < lengths.size(); ++symbol)
    {
        if (lengths[symbol] != 0)
        {
            table.codes[symbol] = next[lengths[symbol]]++;
        }
    }
    return table;
}

Table FixedLiteral()
{
    std::vector<uint8_t> lengths(288, 8);
    std::fill(lengths.begin() + 144, lengths.begin() + 256, 9);
    std::fill(lengths.begin() + 256, lengths.begin() + 280, 7);
    return MakeTable(lengths);
}

Table FixedDistance()
{
    return MakeTable(std::vector<uint8_t>(32, 5));
}

// A complete code over the used symbols; one used symbol gets a single 1-bit code.
std::vector<uint8_t> Balanced(const std::vector<bool>& used)
{
    const size_t k = static_cast<size_t>(std::count(used.begin(), used.end(), true));
    std::vector<uint8_t> lengths(used.size(), 0);
    if (k == 0)
    {
        return lengths;
    }
    uint32_t depth = 1;
    while ((size_t{1} << depth) < k)
    {
        ++depth;
    }
    size_t shorter = (size_t{1} << depth) - k;
    for (size_t symbol = 0; symbol < used.size(); ++symbol)
    {
        if (used[symbol])
        {
            lengths[symbol] = static_cast<uint8_t>(shorter != 0 && k > 1 ? depth - 1 : depth);
            if (shorter != 0 && k > 1)
            {
                --shorter;
            }
        }
    }
    if (k == 1)
    {
        for (uint8_t& length : lengths)
        {
            length = length != 0 ? 1 : 0;
        }
    }
    return lengths;
}

struct Item
{
    bool match;
    uint8_t literal;
    uint32_t length;
    uint32_t distance;
};

Item Lit(uint8_t byte)
{
    return {false, byte, 0, 0};
}

Item Match(uint32_t length, uint32_t distance)
{
    return {true, 0, length, distance};
}

void Apply(Bytes& data, const Item& item)
{
    if (!item.match)
    {
        data.push_back(item.literal);
        return;
    }
    for (uint32_t i = 0; i < item.length; ++i)
    {
        data.push_back(data[data.size() - item.distance]);
    }
}

struct Coded
{
    uint32_t symbol;
    uint32_t extraBits;
    uint32_t extra;
};

Coded LengthCoded(uint32_t length)
{
    if (length == 258)
    {
        return {285, 0, 0};
    }
    uint32_t base = 3;
    Coded coded{};
    for (uint32_t k = 0; k < 28; ++k)
    {
        const uint32_t extraBits = k < 8 ? 0 : (k - 4) / 4;
        if (base <= length)
        {
            coded = {257 + k, extraBits, length - base};
        }
        base += uint32_t{1} << extraBits;
    }
    return coded;
}

Coded DistanceCoded(uint32_t distance)
{
    uint32_t base = 1;
    Coded coded{};
    for (uint32_t k = 0; k < 30; ++k)
    {
        const uint32_t extraBits = k < 4 ? 0 : (k - 2) / 2;
        if (base <= distance)
        {
            coded = {k, extraBits, distance - base};
        }
        base += uint32_t{1} << extraBits;
    }
    return coded;
}

void WriteItems(BitWriter& writer, const Table& literal, const Table& distance,
                const std::vector<Item>& items)
{
    for (const Item& item : items)
    {
        if (!item.match)
        {
            literal.Put(writer, item.literal);
            continue;
        }
        const Coded length = LengthCoded(item.length);
        literal.Put(writer, length.symbol);
        writer.Bits(length.extra, length.extraBits);
        const Coded far = DistanceCoded(item.distance);
        distance.Put(writer, far.symbol);
        writer.Bits(far.extra, far.extraBits);
    }
    literal.Put(writer, 256);
}

void WriteStored(BitWriter& writer, const Bytes& data, bool final)
{
    writer.Bits(final ? 1 : 0, 1);
    writer.Bits(0, 2);
    writer.Align();
    const uint32_t length = static_cast<uint32_t>(data.size());
    writer.Bits(length, 16);
    writer.Bits(~length & 0xFFFF, 16);
    for (const uint8_t byte : data)
    {
        writer.Bits(byte, 8);
    }
}

void WriteFixed(BitWriter& writer, const std::vector<Item>& items, bool final)
{
    writer.Bits(final ? 1 : 0, 1);
    writer.Bits(1, 2);
    WriteItems(writer, FixedLiteral(), FixedDistance(), items);
}

struct LengthSymbol
{
    uint32_t symbol;
    uint32_t extraBits;
    uint32_t extra;
};

// The code-length alphabet's own code lengths are given, so a test can make them invalid.
void WriteDynamicHeader(BitWriter& writer, bool final, uint32_t literalCount,
                        uint32_t distanceCount, const std::vector<uint8_t>& codeLengths,
                        const std::vector<LengthSymbol>& symbols)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    writer.Bits(final ? 1 : 0, 1);
    writer.Bits(2, 2);
    writer.Bits(literalCount - 257, 5);
    writer.Bits(distanceCount - 1, 5);
    writer.Bits(15, 4);
    for (const uint8_t symbol : order)
    {
        writer.Bits(codeLengths[symbol], 3);
    }
    const Table code = MakeTable(codeLengths);
    for (const LengthSymbol& item : symbols)
    {
        code.Put(writer, item.symbol);
        writer.Bits(item.extra, item.extraBits);
    }
}

std::vector<LengthSymbol> Plain(const std::vector<uint8_t>& lengths)
{
    std::vector<LengthSymbol> symbols;
    for (const uint8_t length : lengths)
    {
        symbols.push_back({length, 0, 0});
    }
    return symbols;
}

std::vector<uint8_t> CodeLengthsFor(const std::vector<uint8_t>& lengths)
{
    std::vector<bool> used(19, false);
    for (const uint8_t length : lengths)
    {
        used[length] = true;
    }
    if (std::count(used.begin(), used.end(), true) < 2)
    {
        used[used[0] ? 1 : 0] = true;
    }
    return Balanced(used);
}

void WriteTables(BitWriter& writer, bool final, std::vector<uint8_t> literal,
                 std::vector<uint8_t> distance)
{
    std::vector<uint8_t> all = literal;
    all.insert(all.end(), distance.begin(), distance.end());
    WriteDynamicHeader(writer, final, static_cast<uint32_t>(literal.size()),
                       static_cast<uint32_t>(distance.size()), CodeLengthsFor(all), Plain(all));
}

void WriteDynamic(BitWriter& writer, const std::vector<Item>& items, bool final)
{
    std::vector<bool> literalUsed(286, false);
    std::vector<bool> distanceUsed(30, false);
    literalUsed[256] = true;
    for (const Item& item : items)
    {
        if (item.match)
        {
            literalUsed[LengthCoded(item.length).symbol] = true;
            distanceUsed[DistanceCoded(item.distance).symbol] = true;
        }
        else
        {
            literalUsed[item.literal] = true;
        }
    }
    if (std::count(literalUsed.begin(), literalUsed.end(), true) < 2)
    {
        literalUsed[0] = true;
    }
    std::vector<uint8_t> literal = Balanced(literalUsed);
    std::vector<uint8_t> distance = Balanced(distanceUsed);
    while (literal.size() > 257 && literal.back() == 0)
    {
        literal.pop_back();
    }
    while (distance.size() > 1 && distance.back() == 0)
    {
        distance.pop_back();
    }
    WriteTables(writer, final, literal, distance);
    WriteItems(writer, MakeTable(literal), MakeTable(distance), items);
}

Bytes Zlib(const Bytes& deflate, const Bytes& plain)
{
    Bytes stream = {0x78, 0x9C};
    stream = Cat(stream, deflate);
    const uint32_t adler = ReferenceAdler32(plain);
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        stream.push_back(static_cast<uint8_t>(adler >> shift));
    }
    return stream;
}

Bytes Random(size_t count, uint32_t seed)
{
    std::mt19937 random(seed);
    Bytes bytes(count);
    for (uint8_t& byte : bytes)
    {
        byte = static_cast<uint8_t>(random());
    }
    return bytes;
}

// A stored block of 40000 random bytes, then matches at the largest distance and across the ring's
// wrap, until well past two ring lengths.
void MatchStream(bool dynamic, Bytes* stream, Bytes* plain)
{
    *plain = Random(40000, 7);
    std::vector<Item> items = {Match(258, 32768), Match(100, 20000), Match(3, 3), Lit('x'),
                               Match(258, 1),     Match(5, 32768),   Lit('y'),    Match(30, 31)};
    for (int i = 0; i < 300; ++i)
    {
        items.push_back(Match(258, 32768));
        items.push_back(Match(static_cast<uint32_t>(3 + i % 255), static_cast<uint32_t>(1 + i * 97)));
    }
    for (const Item& item : items)
    {
        Apply(*plain, item);
    }
    BitWriter writer;
    WriteStored(writer, Random(40000, 7), false);
    if (dynamic)
    {
        WriteDynamic(writer, items, true);
    }
    else
    {
        WriteFixed(writer, items, true);
    }
    *stream = Zlib(writer.Finish(), *plain);
}

} // namespace

TEST_CASE("inflate: zlib vectors from python decode in any piece size", "[image][inflate]")
{
    const Bytes lines = Cat(Cat(Text(1), Text(2)), Cat(Text(3), Text(4)));
    const std::vector<std::pair<Bytes, Bytes>> vectors = {
        {Bytes(std::begin(Empty), std::end(Empty)), {}},
        {Bytes(std::begin(Single), std::end(Single)), {'a'}},
        {Bytes(std::begin(Run), std::end(Run)), Bytes(1000, 'a')},
        {Bytes(std::begin(Stored), std::end(Stored)), Text(5)},
        {Bytes(std::begin(Fixed), std::end(Fixed)), Text(6)},
        {Bytes(std::begin(Dynamic), std::end(Dynamic)), Text(60)},
        {Bytes(std::begin(Flushed), std::end(Flushed)), lines},
    };
    for (const auto& [stream, expected] : vectors)
    {
        CheckDecodes(stream, expected);
    }
}

TEST_CASE("inflate: every proper prefix of a stream is Truncated", "[image][inflate]")
{
    const Bytes stream(std::begin(Dynamic), std::end(Dynamic));
    for (size_t size = 0; size < stream.size(); ++size)
    {
        const Bytes prefix(stream.begin(), stream.begin() + static_cast<std::ptrdiff_t>(size));
        REQUIRE(Error(prefix, 3000) == DecodeError::Truncated);
    }
    const Bytes flushed(std::begin(Flushed), std::end(Flushed));
    for (size_t size = 0; size < flushed.size(); ++size)
    {
        const Bytes prefix(flushed.begin(), flushed.begin() + static_cast<std::ptrdiff_t>(size));
        REQUIRE(Error(prefix, 3000, 5) == DecodeError::Truncated);
    }
}

TEST_CASE("inflate: the Deflater's output decodes", "[image][inflate]")
{
    struct Sink final : FeatherOS::Graphics::ByteSink
    {
        bool Write(const uint8_t* bytes, size_t count) override
        {
            data.insert(data.end(), bytes, bytes + count);
            return true;
        }
        Bytes data;
    };

    Bytes structured;
    for (int i = 0; i < 100000; ++i)
    {
        structured.push_back(static_cast<uint8_t>((static_cast<uint32_t>(i) * static_cast<uint32_t>(i)) >> 7));
    }
    for (const Bytes& plain :
         {Bytes{}, Bytes(1000, 'a'), Random(1, 1), Random(100, 2), Random(70000, 3), structured})
    {
        Sink sink;
        FeatherOS::Graphics::Deflater deflater(&sink);
        REQUIRE(deflater.Valid());
        REQUIRE(deflater.Feed(plain.data(), plain.size()));
        REQUIRE(deflater.Finish());
        CheckDecodes(sink.data, plain);
    }
}

TEST_CASE("inflate: matches at the largest distance and across the ring wrap", "[image][inflate]")
{
    for (const bool dynamic : {false, true})
    {
        Bytes stream;
        Bytes plain;
        MatchStream(dynamic, &stream, &plain);
        REQUIRE(plain.size() > 3 * 32768);
        CheckDecodes(stream, plain);
    }
}

TEST_CASE("inflate: a dynamic block without matches has no distance codes", "[image][inflate]")
{
    BitWriter writer;
    const std::vector<Item> items = {Lit('h'), Lit('i')};
    WriteDynamic(writer, items, true);
    CheckDecodes(Zlib(writer.Finish(), {'h', 'i'}), {'h', 'i'});
}

TEST_CASE("inflate: several block types in one stream", "[image][inflate]")
{
    BitWriter writer;
    Bytes plain = {1, 2, 3};
    WriteStored(writer, plain, false);
    std::vector<Item> items = {Lit(9), Match(10, 4)};
    for (const Item& item : items)
    {
        Apply(plain, item);
    }
    WriteFixed(writer, items, false);
    WriteFixed(writer, {}, false);
    WriteDynamic(writer, items, false);
    for (const Item& item : items)
    {
        Apply(plain, item);
    }
    WriteStored(writer, {}, true);
    CheckDecodes(Zlib(writer.Finish(), plain), plain);
}

TEST_CASE("inflate: the sink never gets more than the limit", "[image][inflate]")
{
    const Bytes plain = Text(60);
    const Bytes stream(std::begin(Dynamic), std::end(Dynamic));
    const uint64_t size = plain.size();

    const Outcome exact = Inflate(stream, size);
    REQUIRE(exact.error == DecodeError::None);

    const Outcome over = Inflate(stream, size - 1);
    REQUIRE(over.error == DecodeError::DataSize);
    REQUIRE(over.produced == size - 1);
    REQUIRE(over.total <= size - 1);

    const Outcome under = Inflate(stream, size + 1);
    REQUIRE(under.error == DecodeError::DataSize);

    const Outcome none = Inflate(stream, 0);
    REQUIRE(none.error == DecodeError::DataSize);
    REQUIRE(none.produced == 0);
    REQUIRE(none.total == 0);

    const Bytes empty(std::begin(Empty), std::end(Empty));
    REQUIRE(Error(empty, 0) == DecodeError::None);
    REQUIRE(Error(empty, 1) == DecodeError::DataSize);
}

TEST_CASE("inflate: a zip bomb stops at the limit with bounded work and memory", "[image][inflate]")
{
    // One literal, then matches of 258 at distance 1 coded in 2 bits each: about 1 GiB inflated.
    std::vector<uint8_t> literal(286, 0);
    literal[285] = 1;
    literal[0] = 2;
    literal[256] = 2;
    BitWriter writer;
    WriteTables(writer, true, literal, {1});
    const Table table = MakeTable(literal);
    const Table distance = MakeTable({1});
    table.Put(writer, 0);
    for (int i = 0; i < 4161000; ++i)
    {
        table.Put(writer, 285);
        distance.Put(writer, 0);
    }
    table.Put(writer, 256);
    const Bytes bomb = Zlib(writer.Finish(), {});
    REQUIRE(bomb.size() < (size_t{2} << 20));

    const Bytes small = Zlib({0x01, 0x02, 0x00, 0xFD, 0xFF, 0, 0}, {0, 0});
    REQUIRE(Error(small, 2) == DecodeError::None);

    const uint64_t limit = 2;
    const auto run = [&](const Bytes& stream, DecodeError* error, uint64_t* produced,
                         uint64_t* work, uint64_t* total) {
        Pieces source(stream, SIZE_MAX);
        Collect sink;
        sink.keep = false;
        sink.failOver = limit + 65536;
        Inflater inflater(&source, &sink, limit);
        StartCountingAllocations();
        *error = inflater.Run();
        const size_t allocated = StopCountingAllocations();
        *produced = inflater.Produced();
        *work = inflater.Work();
        *total = sink.total;
        return allocated;
    };
    DecodeError smallError;
    DecodeError bombError;
    uint64_t smallProduced, smallWork, smallTotal;
    uint64_t bombProduced, bombWork, bombTotal;
    const size_t smallAllocated = run(small, &smallError, &smallProduced, &smallWork, &smallTotal);
    const size_t bombAllocated = run(bomb, &bombError, &bombProduced, &bombWork, &bombTotal);

    REQUIRE(smallError == DecodeError::None);
    REQUIRE(bombError == DecodeError::DataSize);
    REQUIRE(bombProduced <= limit + 1);
    REQUIRE(bombTotal <= limit);
    REQUIRE(bombWork < 100000);
    REQUIRE(bombAllocated == smallAllocated);
}

TEST_CASE("inflate: empty blocks cost work only in proportion to their bytes", "[image][inflate]")
{
    const auto check = [](const Bytes& stream) {
        const Outcome outcome = Inflate(stream, 0);
        REQUIRE(outcome.error == DecodeError::None);
        REQUIRE(WithinWork(outcome, stream.size(), 0));
    };

    BitWriter fixed;
    for (int i = 0; i < 100000; ++i)
    {
        WriteFixed(fixed, {}, false);
    }
    WriteFixed(fixed, {}, true);
    check(Zlib(fixed.Finish(), {}));

    BitWriter stored;
    for (int i = 0; i < 20000; ++i)
    {
        WriteStored(stored, {}, false);
    }
    WriteStored(stored, {}, true);
    check(Zlib(stored.Finish(), {}));

    BitWriter dynamic;
    for (int i = 0; i < 2000; ++i)
    {
        WriteDynamic(dynamic, {}, false);
    }
    WriteDynamic(dynamic, {}, true);
    check(Zlib(dynamic.Finish(), {}));
}

TEST_CASE("inflate: zlib header errors", "[image][inflate]")
{
    const Bytes good(std::begin(Single), std::end(Single));
    REQUIRE(Error(good, 1) == DecodeError::None);

    Bytes bad = good;
    bad[0] = 0x77; // CM 7
    bad[1] = 0x9C;
    REQUIRE(Error(bad, 1) == DecodeError::BadZlib);
    bad = good;
    bad[1] ^= 1; // check bits
    REQUIRE(Error(bad, 1) == DecodeError::BadZlib);
    bad = good;
    bad[0] = 0x88; // CINFO 8
    bad[1] = 0x1C;
    REQUIRE(Error(bad, 1) == DecodeError::BadZlib);
    bad = good;
    bad[0] = 0x78;
    bad[1] = 0xBB; // FDICT, with correct check bits
    REQUIRE((bad[0] * 256 + bad[1]) % 31 == 0);
    REQUIRE(Error(bad, 1) == DecodeError::BadZlib);
}

TEST_CASE("inflate: trailer errors", "[image][inflate]")
{
    const Bytes good(std::begin(Fixed), std::end(Fixed));
    const uint64_t size = Text(6).size();
    REQUIRE(Error(good, size) == DecodeError::None);

    Bytes bad = good;
    bad.back() ^= 0x40;
    REQUIRE(Error(bad, size) == DecodeError::BadZlib);
    bad = good;
    bad[bad.size() - 4] ^= 0x01;
    REQUIRE(Error(bad, size) == DecodeError::BadZlib);
    for (const size_t piece : {SIZE_MAX, size_t{1}, size_t{7}})
    {
        bad = good;
        bad.push_back(0);
        REQUIRE(Error(bad, size, piece) == DecodeError::BadZlib);
    }
}

TEST_CASE("inflate: block errors", "[image][inflate]")
{
    const auto stream = [](auto&& write, const Bytes& plain = {}) {
        BitWriter writer;
        write(writer);
        return Zlib(writer.Finish(), plain);
    };

    REQUIRE(Error(stream([](BitWriter& w) { w.Bits(1, 1); w.Bits(3, 2); })) ==
            DecodeError::BadDeflate);
    REQUIRE(Error(stream([](BitWriter& w) {
                w.Bits(1, 1);
                w.Bits(0, 2);
                w.Align();
                w.Bits(5, 16);
                w.Bits(5, 16);
            })) == DecodeError::BadDeflate);
    REQUIRE(Error(stream([](BitWriter& w) {
                w.Bits(1, 1);
                w.Bits(0, 2);
                w.Align();
                w.Bits(3, 16);
                w.Bits(~3u & 0xFFFF, 16);
                w.Bits(1, 8);
            })) == DecodeError::Truncated);

    // A distance beyond the bytes produced so far; there is no preset dictionary.
    REQUIRE(Error(stream([](BitWriter& w) { WriteFixed(w, {Lit('a'), Match(3, 2)}, true); })) ==
            DecodeError::BadDeflate);
    REQUIRE(Error(stream([](BitWriter& w) { WriteFixed(w, {Match(3, 1)}, true); })) ==
            DecodeError::BadDeflate);
    REQUIRE(Error(stream([](BitWriter& w) { WriteFixed(w, {Lit('a'), Match(3, 1)}, true); },
                         Bytes(4, 'a')),
                  4) == DecodeError::None);

    // Fixed symbols 286 and 287, and distance codes 30 and 31, exist in the table but are invalid.
    for (const uint32_t symbol : {286u, 287u})
    {
        REQUIRE(Error(stream([&](BitWriter& w) {
                    w.Bits(1, 1);
                    w.Bits(1, 2);
                    FixedLiteral().Put(w, symbol);
                    w.Bits(0, 16);
                })) == DecodeError::BadDeflate);
    }
    for (const uint32_t symbol : {30u, 31u})
    {
        REQUIRE(Error(stream([&](BitWriter& w) {
                    w.Bits(1, 1);
                    w.Bits(1, 2);
                    FixedLiteral().Put(w, 'a');
                    FixedLiteral().Put(w, 257);
                    FixedDistance().Put(w, symbol);
                    w.Bits(0, 16);
                })) == DecodeError::BadDeflate);
    }
}

TEST_CASE("inflate: dynamic header errors", "[image][inflate]")
{
    const auto header = [](uint32_t literalCount, uint32_t distanceCount,
                           const std::vector<uint8_t>& codeLengths,
                           const std::vector<LengthSymbol>& symbols) {
        BitWriter writer;
        WriteDynamicHeader(writer, true, literalCount, distanceCount, codeLengths, symbols);
        writer.Bits(0, 32);
        writer.Bits(0, 32);
        return Zlib(writer.Finish(), {});
    };
    std::vector<uint8_t> twoCodes(19, 0);
    twoCodes[0] = 1;
    twoCodes[1] = 1;

    REQUIRE(Error(header(288, 1, twoCodes, Plain(std::vector<uint8_t>(289, 1)))) ==
            DecodeError::BadDeflate);
    REQUIRE(Error(header(287, 1, twoCodes, Plain(std::vector<uint8_t>(288, 1)))) ==
            DecodeError::BadDeflate);
    REQUIRE(Error(header(257, 31, twoCodes, Plain(std::vector<uint8_t>(288, 1)))) ==
            DecodeError::BadDeflate);

    // The code-length code itself: over-subscribed, then incomplete.
    REQUIRE(Error(header(257, 1, std::vector<uint8_t>(19, 1), {})) == DecodeError::BadDeflate);
    std::vector<uint8_t> single(19, 0);
    single[0] = 1;
    REQUIRE(Error(header(257, 1, single, Plain(std::vector<uint8_t>(258, 0)))) ==
            DecodeError::BadDeflate);

    // Repeat 16 with nothing before it, and repeats past HLIT + HDIST.
    std::vector<uint8_t> repeat(19, 0);
    repeat[16] = 1;
    repeat[0] = 1;
    REQUIRE(Error(header(257, 1, repeat, {{16, 2, 0}})) == DecodeError::BadDeflate);
    std::vector<uint8_t> zeros(19, 0);
    zeros[18] = 1;
    zeros[0] = 1;
    REQUIRE(Error(header(257, 1, zeros, {{18, 7, 127}, {18, 7, 127}})) == DecodeError::BadDeflate);

    // Symbol 256 without a code.
    std::vector<uint8_t> noEnd(258, 0);
    noEnd[0] = 1;
    noEnd[1] = 1;
    noEnd[257] = 1;
    REQUIRE(Error(header(257, 1, CodeLengthsFor(noEnd), Plain(noEnd))) == DecodeError::BadDeflate);

    // Literal codes over-subscribed, then incomplete.
    std::vector<uint8_t> literal(258, 0);
    literal[0] = literal[1] = literal[256] = 1;
    literal[257] = 1;
    REQUIRE(Error(header(257, 1, CodeLengthsFor(literal), Plain(literal))) ==
            DecodeError::BadDeflate);
    literal.assign(258, 0);
    literal[0] = literal[256] = 2;
    literal[257] = 1;
    REQUIRE(Error(header(257, 1, CodeLengthsFor(literal), Plain(literal))) ==
            DecodeError::BadDeflate);

    // Distance codes: two of length 2 are incomplete, one of length 2 is too; one of length 1 is
    // the permitted exception.
    literal.assign(257, 0);
    literal[0] = literal[256] = 1;
    for (const std::vector<uint8_t>& distance : {std::vector<uint8_t>{2, 2}, std::vector<uint8_t>{2}})
    {
        std::vector<uint8_t> all = literal;
        all.insert(all.end(), distance.begin(), distance.end());
        BitWriter writer;
        WriteDynamicHeader(writer, true, 257, static_cast<uint32_t>(distance.size()),
                           CodeLengthsFor(all), Plain(all));
        writer.Bits(0, 32);
        writer.Bits(0, 32);
        REQUIRE(Error(Zlib(writer.Finish(), {})) == DecodeError::BadDeflate);
    }
}

TEST_CASE("inflate: source and sink failures end the run with their error", "[image][inflate]")
{
    const Bytes stream(std::begin(Dynamic), std::end(Dynamic));
    {
        Pieces source(stream, 10);
        source.FailAfter(3, DecodeError::BadChunk);
        Collect sink;
        Inflater inflater(&source, &sink, Text(60).size());
        REQUIRE(inflater.Run() == DecodeError::BadChunk);
    }
    {
        const Bytes plain = Random(100000, 5);
        BitWriter writer;
        WriteStored(writer, Bytes(plain.begin(), plain.begin() + 40000), false);
        WriteStored(writer, Bytes(plain.begin() + 40000, plain.end()), true);
        const Bytes big = Zlib(writer.Finish(), plain);
        Pieces source(big, 4096);
        Collect sink;
        sink.failOver = 40000;
        Inflater inflater(&source, &sink, plain.size());
        REQUIRE(inflater.Run() == DecodeError::BadFilter);
        REQUIRE(sink.total == 65536);
    }
}

TEST_CASE("reader: reads are checked against the bytes left", "[image][reader]")
{
    const uint8_t bytes[] = {1, 2, 3, 4, 5, 6, 7};
    Reader reader(bytes, sizeof(bytes));
    REQUIRE(reader.Need(7));
    REQUIRE_FALSE(reader.Need(8));
    REQUIRE_FALSE(reader.Need(SIZE_MAX));

    uint8_t u8 = 0;
    uint16_t u16 = 0;
    uint32_t u32 = 0;
    REQUIRE(reader.U8(&u8));
    REQUIRE(u8 == 1);
    REQUIRE(reader.U16Le(&u16));
    REQUIRE(u16 == 0x0302);
    REQUIRE(reader.U32Be(&u32));
    REQUIRE(u32 == 0x04050607);
    REQUIRE(reader.Left() == 0);
    REQUIRE(reader.Offset() == 7);
    REQUIRE_FALSE(reader.U8(&u8));
    REQUIRE(reader.Need(0));
    REQUIRE(reader.Take(0) != nullptr);
    REQUIRE(reader.Take(1) == nullptr);

    Reader little(bytes, sizeof(bytes));
    REQUIRE(little.U32Le(&u32));
    REQUIRE(u32 == 0x04030201);
}

TEST_CASE("reader: a failed read consumes nothing", "[image][reader]")
{
    const uint8_t bytes[] = {1, 2, 3};
    Reader reader(bytes, sizeof(bytes));
    uint32_t u32 = 0;
    REQUIRE_FALSE(reader.U32Le(&u32));
    REQUIRE_FALSE(reader.U32Be(&u32));
    REQUIRE_FALSE(reader.Skip(4));
    REQUIRE_FALSE(reader.Skip(SIZE_MAX));
    REQUIRE(reader.Offset() == 0);
    REQUIRE(reader.Skip(2));
    REQUIRE_FALSE(reader.Skip(SIZE_MAX));
    REQUIRE(reader.Take(1) == bytes + 2);
    REQUIRE(reader.Left() == 0);

    Reader empty(nullptr, 0);
    REQUIRE(empty.Need(0));
    REQUIRE_FALSE(empty.Need(1));
    REQUIRE(empty.Take(1) == nullptr);
}
