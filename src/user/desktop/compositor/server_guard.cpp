#include "user/desktop/compositor/server.h"

#include "user/desktop/compositor/seat.h"

#include <algorithm>

// The portal's Full Disk Access dialog (docs/design/folder-grants.md D8). Only the person at a
// device may answer it: injected input and accessibility actions never reach it, and nothing
// reaches it while another surface is drawn over it or right after it showed.

namespace FeatherOS::Desktop
{

using Wire::ErrorCode;

namespace
{

// A popup of a popup of the dialog is still the dialog's.
constexpr int MaxGuardDepth = 8;

} // namespace

Server::Fault Server::OnSetGuarded(Surf* surf)
{
    if (surf->role != Wire::RoleWindow)
    {
        return Failure(ErrorCode::BadMessage, "only a window is guarded");
    }
    if (!surf->guarded)
    {
        surf->guarded = true;
        m_guarded.push_back(surf->id);
    }
    surf->guard_until = m_now + GuardedInputDelayMs;
    return Fault();
}

Server::Surf* Server::GuardOf(SurfaceId surface) const
{
    Surf* surf = FindById(surface);
    for (int depth = 0; surf != nullptr && depth < MaxGuardDepth; ++depth)
    {
        if (surf->guarded)
        {
            return surf;
        }
        surf = surf->parent != 0 ? FindById(surf->parent) : nullptr;
    }
    return nullptr;
}

bool Server::IsGuarded(SurfaceId surface) const
{
    return GuardOf(surface) != nullptr;
}

bool Server::GuardOverlapped(const Surf* guard) const
{
    if (!guard->mapped || guard->node == 0)
    {
        return true;
    }
    // The portal's own surfaces (the dialog's popups) do not count.
    std::vector<NodeId> mine;
    for (const auto& own : guard->client->surfaces)
    {
        if (own->node != 0)
        {
            mine.push_back(own->node);
        }
    }
    return m_scene->Overlapped(guard->node, mine);
}

void Server::UpdateGuards()
{
    for (size_t index = 0; index < m_guarded.size();)
    {
        Surf* guard = FindById(m_guarded[index]);
        if (guard == nullptr || !guard->guarded)
        {
            m_guarded.erase(m_guarded.begin() + static_cast<ptrdiff_t>(index));
            continue;
        }
        ++index;
        if (!guard->mapped)
        {
            continue;
        }
        if (GuardOverlapped(guard))
        {
            guard->guard_until = GuardWaiting;
        }
        else if (guard->guard_until == GuardWaiting)
        {
            guard->guard_until = m_now + GuardedInputDelayMs;
        }
    }
}

bool Server::GuardBlocks(Surf* surf, bool injected)
{
    Surf* guard = GuardOf(surf->id);
    if (guard == nullptr)
    {
        return false;
    }
    if (injected)
    {
        m_injection_guarded = true;
        return true;
    }
    if (GuardOverlapped(guard))
    {
        guard->guard_until = GuardWaiting;
        return true;
    }
    if (guard->guard_until == GuardWaiting)
    {
        guard->guard_until = m_now + GuardedInputDelayMs;
    }
    return m_now < guard->guard_until;
}

bool Server::GuardTakesInput(SurfaceId surface)
{
    Surf* surf = FindById(surface);
    return surf != nullptr && !GuardBlocks(surf, false);
}

bool Server::InjectedKey(uint32_t code) const
{
#if FEATHEROS_TEST_BUILD
    return m_injecting_now || (code != 0 && m_injector.HoldsKey(static_cast<uint16_t>(code)));
#else
    (void)code;
    return false;
#endif
}

bool Server::GuardedAt(int32_t x, int32_t y) const
{
    if (m_guarded.empty())
    {
        return false;
    }
    if (GuardOf(SurfaceAt(x, y)) != nullptr)
    {
        return true;
    }
    return m_observer != nullptr && GuardOf(m_observer->WindowAt(x, y)) != nullptr;
}

bool Server::InjectionReachesGuard(const Seat& seat) const
{
#if FEATHEROS_TEST_BUILD
    if (m_guarded.empty())
    {
        return false;
    }
    Wire::InjectKey key = {};
    Wire::InjectPointer pointer = {};
    if (m_injector.Next(&key, &pointer))
    {
        return GuardOf(seat.Focus()) != nullptr;
    }
    // A press, a release or a turn of the wheel where the pointer is now counts as well as
    // anything where it goes.
    const bool acts = pointer.buttons != m_injector.Buttons() || pointer.wheel_vertical != 0 ||
                      pointer.wheel_horizontal != 0;
    return GuardedAt(pointer.x, pointer.y) || (acts && GuardedAt(seat.X(), seat.Y())) ||
           (seat.ButtonsDown() != 0 && GuardOf(seat.Over()) != nullptr);
#else
    (void)seat;
    return false;
#endif
}

} // namespace FeatherOS::Desktop
