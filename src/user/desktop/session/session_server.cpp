#include "user/desktop/session/session_server.h"

#include "user/desktop/session/control.h"

namespace FeatherOS::Desktop::Session
{

namespace
{

SessionReply Reply(LaunchStatus status, uint64_t process = 0)
{
    SessionReply reply;
    reply.status = static_cast<uint32_t>(status);
    reply.process = process;
    return reply;
}

} // namespace

SessionServer::SessionServer(SessionBackend& backend) : m_backend(backend) {}

int SessionServer::Open(uint64_t peer_process, int64_t now)
{
    if (peer_process == 0)
    {
        return -1;
    }
    size_t used = 0;
    size_t ordinary = 0;
    int free_slot = -1;
    for (int index = 0; index < static_cast<int>(MaxSessionConnections); ++index)
    {
        const Slot& slot = m_slots[index];
        if (slot.state == State::Free)
        {
            free_slot = free_slot < 0 ? index : free_slot;
            continue;
        }
        ++used;
        ordinary += slot.shell ? 0 : 1;
    }
    const bool shell = (m_backend.RolesOf(peer_process) & RoleShell) != 0;
    if (free_slot < 0 || (!shell && ordinary >= MaxSessionConnections - ShellReservedConnections))
    {
        return -1;
    }
    Slot& slot = m_slots[free_slot];
    slot = Slot();
    slot.state = State::Reading;
    slot.peer = peer_process;
    slot.shell = shell;
    slot.deadline = now + SessionRequestMs;
    return free_slot;
}

void SessionServer::Close(int slot)
{
    if (slot >= 0 && slot < static_cast<int>(MaxSessionConnections))
    {
        m_slots[slot].state = State::Free;
    }
}

size_t SessionServer::Count() const
{
    size_t count = 0;
    for (const Slot& slot : m_slots)
    {
        count += slot.state == State::Free ? 0 : 1;
    }
    return count;
}

bool SessionServer::IsOpen(int slot) const
{
    return slot >= 0 && slot < static_cast<int>(MaxSessionConnections) &&
           m_slots[slot].state != State::Free;
}

bool SessionServer::WantsRead(int slot) const
{
    return IsOpen(slot) && m_slots[slot].state == State::Reading;
}

void SessionServer::Fail(int slot)
{
    if (IsOpen(slot))
    {
        m_slots[slot].state = State::Done;
    }
}

void SessionServer::Received(int slot, const uint8_t* bytes, size_t count, int64_t now)
{
    if (!WantsRead(slot))
    {
        return;
    }
    Slot& s = m_slots[slot];
    size_t offset = 0;
    while (offset < count && s.state == State::Reading)
    {
        const size_t taken = s.decoder.Feed(bytes + offset, count - offset);
        offset += taken;
        for (;;)
        {
            SessionMessage message;
            const Wire::DecodeStatus status = s.decoder.Next(&message);
            if (status == Wire::DecodeStatus::Bad)
            {
                s.state = State::Done;
                return;
            }
            if (status != Wire::DecodeStatus::Ready)
            {
                break;
            }
            if (!s.seen)
            {
                s.seen = true;
                s.op = message.op;
            }
            const SessionRequest::Step step = s.request.Offer(message);
            if (step == SessionRequest::Step::Bad)
            {
                s.state = State::Done;
                return;
            }
            if (step == SessionRequest::Step::More)
            {
                // Documents reach a program through the gate's pipe from M44 B1; until then the
                // first Launch that brings any is answered without reading them.
                Answer(s, Reply(LaunchStatus::Refused), now);
                return;
            }
            Handle(s, now);
            return;
        }
        if (taken == 0)
        {
            s.state = State::Done;
            return;
        }
    }
}

void SessionServer::Handle(Slot& slot, int64_t now)
{
    const uint32_t roles = m_backend.RolesOf(slot.peer);
    if (!MayRequest(slot.op, roles))
    {
        Answer(slot, Reply(LaunchStatus::Refused), now);
        return;
    }
    if (slot.op == SessionOp::EndSession)
    {
        Answer(slot, m_backend.EndSession(slot.request.EndRequest().kind, now), now);
        return;
    }
    Answer(slot, m_backend.Launch(slot.request.LaunchRequest(), roles, now), now);
}

void SessionServer::Answer(Slot& slot, const SessionReply& reply, int64_t now)
{
    Result result = {};
    result.status = reply.status;
    result.process_low = static_cast<uint32_t>(reply.process);
    result.process_high = static_cast<uint32_t>(reply.process >> 32);
    slot.reply_size = EncodeSession(result, slot.reply, sizeof(slot.reply));
    slot.reply_sent = 0;
    slot.state = slot.reply_size == 0 ? State::Done : State::Writing;
    slot.deadline = now + SessionReplyMs;
}

bool SessionServer::WantsWrite(int slot) const
{
    return IsOpen(slot) && m_slots[slot].state == State::Writing;
}

const uint8_t* SessionServer::Pending(int slot, size_t* count) const
{
    *count = 0;
    if (!WantsWrite(slot))
    {
        return nullptr;
    }
    const Slot& s = m_slots[slot];
    *count = s.reply_size - s.reply_sent;
    return s.reply + s.reply_sent;
}

void SessionServer::Written(int slot, size_t count)
{
    if (!WantsWrite(slot))
    {
        return;
    }
    Slot& s = m_slots[slot];
    s.reply_sent += count < s.reply_size - s.reply_sent ? count : s.reply_size - s.reply_sent;
    if (s.reply_sent == s.reply_size)
    {
        s.state = State::Done;
    }
}

bool SessionServer::Finished(int slot) const
{
    return IsOpen(slot) && m_slots[slot].state == State::Done;
}

void SessionServer::Expire(int64_t now)
{
    for (Slot& slot : m_slots)
    {
        if ((slot.state == State::Reading || slot.state == State::Writing) && now >= slot.deadline)
        {
            slot.state = State::Done;
        }
    }
}

int64_t SessionServer::NextDeadline() const
{
    int64_t best = -1;
    for (const Slot& slot : m_slots)
    {
        if ((slot.state == State::Reading || slot.state == State::Writing) &&
            (best < 0 || slot.deadline < best))
        {
            best = slot.deadline;
        }
    }
    return best;
}

DesktopBackend::DesktopBackend(const Registry& registry, Supervisor& supervisor)
    : m_registry(registry), m_supervisor(supervisor)
{
}

uint32_t DesktopBackend::RolesOf(uint64_t process)
{
    return m_supervisor.RolesOf(process);
}

bool DesktopBackend::Spend(Ring& ring, int64_t now)
{
    const size_t at = ring.count % LaunchesPerWindow;
    if (ring.count >= LaunchesPerWindow && now - ring.times[at] < LaunchWindowMs)
    {
        return false;
    }
    ring.times[at] = now;
    ++ring.count;
    return true;
}

SessionReply DesktopBackend::Launch(const Session::Launch& request, uint32_t asker_roles,
                                    int64_t now)
{
    const AppEntry* entry = m_registry.Find(request.app_id);
    if (entry == nullptr)
    {
        return Reply(LaunchStatus::UnknownApp);
    }
    const uint64_t running = m_supervisor.RunningApp(entry->id.c_str());
    if (running != 0 &&
        ((entry->flags & AppSingle) != 0 || (request.flags & LaunchNewInstance) == 0))
    {
        return Reply(LaunchStatus::AlreadyRunning, running);
    }
    LaunchPlan plan;
    uint32_t status = 0;
    if (!PlanLaunch(*entry, request.documents, m_supervisor.LaunchLoad(), &plan, &status))
    {
        return Reply(static_cast<LaunchStatus>(status));
    }
    // A launch that cannot be tried costs nothing; one that is tried and fails to start has done
    // the work and costs its place.
    if (!m_supervisor.AcceptsLaunch())
    {
        return Reply(LaunchStatus::CannotStart);
    }
    const bool by_shell = (asker_roles & RoleShell) != 0;
    if (!Spend(by_shell ? m_shell_launches : m_other_launches, now))
    {
        return Reply(LaunchStatus::TooManyPrograms);
    }
    const Started started = m_supervisor.Launch(plan, by_shell, now);
    return Reply(static_cast<LaunchStatus>(started.status), started.process);
}

SessionReply DesktopBackend::EndSession(uint32_t kind, int64_t now)
{
    switch (m_supervisor.EndSession(static_cast<EndKind>(kind), now))
    {
    case EndResult::Started:
        return Reply(LaunchStatus::Started);
    case EndResult::NotLeader:
        return Reply(LaunchStatus::Refused);
    case EndResult::Busy:
        break;
    }
    return Reply(LaunchStatus::CannotStart);
}

} // namespace FeatherOS::Desktop::Session
