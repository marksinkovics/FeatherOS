#include "gzip_codec.h"

#include <string.h>

#include <vector>

namespace FeatherOS::User::Tools
{

uint32_t Crc32(uint32_t crc, const void* data, size_t size)
{
    static uint32_t table[256];
    static bool ready = false;
    if (!ready)
    {
        for (uint32_t n = 0; n < 256; ++n)
        {
            uint32_t value = n;
            for (int bit = 0; bit < 8; ++bit)
            {
                value = (value & 1) != 0 ? 0xEDB88320U ^ (value >> 1) : value >> 1;
            }
            table[n] = value;
        }
        ready = true;
    }
    const auto* bytes = static_cast<const unsigned char*>(data);
    crc = ~crc;
    for (size_t i = 0; i < size; ++i)
    {
        crc = table[(crc ^ bytes[i]) & 0xff] ^ (crc >> 8);
    }
    return ~crc;
}

bool IsGzip(const std::string& input)
{
    return input.size() >= 3 && static_cast<unsigned char>(input[0]) == 0x1f &&
           static_cast<unsigned char>(input[1]) == 0x8b &&
           static_cast<unsigned char>(input[2]) == 8;
}

namespace
{

const uint16_t LengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint16_t LengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t DistanceBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint16_t DistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

class BitWriter
{
public:
    explicit BitWriter(std::string* out) : m_out(out) {}
    void Bits(uint32_t value, int count)
    {
        m_bits |= static_cast<uint64_t>(value) << m_count;
        m_count += count;
        while (m_count >= 8)
        {
            m_out->push_back(static_cast<char>(m_bits & 0xff));
            m_bits >>= 8;
            m_count -= 8;
        }
    }
    // Huffman codes go out most significant bit first.
    void Code(uint32_t code, int length)
    {
        uint32_t reversed = 0;
        for (int i = 0; i < length; ++i)
        {
            reversed |= ((code >> i) & 1U) << (length - 1 - i);
        }
        Bits(reversed, length);
    }
    void Flush()
    {
        if (m_count > 0)
        {
            m_out->push_back(static_cast<char>(m_bits & 0xff));
            m_bits = 0;
            m_count = 0;
        }
    }

private:
    std::string* m_out;
    uint64_t m_bits = 0;
    int m_count = 0;
};

void FixedLiteral(BitWriter* writer, int symbol)
{
    if (symbol < 144)
    {
        writer->Code(static_cast<uint32_t>(0x30 + symbol), 8);
    }
    else if (symbol < 256)
    {
        writer->Code(static_cast<uint32_t>(0x190 + symbol - 144), 9);
    }
    else if (symbol < 280)
    {
        writer->Code(static_cast<uint32_t>(symbol - 256), 7);
    }
    else
    {
        writer->Code(static_cast<uint32_t>(0xC0 + symbol - 280), 8);
    }
}

std::string Deflate(const std::string& input)
{
    std::string out;
    BitWriter writer(&out);
    writer.Bits(1, 1);
    writer.Bits(1, 2);
    constexpr size_t HashSize = 1 << 15;
    std::vector<int> head(HashSize, -1);
    std::vector<int> previous(input.size(), -1);
    const auto* data = reinterpret_cast<const unsigned char*>(input.data());
    const size_t size = input.size();
    auto hash = [&](size_t i)
    {
        return ((static_cast<size_t>(data[i]) << 10) ^ (static_cast<size_t>(data[i + 1]) << 5) ^
                data[i + 2]) &
               (HashSize - 1);
    };
    size_t i = 0;
    while (i < size)
    {
        size_t best_length = 0;
        size_t best_distance = 0;
        if (i + 2 < size)
        {
            int candidate = head[hash(i)];
            int chain = 48;
            while (candidate >= 0 && i - static_cast<size_t>(candidate) <= 32768 && chain-- > 0)
            {
                size_t length = 0;
                const size_t limit = std::min<size_t>(258, size - i);
                while (length < limit && data[candidate + length] == data[i + length])
                {
                    ++length;
                }
                if (length > best_length)
                {
                    best_length = length;
                    best_distance = i - static_cast<size_t>(candidate);
                    if (length == limit)
                    {
                        break;
                    }
                }
                candidate = previous[static_cast<size_t>(candidate)];
            }
        }
        const size_t step = best_length >= 3 ? best_length : 1;
        if (best_length >= 3)
        {
            int code = 28;
            while (LengthBase[code] > best_length)
            {
                --code;
            }
            FixedLiteral(&writer, 257 + code);
            writer.Bits(static_cast<uint32_t>(best_length - LengthBase[code]), LengthExtra[code]);
            int distance_code = 29;
            while (DistanceBase[distance_code] > best_distance)
            {
                --distance_code;
            }
            writer.Code(static_cast<uint32_t>(distance_code), 5);
            writer.Bits(static_cast<uint32_t>(best_distance - DistanceBase[distance_code]),
                        DistanceExtra[distance_code]);
        }
        else
        {
            FixedLiteral(&writer, data[i]);
        }
        for (size_t k = 0; k < step; ++k)
        {
            if (i + k + 2 < size)
            {
                const size_t h = hash(i + k);
                previous[i + k] = head[h];
                head[h] = static_cast<int>(i + k);
            }
        }
        i += step;
    }
    FixedLiteral(&writer, 256);
    writer.Flush();
    return out;
}

struct Huffman
{
    uint16_t count[16];
    uint16_t symbol[320];
};

void Build(Huffman* table, const uint16_t* lengths, int n)
{
    memset(table->count, 0, sizeof(table->count));
    for (int i = 0; i < n; ++i)
    {
        ++table->count[lengths[i]];
    }
    uint16_t offsets[16];
    offsets[1] = 0;
    for (int len = 1; len < 15; ++len)
    {
        offsets[len + 1] = static_cast<uint16_t>(offsets[len] + table->count[len]);
    }
    for (int i = 0; i < n; ++i)
    {
        if (lengths[i] != 0)
        {
            table->symbol[offsets[lengths[i]]++] = static_cast<uint16_t>(i);
        }
    }
}

struct State
{
    const unsigned char* data;
    size_t size;
    size_t at = 0;
    uint32_t bits = 0;
    int count = 0;
    std::string* out;
    bool failed = false;
};

int Take(State* state, int need)
{
    uint32_t value = state->bits;
    while (state->count < need)
    {
        if (state->at >= state->size)
        {
            state->failed = true;
            return 0;
        }
        value |= static_cast<uint32_t>(state->data[state->at++]) << state->count;
        state->count += 8;
    }
    state->bits = value >> need;
    state->count -= need;
    return static_cast<int>(value & ((1UL << need) - 1));
}

int Decode(State* state, const Huffman* table)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= 15; ++len)
    {
        code |= Take(state, 1);
        if (state->failed)
        {
            return -1;
        }
        const int count = table->count[len];
        if (code - count < first)
        {
            return table->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    state->failed = true;
    return -1;
}

bool Codes(State* state, const Huffman* lengths_table, const Huffman* distance_table)
{
    while (true)
    {
        int symbol = Decode(state, lengths_table);
        if (symbol < 0)
        {
            return false;
        }
        if (symbol < 256)
        {
            state->out->push_back(static_cast<char>(symbol));
        }
        else if (symbol == 256)
        {
            return true;
        }
        else
        {
            symbol -= 257;
            if (symbol >= 29)
            {
                return false;
            }
            const int length = LengthBase[symbol] + Take(state, LengthExtra[symbol]);
            const int distance_symbol = Decode(state, distance_table);
            if (distance_symbol < 0 || distance_symbol >= 30)
            {
                return false;
            }
            const size_t distance =
                DistanceBase[distance_symbol] +
                static_cast<size_t>(Take(state, DistanceExtra[distance_symbol]));
            if (state->failed || distance > state->out->size())
            {
                return false;
            }
            for (int i = 0; i < length; ++i)
            {
                state->out->push_back((*state->out)[state->out->size() - distance]);
            }
        }
    }
}

} // namespace

bool Inflate(const unsigned char* data, size_t size, std::string* output, size_t* used,
             std::string* error)
{
    State state;
    state.data = data;
    state.size = size;
    state.out = output;
    static Huffman fixed_lengths;
    static Huffman fixed_distances;
    static bool fixed_ready = false;
    if (!fixed_ready)
    {
        uint16_t lengths[320];
        int i = 0;
        for (; i < 144; ++i)
        {
            lengths[i] = 8;
        }
        for (; i < 256; ++i)
        {
            lengths[i] = 9;
        }
        for (; i < 280; ++i)
        {
            lengths[i] = 7;
        }
        for (; i < 288; ++i)
        {
            lengths[i] = 8;
        }
        Build(&fixed_lengths, lengths, 288);
        for (i = 0; i < 30; ++i)
        {
            lengths[i] = 5;
        }
        Build(&fixed_distances, lengths, 30);
        fixed_ready = true;
    }
    bool last;
    do
    {
        last = Take(&state, 1) != 0;
        const int type = Take(&state, 2);
        if (state.failed)
        {
            *error = "unexpected end of data";
            return false;
        }
        if (type == 0)
        {
            state.bits = 0;
            state.count = 0;
            if (state.at + 4 > size)
            {
                *error = "unexpected end of data";
                return false;
            }
            const size_t length = data[state.at] | (static_cast<size_t>(data[state.at + 1]) << 8);
            state.at += 4;
            if (state.at + length > size)
            {
                *error = "unexpected end of data";
                return false;
            }
            output->append(reinterpret_cast<const char*>(data + state.at), length);
            state.at += length;
        }
        else if (type == 1)
        {
            if (!Codes(&state, &fixed_lengths, &fixed_distances))
            {
                *error = "invalid compressed data";
                return false;
            }
        }
        else if (type == 2)
        {
            const int nlen = Take(&state, 5) + 257;
            const int ndist = Take(&state, 5) + 1;
            const int ncode = Take(&state, 4) + 4;
            if (state.failed || nlen > 286 || ndist > 30)
            {
                *error = "invalid compressed data";
                return false;
            }
            static const uint8_t order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                              11, 4,  12, 3, 13, 2, 14, 1, 15};
            uint16_t lengths[320];
            memset(lengths, 0, sizeof(lengths));
            for (int i = 0; i < ncode; ++i)
            {
                lengths[order[i]] = static_cast<uint16_t>(Take(&state, 3));
            }
            Huffman code_table;
            Build(&code_table, lengths, 19);
            int index = 0;
            memset(lengths, 0, sizeof(lengths));
            while (index < nlen + ndist)
            {
                int symbol = Decode(&state, &code_table);
                if (symbol < 0)
                {
                    *error = "invalid compressed data";
                    return false;
                }
                if (symbol < 16)
                {
                    lengths[index++] = static_cast<uint16_t>(symbol);
                    continue;
                }
                int repeat;
                uint16_t value = 0;
                if (symbol == 16)
                {
                    if (index == 0)
                    {
                        *error = "invalid compressed data";
                        return false;
                    }
                    value = lengths[index - 1];
                    repeat = 3 + Take(&state, 2);
                }
                else if (symbol == 17)
                {
                    repeat = 3 + Take(&state, 3);
                }
                else
                {
                    repeat = 11 + Take(&state, 7);
                }
                if (index + repeat > nlen + ndist)
                {
                    *error = "invalid compressed data";
                    return false;
                }
                while (repeat-- > 0)
                {
                    lengths[index++] = value;
                }
            }
            Huffman literal_table;
            Huffman distance_table;
            Build(&literal_table, lengths, nlen);
            Build(&distance_table, lengths + nlen, ndist);
            if (!Codes(&state, &literal_table, &distance_table))
            {
                *error = "invalid compressed data";
                return false;
            }
        }
        else
        {
            *error = "invalid block type";
            return false;
        }
    } while (!last);
    *used = state.at;
    return true;
}

