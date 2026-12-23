#include "filesystem.h"

#include "kernel/memory/heap.h"

namespace FeatherOS::Filesystem
{

Sync::VolumeMutex& Driver::VolumeLock()
{
    return own_lock;
}

bool Driver::Open(const char* /*path*/, Node* /*node*/, uint64_t* /*size*/)
{
    return false;
}

bool Driver::Stat(const char* /*path*/, FileInfo* /*info*/)
{
    return false;
}

namespace
{

struct PrefixText
{
    char text[User::MaximumPathLength];
};

Security::ChainNode ToChainNode(const FileInfo& info)
{
    return {info.mode, info.owner, info.group};
}

uint32_t SkipSeparators(const char* path, uint32_t position)
{
    while (path[position] == '/')
    {
        ++position;
    }
    return position;
}

} // namespace

ChainEnd Driver::StatChain(const char* path, ChainCheck& check)
{
    const Memory::HeapObject<PrefixText> prefix;
    if (!prefix || path == nullptr)
    {
        return ChainEnd::Failed;
    }
    FileInfo info{};
    if (!Stat("", &info))
    {
        return ChainEnd::Failed;
    }
    uint32_t position = SkipSeparators(path, 0);
    bool more = path[position] != '\0';
    if (!check.Node(ToChainNode(info), !more))
    {
        return ChainEnd::Stopped;
    }
    uint32_t length = 0;
    while (more)
    {
        if ((info.mode & User::ModeTypeMask) != User::ModeDirectory)
        {
            return ChainEnd::NotDirectory;
        }
        uint32_t end = position;
        while (path[end] != '\0' && path[end] != '/')
        {
            ++end;
        }
        const uint32_t separator = length == 0 ? 0 : 1;
        if (length + separator + (end - position) >= sizeof(prefix->text))
        {
            return ChainEnd::Failed;
        }
        if (separator != 0)
        {
            prefix->text[length++] = '/';
        }
        for (; position < end; ++position)
        {
            prefix->text[length++] = path[position];
        }
        prefix->text[length] = '\0';
        position = SkipSeparators(path, end);
        more = path[position] != '\0';
        if (!Stat(prefix->text, &info))
        {
            if (Dead())
            {
                return ChainEnd::Failed;
            }
            return more ? ChainEnd::NotDirectory : ChainEnd::Missing;
        }
        if (!check.Node(ToChainNode(info), !more))
        {
            return ChainEnd::Stopped;
        }
    }
    return ChainEnd::Whole;
}

bool Driver::StatNode(const Node& /*node*/, FileInfo* /*info*/)
{
    return false;
}

bool Driver::Read(const Node& /*node*/, uint64_t /*size*/, uint64_t /*offset*/, void* /*buffer*/,
                  uint64_t /*length*/, uint64_t* /*bytes_read*/)
{
    return false;
}

void Driver::Close(const Node& /*node*/) {}

bool Driver::Create(const char* /*path*/, const Creation& /*creation*/, Node* /*node*/,
                    uint64_t* /*size*/)
{
    return false;
}

bool Driver::Write(Node* /*node*/, uint64_t* /*size*/, uint64_t /*offset*/, const void* /*buffer*/,
                   uint64_t /*length*/, uint64_t* /*bytes_written*/, bool /*reserve*/)
{
    return false;
}

bool Driver::Truncate(Node* /*node*/, uint64_t* /*size*/, uint64_t /*new_size*/)
{
    return false;
}

bool Driver::Remove(const char* /*path*/)
{
    return false;
}

bool Driver::MakeDirectory(const char* /*path*/, const Creation& /*creation*/)
{
    return false;
}

bool Driver::RemoveDirectory(const char* /*path*/)
{
    return false;
}

bool Driver::Rename(const char* /*from*/, const char* /*to*/, bool /*reserve*/)
{
    return false;
}

bool Driver::IsDirectory(const char* /*path*/)
{
    return false;
}

bool Driver::ReadDirectory(const char* /*path*/, uint32_t /*index*/, DirectoryEntry* /*entry*/)
{
    return false;
}

uint64_t Driver::ReadDirectoryFrom(const char* path, uint64_t* cursor, DirectoryEntry* entries,
                                   uint32_t capacity, uint32_t* count)
{
    *count = 0;
    if (!IsDirectory(path))
    {
        return User::SyscallErrorNotDirectory;
    }
    uint64_t index = *cursor;
    for (; *count < capacity && index <= UINT32_MAX; ++index, ++*count)
    {
        entries[*count] = {};
        if (!ReadDirectory(path, static_cast<uint32_t>(index), &entries[*count]))
        {
            break;
        }
    }
    *cursor = index;
    return 0;
}

bool Driver::IsRequestFile(const char* /*path*/)
{
    return false;
}

bool Driver::IsRequestNode(const Node& /*node*/)
{
    return false;
}

bool Driver::IsReadOnly(const char* /*path*/)
{
    return properties.read_only;
}

bool Driver::SupportsLinks(LinkKind /*kind*/)
{
    return false;
}

bool Driver::FindLink(const char* /*path*/, uint32_t* /*link_end*/)
{
    return false;
}

bool Driver::ReadLink(const char* /*path*/, char* /*buffer*/, uint32_t /*capacity*/,
                      uint32_t* /*length*/)
{
    return false;
}

bool Driver::SymbolicLink(const char* /*path*/, const char* /*target*/,
                          const Creation& /*creation*/)
{
    return false;
}

bool Driver::Link(const char* /*from*/, const char* /*to*/, bool /*reserve*/)
{
    return false;
}

bool Driver::StoresAttributes() const
{
    return false;
}

bool Driver::IsSquashed() const
{
    return false;
}

bool Driver::CarriesSetId() const
{
    return false;
}

bool Driver::SquashTo(uint32_t /*owner*/)
{
    return false;
}

void Driver::Unsquash() {}

bool Driver::SetAttributes(const char* /*path*/, const AttributeChange& /*change*/)
{
    return false;
}

bool Driver::SetNodeAttributes(const Node& /*node*/, const AttributeChange& /*change*/)
{
    return false;
}

bool Driver::ClearSetIdBits(const Node& /*node*/)
{
    return true;
}

bool Driver::Counts(VolumeCounts* /*counts*/)
{
    return false;
}

bool Driver::Sync()
{
    return true;
}

bool Driver::Detach()
{
    return Sync();
}

bool Driver::SyncsInBackground() const
{
    return false;
}

bool Driver::Dead() const
{
    return false;
}

uint64_t Driver::LastError()
{
    return User::SyscallErrorFailed;
}

bool Driver::OpenForMount(MountMode /*mode*/, bool* writable)
{
    *writable = true;
    return true;
}

bool Driver::ReopenForRemount(MountMode /*mode*/, bool* writable)
{
    *writable = true;
    return true;
}

bool Driver::RefusesWrites() const
{
    return false;
}

bool Driver::RemountReplays()
{
    return false;
}

void Driver::RefreshMode()
{
    if (RefusesWrites())
    {
        mounted_read_only.store(true, std::memory_order_relaxed);
    }
}

void Driver::ForceReadOnly()
{
    mounted_read_only.store(true, std::memory_order_relaxed);
}

bool Driver::Remount(MountMode mode)
{
    bool writable = false;
    if (!ReopenForRemount(mode, &writable))
    {
        RefreshMode();
        return false;
    }
    mounted_read_only.store(mode == MountMode::ReadOnly || !writable, std::memory_order_relaxed);
    return mode == MountMode::ReadOnly || writable;
}

bool Driver::PrepareMount(MountMode mode)
{
    if (properties.read_only)
    {
        mounted_read_only.store(true, std::memory_order_relaxed);
        return true;
    }
    bool writable = false;
    if (!OpenForMount(mode, &writable))
    {
        return false;
    }
    mounted_read_only.store(mode == MountMode::ReadOnly || !writable, std::memory_order_relaxed);
    return true;
}

uint64_t ReadDirectoryChecked(Driver& driver, const char* path, uint64_t* cursor,
                              DirectoryEntry* entries, uint32_t capacity, uint32_t* count)
{
    uint64_t next = *cursor;
    uint32_t got = 0;
    const uint64_t error = driver.ReadDirectoryFrom(path, &next, entries, capacity, &got);
    *count = 0;
    if (error != 0)
    {
        return error;
    }
    if (got > capacity || next >= DirectoryCursorLimit)
    {
        return User::SyscallErrorInputOutput;
    }
    *cursor = next;
    *count = got;
    return 0;
}

} // namespace FeatherOS::Filesystem
