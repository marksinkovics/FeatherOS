#ifndef FEATHEROS_USER_TOOLS_GZIP_CODEC_H
#define FEATHEROS_USER_TOOLS_GZIP_CODEC_H

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace FeatherOS::User::Tools
{

uint32_t Crc32(uint32_t crc, const void* data, size_t size);

// RFC 1951 deflate by LZ77 with hash chains and the fixed Huffman code, in an RFC 1952 member.
std::string GzipCompress(const std::string& input, const std::string& name, uint32_t mtime);

// All members of a gzip stream; false sets error. Stored, fixed and dynamic blocks.
bool GzipDecompress(const std::string& input, std::string* output, std::string* error);

// A raw deflate stream starting at offset; *used is the bytes it took.
bool Inflate(const unsigned char* data, size_t size, std::string* output, size_t* used,
             std::string* error);

bool IsGzip(const std::string& input);

} // namespace FeatherOS::User::Tools

#endif
