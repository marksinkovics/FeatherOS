#ifndef FEATHEROS_USER_EDITOR_LSP_JSON_RPC_H
#define FEATHEROS_USER_EDITOR_LSP_JSON_RPC_H

#include <stddef.h>

#include <string>
#include <string_view>

namespace FeatherOS::Editor::Lsp
{

// `Content-Length: N\r\n\r\n` followed by the body.
std::string Frame(std::string_view body);

// Splits a byte stream into message bodies; a chunk may hold part of a message or several.
class FrameReader
{
public:
    static constexpr size_t MaxBody = 64 * 1024 * 1024;

    void Append(const char* data, size_t size);
    // True with the next whole body in `*body`. False when more bytes are needed or after Broken().
    bool Next(std::string* body);
    // A header without a usable Content-Length, or a body above MaxBody: the stream is lost.
    bool Broken() const;

private:
    std::string m_buffer;
    bool m_broken = false;
};

} // namespace FeatherOS::Editor::Lsp

#endif
