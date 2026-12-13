#include "user/desktop/session/removable.h"

#include "user/desktop/session/session_wire.h"
#include "user/syscall_abi.h"

#include <errno.h>

#include <stdio.h>
#include <string.h>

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

// Whether /proc/mounts has `target` mounted, and from which source.
bool MountedAt(std::string_view mounts, std::string_view target, std::string_view* source)
{
    bool found = false;
    ForEachLine(mounts,
                [&](std::string_view line)
                {
                    std::string_view words[MaxWords];
                    if (SplitWords(line, words) >= 2 && words[1] == target)
                    {
                        found = true;
                        *source = words[0];
                    }
                });
    return found;
}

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
                            (words[1].substr(0, 7) != "/media/" || words[1].substr(7) != words[0]))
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

bool PlanMount(const RemovableVolume& volume, const RemovablePeer& peer, uint32_t session_user,
               MountPlan* plan)
{
    if (JudgeMountRequest(peer, session_user) != MountVerdict::Allowed ||
        !ValidDiskName(volume.disk) || !ValidDiskName(volume.type))
    {
        return false;
    }
    *plan = MountPlan{};
    memcpy(plan->source, volume.disk.data(), volume.disk.size());
    memcpy(plan->type, volume.type.data(), volume.type.size());
    snprintf(plan->target, sizeof(plan->target), "%s/%.*s", MediaRoot,
             static_cast<int>(volume.disk.size()), volume.disk.data());
    plan->flags = User::MountNoExecute | User::MountOwner;
    plan->owner = session_user;
    return true;
}

bool IsMediaMountPoint(std::string_view path)
{
    constexpr std::string_view Prefix = "/media/";
    return path.size() > Prefix.size() && path.substr(0, Prefix.size()) == Prefix &&
           ValidDiskName(path.substr(Prefix.size()));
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
    MountPlan plan;
    if (!PlanMount({disk, listing.type, {}}, peer, session_user, &plan))
    {
        return Outcome(RemovableResult::Refused);
    }
    const std::string mounts = host.Mounts();
    std::string_view source;
    const bool mounted = MountedAt(mounts, plan.target, &source);
    if (action == RemovableUnmount)
    {
        if (!mounted || source != disk)
        {
            return Outcome(RemovableResult::Refused);
        }
        const int error = host.Unmount(plan.target);
        if (error == 0)
        {
            host.RemoveDirectory(plan.target);
        }
        return Finish(error);
    }
    if (action != RemovableMount)
    {
        return Outcome(RemovableResult::Refused);
    }
    if (mounted)
    {
        return Finish(EBUSY);
    }
    int error = RootDirectory(host, MediaRoot);
    if (error == 0)
    {
        error = RootDirectory(host, plan.target);
    }
    return Finish(error != 0 ? error : host.Mount(plan));
}

} // namespace FeatherOS::Desktop::Session
