#include "user/desktop/session/removable.h"

#include "user/syscall_abi.h"

#include <stdio.h>
#include <string.h>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr uint32_t NoUser = 0xFFFFFFFFU;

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

} // namespace FeatherOS::Desktop::Session
