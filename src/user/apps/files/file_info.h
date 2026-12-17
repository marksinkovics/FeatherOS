#ifndef FEATHEROS_USER_APPS_FILES_FILE_INFO_H
#define FEATHEROS_USER_APPS_FILES_FILE_INFO_H

#include "user/desktop/trash/trash.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

// What `lstat` says of a name: the link itself, never its target.
struct FileInfo
{
    Desktop::Trash::NodeKind kind = Desktop::Trash::NodeKind::File;
    uint64_t node = 0;
    uint64_t volume = 0;
    uint64_t size = 0;
    int64_t changed = 0;
    int64_t modified = 0;
    uint32_t mode = 0;
    uint32_t owner = 0;
    uint32_t group = 0;
};

// The model's view of the file system, one call each, so that a test can fail every one.
class DirectorySource
{
public:
    virtual ~DirectorySource() = default;

    virtual Desktop::Trash::Error Open(const std::string& path, int64_t* handle) = 0;
    // Appends at most max names, never "." or ".."; none appended is the end.
    virtual Desktop::Trash::Error ReadNames(int64_t handle, size_t max,
                                            std::vector<std::string>* names) = 0;
    virtual void Close(int64_t handle) = 0;
    virtual Desktop::Trash::Error Lstat(const std::string& path, FileInfo* info) = 0;
    // The path with every link on the way followed, the last one too (realpath): a folder is
    // checked, listed and changed only by this name, so a link cannot lead into a place that is
    // refused.
    virtual Desktop::Trash::Error Resolve(const std::string& path, std::string* real) = 0;
};

enum class VolumeKind : uint8_t
{
    Ext,
    Fat16,
    Fat32,
    ExFat,
    Temporary,
    Other,
};

struct VolumeInfo
{
    uint64_t free_bytes = 0;
    uint32_t block_bytes = 4096;
    bool read_only = false;
    VolumeKind kind = VolumeKind::Other;
};

// What the operations need: the trash library's calls and the identity of a name.
class OperationFiles : public Desktop::Trash::Files
{
public:
    virtual Desktop::Trash::Error Lstat(const std::string& path, FileInfo* info) = 0;
    virtual Desktop::Trash::Error Resolve(const std::string& path, std::string* real) = 0;

    // Every handle is the implementation's; 0 is never a handle.
    virtual Desktop::Trash::Error OpenRead(const std::string& path, int64_t* handle,
                                           FileInfo* opened) = 0;
    // Exists for any name taken, a dangling link too; never opens what is there.
    virtual Desktop::Trash::Error CreateExclusive(const std::string& path, uint32_t mode,
                                                  int64_t* handle, FileInfo* created) = 0;
    // *got 0 is the end.
    virtual Desktop::Trash::Error ReadChunk(int64_t handle, char* buffer, size_t capacity,
                                            size_t* got) = 0;
    // All of size or an error.
    virtual Desktop::Trash::Error WriteChunk(int64_t handle, const char* data, size_t size) = 0;
    // The close's own error counts: a failed close is a failed write.
    virtual Desktop::Trash::Error CloseFile(int64_t handle) = 0;
    virtual Desktop::Trash::Error ReadLink(const std::string& path, std::string* target) = 0;
    // Exists for a name taken.
    virtual Desktop::Trash::Error MakeLink(const std::string& target, const std::string& path) = 0;
    virtual Desktop::Trash::Error SetMode(const std::string& path, uint32_t mode) = 0;
    virtual Desktop::Trash::Error Volume(const std::string& path, VolumeInfo* info) = 0;
    virtual void Sync() = 0;
    // rename(2): a file or link at `to` is replaced in the one call. The only call here that can
    // destroy data by name.
    virtual Desktop::Trash::Error Replace(const std::string& from, const std::string& to) = 0;
};

} // namespace FeatherOS::FilesApp

#endif
