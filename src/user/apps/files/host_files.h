#ifndef FEATHEROS_USER_APPS_FILES_HOST_FILES_H
#define FEATHEROS_USER_APPS_FILES_HOST_FILES_H

#include "user/apps/files/file_info.h"
#include "user/desktop/trash/system_files.h"

#include <dirent.h>

#include <vector>

namespace FeatherOS::FilesApp
{

// The operations' and the model's files over the C library: the target's, and the host's in tests,
// where a temporary folder is real.
class HostFiles : public OperationFiles, public DirectorySource
{
public:
    HostFiles() = default;
    ~HostFiles() override;
    HostFiles(const HostFiles&) = delete;
    HostFiles& operator=(const HostFiles&) = delete;

    Desktop::Trash::Error Stat(const std::string& path, bool follow,
                               Desktop::Trash::NodeKind* kind) override;
    Desktop::Trash::Error MakeDirectory(const std::string& path) override;
    Desktop::Trash::Error CreateFile(const std::string& path, const std::string& contents) override;
    Desktop::Trash::Error ReadFile(const std::string& path, size_t limit,
                                   std::string* contents) override;
    Desktop::Trash::Error Rename(const std::string& from, const std::string& to) override;
    Desktop::Trash::Error Link(const std::string& from, const std::string& to) override;
    Desktop::Trash::Error Unlink(const std::string& path) override;
    Desktop::Trash::Error RemoveDirectory(const std::string& path) override;
    Desktop::Trash::Error
    ListDirectory(const std::string& path,
                  const std::function<bool(const std::string&)>& visit) override;
    Desktop::Trash::Error IsMountPoint(const std::string& path, bool* mounted) override;
    Desktop::Trash::Error Lstat(const std::string& path, FileInfo* info) override;
    Desktop::Trash::Error Resolve(const std::string& path, std::string* real) override;

    Desktop::Trash::Error Open(const std::string& path, int64_t* handle) override;
    Desktop::Trash::Error ReadNames(int64_t handle, size_t max,
                                    std::vector<std::string>* names) override;
    void Close(int64_t handle) override;

private:
    Desktop::Trash::SystemFiles m_system;
    std::vector<DIR*> m_open;
};

} // namespace FeatherOS::FilesApp

#endif
