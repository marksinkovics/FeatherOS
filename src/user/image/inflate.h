#ifndef FEATHEROS_USER_IMAGE_INFLATE_H
#define FEATHEROS_USER_IMAGE_INFLATE_H

#include "image.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

class InflateSource
{
public:
    virtual ~InflateSource() = default;
    // A non-empty span, an empty span at the end of the data, or false with `error` set.
    virtual bool Next(const uint8_t** bytes, size_t* count, DecodeError* error) = 0;
};

class InflateSink
{
public:
    virtual ~InflateSink() = default;
    // False stops the inflater with `error`.
    virtual bool Put(const uint8_t* bytes, size_t count, DecodeError* error) = 0;
};

// A zlib stream (RFC 1950, RFC 1951) with fixed memory: the 32 KiB history ring is also the
// output batch, and the code tables are constant-size.
class Inflater
{
public:
    // `limit` is the most bytes the sink may receive in total; one more is DataSize.
    Inflater(InflateSource* source, InflateSink* sink, uint64_t limit);
    ~Inflater();
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;

    // Header, blocks up to BFINAL, Adler-32, and no input left. Call once.
    DecodeError Run();
    uint64_t Produced() const;
    // Abstract work units: bits read, bytes copied, table entries built.
    uint64_t Work() const;

private:
    struct Memory;
    struct Huffman;

    bool Header();
    bool Block(bool* last);
    bool Stored();
    bool Fixed();
    bool Dynamic();
    bool Codes();
    bool Trailer();
    bool PullByte(uint8_t* byte);
    bool Bits(uint32_t count, uint32_t* value);
    bool DecodeSymbol(const Huffman& table, uint32_t* symbol);
    bool Emit(uint8_t byte);
    bool Flush();
    int Construct(Huffman* table, const uint8_t* lengths, uint32_t count);

    bool Fail(DecodeError error);

    InflateSource* m_source;
    InflateSink* m_sink;
    uint64_t m_limit;
    Memory* m_memory = nullptr;
    const uint8_t* m_span = nullptr;
    size_t m_left = 0;
    uint32_t m_bits = 0;
    uint32_t m_bitCount = 0;
    uint64_t m_produced = 0;
    uint64_t m_flushed = 0;
    uint64_t m_work = 0;
    uint32_t m_adler = 1;
    bool m_haveFixed = false;
    bool m_ended = false;
    DecodeError m_error = DecodeError::None;
};

} // namespace FeatherOS::Image

#endif
