#include "user/apps/files/properties.h"

#include "user/apps/files/format.h"

namespace FeatherOS::FilesApp
{

namespace
{

constexpr uint32_t SetUser = 04000;
constexpr uint32_t SetGroup = 02000;
constexpr uint32_t Sticky = 01000;

char Execute(uint32_t mode, uint32_t execute_bit, uint32_t special, char lower, char upper)
{
    const bool run = (mode & execute_bit) != 0;
    if ((mode & special) != 0)
    {
        return run ? lower : upper;
    }
    return run ? 'x' : '-';
}

} // namespace

std::string ModeLetters(uint32_t mode)
{
    std::string letters(SwitchCount, '-');
    letters[0] = (mode & 0400) != 0 ? 'r' : '-';
    letters[1] = (mode & 0200) != 0 ? 'w' : '-';
    letters[2] = Execute(mode, 0100, SetUser, 's', 'S');
    letters[3] = (mode & 0040) != 0 ? 'r' : '-';
    letters[4] = (mode & 0020) != 0 ? 'w' : '-';
    letters[5] = Execute(mode, 0010, SetGroup, 's', 'S');
    letters[6] = (mode & 0004) != 0 ? 'r' : '-';
    letters[7] = (mode & 0002) != 0 ? 'w' : '-';
    letters[8] = Execute(mode, 0001, Sticky, 't', 'T');
    return letters;
}

std::string ModeOctal(uint32_t mode)
{
    std::string digits(4, '0');
    for (size_t index = 0; index < 4; ++index)
    {
        digits[3 - index] = static_cast<char>('0' + ((mode >> (3 * index)) & 7));
    }
    return digits;
}

bool SwitchOn(uint32_t mode, size_t index)
{
    return index < SwitchCount && (mode & (0400u >> index)) != 0;
}

const char* SwitchLabel(size_t index)
{
    static const char* const Labels[SwitchCount] = {
        "Owner read",    "Owner write", "Owner execute", "Group read",    "Group write",
        "Group execute", "Others read", "Others write",  "Others execute"};
    return index < SwitchCount ? Labels[index] : "";
}

uint32_t ModeWithSwitches(uint32_t mode, const bool (&on)[SwitchCount])
{
    uint32_t result = mode & 07777 & ~PermissionBits;
    for (size_t index = 0; index < SwitchCount; ++index)
    {
        if (on[index])
        {
            result |= 0400u >> index;
        }
    }
    return result;
}

const char* KindName(Desktop::Trash::NodeKind kind)
{
    switch (kind)
    {
    case Desktop::Trash::NodeKind::File:
        return "File";
    case Desktop::Trash::NodeKind::Directory:
        return "Folder";
    case Desktop::Trash::NodeKind::Link:
        return "Link";
    case Desktop::Trash::NodeKind::Other:
        break;
    }
    return "Special file";
}

bool MayChangeMode(uint32_t user, const FileInfo& info, bool read_only_volume, bool in_trash)
{
    if (read_only_volume || in_trash)
    {
        return false;
    }
    if (info.kind != Desktop::Trash::NodeKind::File &&
        info.kind != Desktop::Trash::NodeKind::Directory)
    {
        return false;
    }
    return user == 0 || user == info.owner;
}

std::vector<InfoRow> InfoRows(const FileInfo& info, const std::string& shown_name,
                              const std::string& owner, const std::string& group)
{
    std::vector<InfoRow> rows;
    rows.push_back({"Name", shown_name});
    rows.push_back({"Kind", KindName(info.kind)});
    rows.push_back(
        {"Size", info.kind == Desktop::Trash::NodeKind::Directory ? "-" : FormatSize(info.size)});
    rows.push_back({"Changed", FormatDate(info.changed)});
    rows.push_back({"Owner", owner});
    rows.push_back({"Group", group});
    rows.push_back({"Mode", ModeLetters(info.mode) + " (" + ModeOctal(info.mode) + ")"});
    return rows;
}

} // namespace FeatherOS::FilesApp
