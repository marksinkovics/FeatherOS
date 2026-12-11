#include "deflate.h"

#include <new>
#include <string.h>

namespace FeatherOS::Graphics
{

namespace
{

constexpr size_t HashSize = size_t{1} << Deflater::HashBits;
constexpr size_t WindowMask = Deflater::Window - 1;
constexpr size_t OutputSize = 4096;
constexpr uint32_t AdlerModulus = 65521;
// The most bytes that can be summed before the 32-bit sums could overflow.
constexpr size_t AdlerRun = 5552;
constexpr uint32_t EndOfBlock = 256;
constexpr uint32_t FixedBlock = 1;

constexpr uint16_t LengthBase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t LengthExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t DistanceBase[] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                     33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t DistanceExtra[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                     6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// Huffman codes go into the stream from their most significant bit, everything else from the least.
uint32_t Reverse(uint32_t code, uint32_t count)
{
    uint32_t reversed = 0;
    for (uint32_t bit = 0; bit < count; ++bit)
    {
        reversed = reversed << 1 | (code >> bit & 1);
    }
    return reversed;
}

uint32_t Hash(const uint8_t* bytes)
{
    return (uint32_t{bytes[0]} << 10 ^ uint32_t{bytes[1]} << 5 ^ bytes[2]) & (HashSize - 1);
}

} // namespace

struct Deflater::Memory
{
    uint8_t window[2 * Window];
    int32_t head[HashSize];
    int32_t previous[Window];
    uint8_t output[OutputSize];
};

uint32_t Adler32(const uint8_t* bytes, size_t count, uint32_t adler)
{
    uint32_t low = adler & 0xFFFF;
    uint32_t high = adler >> 16;
    while (count > 0)
    {
        const size_t run = count < AdlerRun ? count : AdlerRun;
        for (size_t index = 0; index < run; ++index)
        {
            low += bytes[index];
            high += low;
        }
        low %= AdlerModulus;
        high %= AdlerModulus;
        bytes += run;
        count -= run;
    }
    return high << 16 | low;
}

Deflater::Deflater(ByteSink* sink) : m_sink(sink), m_memory(new (std::nothrow) Memory)
{
    if (m_memory == nullptr)
    {
        m_failed = true;
        return;
    }
    memset(m_memory->head, 0xFF, sizeof(m_memory->head));
    memset(m_memory->previous, 0xFF, sizeof(m_memory->previous));
}

Deflater::~Deflater()
{
    delete m_memory;
}

bool Deflater::Valid() const
{
    return m_memory != nullptr;
}

size_t Deflater::LongestChain() const
{
    return m_longest_chain;
}

bool Deflater::Feed(const uint8_t* bytes, size_t count)
{
    if (m_failed || m_finished)
    {
        return false;
    }
    if (count == 0)
    {
        return true;
    }
    PutHeader();
    m_adler = Adler32(bytes, count, m_adler);
    PutBits(0, 1);
    PutBits(FixedBlock, 2);
    while (count > 0 && !m_failed)
    {
        if (m_size == 2 * Window)
        {
            Slide();
        }
        const size_t space = 2 * Window - m_size;
        const size_t taken = count < space ? count : space;
        memcpy(m_memory->window + m_size, bytes, taken);
        m_size += taken;
        bytes += taken;
        count -= taken;
        Compress();
    }
    PutSymbol(EndOfBlock);
    Flush();
    return !m_failed;
}

bool Deflater::Finish()
{
    if (m_failed || m_finished)
    {
        return !m_failed;
    }
    PutHeader();
    // Feed cannot know that it is the last, so an empty block carries BFINAL.
    PutBits(1, 1);
    PutBits(FixedBlock, 2);
    PutSymbol(EndOfBlock);
    if (m_bit_count > 0)
    {
        PutBits(0, 8 - m_bit_count);
    }
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        PutByte(static_cast<uint8_t>(m_adler >> shift));
    }
    Flush();
    m_finished = true;
    return !m_failed;
}

void Deflater::Compress()
{
    while (m_position < m_size)
    {
        InsertBefore(m_position);
        size_t distance = 0;
        const size_t length = FindMatch(&distance);
        if (length >= MinMatch)
        {
            PutMatch(length, distance);
            m_position += length;
        }
        else
        {
            PutSymbol(m_memory->window[m_position]);
            ++m_position;
        }
    }
}

void Deflater::Slide()
{
    memmove(m_memory->window, m_memory->window + Window, Window);
    m_size -= Window;
    m_position -= Window;
    m_inserted -= Window;
    constexpr int32_t Shift = Window;
    for (int32_t& entry : m_memory->head)
    {
        entry = entry >= Shift ? entry - Shift : -1;
    }
    for (int32_t& entry : m_memory->previous)
    {
        entry = entry >= Shift ? entry - Shift : -1;
    }
}

// The last two positions of a Feed wait here until the bytes their hash needs have arrived.
void Deflater::InsertBefore(size_t position)
{
    while (m_inserted < position && m_inserted + MinMatch <= m_size)
    {
        const uint32_t hash = Hash(m_memory->window + m_inserted);
        m_memory->previous[m_inserted & WindowMask] = m_memory->head[hash];
        m_memory->head[hash] = static_cast<int32_t>(m_inserted);
        ++m_inserted;
    }
}

size_t Deflater::FindMatch(size_t* distance)
{
    const size_t available = m_size - m_position;
    if (available < MinMatch)
    {
        return 0;
    }
    const size_t limit = available < MaxMatch ? available : MaxMatch;
    const uint8_t* current = m_memory->window + m_position;
    int32_t candidate = m_memory->head[Hash(current)];
    size_t best = MinMatch - 1;
    size_t tried = 0;
    while (candidate >= 0 && m_position - static_cast<size_t>(candidate) <= Window &&
           tried < ChainLimit)
    {
        ++tried;
        const uint8_t* earlier = m_memory->window + candidate;
        size_t length = 0;
        while (length < limit && earlier[length] == current[length])
        {
            ++length;
        }
        if (length > best)
        {
            best = length;
            *distance = m_position - static_cast<size_t>(candidate);
            if (length == limit)
            {
                break;
            }
        }
        const int32_t next = m_memory->previous[static_cast<size_t>(candidate) & WindowMask];
        if (next >= candidate)
        {
            break;
        }
        candidate = next;
    }
    if (tried > m_longest_chain)
    {
        m_longest_chain = tried;
    }
    return best >= MinMatch ? best : 0;
}

void Deflater::PutMatch(size_t length, size_t distance)
{
    size_t code = sizeof(LengthBase) / sizeof(LengthBase[0]) - 1;
    while (LengthBase[code] > length)
    {
        --code;
    }
    PutSymbol(EndOfBlock + 1 + static_cast<uint32_t>(code));
    PutBits(static_cast<uint32_t>(length - LengthBase[code]), LengthExtra[code]);

    code = sizeof(DistanceBase) / sizeof(DistanceBase[0]) - 1;
    while (DistanceBase[code] > distance)
    {
        --code;
    }
    PutBits(Reverse(static_cast<uint32_t>(code), 5), 5);
    PutBits(static_cast<uint32_t>(distance - DistanceBase[code]), DistanceExtra[code]);
}

// The fixed literal and length code of RFC 1951 section 3.2.6.
void Deflater::PutSymbol(uint32_t symbol)
{
    if (symbol < 144)
    {
        PutBits(Reverse(0x30 + symbol, 8), 8);
    }
    else if (symbol < 256)
    {
        PutBits(Reverse(0x190 + symbol - 144, 9), 9);
    }
    else if (symbol < 280)
    {
        PutBits(Reverse(symbol - 256, 7), 7);
    }
    else
    {
        PutBits(Reverse(0xC0 + symbol - 280, 8), 8);
    }
}

void Deflater::PutBits(uint32_t value, uint32_t count)
{
    m_bits |= value << m_bit_count;
    m_bit_count += count;
    while (m_bit_count >= 8)
    {
        PutByte(static_cast<uint8_t>(m_bits));
        m_bits >>= 8;
        m_bit_count -= 8;
    }
}

void Deflater::PutByte(uint8_t byte)
{
    m_memory->output[m_buffered++] = byte;
    if (m_buffered == OutputSize)
    {
        Flush();
    }
}

void Deflater::PutHeader()
{
    if (!m_started)
    {
        m_started = true;
        PutByte(0x78);
        PutByte(0x5E);
    }
}

void Deflater::Flush()
{
    if (m_buffered > 0 && !m_failed && !m_sink->Write(m_memory->output, m_buffered))
    {
        m_failed = true;
    }
    m_buffered = 0;
}

} // namespace FeatherOS::Graphics
