#include "user/desktop/compositor/server.h"

#include "user/desktop/compositor/capture_policy.h"
#include "user/desktop/wire/encoder.h"

// Screen capture on the server's side (docs/design/screenshot.md 3.2): the checks and the one
// request each client may have waiting. Nothing is drawn here.

namespace FeatherOS::Desktop
{

using Wire::ErrorCode;

Server::Fault Server::OnCapture(Client* client, const Wire::Capture& request)
{
    if (!Wire::ValidCapture(request))
    {
        return Failure(ErrorCode::BadMessage, "bad capture");
    }
    const Buffer* buffer = FindBuffer(*client, request.buffer);
    if (buffer == nullptr)
    {
        return Failure(ErrorCode::BadObject, "no such buffer");
    }
    if (buffer->format != Wire::FormatPremultipliedArgb)
    {
        return Failure(ErrorCode::BadObject, "capture into a buffer without alpha");
    }
    if (buffer->current_on != nullptr || buffer->pending_on != nullptr)
    {
        return Failure(ErrorCode::BadObject, "capture into a buffer in use");
    }
    client->captured = true;
    Wire::Captured refusal = {};
    refusal.serial = request.serial;
    if (client->capture_pending)
    {
        refusal.status = Wire::CaptureBusy;
        SendCaptured(client, refusal);
        return Fault();
    }
    // The slot about to be written holds the oldest of the last CapturesPerSecond.
    int64_t& oldest = client->capture_times[client->capture_slot];
    if (CaptureRated(HeldRoles(client)) && oldest >= 0 && m_now - oldest < 1000)
    {
        refusal.status = Wire::CaptureRate;
        SendCaptured(client, refusal);
        return Fault();
    }
    oldest = m_now;
    client->capture_slot = (client->capture_slot + 1) % Wire::CapturesPerSecond;
    client->capture_pending = true;
    client->capture = request;
    client->capture_arrival = ++m_capture_arrivals;
    return Fault();
}

void Server::SendCaptured(Client* client, const Wire::Captured& body)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(0, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Wire::Opcode::Captured, 0, message, size);
    }
}

bool Server::NextCapture(ClientId* client, Wire::Capture* capture) const
{
    const Client* next = nullptr;
    for (const auto& entry : m_clients)
    {
        const Client* waiting = entry.second.get();
        if (waiting->capture_pending && !waiting->doomed &&
            (next == nullptr || waiting->capture_arrival < next->capture_arrival))
        {
            next = waiting;
        }
    }
    if (next == nullptr)
    {
        return false;
    }
    *client = next->id;
    *capture = next->capture;
    return true;
}

bool Server::AnswerCapture(ClientId client, const Wire::Captured& answer)
{
    Client* asker = FindClient(client);
    if (asker == nullptr || !asker->capture_pending)
    {
        return false;
    }
    asker->capture_pending = false;
    SendCaptured(asker, answer);
    return true;
}

bool Server::CaptureTarget(ClientId client, uint32_t number, uint32_t** pixels, uint64_t* room)
{
    Client* asker = FindClient(client);
    const Buffer* buffer = asker != nullptr ? FindBuffer(*asker, number) : nullptr;
    if (buffer == nullptr || buffer->format != Wire::FormatPremultipliedArgb ||
        buffer->current_on != nullptr || buffer->pending_on != nullptr)
    {
        return false;
    }
    *pixels = buffer->pixels;
    *room = uint64_t{buffer->width} * buffer->height;
    return true;
}

Graphics::Rectangle Server::OutputBounds() const
{
    return {0, 0, m_output_width, m_output_height};
}

} // namespace FeatherOS::Desktop
