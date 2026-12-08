#include "directory_stream.h"

namespace FeatherOS::LibC
{

uint64_t NextDirectoryEntry(DirectoryStream& stream, const char* path, ReadEntriesCall read,
                            const User::DirectoryEntry** entry)
{
    *entry = nullptr;
    if (stream.next >= stream.count)
    {
        User::DirectoryRead request = {
            .cursor = stream.cursor,
            .entries = reinterpret_cast<uint64_t>(stream.entries),
            .capacity = DirectoryBatch,
        };
        const uint64_t result = read(path, &request);
        stream.next = 0;
        stream.count = 0;
        if (result == User::SyscallErrorNotFound)
        {
            return 0;
        }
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
        if (result == 0)
        {
            return 0;
        }
    }
    *entry = &stream.entries[stream.next++];
    return 0;
}

} // namespace FeatherOS::LibC
