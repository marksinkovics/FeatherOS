#include "user/desktop/compositor/server.h"

#include "user/desktop/compositor/seat.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/encoder.h"

// Injected input on the server's side (docs/design/screenshot.md section 7). Round::ApplyInput
// does the applying. Everything but the answers to a production build is compiled out there.

namespace FeatherOS::Desktop
{

#if FEATHEROS_TEST_BUILD

using Wire::ErrorCode;

template <typename Body> void Server::QueueInjection(Client* client, const Body& request)
{
    const bool taken = m_injecting != 0 && m_injecting != client->id &&
                       (m_injector.Pending() || m_injector.Holding());
    if (taken || !m_injector.Queue(request))
    {
        SendInjected(client, request.serial, Wire::InjectBusy);
        return;
    }
    m_injecting = client->id;
}

Server::Fault Server::OnInjectKey(Client* client, const Wire::InjectKey& request)
{
    if (!Wire::ValidInjectKey(request))
    {
        return Failure(ErrorCode::BadMessage, "bad injection");
    }
    QueueInjection(client, request);
    return Fault();
}

Server::Fault Server::OnInjectPointer(Client* client, const Wire::InjectPointer& request)
{
    if (!Wire::ValidInjectPointer(request))
    {
        return Failure(ErrorCode::BadMessage, "bad injection");
    }
    QueueInjection(client, request);
    return Fault();
}

void Server::SendInjected(Client* client, uint32_t serial, uint32_t status)
{
    Wire::Injected body = {};
    body.serial = serial;
    body.status = status;
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Wire::Opcode::Injected, 0, message, size);
    }
}

void Server::EndInjection()
{
    m_injector.DropQueue();
    m_injecting = 0;
    m_injection_release = m_injector.Holding();
}

bool Server::InjectionPending() const
{
    const Client* client = FindClient(m_injecting);
    return client != nullptr && !client->doomed && m_injector.Pending();
}

bool Server::AdvanceAwaitsInjection() const
{
    return InjectionPending() && m_injector.Done() < m_advance.injections;
}

void Server::ApplyInjection(Seat* seat)
{
    // A release owed goes before the next connection's keys.
    ApplySeatActions(seat);
    if (!InjectionPending())
    {
        return;
    }
    if (!HoldsRole(FindClient(m_injecting), Session::RoleTester))
    {
        EndInjection();
        return;
    }
    const ClientId owner = m_injecting;
    uint32_t status = seat->IsHidden() ? Wire::InjectHidden : Wire::InjectDone;
    uint32_t serial = 0;
    if (InjectionReachesGuard(*seat))
    {
        serial = m_injector.Skip();
        status = Wire::InjectRefused;
    }
    else
    {
        // The check above looks ahead; delivery drops whatever still reaches a guard.
        const Graphics::Rectangle output = OutputBounds();
        m_injecting_now = true;
        m_injection_guarded = false;
        serial = m_injector.Apply(*seat, static_cast<uint32_t>(m_ui), output.width, output.height);
        m_injecting_now = false;
        if (m_injection_guarded)
        {
            status = Wire::InjectRefused;
        }
    }
    if (Client* client = FindClient(owner); client != nullptr)
    {
        SendInjected(client, serial, status);
    }
}

#else

bool Server::InjectionPending() const
{
    return false;
}

bool Server::AdvanceAwaitsInjection() const
{
    return false;
}

void Server::ApplyInjection(Seat*) {}

void Server::EndInjection() {}

#endif

} // namespace FeatherOS::Desktop
