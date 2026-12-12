#include "inflate.h"

#include "../graphics/deflate.h"

#include <new>

namespace FeatherOS::Image
{

namespace
{

constexpr size_t RingSize = 32768;
constexpr size_t RingMask = RingSize - 1;
constexpr uint32_t MaxBits = 15;
constexpr uint32_t MaxLiteralSymbols = 288;
constexpr uint32_t MaxDistanceSymbols = 32;
constexpr uint32_t LiteralCodes = 286;
constexpr uint32_t DistanceCodes = 30;
constexpr uint32_t EndOfBlock = 256;
constexpr uint32_t CodeLengthSymbols = 19;

constexpr uint16_t LengthBase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t LengthExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t DistanceBase[] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                     33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t DistanceExtra[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                     6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
constexpr uint8_t CodeLengthOrder[CodeLengthSymbols] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                        11, 4,  12, 3, 13, 2, 14, 1, 15};

} // namespace

struct Inflater::Huffman
{
    uint16_t count[MaxBits + 1];
    uint16_t symbol[MaxLiteralSymbols];
};

struct Inflater::Memory
{
    uint8_t ring[RingSize];
    Huffman literal;
    Huffman distance;
    Huffman lengthCode;
    uint8_t lengths[MaxLiteralSymbols + MaxDistanceSymbols];
};

Inflater::Inflater(InflateSource* source, InflateSink* sink, uint64_t limit)
    : m_source(source), m_sink(sink), m_limit(limit)
{
}

Inflater::~Inflater()
{
    delete m_memory;
}

uint64_t Inflater::Produced() const
{
    return m_produced;
}

uint64_t Inflater::Work() const
{
    return m_work;
}

DecodeError Inflater::Run()
{
    if (m_memory == nullptr)
    {
        m_memory = new (std::nothrow) Memory;
        if (m_memory == nullptr)
        {
            return DecodeError::OutOfMemory;
        }
    }
    if (!Header())
    {
        return m_error;
    }
    bool last = false;
    while (!last)
    {
        if (!Block(&last))
        {
            return m_error;
        }
    }
    if (!Flush() || !Trailer())
    {
        return m_error;
    }
    return DecodeError::None;
}

bool Inflater::Fail(DecodeError error)
{
    if (m_error == DecodeError::None)
    {
        m_error = error;
    }
    return false;
}

bool Inflater::PullByte(uint8_t* byte)
{
    if (m_left == 0)
    {
        if (m_ended)
        {
            return Fail(DecodeError::Truncated);
        }
        DecodeError error = DecodeError::None;
        if (!m_source->Next(&m_span, &m_left, &error))
        {
            return Fail(error == DecodeError::None ? DecodeError::Truncated : error);
        }
        if (m_left == 0)
        {
            m_ended = true;
            return Fail(DecodeError::Truncated);
        }
    }
    *byte = *m_span;
    ++m_span;
    --m_left;
    return true;
}

bool Inflater::Bits(uint32_t count, uint32_t* value)
{
    while (m_bitCount < count)
    {
        uint8_t byte = 0;
        if (!PullByte(&byte))
        {
            return false;
        }
        m_bits |= static_cast<uint32_t>(byte) << m_bitCount;
        m_bitCount += 8;
    }
    *value = m_bits & ((uint32_t{1} << count) - 1);
    m_bits >>= count;
    m_bitCount -= count;
    m_work += count;
    return true;
}

bool Inflater::Header()
{
    uint32_t cmf = 0;
    uint32_t flags = 0;
    if (!Bits(8, &cmf) || !Bits(8, &flags))
    {
        return false;
    }
    const bool compression = (cmf & 15) == 8 && (cmf >> 4) <= 7;
    const bool check = (cmf * 256 + flags) % 31 == 0;
    const bool dictionary = (flags & 0x20) != 0;
    if (!compression || !check || dictionary)
    {
        return Fail(DecodeError::BadZlib);
    }
    return true;
}

bool Inflater::Block(bool* last)
{
    uint32_t final = 0;
    uint32_t type = 0;
    if (!Bits(1, &final) || !Bits(2, &type))
    {
        return false;
    }
    *last = final != 0;
    switch (type)
    {
    case 0:
        return Stored();
    case 1:
        return Fixed();
    case 2:
        return Dynamic();
    default:
        return Fail(DecodeError::BadDeflate);
    }
}

bool Inflater::Emit(uint8_t byte)
{
    // The check comes before the store, so nothing past the limit is ever written or passed on.
    if (m_produced >= m_limit)
    {
        return Fail(DecodeError::DataSize);
    }
    m_memory->ring[m_produced & RingMask] = byte;
    ++m_produced;
    ++m_work;
    return (m_produced & RingMask) != 0 || Flush();
}

// Called at every ring wrap and at the end, so the pending bytes never span the ring's end.
bool Inflater::Flush()
{
    const size_t count = static_cast<size_t>(m_produced - m_flushed);
    if (count == 0)
    {
        return true;
    }
    const uint8_t* bytes = m_memory->ring + (m_flushed & RingMask);
    m_adler = Graphics::Adler32(bytes, count, m_adler);
    DecodeError error = DecodeError::None;
    if (!m_sink->Put(bytes, count, &error))
    {
        return Fail(error == DecodeError::None ? DecodeError::DataSize : error);
    }
    m_flushed = m_produced;
    return true;
}

bool Inflater::Stored()
{
    m_bits = 0;
    m_bitCount = 0;
    uint32_t length = 0;
    uint32_t complement = 0;
    if (!Bits(16, &length) || !Bits(16, &complement))
    {
        return false;
    }
    if (length != (~complement & 0xFFFF))
    {
        return Fail(DecodeError::BadDeflate);
    }
    for (uint32_t i = 0; i < length; ++i)
    {
        uint8_t byte = 0;
        if (!PullByte(&byte) || !Emit(byte))
        {
            return false;
        }
    }
    return true;
}

// Returns the unassigned code space: above 0 the code is incomplete, below 0 over-subscribed.
int Inflater::Construct(Huffman* table, const uint8_t* lengths, uint32_t count)
{
    for (uint32_t len = 0; len <= MaxBits; ++len)
    {
        table->count[len] = 0;
    }
    for (uint32_t symbol = 0; symbol < count; ++symbol)
    {
        ++table->count[lengths[symbol]];
    }
    m_work += 2 * static_cast<uint64_t>(count) + MaxBits + 1;
    int left = 1;
    for (uint32_t len = 1; len <= MaxBits; ++len)
    {
        left <<= 1;
        left -= table->count[len];
        if (left < 0)
        {
            return left;
        }
    }
    uint16_t offsets[MaxBits + 1];
    offsets[1] = 0;
    for (uint32_t len = 1; len < MaxBits; ++len)
    {
        offsets[len + 1] = static_cast<uint16_t>(offsets[len] + table->count[len]);
    }
    for (uint32_t symbol = 0; symbol < count; ++symbol)
    {
        if (lengths[symbol] != 0)
        {
            table->symbol[offsets[lengths[symbol]]++] = static_cast<uint16_t>(symbol);
        }
    }
    return left;
}

bool Inflater::DecodeSymbol(const Huffman& table, uint32_t* symbol)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (uint32_t len = 1; len <= MaxBits; ++len)
    {
        uint32_t bit = 0;
        if (!Bits(1, &bit))
        {
            return false;
        }
        code |= static_cast<int>(bit);
        const int count = table.count[len];
        if (code - count < first)
        {
            *symbol = table.symbol[index + (code - first)];
            return true;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return Fail(DecodeError::BadDeflate);
}

bool Inflater::Fixed()
{
    if (!m_haveFixed)
    {
        uint8_t* lengths = m_memory->lengths;
        uint32_t symbol = 0;
        for (; symbol < 144; ++symbol)
        {
            lengths[symbol] = 8;
        }
        for (; symbol < 256; ++symbol)
        {
            lengths[symbol] = 9;
        }
        for (; symbol < 280; ++symbol)
        {
            lengths[symbol] = 7;
        }
        for (; symbol < MaxLiteralSymbols; ++symbol)
        {
            lengths[symbol] = 8;
        }
        Construct(&m_memory->literal, lengths, MaxLiteralSymbols);
        for (symbol = 0; symbol < MaxDistanceSymbols; ++symbol)
        {
            lengths[symbol] = 5;
        }
        Construct(&m_memory->distance, lengths, MaxDistanceSymbols);
        m_haveFixed = true;
    }
    return Codes();
}

bool Inflater::Dynamic()
{
    uint32_t literalCount = 0;
    uint32_t distanceCount = 0;
    uint32_t codeCount = 0;
    if (!Bits(5, &literalCount) || !Bits(5, &distanceCount) || !Bits(4, &codeCount))
    {
        return false;
    }
    literalCount += 257;
    distanceCount += 1;
    codeCount += 4;
    if (literalCount > LiteralCodes || distanceCount > DistanceCodes)
    {
        return Fail(DecodeError::BadDeflate);
    }
    m_haveFixed = false;

    uint8_t* lengths = m_memory->lengths;
    uint8_t codeLengths[CodeLengthSymbols] = {};
    for (uint32_t i = 0; i < codeCount; ++i)
    {
        uint32_t value = 0;
        if (!Bits(3, &value))
        {
            return false;
        }
        codeLengths[CodeLengthOrder[i]] = static_cast<uint8_t>(value);
    }
    if (Construct(&m_memory->lengthCode, codeLengths, CodeLengthSymbols) != 0)
    {
        return Fail(DecodeError::BadDeflate);
    }

    const uint32_t total = literalCount + distanceCount;
    uint32_t index = 0;
    while (index < total)
    {
        uint32_t symbol = 0;
        if (!DecodeSymbol(m_memory->lengthCode, &symbol))
        {
            return false;
        }
        if (symbol < 16)
        {
            lengths[index++] = static_cast<uint8_t>(symbol);
            continue;
        }
        uint8_t value = 0;
        uint32_t repeat = 0;
        if (symbol == 16)
        {
            if (index == 0)
            {
                return Fail(DecodeError::BadDeflate);
            }
            value = lengths[index - 1];
            if (!Bits(2, &repeat))
            {
                return false;
            }
            repeat += 3;
        }
        else if (symbol == 17)
        {
            if (!Bits(3, &repeat))
            {
                return false;
            }
            repeat += 3;
        }
        else
        {
            if (!Bits(7, &repeat))
            {
                return false;
            }
            repeat += 11;
        }
        if (repeat > total - index)
        {
            return Fail(DecodeError::BadDeflate);
        }
        m_work += repeat;
        for (; repeat != 0; --repeat)
        {
            lengths[index++] = value;
        }
    }

    if (lengths[EndOfBlock] == 0)
    {
        return Fail(DecodeError::BadDeflate);
    }
    if (Construct(&m_memory->literal, lengths, literalCount) != 0)
    {
        return Fail(DecodeError::BadDeflate);
    }
    const int left = Construct(&m_memory->distance, lengths + literalCount, distanceCount);
    const uint32_t used = distanceCount - m_memory->distance.count[0];
    const bool single = used == 1 && m_memory->distance.count[1] == 1;
    if (left < 0 || (left > 0 && used != 0 && !single))
    {
        return Fail(DecodeError::BadDeflate);
    }
    return Codes();
}

bool Inflater::Codes()
{
    for (;;)
    {
        uint32_t symbol = 0;
        if (!DecodeSymbol(m_memory->literal, &symbol))
        {
            return false;
        }
        if (symbol < EndOfBlock)
        {
            if (!Emit(static_cast<uint8_t>(symbol)))
            {
                return false;
            }
            continue;
        }
        if (symbol == EndOfBlock)
        {
            return true;
        }
        symbol -= EndOfBlock + 1;
        if (symbol >= sizeof(LengthBase) / sizeof(LengthBase[0]))
        {
            return Fail(DecodeError::BadDeflate);
        }
        uint32_t extra = 0;
        if (!Bits(LengthExtra[symbol], &extra))
        {
            return false;
        }
        const uint32_t length = LengthBase[symbol] + extra;

        if (!DecodeSymbol(m_memory->distance, &symbol))
        {
            return false;
        }
        if (symbol >= DistanceCodes)
        {
            return Fail(DecodeError::BadDeflate);
        }
        if (!Bits(DistanceExtra[symbol], &extra))
        {
            return false;
        }
        const uint32_t distance = DistanceBase[symbol] + extra;
        if (distance > m_produced)
        {
            return Fail(DecodeError::BadDeflate);
        }
        for (uint32_t i = 0; i < length; ++i)
        {
            if (!Emit(m_memory->ring[(m_produced - distance) & RingMask]))
            {
                return false;
            }
        }
    }
}

bool Inflater::Trailer()
{
    m_bits = 0;
    m_bitCount = 0;
    uint32_t adler = 0;
    for (int i = 0; i < 4; ++i)
    {
        uint8_t byte = 0;
        if (!PullByte(&byte))
        {
            return false;
        }
        adler = (adler << 8) | byte;
    }
    if (adler != m_adler)
    {
        return Fail(DecodeError::BadZlib);
    }
    if (m_left == 0)
    {
        DecodeError error = DecodeError::None;
        if (!m_source->Next(&m_span, &m_left, &error))
        {
            return Fail(error == DecodeError::None ? DecodeError::Truncated : error);
        }
    }
    if (m_left != 0)
    {
        return Fail(DecodeError::BadZlib);
    }
    if (m_produced != m_limit)
    {
        return Fail(DecodeError::DataSize);
    }
    return true;
}

} // namespace FeatherOS::Image
