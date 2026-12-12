#ifndef FEATHEROS_USER_APPS_FILES_PROPERTIES_H
#define FEATHEROS_USER_APPS_FILES_PROPERTIES_H

#include "user/apps/files/file_info.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr uint32_t PermissionBits = 0777;
constexpr size_t SwitchCount = 9;

// Nine letters of the permission bits; the set-id and sticky bits show as s, S, t and T.
std::string ModeLetters(uint32_t mode);
// Four octal digits of the low twelve bits.
std::string ModeOctal(uint32_t mode);

// Switch 0 is owner read, 1 owner write, 2 owner execute, 3 to 5 the group's, 6 to 8 the others';
// a switch is the permission bit of the same position, counted from the highest.
bool SwitchOn(uint32_t mode, size_t index);
const char* SwitchLabel(size_t index);
// The mode with the nine permission bits taken from on[], the set-id and sticky bits as they were.
uint32_t ModeWithSwitches(uint32_t mode, const bool (&on)[SwitchCount]);

const char* KindName(Desktop::Trash::NodeKind kind);

// Only the owner or the administrator changes a mode, and only of a file or folder: `chmod` on a
// link would change its target.
bool MayChangeMode(uint32_t user, const FileInfo& info, bool read_only_volume, bool in_trash);

struct InfoRow
{
    std::string label;
    std::string value;
};

// shown_name, owner and group are already text for the window.
std::vector<InfoRow> InfoRows(const FileInfo& info, const std::string& shown_name,
                              const std::string& owner, const std::string& group);

} // namespace FeatherOS::FilesApp

#endif
