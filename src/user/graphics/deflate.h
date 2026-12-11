#ifndef FEATHEROS_USER_GRAPHICS_DEFLATE_H
#define FEATHEROS_USER_GRAPHICS_DEFLATE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Graphics
{

class ByteSink
{
public:
    virtual ~ByteSink() = default;
    virtual bool Write(const uint8_t* bytes, size_t count) = 0;
};

uint32_t Adler32(const uint8_t* bytes, size_t count, uint32_t adler = 1);

// A zlib stream (RFC 1950) of fixed-Huffman deflate (RFC 1951, BTYPE 01), greedy LZ77.
class Deflater
{
public:
    static constexpr size_t Window = 32768;
    static constexpr size_t HashBits = 15;
    static constexpr size_t ChainLimit = 32;
    static constexpr size_t MinMatch = 3;
    static constexpr size_t MaxMatch = 258;

    explicit Deflater(ByteSink* sink);
    ~Deflater();
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;

    // False when the tables could not be allocated.
    bool Valid() const;
    // False: the sink failed, the tables are missing or the stream is finished; nothing more is
    // written.
    bool Feed(const uint8_t* bytes, size_t count);
    bool Finish();
    // The most chain candidates any one match search has looked at.
    size_t LongestChain() const;

private:
    struct Memory;

    void Compress();
    void Slide();
    void InsertBefore(size_t position);
    size_t FindMatch(size_t* distance);
    void PutBits(uint32_t value, uint32_t count);
    void PutSymbol(uint32_t symbol);
    void PutMatch(size_t length, size_t distance);
    void PutByte(uint8_t byte);
    void PutHeader();
    void Flush();

    ByteSink* m_sink;
    Memory* m_memory;
    size_t m_size = 0;
    size_t m_position = 0;
    size_t m_inserted = 0;
    size_t m_buffered = 0;
    size_t m_longest_chain = 0;
    uint32_t m_bits = 0;
    uint32_t m_bit_count = 0;
    uint32_t m_adler = 1;
    bool m_started = false;
    bool m_finished = false;
    bool m_failed = false;
};

} // namespace FeatherOS::Graphics

#endif
