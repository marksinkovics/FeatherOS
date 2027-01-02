#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"

// The resolution menu on the server's side (docs/plans/a4-resolution-menu.md): the checks and the
// answers. The trial and its revert rule are ModeSwitch's.

namespace FeatherOS::Desktop
{

using Wire::ErrorCode;
using Wire::Opcode;

void Server::SetModeControl(ModeControl* control)
{
    m_modes.SetControl(control);
}

Server::Fault Server::OnModesGet(Client* client)
{
    Wire::Modes body = {};
    m_modes.Fill(&body);
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Opcode::Modes, 0, message, size);
    }
    return Fault();
}

Server::Fault Server::OnRaiseWindow(Client* client, const Wire::RaiseWindow& request)
{
    if (request.reserved != 0)
    {
        return Failure(ErrorCode::BadMessage, "bad raise request");
    }
    const Surf* target = FindSurf(*client, request.window);
    if (target == nullptr || target->role != Wire::RoleWindow)
    {
        return Failure(ErrorCode::BadObject, "no such window");
    }
    // Focus stealing: only a client that has the focus may move it, and only between its own.
    if (!target->mapped || m_observer == nullptr || ClientOf(m_focused) != client->id)
    {
        return Fault();
    }
    m_observer->WindowRaiseRequested(target->id);
    return Fault();
}

Server::Fault Server::OnModeSet(Client* client, const Wire::ModeSet& set)
{
    if (!Wire::ValidModeSet(set))
    {
        return Failure(ErrorCode::BadMessage, "bad mode");
    }
    SendModeResult(m_modes.Request(client->id, set.width, set.height, m_now));
    return Fault();
}

Server::Fault Server::OnModeAnswer(Client* client, const Wire::ModeAnswer& answer)
{
    if (!Wire::ValidModeAnswer(answer))
    {
        return Failure(ErrorCode::BadMessage, "bad mode answer");
    }
    SendModeResult(m_modes.Answer(client->id, answer.keep != 0));
    return Fault();
}

void Server::SendModeResult(const ModeSwitch::Outcome& outcome)
{
    if (outcome.status == 0)
    {
        return;
    }
    const auto found = m_clients.find(outcome.asker);
    if (found == m_clients.end())
    {
        return;
    }
    Client* client = found->second.get();
    if (!client->greeted || client->doomed)
    {
        return;
    }
    Wire::ModeResult body = {};
    body.status = outcome.status;
    body.width = outcome.size.width;
    body.height = outcome.size.height;
    body.timeout_ms = outcome.timeout_ms;
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Opcode::ModeResult, 0, message, size);
    }
}

} // namespace FeatherOS::Desktop
