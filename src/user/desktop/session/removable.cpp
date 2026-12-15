#include "user/desktop/session/removable.h"

#include "user/desktop/session/session_wire.h"
#include "user/syscall_abi.h"

#include <errno.h>

#include <stdio.h>
#include <string.h>
#include <utility>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr uint32_t NoUser = 0xFFFFFFFFU;
constexpr size_t MaxWords = 8;

size_t SplitWords(std::string_view line, std::string_view* words)
{
    size_t count = 0;
    size_t at = 0;
    while (at < line.size() && count < MaxWords)
    {
        while (at < line.size() && line[at] == ' ')
        {
            ++at;
        }
        size_t stop = at;
        while (stop < line.size() && line[stop] != ' ')
        {
            ++stop;
        }
        if (stop > at)
        {
            words[count++] = line.substr(at, stop - at);
        }
        at = stop;
    }
    return count;
}

template <typename Visit> void ForEachLine(std::string_view text, Visit visit)
{
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        visit(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    }
}

bool IsDiskKind(std::string_view word)
{
    return word == "virtio" || word == "usb" || word == "nvme" || word == "ahci";
}

bool PointTaken(std::string_view mounts, std::string_view target)
{
    bool found = false;
    ForEachLine(mounts,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    found =
                        found || (SplitWords(line, words) >= 2 && UnescapeWord(words[1]) == target);
                });
    return found;
}

// No `/`, control byte or leading `.`, so the name is one harmless path component.
bool ValidUtf8(std::string_view text)
{
    for (size_t at = 0; at < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[at]);
        const size_t length = lead < 0x80             ? 1
                              : (lead & 0xE0) == 0xC0 ? 2
                              : (lead & 0xF0) == 0xE0 ? 3
                              : (lead & 0xF8) == 0xF0 ? 4
                                                      : 0;
        if (length == 0 || at + length > text.size())
        {
            return false;
        }
        uint32_t code = length == 1 ? lead : lead & (0x7FU >> length);
        for (size_t index = 1; index < length; ++index)
        {
            const auto next = static_cast<unsigned char>(text[at + index]);
            if ((next & 0xC0) != 0x80)
            {
                return false;
            }
            code = (code << 6) | (next & 0x3FU);
        }
        constexpr uint32_t Smallest[] = {0, 0, 0x80, 0x800, 0x10000};
        if (code < Smallest[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
        {
            return false;
        }
        at += length;
    }
    return true;
}

bool PlainName(std::string_view name, size_t limit)
{
    if (name.empty() || name.size() > limit || name[0] == '.')
    {
        return false;
    }
    for (const char c : name)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '/' || byte < 0x20 || byte == 0x7F)
        {
            return false;
        }
    }
    return ValidUtf8(name);
}

constexpr unsigned MaxSuffix = 99;

// A real directory of uid 0, made if missing: nothing a user made or linked is mounted over.
int RootDirectory(RemovableHost& host, const char* path)
{
    PathFacts facts = host.Inspect(path);
    if (!facts.exists)
    {
        const int error = host.MakeDirectory(path);
        if (error != 0 && error != EEXIST)
        {
            return error;
        }
        facts = host.Inspect(path);
    }
    return facts.exists && facts.directory && facts.owner == 0 && (facts.mode & 022) == 0 ? 0
                                                                                          : EPERM;
}

// Eject unmounts every volume of the disk: only those `desktop` mounted, so it never takes one an
// administrator mounted elsewhere.
bool OnlyMediaMounts(std::string_view partitions, std::string_view mounts, std::string_view disk)
{
    bool inside = false;
    bool only = true;
    std::string_view volumes[64];
    size_t count = 0;
    ForEachLine(partitions,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    if (SplitWords(line, words) < 4)
                    {
                        return;
                    }
                    if (IsDiskKind(words[3]))
                    {
                        inside = words[0] == disk;
                    }
                    else if (inside && count < 64)
                    {
                        volumes[count++] = words[0];
                    }
                });
    ForEachLine(mounts,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    if (SplitWords(line, words) < 2)
                    {
                        return;
                    }
                    for (size_t index = 0; index < count; ++index)
                    {
                        if (words[0] == volumes[index] &&
                            !IsMediaMountPoint(UnescapeWord(words[1])))
                        {
                            only = false;
                        }
                    }
                });
    return only;
}

RemovableOutcome Outcome(RemovableResult result, int error = 0)
{
    return {result, error};
}

RemovableOutcome Finish(int error)
{
    return error == 0 ? Outcome(RemovableResult::Done) : Outcome(RemovableResult::Failed, error);
}

} // namespace

bool ValidDiskName(std::string_view name)
{
    if (name.empty() || name.size() > MaxDiskNameLength)
    {
        return false;
    }
    for (size_t index = 0; index < name.size(); ++index)
    {
        const char c = name[index];
        const bool letter = c >= 'a' && c <= 'z';
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !(digit && index != 0))
        {
            return false;
        }
    }
    return true;
}

MountVerdict JudgeMountRequest(const RemovablePeer& peer, uint32_t session_user)
{
    if (!peer.valid)
    {
        return MountVerdict::Refused;
    }
    if (peer.set_id)
    {
        return MountVerdict::Disconnect;
    }
    const bool user = peer.real_user == session_user && session_user != 0 && session_user != NoUser;
    const bool power = (peer.rights & User::RightPower) != 0;
    return user && power && !peer.view ? MountVerdict::Allowed : MountVerdict::Refused;
}

std::string MediaName(std::string_view label, std::string_view disk)
{
    return std::string(PlainName(label, MaxLabelLength) ? label : disk);
}

