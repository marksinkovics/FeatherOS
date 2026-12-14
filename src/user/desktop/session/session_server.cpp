#include "user/desktop/session/session_server.h"

#include "user/desktop/session/control.h"
#include "user/desktop/session/gate.h"

#include <string.h>
#include <unistd.h>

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

int SessionServer::Open(uint64_t peer_process, int64_t now, uint32_t peer_uid,
                        const RemovablePeer& removable)
{
    if (peer_process == 0)
    {
        return -1;
    }
    // Refused before it takes a slot: a silent stranger would otherwise hold one until its
    // deadline, and reconnect.
    const uint32_t roles = m_backend.RolesOf(peer_process);
    if (roles == 0 && peer_uid != 0 && !m_backend.AdmitsUser(peer_uid))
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
    const bool shell = (roles & RoleShell) != 0;
    if (free_slot < 0 || (!shell && ordinary >= MaxSessionConnections - ShellReservedConnections))
    {
        return -1;
    }
    Slot& slot = m_slots[free_slot];
    slot = Slot();
    slot.state = State::Reading;
    slot.peer = peer_process;
    slot.uid = peer_uid;
    slot.shell = shell;
    slot.removable = removable;
    slot.deadline = now + SessionRequestMs;
    return free_slot;
}

void SessionServer::ReleaseDescriptors(Slot& slot)
{
    if (slot.pending >= 0)
    {
        close(slot.pending);
        slot.pending = -1;
    }
    for (int& descriptor : slot.documents)
    {
        if (descriptor >= 0)
        {
            close(descriptor);
            descriptor = -1;
        }
    }
}

void SessionServer::End(Slot& slot)
{
    ReleaseDescriptors(slot);
    slot.state = State::Done;
}

void SessionServer::Close(int slot)
{
    if (slot >= 0 && slot < static_cast<int>(MaxSessionConnections))
    {
        ReleaseDescriptors(m_slots[slot]);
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
        End(m_slots[slot]);
    }
}

void SessionServer::Received(int slot, const uint8_t* bytes, size_t count, int64_t now,
                             const int* descriptors, size_t descriptor_count)
{
    if (!WantsRead(slot))
    {
        for (size_t index = 0; index < descriptor_count; ++index)
        {
            close(descriptors[index]);
        }
        return;
    }
    Slot& s = m_slots[slot];
    if (descriptor_count > 0)
    {
        if (descriptor_count > 1 || s.pending >= 0 || !s.decoder.Empty())
        {
            for (size_t index = 0; index < descriptor_count; ++index)
            {
                close(descriptors[index]);
            }
            End(s);
            return;
        }
        s.pending = descriptors[0];
    }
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
                End(s);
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
            const bool is_document = message.op == SessionOp::LaunchDocument;
            if (is_document != (s.pending >= 0))
            {
                End(s);
                return;
            }
            const SessionRequest::Step step = s.request.Offer(message);
            if (step == SessionRequest::Step::Bad)
            {
                End(s);
                return;
            }
            if (message.op == SessionOp::Launch &&
                (message.body.launch.flags & LaunchHasNote) != 0 &&
                !MayRequest(SessionOp::LaunchNote, m_backend.RolesOf(s.peer)))
            {
                End(s);
                return;
            }
            if (is_document)
            {
                const uint32_t index = message.body.document.index;
                s.documents[index] = s.pending;
                s.pending = -1;
                memcpy(s.names[index], message.body.document.name, DocumentNameLength);
            }
            if (step == SessionRequest::Step::More)
            {
                continue;
            }
            Handle(s, now);
            return;
        }
        if (taken == 0)
        {
            End(s);
            return;
        }
    }
}

