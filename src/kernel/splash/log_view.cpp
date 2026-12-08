#include "kernel/splash/log_view.h"

namespace FeatherOS::Splash
{

namespace
{

// Calls emit(offset, length) for every row, in order.
template <typename Emit>
void ForEachRow(const char* text, size_t length, uint32_t columns, Emit emit)
{
    size_t start = 0;
    while (start < length)
    {
        size_t end = start;
        while (end < length && text[end] != '\n')
        {
            ++end;
        }
        size_t at = start;
        do
        {
            const size_t piece = end - at < columns ? end - at : columns;
            emit(at, piece);
            at += piece;
        } while (at < end);
        start = end + 1;
    }
}

} // namespace

uint32_t WrapLogTail(const char* text, size_t length, uint32_t columns, LogRow* rows,
                     uint32_t capacity)
{
    if (columns == 0 || capacity == 0 || length > UINT16_MAX)
    {
        return 0;
    }
    uint32_t total = 0;
    ForEachRow(text, length, columns, [&](size_t, size_t) { ++total; });
    const uint32_t skip = total > capacity ? total - capacity : 0;
    uint32_t index = 0;
    ForEachRow(text, length, columns,
               [&](size_t offset, size_t piece)
               {
                   if (index >= skip)
                   {
                       rows[index - skip] = {static_cast<uint16_t>(offset),
                                             static_cast<uint16_t>(piece)};
                   }
                   ++index;
               });
    return total - skip;
}

} // namespace FeatherOS::Splash
