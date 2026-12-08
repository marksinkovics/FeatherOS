#ifndef FEATHEROS_KERNEL_SPLASH_LOG_VIEW_H
#define FEATHEROS_KERNEL_SPLASH_LOG_VIEW_H

#include <stddef.h>
#include <stdint.h>

// The log that Esc opens under the splash (docs/design/M38.md 1.6.4): which rows of the kernel
// log's snapshot show. Pure, so the wrapping is host-tested.
namespace FeatherOS::Splash
{

struct LogRow
{
    uint16_t offset;
    uint16_t length;
};

// The last `capacity` rows of `text`, lines wrapped after `columns` bytes, oldest first, in
// `rows`; returns how many (fewer at the start of a log). A final newline starts no row, and an
// empty line is a row of length 0. `length` must fit 16 bits.
uint32_t WrapLogTail(const char* text, size_t length, uint32_t columns, LogRow* rows,
                     uint32_t capacity);

} // namespace FeatherOS::Splash

#endif