void SessionServer::Handle(Slot& slot, int64_t now)
{
    const uint32_t roles = m_backend.RolesOf(slot.peer);
    // `desktop` starts what is asked as the session's user, so only that user and uid 0 may ask:
    // anyone else would borrow the identity.
    if (!MayRequest(slot.op, roles) ||
        (slot.op == SessionOp::Launch && !m_backend.AdmitsUser(slot.uid)))
    {
        Answer(slot, Reply(LaunchStatus::Refused), now);
        return;
    }
    if (slot.op == SessionOp::GrantChange)
    {
        Answer(slot, m_backend.ChangeGrant(slot.request.GrantRequest(), roles, slot.peer), now);
        return;
    }
    if (slot.op == SessionOp::EndSession)
    {
        Answer(slot, m_backend.EndSession(slot.request.EndRequest().kind, now), now);
        return;
    }
    if (slot.op == SessionOp::Removable)
    {
        const SessionReply reply =
            m_backend.Removable(slot.request.RemovableRequest(), slot.removable);
        if (reply.disconnect)
        {
            End(slot);
            return;
        }
        Answer(slot, reply, now);
        return;
    }
    const Session::Launch& request = slot.request.LaunchRequest();
    LaunchExtras extras;
    extras.asker = slot.peer;
    // Fails closed: an asker that cannot be told apart counts as confined.
    extras.asker_confined = !slot.removable.valid || slot.removable.view;
    if ((request.flags & LaunchHasNote) != 0)
    {
        char clean[MaxNoteBytes + 1];
        const LaunchNote& note = slot.request.NoteRequest();
        extras.note.assign(
            clean, CleanNote(std::string_view(note.text, strnlen(note.text, NoteLength)), clean));
    }
    for (uint32_t index = 0; index < request.documents; ++index)
    {
        extras.documents.emplace_back(slot.names[index],
                                      strnlen(slot.names[index], DocumentNameLength));
        extras.descriptors.push_back(slot.documents[index]);
    }
    Answer(slot, m_backend.Launch(request, roles, now, extras), now);
    ReleaseDescriptors(slot);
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
            End(slot);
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

DesktopBackend::DesktopBackend(const Registry& registry, Supervisor& supervisor,
                               RemovableHost* removable)
    : m_registry(registry), m_supervisor(supervisor), m_removable(removable)
{
}

uint32_t DesktopBackend::RolesOf(uint64_t process)
{
    return m_supervisor.RolesOf(process);
}

bool DesktopBackend::AdmitsUser(uint32_t uid)
{
    return m_supervisor.AdmitsUser(uid);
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
                                    int64_t now, const LaunchExtras& extras)
{
    const AppEntry* entry = m_registry.Find(request.app_id);
    if (entry == nullptr)
    {
        return Reply(LaunchStatus::UnknownApp);
    }
    if (request.documents != extras.documents.size())
    {
        return Reply(LaunchStatus::Refused);
    }
    const uint64_t running = m_supervisor.RunningApp(entry->id.c_str());
    const bool by_shell = (asker_roles & RoleShell) != 0;
    // A delivery that falls back to a launch is one launch.
    bool spent = false;
    if (running != 0 && (entry->flags & AppDeliver) != 0 && !extras.asker_confined &&
        (!extras.documents.empty() || !extras.note.empty()))
    {
        if (!Spend(by_shell ? m_shell_launches : m_other_launches, now))
        {
            return Reply(LaunchStatus::TooManyPrograms);
        }
        spent = true;
        if (m_supervisor.Deliver(running, extras, by_shell))
        {
            return Reply(LaunchStatus::Started, running);
        }
    }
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
    if (!spent && !Spend(by_shell ? m_shell_launches : m_other_launches, now))
    {
        return Reply(LaunchStatus::TooManyPrograms);
    }
    const Started started = m_supervisor.Launch(plan, by_shell, now, &extras);
    return Reply(static_cast<LaunchStatus>(started.status), started.process);
}

SessionReply DesktopBackend::ChangeGrant(const GrantChange& change, uint32_t asker_roles,
                                         uint64_t asker)
{
    SessionReply reply;
    reply.status = static_cast<uint32_t>(LaunchStatus::Refused);
    // Only an app the registry lists as confined has grants.
    const AppEntry* entry = m_registry.Find(change.app_id);
    if (entry != nullptr && entry->confined &&
        m_supervisor.ChangeGrant(change, asker_roles, asker, (entry->flags & AppOpensFiles) != 0))
    {
        reply.status = static_cast<uint32_t>(LaunchStatus::Started);
    }
    return reply;
}

SessionReply DesktopBackend::EndSession(uint32_t kind, int64_t now)
{
    switch (m_supervisor.EndSession(static_cast<EndKind>(kind & ~EndAnyway), now,
                                    (kind & EndAnyway) != 0))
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

SessionReply DesktopBackend::Removable(const Session::Removable& request, const RemovablePeer& peer)
{
    if (m_removable == nullptr)
    {
        return Reply(LaunchStatus::Refused);
    }
    const uint32_t session_user = m_supervisor.SessionUser();
    const RemovableOutcome outcome = ExecuteRemovable(
        request.action, std::string_view(request.disk, strnlen(request.disk, RemovableDiskLength)),
        peer, session_user, *m_removable);
    switch (outcome.result)
    {
    case RemovableResult::Done:
        return Reply(LaunchStatus::Started);
    case RemovableResult::Failed:
        return Reply(LaunchStatus::Failed, static_cast<uint32_t>(outcome.error));
    case RemovableResult::Disconnect:
    {
        SessionReply reply = Reply(LaunchStatus::Refused);
        reply.disconnect = true;
        return reply;
    }
    case RemovableResult::Refused:
        break;
    }
    return Reply(LaunchStatus::Refused);
}

} // namespace FeatherOS::Desktop::Session
