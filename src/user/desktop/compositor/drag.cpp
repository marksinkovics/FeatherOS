#include "user/desktop/compositor/drag.h"

#include "user/ui/file_list.h"

#include <vector>

namespace FeatherOS::Desktop
{

namespace
{

constexpr uint32_t FilesKind = static_cast<uint32_t>(Wire::ClipboardKind::Files);

}

Drag::Drag(DragHost* host) : m_host(host) {}

void Drag::Start(uint32_t client, const Wire::DragStart& start, const DragGate& gate, int64_t now)
{
    // R2: a restricted program could label any path as something else and have it dropped.
    if (Active() || gate.surface == 0 || !gate.desk_open || gate.grab_active ||
        (gate.restricted && start.kind == FilesKind))
    {
        m_host->DragEnd(client, start.id, 0, DragReason::Refused);
        return;
    }
    m_state = DragState::Collecting;
    m_store.Clear();
    if (++m_next == 0)
    {
        ++m_next;
    }
    m_offer = {m_next, start.kind, start.actions, 0};
    m_client = client;
    m_id = start.id;
    m_button = start.button;
    m_source = gate.surface;
    m_restricted = gate.restricted;
    m_deadline = now + Wire::ClipboardSetMs;
    m_over = 0;
    m_over_client = 0;
    m_accepted = 0;
    m_raise = -1;
}

void Drag::Content(uint32_t client, const Wire::ClipboardSet& chunk, int64_t now)
{
    if (m_state != DragState::Collecting || client != m_client || chunk.serial != m_id)
    {
        return;
    }
    if (now >= m_deadline)
    {
        End(DragReason::Timeout);
        return;
    }
    if (static_cast<uint32_t>(Wire::KindOf(chunk)) != m_offer.kind)
    {
        End(DragReason::BadContent);
        return;
    }
    const ClipboardStore::Outcome outcome = m_store.Set(client, chunk, now);
    if (outcome == ClipboardStore::Outcome::Pending)
    {
        return;
    }
    if (outcome == ClipboardStore::Outcome::Dropped || m_store.Bytes().empty())
    {
        End(DragReason::BadContent);
        return;
    }
    m_offer.count = 1;
    if (m_offer.kind == FilesKind)
    {
        std::vector<UI::FileListEntry> entries;
        if (!UI::DecodeFileList(m_store.Bytes(), &entries))
        {
            End(DragReason::BadContent);
            return;
        }
        m_offer.count = static_cast<uint32_t>(entries.size());
    }
    if (!m_host->DragGrab(m_source, m_button))
    {
        End(DragReason::NotGrabbed);
        return;
    }
    m_state = DragState::Dragging;
}

void Drag::Leave()
{
    if (m_over != 0)
    {
        m_host->DragLeave(m_over, m_offer.drag);
    }
    m_over = 0;
    m_over_client = 0;
    m_accepted = 0;
    m_raise = -1;
}

void Drag::Over(SurfaceId surface, uint32_t client, int32_t x, int32_t y, uint32_t modifiers,
                int64_t now)
{
    if (m_state != DragState::Dragging)
    {
        return;
    }
    if (surface != m_over)
    {
        Leave();
        if (surface == 0)
        {
            return;
        }
        m_over = surface;
        m_over_client = client;
        m_raise = now + DragRaiseMs;
        m_host->DragEnter(surface, m_offer, x, y);
    }
    else if (surface == 0 || (x == m_x && y == m_y && modifiers == m_modifiers))
    {
        return;
    }
    else
    {
        m_host->DragMotion(surface, m_offer.drag, x, y, modifiers);
    }
    m_x = x;
    m_y = y;
    m_modifiers = modifiers;
}

void Drag::Accept(uint32_t client, SurfaceId surface, const Wire::DragAccept& accept)
{
    if (m_state != DragState::Dragging || accept.drag != m_offer.drag || surface == 0 ||
        surface != m_over || client != m_over_client)
    {
        return;
    }
    m_accepted = (accept.action & m_offer.actions) == accept.action ? accept.action : 0;
}

void Drag::Release(uint32_t button, SurfaceId surface, int32_t x, int32_t y, uint32_t modifiers,
                   int64_t now)
{
    if (!Active() || button != m_button)
    {
        return;
    }
    if (m_state == DragState::Collecting)
    {
        End(now >= m_deadline ? DragReason::Timeout : DragReason::ReleasedEarly);
        return;
    }
    if (surface == 0 || surface != m_over || m_accepted == 0)
    {
        End(DragReason::NotAccepted);
        return;
    }
    m_state = DragState::Dropped;
    const uint32_t action = m_accepted;
    m_host->DragDrop(surface, m_offer, action, x, y, modifiers, m_restricted, m_store.Bytes());
    m_store.Clear();
    m_over = 0;
    m_accepted = 0;
    m_raise = -1;
    m_host->DragEnd(m_client, m_id, action, DragReason::Dropped);
}

void Drag::End(DragReason reason)
{
    Leave();
    m_state = DragState::Cancelled;
    m_store.Clear();
    m_host->DragEnd(m_client, m_id, 0, reason);
}

void Drag::Cancel(DragReason reason)
{
    if (Active())
    {
        End(reason);
    }
}

void Drag::CancelBySource(uint32_t client, uint32_t id)
{
    if (Active() && client == m_client && id == m_id)
    {
        End(DragReason::SourceCancel);
    }
}

void Drag::SurfaceRemoved(SurfaceId surface)
{
    if (!Active() || surface == 0)
    {
        return;
    }
    // A surface that went is told nothing.
    const bool target = surface == m_over;
    const bool accepted = target && m_accepted != 0;
    if (target)
    {
        m_over = 0;
        Leave();
    }
    if (surface == m_source)
    {
        End(DragReason::SourceGone);
    }
    else if (accepted)
    {
        End(DragReason::TargetGone);
    }
}

void Drag::ClientGone(uint32_t client)
{
    if (!Active())
    {
        return;
    }
    const bool target = m_over != 0 && m_over_client == client;
    const bool accepted = target && m_accepted != 0;
    if (target)
    {
        m_over = 0;
        Leave();
    }
    if (client == m_client)
    {
        End(DragReason::SourceGone);
    }
    else if (accepted)
    {
        End(DragReason::TargetGone);
    }
}

void Drag::Tick(int64_t now)
{
    if (m_state == DragState::Collecting && now >= m_deadline)
    {
        End(DragReason::Timeout);
    }
    else if (m_state == DragState::Dragging && m_raise >= 0 && now >= m_raise)
    {
        m_raise = -1;
        m_host->DragRaise(m_over);
    }
}

int64_t Drag::Deadline() const
{
    if (m_state == DragState::Collecting)
    {
        return m_deadline;
    }
    return m_state == DragState::Dragging ? m_raise : -1;
}

} // namespace FeatherOS::Desktop
