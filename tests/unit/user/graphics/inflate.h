#ifndef FEATHEROS_TESTS_USER_GRAPHICS_INFLATE_H
#define FEATHEROS_TESTS_USER_GRAPHICS_INFLATE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace FeatherOS::TestSupport
{

// A reference decoder for stored and fixed-Huffman blocks, written from RFC 1951. Lengths and
// distances are computed rather than tabled, so it shares no table with the encoder under test.
class Inflater
{
public:
    Inflater(const uint8_t* bytes, size_t count) : m_bytes(bytes), m_count(count) {}

    bool Run(std::vector<uint8_t>& out)
    {
        bool last = false;
        while (!last)
        {
            last = Bits(1) != 0;
            const uint32_t type = Bits(2);
            const bool decoded = type == 0 ? Stored(out) : type == 1 && Fixed(out);
            if (!decoded || m_overrun)
            {
                return false;
            }
        }
        return true;
    }

    // Whole bytes taken, the last one possibly in part.
    size_t Used() const
    {
        return (m_bit + 7) / 8;
    }

private:
    uint32_t Bits(uint32_t count)
    {
        uint32_t value = 0;
        for (uint32_t index = 0; index < count; ++index)
        {
            if (m_bit / 8 >= m_count)
            {
                m_overrun = true;
                return value;
            }
            value |= static_cast<uint32_t>(m_bytes[m_bit / 8] >> (m_bit % 8) & 1) << index;
            ++m_bit;
        }
        return value;
    }

    uint32_t CodeBits(uint32_t code, uint32_t count)
    {
        for (uint32_t index = 0; index < count; ++index)
        {
            code = code << 1 | Bits(1);
        }
        return code;
    }

    uint32_t Symbol()
    {
        uint32_t code = CodeBits(0, 7);
        if (code <= 0x17)
        {
            return 256 + code;
        }
        code = CodeBits(code, 1);
        if (code >= 0x30 && code <= 0xBF)
        {
            return code - 0x30;
        }
        if (code >= 0xC0 && code <= 0xC7)
        {
            return 280 + code - 0xC0;
        }
        return 144 + CodeBits(code, 1) - 0x190;
    }

    bool Stored(std::vector<uint8_t>& out)
    {
        m_bit = (m_bit + 7) / 8 * 8;
        const uint32_t length = Bits(16);
        if ((Bits(16) ^ 0xFFFF) != length)
        {
            return false;
        }
        for (uint32_t index = 0; index < length && !m_overrun; ++index)
        {
            out.push_back(static_cast<uint8_t>(Bits(8)));
        }
        return true;
    }

    bool Fixed(std::vector<uint8_t>& out)
    {
        while (!m_overrun)
        {
            const uint32_t symbol = Symbol();
            if (symbol < 256)
            {
                out.push_back(static_cast<uint8_t>(symbol));
                continue;
            }
            if (symbol == 256)
            {
                return true;
            }
            if (symbol > 285)
            {
                return false;
            }
            uint32_t length = symbol - 254;
            if (symbol == 285)
            {
                length = 258;
            }
            else if (symbol >= 265)
            {
                const uint32_t extra = (symbol - 261) / 4;
                length = 3 + ((4 + (symbol - 265) % 4) << extra);
                length += Bits(extra);
            }
            const uint32_t code = CodeBits(0, 5);
            if (code > 29)
            {
                return false;
            }
            uint32_t distance = code + 1;
            if (code >= 4)
            {
                const uint32_t extra = code / 2 - 1;
                distance = 1 + ((2 + code % 2) << extra);
                distance += Bits(extra);
            }
            if (distance > out.size())
            {
                return false;
            }
            for (uint32_t index = 0; index < length; ++index)
            {
                out.push_back(out[out.size() - distance]);
            }
        }
        return false;
    }

    const uint8_t* m_bytes;
    size_t m_count;
    size_t m_bit = 0;
    bool m_overrun = false;
};

inline uint32_t ReferenceAdler32(const std::vector<uint8_t>& bytes)
{
    uint32_t low = 1;
    uint32_t high = 0;
    for (const uint8_t byte : bytes)
    {
        low = (low + byte) % 65521;
        high = (high + low) % 65521;
    }
    return high << 16 | low;
}

inline uint32_t BigEndian32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) << 24 | static_cast<uint32_t>(bytes[1]) << 16 |
           static_cast<uint32_t>(bytes[2]) << 8 | bytes[3];
}

// A whole zlib stream: the header check, the blocks, and the Adler-32 with nothing after it.
inline bool ZlibDecode(const std::vector<uint8_t>& stream, std::vector<uint8_t>& out)
{
    if (stream.size() < 6 || (stream[0] & 0x0F) != 8 || (stream[0] << 8 | stream[1]) % 31 != 0 ||
        (stream[1] & 0x20) != 0)
    {
        return false;
    }
    Inflater inflater(stream.data() + 2, stream.size() - 2);
    if (!inflater.Run(out) || inflater.Used() + 6 != stream.size())
    {
        return false;
    }
    return BigEndian32(stream.data() + stream.size() - 4) == ReferenceAdler32(out);
}

} // namespace FeatherOS::TestSupport

#endif
