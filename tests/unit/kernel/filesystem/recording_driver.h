#ifndef FEATHEROS_TESTS_RECORDING_DRIVER_H
#define FEATHEROS_TESTS_RECORDING_DRIVER_H

#include "kernel/filesystem/filesystem.h"

#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

struct RecordedCall
{
    std::string call;
    // The path, or the first of two; empty for node calls.
    std::string path;
    // The second path of Rename and Link, the target of SymbolicLink.
    std::string other;

    bool operator==(const RecordedCall&) const = default;
};

// Forwards every call to inner and records it first, in order. Dead, LastError and the other
// polled queries are not recorded. It shares inner's volume lock, as drivers that share state
// must, so the VFS's lock rules hold for it.
class RecordingDriver final : public Filesystem::Driver
{
public:
    explicit RecordingDriver(Filesystem::Driver& inner);

    // Runs before each recorded call is forwarded, under the VFS's hold of the volume lock, so a
    // test can change the filesystem at a chosen call. Not under the recorder's own mutex.
    using Hook = std::function<void(const RecordedCall&)>;
    void SetHook(Hook hook);
    std::vector<RecordedCall> Calls() const;
    void Clear();

    // Answers instead of inner: the volume reads only, takes no links, or cannot be read at all.
    void SetReadOnly(bool value);
    void SetLinksSupported(bool value);
    // Claims hard links and records Link without forwarding it, for a volume that has none.
    void SetFakeHardLinks(bool value);
    void SetChainFails(bool value);

    Sync::VolumeMutex& VolumeLock() override;
    bool Open(const char* path, Filesystem::Node* node, uint64_t* size) override;
    bool Stat(const char* path, Filesystem::FileInfo* info) override;
    Filesystem::ChainEnd StatChain(const char* path, Filesystem::ChainCheck& check) override;
    bool StatNode(const Filesystem::Node& node, Filesystem::FileInfo* info) override;
    bool Read(const Filesystem::Node& node, uint64_t size, uint64_t offset, void* buffer,
              uint64_t length, uint64_t* bytes_read) override;
    void Close(const Filesystem::Node& node) override;
    bool Create(const char* path, const Filesystem::Creation& creation, Filesystem::Node* node,
                uint64_t* size) override;
    bool Write(Filesystem::Node* node, uint64_t* size, uint64_t offset, const void* buffer,
               uint64_t length, uint64_t* bytes_written, bool reserve) override;
    bool Truncate(Filesystem::Node* node, uint64_t* size, uint64_t new_size) override;
    bool Remove(const char* path) override;
    bool MakeDirectory(const char* path, const Filesystem::Creation& creation) override;
    bool RemoveDirectory(const char* path) override;
    bool Rename(const char* from, const char* to, bool reserve) override;
    bool IsDirectory(const char* path) override;
    bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry) override;
    bool IsReadOnly(const char* path) override;
    bool SupportsLinks(Filesystem::LinkKind kind) override;
    bool FindLink(const char* path, uint32_t* link_end) override;
    bool ReadLink(const char* path, char* buffer, uint32_t capacity, uint32_t* length) override;
    bool SymbolicLink(const char* path, const char* target,
                      const Filesystem::Creation& creation) override;
    bool Link(const char* from, const char* to, bool reserve) override;
    bool StoresAttributes() const override;
    bool IsSquashed() const override;
    void SetSquashed(bool value);
    bool SetAttributes(const char* path, const Filesystem::AttributeChange& change) override;
    bool ClearSetIdBits(const Filesystem::Node& node) override;
    bool Sync() override;
    bool Detach() override;
    bool SyncsInBackground() const override;
    bool Dead() const override;
    uint64_t LastError() override;

private:
    void Record(const char* call, const char* path = "", const char* other = "");

    Filesystem::Driver& inner;
    bool read_only = false;
    bool links_supported = true;
    bool fake_hard_links = false;
    bool fake_squashed = false;
    bool chain_fails = false;
    mutable std::mutex lock;
    std::vector<RecordedCall> calls;
    Hook hook;
};

} // namespace FeatherOS::Testing

#endif
