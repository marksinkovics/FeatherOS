#ifndef FEATHEROS_USER_TEXT_FOREIGN_H
#define FEATHEROS_USER_TEXT_FOREIGN_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::Text
{

// How the party that draws treats the code points of a string (design 1.9). The party that draws
// decides, never the sender.
enum class Policy : uint8_t
{
    // A program's own strings: drawn as they are.
    Own,
    // The user's text: a newline ends a line.
    Document,
    // Text from another process, a file system or the network: controls and invisible or
    // direction-changing code points are drawn as a replacement character or the missing box.
    Untrusted,
};

// Bytes from outside: a window's title, a directory entry, anything read from a socket. The only
// way to draw one is Layout::Set(const Foreign&), which applies Policy::Untrusted; the bytes are
// reachable for uses that are not display.
class Foreign
{
public:
    Foreign() = default;
    // At most `cap` bytes, cut at a cluster boundary.
    explicit Foreign(std::string_view bytes, size_t cap = SIZE_MAX);

    std::string_view Bytes() const;
    size_t Size() const;
    bool Empty() const;

private:
    std::string m_bytes;
};

} // namespace FeatherOS::Text

#endif
