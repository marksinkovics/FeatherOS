#ifndef FEATHEROS_USER_DESKTOP_SESSION_DIRECTORY_SOURCE_H
#define FEATHEROS_USER_DESKTOP_SESSION_DIRECTORY_SOURCE_H

#include "user/desktop/session/registry.h"

#include <string>

namespace FeatherOS::Desktop::Session
{

// The registry's files in a folder of the system: `desktop` and `shell` each read it for
// themselves (design 1.1).
class DirectorySource final : public FileSource
{
public:
    explicit DirectorySource(std::string directory);

    bool List(std::vector<std::string>* names, size_t limit) override;
    bool Read(const std::string& name, std::string* bytes, size_t limit) override;

private:
    std::string m_directory;
};

} // namespace FeatherOS::Desktop::Session

#endif
