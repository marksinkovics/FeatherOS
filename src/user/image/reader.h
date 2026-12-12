#ifndef FEATHEROS_USER_IMAGE_READER_H
#define FEATHEROS_USER_IMAGE_READER_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Image
{

// The only cursor over untrusted input. Every read is checked against the bytes left, and a failed
// read consumes nothing.
class Reader
{
public:
    Reader(const uint8_t* bytes, size_t count);

    bool Need(size_t count) const;
    bool Skip(size_t count);
    bool U8(uint8_t* value);
    bool U16Le(uint16_t* value);
    bool U32Le(uint32_t* value);
    bool U32Be(uint32_t* value);
    // Null when the bytes are not all there.
    const uint8_t* Take(size_t count);
    size_t Offset() const;
    size_t Left() const;

private:
    const uint8_t* m_bytes;
    size_t m_count;
    size_t m_offset = 0;
};

} // namespace FeatherOS::Image

#endif
