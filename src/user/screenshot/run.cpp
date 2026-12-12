#include "user/screenshot/run.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/wire/glyphs.h"
#include "user/screenshot/note.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

namespace FeatherOS::Screenshot
{

namespace
{

namespace Wire = Desktop::Wire;
using Desktop::Connection;

constexpr int FlushTimeoutMs = 1000;
constexpr uint32_t NoticeId = 1;
constexpr char TooLarge[] = "screen too large to capture";
constexpr char TooLong[] = "took too long";
constexpr char Failed[] = "the capture failed";

class Events final : public Desktop::Listener
{
public:
    uint32_t serial = 0;
    bool answered = false;
    bool refused = false;
    Wire::Captured captured = {};

    void OnCaptured(const Wire::Captured& answer) override
    {
        if (answer.serial == serial)
        {
            captured = answer;
            answered = true;
        }
    }

    void OnDisconnected(Desktop::DisconnectReason reason, uint32_t code, const char*) override
    {
        refused = reason == Desktop::DisconnectReason::ServerError &&
                  code == static_cast<uint32_t>(Wire::ErrorCode::NotPermitted);
    }
};

template <typename Done> bool WaitFor(Connection& connection, Desktop::Peer& peer, const Done& done)
{
    const int64_t deadline = peer.NowMilliseconds() + CaptureTimeoutMs;
    while (!done())
    {
        const int64_t left = deadline - peer.NowMilliseconds();
        if (left <= 0 || connection.Dispatch(static_cast<int>(left)) < 0)
        {
            return false;
        }
    }
    return true;
}

void Post(Connection& connection, bool saved, const char* body)
{
    Wire::Notify notify = {};
    notify.id = NoticeId;
    const char* glyph = saved ? "monitor" : "warning";
    notify.glyph = Wire::GlyphByName(glyph, strlen(glyph));
    notify.flags = saved ? Wire::NoticeShowFolder | Wire::NoticeShowFile : 0;
    snprintf(notify.text, sizeof(notify.text), "%s\n%s",
             saved ? "Screenshot saved" : "Screenshot not saved", body);
    if (!connection.Notify(notify) || !connection.Flush(FlushTimeoutMs))
    {
        fprintf(stderr, "screenshot: the notice was not sent: %s\n", body);
    }
}

const char* StatusReason(uint32_t status)
{
    switch (status)
    {
    case Wire::CaptureClosed:
        return "the screen is locked";
    case Wire::CaptureNoWindow:
    case Wire::CaptureGone:
        return "the window is gone";
    case Wire::CaptureTooSmall:
        return TooLarge;
    case Wire::CaptureEmpty:
        return "the area is off the screen";
    default:
        return Failed;
    }
}

const char* ErrorReason(int error)
{
    switch (error)
    {
    case ENOSPC:
        return "the disk is full";
    case EROFS:
    case EACCES:
    case ENOTDIR:
        return "the folder cannot be written";
    case EEXIST:
        return "a file of that name exists";
    default:
        return strerror(error);
    }
}

// For a request whose answer did not come: the connection ended, or the time ran out.
int NoAnswer(Connection& connection, const Events& events)
{
    if (connection.Connected())
    {
        Post(connection, false, TooLong);
        return ExitNotSaved;
    }
    if (events.refused)
    {
        fputs("screenshot: not permitted; press Super+Shift+3, or use uitest in a test build\n",
              stderr);
        return ExitNotPermitted;
    }
    fputs("screenshot: the compositor closed the connection\n", stderr);
    return ExitNotSaved;
}

void Answer(void* context)
{
    static_cast<Connection*>(context)->Dispatch(0);
}

int Take(Connection& connection, Desktop::Peer& peer, Events& events, Files& files,
         const RunRequest& request, const Note& note, Connection::CaptureBuffer* buffer)
{
    if (!WaitFor(connection, peer, [&] { return connection.OutputWidth() != 0; }))
    {
        return NoAnswer(connection, events);
    }
    uint32_t width = connection.OutputWidth();
    uint32_t height = connection.OutputHeight();
    for (int attempt = 1;; ++attempt)
    {
        if (!connection.CreateCaptureBuffer(width, height, buffer))
        {
            if (!connection.Connected())
            {
                return NoAnswer(connection, events);
            }
            Post(connection, false, TooLarge);
            return ExitNotSaved;
        }
        events.serial = static_cast<uint32_t>(attempt);
        events.answered = false;
        connection.Capture(events.serial, buffer->number, note.what);
        if (!WaitFor(connection, peer, [&] { return events.answered; }))
        {
            return NoAnswer(connection, events);
        }
        if (events.captured.status != Wire::CaptureTooSmall ||
            note.what.kind != Wire::CaptureWindow || attempt != 1)
        {
            break;
        }
        width = events.captured.width;
        height = events.captured.height;
        connection.DestroyCaptureBuffer(buffer);
    }

    const Wire::Captured& captured = events.captured;
    if (captured.status != Wire::CaptureDone)
    {
        Post(connection, false, StatusReason(captured.status));
        return ExitNotSaved;
    }
    if (uint64_t{captured.width} * captured.height * sizeof(uint32_t) > buffer->bytes)
    {
        Post(connection, false, Failed);
        return ExitNotSaved;
    }
    SaveRequest save;
    save.folder = FolderPath(request.home, note.folder);
    save.pid = request.pid;
    save.time = request.time;
    save.image = {buffer->pixels, static_cast<int32_t>(captured.width),
                  static_cast<int32_t>(captured.height), static_cast<int32_t>(captured.width),
                  (captured.flags & Wire::CapturedOpaque) != 0
                      ? Graphics::PixelFormat::Xrgb
                      : Graphics::PixelFormat::PremultipliedArgb};
    save.between = Answer;
    save.context = &connection;
    const Saved saved = save.folder.empty() ? Saved{EACCES, {}} : Save(files, save);
    if (saved.error != 0)
    {
        Post(connection, false, ErrorReason(saved.error));
        return ExitNotSaved;
    }
    Post(connection, true, saved.name.c_str());
    return ExitSaved;
}

} // namespace

int Run(Desktop::Peer& peer, Files& files, const RunRequest& request)
{
    Note note;
    if (!ParseNote(request.note, &note))
    {
        fputs("screenshot: bad launch note\n", stderr);
        return ExitNotSaved;
    }
    Events events;
    Connection connection(&peer);
    connection.SetListener(&events);
    if (!connection.Open("screenshot"))
    {
        fputs("screenshot: the compositor did not answer\n", stderr);
        return ExitNotSaved;
    }
    Connection::CaptureBuffer buffer;
    const int status = Take(connection, peer, events, files, request, note, &buffer);
    connection.DestroyCaptureBuffer(&buffer);
    return status;
}

} // namespace FeatherOS::Screenshot