std::string GzipCompress(const std::string& input, const std::string& name, uint32_t mtime)
{
    std::string out;
    out.push_back(static_cast<char>(0x1f));
    out.push_back(static_cast<char>(0x8b));
    out.push_back(8);
    out.push_back(name.empty() ? 0 : 8);
    for (int i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<char>((mtime >> (8 * i)) & 0xff));
    }
    out.push_back(0);
    out.push_back(3);
    if (!name.empty())
    {
        out += name;
        out.push_back(0);
    }
    out += Deflate(input);
    const uint32_t crc = Crc32(0, input.data(), input.size());
    const auto length = static_cast<uint32_t>(input.size());
    for (int i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<char>((crc >> (8 * i)) & 0xff));
    }
    for (int i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<char>((length >> (8 * i)) & 0xff));
    }
    return out;
}

bool GzipDecompress(const std::string& input, std::string* output, std::string* error)
{
    const auto* data = reinterpret_cast<const unsigned char*>(input.data());
    size_t at = 0;
    bool any = false;
    while (at < input.size())
    {
        if (input.size() - at < 18 || data[at] != 0x1f || data[at + 1] != 0x8b || data[at + 2] != 8)
        {
            if (any && input.size() - at < 18)
            {
                break;
            }
            *error = "not in gzip format";
            return false;
        }
        const unsigned flags = data[at + 3];
        size_t cursor = at + 10;
        if ((flags & 4) != 0)
        {
            if (cursor + 2 > input.size())
            {
                *error = "unexpected end of file";
                return false;
            }
            cursor += 2 + (data[cursor] | (static_cast<size_t>(data[cursor + 1]) << 8));
        }
        for (const unsigned flag : {8U, 16U})
        {
            if ((flags & flag) != 0)
            {
                while (cursor < input.size() && data[cursor] != 0)
                {
                    ++cursor;
                }
                ++cursor;
            }
        }
        if ((flags & 2) != 0)
        {
            cursor += 2;
        }
        if (cursor >= input.size())
        {
            *error = "unexpected end of file";
            return false;
        }
        const size_t start = output->size();
        size_t used = 0;
        if (!Inflate(data + cursor, input.size() - cursor, output, &used, error))
        {
            return false;
        }
        cursor += used;
        if (cursor + 8 > input.size())
        {
            *error = "unexpected end of file";
            return false;
        }
        uint32_t crc = 0;
        uint32_t length = 0;
        for (int i = 0; i < 4; ++i)
        {
            crc |= static_cast<uint32_t>(data[cursor + i]) << (8 * i);
            length |= static_cast<uint32_t>(data[cursor + 4 + i]) << (8 * i);
        }
        if (Crc32(0, output->data() + start, output->size() - start) != crc ||
            static_cast<uint32_t>(output->size() - start) != length)
        {
            *error = "crc error";
            return false;
        }
        at = cursor + 8;
        any = true;
    }
    return true;
}

} // namespace FeatherOS::User::Tools