bool PlanMount(const RemovableVolume& volume, const RemovablePeer& peer, uint32_t session_user,
               std::string_view mounts, MountPlan* plan)
{
    if (JudgeMountRequest(peer, session_user) != MountVerdict::Allowed ||
        !ValidDiskName(volume.disk) || !ValidDiskName(volume.type))
    {
        return false;
    }
    *plan = MountPlan{};
    memcpy(plan->source, volume.disk.data(), volume.disk.size());
    memcpy(plan->type, volume.type.data(), volume.type.size());
    const std::string name = MediaName(volume.label, volume.disk);
    for (unsigned suffix = 1;; ++suffix)
    {
        if (suffix > MaxSuffix)
        {
            return false;
        }
        if (suffix == 1)
        {
            snprintf(plan->target, sizeof(plan->target), "%s/%s", MediaRoot, name.c_str());
        }
        else
        {
            snprintf(plan->target, sizeof(plan->target), "%s/%s-%u", MediaRoot, name.c_str(),
                     suffix);
        }
        if (!PointTaken(mounts, plan->target))
        {
            break;
        }
    }
    plan->flags = User::MountNoExecute | User::MountOwner;
    plan->owner = session_user;
    return true;
}

bool IsMediaMountPoint(std::string_view path)
{
    constexpr std::string_view Prefix = "/media/";
    return path.size() > Prefix.size() && path.substr(0, Prefix.size()) == Prefix &&
           PlainName(path.substr(Prefix.size()), MaxMediaNameLength);
}

std::string UnescapeWord(std::string_view word)
{
    std::string text;
    for (size_t at = 0; at < word.size(); ++at)
    {
        const auto octal = [&](size_t index, char top)
        { return index < word.size() && word[index] >= '0' && word[index] <= top; };
        if (word[at] == '\\' && octal(at + 1, '3') && octal(at + 2, '7') && octal(at + 3, '7'))
        {
            text += static_cast<char>(((word[at + 1] - '0') << 6) | ((word[at + 2] - '0') << 3) |
                                      (word[at + 3] - '0'));
            at += 3;
        }
        else
        {
            text += word[at];
        }
    }
    return text;
}

std::string MediaPointOf(std::string_view mounts, std::string_view source)
{
    std::string point;
    ForEachLine(mounts,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    if (point.empty() && SplitWords(line, words) >= 2 && words[0] == source)
                    {
                        std::string candidate = UnescapeWord(words[1]);
                        if (IsMediaMountPoint(candidate))
                        {
                            point = std::move(candidate);
                        }
                    }
                });
    return point;
}

RemovableListing FindRemovable(std::string_view partitions, std::string_view name, bool whole)
{
    RemovableListing listing;
    bool usable = false;
    std::string_view disk;
    ForEachLine(partitions,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    const size_t count = SplitWords(line, words);
                    if (count < 4 || listing.found)
                    {
                        return;
                    }
                    if (IsDiskKind(words[3]))
                    {
                        disk = words[0];
                        usable = count > 4 && words[4] == "removable";
                        for (size_t index = 4; index < count; ++index)
                        {
                            usable = usable && words[index] != "ejected";
                        }
                        listing.found = whole && usable && words[0] == name;
                        return;
                    }
                    // A partition line follows its disk's and starts with its name.
                    if (whole || !usable || words[0] != name ||
                        words[0].substr(0, disk.size()) != disk || !ValidDiskName(words[3]))
                    {
                        return;
                    }
                    listing.found = true;
                    memcpy(listing.type, words[3].data(), words[3].size());
                    if (count > 4)
                    {
                        listing.label = UnescapeWord(words[4]);
                    }
                });
    return listing;
}

RemovableOutcome ExecuteRemovable(uint32_t action, std::string_view disk, const RemovablePeer& peer,
                                  uint32_t session_user, RemovableHost& host)
{
    const MountVerdict verdict = JudgeMountRequest(peer, session_user);
    if (verdict != MountVerdict::Allowed)
    {
        return Outcome(verdict == MountVerdict::Disconnect ? RemovableResult::Disconnect
                                                           : RemovableResult::Refused);
    }
    if (!ValidDiskName(disk))
    {
        return Outcome(RemovableResult::Refused);
    }
    const bool eject = action == RemovableEject;
    const RemovableListing listing = FindRemovable(host.Partitions(), disk, eject);
    if (!listing.found)
    {
        return Outcome(RemovableResult::Refused);
    }
    if (eject)
    {
        if (!OnlyMediaMounts(host.Partitions(), host.Mounts(), disk))
        {
            return Outcome(RemovableResult::Refused);
        }
        char name[MaxDiskNameLength + 1] = {};
        memcpy(name, disk.data(), disk.size());
        return Finish(host.Eject(name));
    }
    const std::string mounts = host.Mounts();
    const std::string point = MediaPointOf(mounts, disk);
    if (action == RemovableUnmount)
    {
        if (point.empty())
        {
            return Outcome(RemovableResult::Refused);
        }
        const int error = host.Unmount(point.c_str());
        if (error == 0)
        {
            host.RemoveDirectory(point.c_str());
        }
        return Finish(error);
    }
    if (action != RemovableMount)
    {
        return Outcome(RemovableResult::Refused);
    }
    if (!point.empty())
    {
        return Finish(EBUSY);
    }
    MountPlan plan;
    if (!PlanMount({disk, listing.type, listing.label}, peer, session_user, mounts, &plan))
    {
        return Outcome(RemovableResult::Refused);
    }
    int error = RootDirectory(host, MediaRoot);
    if (error == 0)
    {
        error = RootDirectory(host, plan.target);
    }
    return Finish(error != 0 ? error : host.Mount(plan));
}

} // namespace FeatherOS::Desktop::Session
