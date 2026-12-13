#ifndef FEATHEROS_USER_DESKTOP_TRASH_SYSTEM_FILES_H
#define FEATHEROS_USER_DESKTOP_TRASH_SYSTEM_FILES_H

#include "user/desktop/trash/trash.h"

#include <functional>
#include <string>

namespace FeatherOS::Desktop::Trash
{

// `Files` over the C library, for the `trash` program and for the shell's look at the folder.
class SystemFiles final : public Files
{
public:
    Error Stat(const std::string& path, bool follow, NodeKind* kind) override;
    Error MakeDirectory(const std::string& path) override;
    Error CreateFile(const std::string& path, const std::string& contents) override;
    Error ReadFile(const std::string& path, size_t limit, std::string* contents) override;
    Error Rename(const std::string& from, const std::string& to) override;
    Error Replace(const std::string& from, const std::string& to);
    Error Link(const std::string& from, const std::string& to) override;
    Error Unlink(const std::string& path) override;
    Error RemoveDirectory(const std::string& path) override;
    Error ListDirectory(const std::string& path,
                        const std::function<bool(const std::string&)>& visit) override;
    Error IsMountPoint(const std::string& path, bool* mounted) override;
};

} // namespace FeatherOS::Desktop::Trash

#endif
