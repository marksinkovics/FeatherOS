#include "recording_driver.h"

#include <utility>

namespace FeatherOS::Testing
{

using namespace Filesystem;

RecordingDriver::RecordingDriver(Driver& inner) : Driver(inner.Attributes()), inner(inner) {}

void RecordingDriver::SetHook(Hook next)
{
    const std::lock_guard guard(lock);
    hook = std::move(next);
}

std::vector<RecordedCall> RecordingDriver::Calls() const
{
    const std::lock_guard guard(lock);
    return calls;
}

void RecordingDriver::Clear()
{
    const std::lock_guard guard(lock);
    calls.clear();
}

void RecordingDriver::Record(const char* call, const char* path, const char* other)
{
    RecordedCall entry{call, path, other};
    Hook copy;
    {
        const std::lock_guard guard(lock);
        calls.push_back(entry);
        copy = hook;
    }
    if (copy)
    {
        copy(entry);
    }
}

Sync::VolumeMutex& RecordingDriver::VolumeLock()
{
    return inner.VolumeLock();
}

bool RecordingDriver::Open(const char* path, Node* node, uint64_t* size)
{
    Record("Open", path);
    return inner.Open(path, node, size);
}

bool RecordingDriver::Stat(const char* path, FileInfo* info)
{
    Record("Stat", path);
    return inner.Stat(path, info);
}

ChainEnd RecordingDriver::StatChain(const char* path, ChainCheck& check)
{
    Record("StatChain", path);
    return chain_fails ? ChainEnd::Failed : inner.StatChain(path, check);
}

bool RecordingDriver::StatNode(const Node& node, FileInfo* info)
{
    Record("StatNode");
    return inner.StatNode(node, info);
}

bool RecordingDriver::Read(const Node& node, uint64_t size, uint64_t offset, void* buffer,
                           uint64_t length, uint64_t* bytes_read)
{
    Record("Read");
    return inner.Read(node, size, offset, buffer, length, bytes_read);
}

void RecordingDriver::Close(const Node& node)
{
    Record("Close");
    inner.Close(node);
}

bool RecordingDriver::Create(const char* path, const Creation& creation, Node* node,
                             uint64_t* size)
{
    Record("Create", path);
    return inner.Create(path, creation, node, size);
}

bool RecordingDriver::Write(Node* node, uint64_t* size, uint64_t offset, const void* buffer,
                            uint64_t length, uint64_t* bytes_written, bool reserve)
{
    Record("Write");
    return inner.Write(node, size, offset, buffer, length, bytes_written, reserve);
}

bool RecordingDriver::Truncate(Node* node, uint64_t* size, uint64_t new_size)
{
    Record("Truncate");
    return inner.Truncate(node, size, new_size);
}

bool RecordingDriver::Remove(const char* path)
{
    Record("Remove", path);
    return inner.Remove(path);
}

bool RecordingDriver::MakeDirectory(const char* path, const Creation& creation)
{
    Record("MakeDirectory", path);
    return inner.MakeDirectory(path, creation);
}

bool RecordingDriver::RemoveDirectory(const char* path)
{
    Record("RemoveDirectory", path);
    return inner.RemoveDirectory(path);
}

bool RecordingDriver::Rename(const char* from, const char* to, bool reserve)
{
    Record("Rename", from, to);
    return inner.Rename(from, to, reserve);
}

bool RecordingDriver::IsDirectory(const char* path)
{
    Record("IsDirectory", path);
    return inner.IsDirectory(path);
}

bool RecordingDriver::ReadDirectory(const char* path, uint32_t index, DirectoryEntry* entry)
{
    Record("ReadDirectory", path);
    return inner.ReadDirectory(path, index, entry);
}

bool RecordingDriver::IsReadOnly(const char* path)
{
    Record("IsReadOnly", path);
    return read_only || inner.IsReadOnly(path);
}

bool RecordingDriver::SupportsLinks(LinkKind kind)
{
    Record("SupportsLinks");
    if (fake_hard_links && kind == LinkKind::Hard)
    {
        return links_supported;
    }
    return links_supported && inner.SupportsLinks(kind);
}

bool RecordingDriver::FindLink(const char* path, uint32_t* link_end)
{
    Record("FindLink", path);
    return inner.FindLink(path, link_end);
}

bool RecordingDriver::ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length)
{
    Record("ReadLink", path);
    return inner.ReadLink(path, buffer, capacity, length);
}

bool RecordingDriver::SymbolicLink(const char* path, const char* target, const Creation& creation)
{
    Record("SymbolicLink", path, target);
    return inner.SymbolicLink(path, target, creation);
}

bool RecordingDriver::Link(const char* from, const char* to, bool reserve)
{
    Record("Link", from, to);
    if (fake_hard_links)
    {
        return true;
    }
    return inner.Link(from, to, reserve);
}

bool RecordingDriver::StoresAttributes() const
{
    return inner.StoresAttributes();
}

bool RecordingDriver::IsSquashed() const
{
    return fake_squashed || inner.IsSquashed();
}

void RecordingDriver::SetSquashed(bool value)
{
    fake_squashed = value;
}

bool RecordingDriver::SetAttributes(const char* path, const AttributeChange& change)
{
    Record("SetAttributes", path);
    return inner.SetAttributes(path, change);
}

bool RecordingDriver::ClearSetIdBits(const Node& node)
{
    Record("ClearSetIdBits");
    return inner.ClearSetIdBits(node);
}

bool RecordingDriver::Sync()
{
    Record("Sync");
    return inner.Sync();
}

bool RecordingDriver::Detach()
{
    Record("Detach");
    return inner.Detach();
}

bool RecordingDriver::SyncsInBackground() const
{
    return inner.SyncsInBackground();
}

void RecordingDriver::SetReadOnly(bool value)
{
    read_only = value;
}

void RecordingDriver::SetLinksSupported(bool value)
{
    links_supported = value;
}

void RecordingDriver::SetFakeHardLinks(bool value)
{
    fake_hard_links = value;
}

void RecordingDriver::SetChainFails(bool value)
{
    chain_fails = value;
}

bool RecordingDriver::Dead() const
{
    return inner.Dead();
}

uint64_t RecordingDriver::LastError()
{
    return inner.LastError();
}

} // namespace FeatherOS::Testing
