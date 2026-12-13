#include "directory_stream.h"

namespace FeatherOS::LibC
{

namespace
{

uint64_t ReadBatch(DirectoryStream& stream, const char* path, ReadEntriesCall read)
{
    User::DirectoryRead request = {
        .cursor = stream.cursor,
        .entries = reinterpret_cast<uint64_t>(stream.entries),
        .capacity = DirectoryBatch,
    };
    const uint64_t result = read(path, &request);
    stream.next = 0;
    stream.count = 0;
    if (User::IsSyscallError(result))
    {
        return result;
    }
    if (result > DirectoryBatch)
    {
        return User::SyscallErrorInputOutput;
    }
    stream.cursor = request.cursor;
    stream.count = static_cast<uint32_t>(result);
    return 0;
}

} // namespace

uint64_t OpenDirectoryStream(DirectoryStream& stream, const char* path, ReadEntriesCall read)
{
    stream = {};
    return ReadBatch(stream, path, read);
}

uint64_t NextDirectoryEntry(DirectoryStream& stream, const char* path, ReadEntriesCall read,
                            const User::DirectoryEntry** entry)
{
    *entry = nullptr;
    if (stream.next >= stream.count)
    {
        const uint64_t result = ReadBatch(stream, path, read);
        if (result == User::SyscallErrorNotFound)
        {
            return 0;
        }
        if (result != 0 || stream.count == 0)
        {
            return result;
        }
    }
    *entry = &stream.entries[stream.next++];
    return 0;
}

} // namespace FeatherOS::LibC
