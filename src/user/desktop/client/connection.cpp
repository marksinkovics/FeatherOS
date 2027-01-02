#include "user/desktop/client/connection.h"

#include "user/desktop/client/shell.h"
#include "user/desktop/client/window.h"

#include <algorithm>
#include <utility>
#include <string.h>

namespace FeatherOS::Desktop
{

using Wire::Opcode;

void Listener::OnOutput(uint32_t, uint32_t, uint32_t) {}
void Listener::OnTheme(uint32_t, uint32_t, uint32_t) {}
void Listener::OnConfigure(Window*, uint32_t, uint32_t, uint32_t, uint32_t) {}
void Listener::OnCloseRequest(Window*) {}
void Listener::OnPopupDone(Window*) {}
void Listener::OnFrame(Window*, uint32_t) {}
void Listener::OnRelease(Window*) {}
void Listener::OnPointerEnter(Window*, int32_t, int32_t) {}
void Listener::OnPointerLeave(Window*) {}
void Listener::OnPointerMotion(Window*, int32_t, int32_t, uint32_t) {}
void Listener::OnPointerButton(Window*, uint32_t, bool, uint32_t, uint32_t) {}
void Listener::OnPointerScroll(Window*, int32_t, int32_t, uint32_t) {}
void Listener::OnKeyEnter(Window*, uint32_t) {}
void Listener::OnKeyLeave(Window*) {}
void Listener::OnKey(Window*, uint32_t, uint32_t, uint32_t, uint32_t) {}
void Listener::OnQuitRequested() {}
void Listener::OnOpenWindow() {}
void Listener::OnOpenDocument(const Wire::OpenDocument& /*document*/) {}
void Listener::OnMenuChosen(uint32_t, uint32_t) {}
void Listener::OnClipboardData(const Wire::ClipboardSet&) {}
void Listener::OnDragEnter(Window*, const Wire::DragEnter&) {}
void Listener::OnDragMotion(Window*, const Wire::DragMotion&) {}
void Listener::OnDragLeave(Window*) {}
void Listener::OnDragDrop(Window*, const Wire::DragDrop&) {}
void Listener::OnDragData(const Wire::ClipboardSet&) {}
void Listener::OnDragEnd(const Wire::DragEnd&) {}
void Listener::OnNotifyActivated(uint32_t) {}
void Listener::OnSettingChanged(const Wire::SettingValue&) {}
void Listener::OnModes(const Wire::Modes&) {}
void Listener::OnModeResult(const Wire::ModeResult&) {}
void Listener::OnAccessState(uint32_t) {}
void Listener::OnAdvanced(const Wire::Advanced&) {}
void Listener::OnCaptured(const Wire::Captured&) {}
void Listener::OnInjected(const Wire::Injected&) {}
bool Listener::OnAccessQuery(uint32_t, const Wire::AccessQuery&)
{
    return false;
}
bool Listener::OnAccessAction(uint32_t, const Wire::AccessAction&)
{
    return false;
}
void Listener::OnDisconnected(DisconnectReason, uint32_t, const char*) {}

Connection::Connection(Peer* peer) : m_peer(peer), m_decoder(Wire::Direction::Events) {}

Connection::~Connection()
{
    for (Window* window : m_windows)
    {
        window->Detach();
    }
    m_windows.clear();
    Fail(DisconnectReason::Closed, 0, "");
}

void Connection::SetListener(Listener* listener)
{
    m_listener = listener;
}

void Connection::SetShellListener(ShellListener* listener)
{
    m_shell_listener = listener;
}

void Connection::SetTasksListener(TasksListener* listener)
{
    m_tasks_listener = listener;
}

bool Connection::TasksAttach()
{
    const bool queued = Alive() && SendBare(Wire::Opcode::TasksAttach, 0);
    m_attached = m_attached || queued;
    Kick();
    return queued && Alive();
}

bool Connection::ShellAttach()
{
    const bool sent = SendNow(0, Wire::ShellAttach{0});
    m_attached = m_attached || sent;
    return sent;
}

bool Connection::ShellAct(uint32_t action, uint32_t window, uint32_t app, uint32_t value)
{
    return SendNow(0, Wire::ShellAction{action, window, app, value});
}

bool Connection::SetIconRect(uint32_t app, int32_t x, int32_t y, int32_t width, int32_t height)
{
    return SendNow(0, Wire::SetIconRect{app, x, y, width, height});
}

bool Connection::SetAppFlags(uint32_t flags)
{
    return SendNow(0, Wire::SetAppFlags{flags});
}

bool Connection::DocumentDropped()
{
    const bool queued = Alive() && SendBare(Wire::Opcode::DocumentDropped, 0);
    Kick();
    return queued && Alive();
}

bool Connection::QuitRefuse()
{
    const bool queued = Alive() && SendBare(Wire::Opcode::QuitRefuse, 0);
    Kick();
    return queued && Alive();
}

bool Connection::ClipboardSet(const Wire::ClipboardSet& chunk)
{
    return SendNow(0, chunk);
}

bool Connection::DragStart(uint32_t id, uint32_t kind, uint32_t actions, uint32_t button,
                           std::string_view bytes)
{
    if (bytes.empty() || bytes.size() > Wire::MaxClipboardBytes ||
        !SendNow(0, Wire::DragStart{id, kind, actions, button}))
    {
        return false;
    }
    size_t offset = 0;
    do
    {
        // The content is more than the queue holds: chunks go only into room.
        if (QueuedBytes() + Wire::MaxMessageSize > MaxQueuedBytes / 2)
        {
            Flush(1000);
            if (QueuedBytes() + Wire::MaxMessageSize > MaxQueuedBytes / 2)
            {
                return false;
            }
        }
        Wire::ClipboardSet chunk = {};
        chunk.serial = id;
        const size_t take = std::min<size_t>(Wire::ClipboardChunkLength, bytes.size() - offset);
        chunk.length = static_cast<uint32_t>(take);
        std::copy_n(bytes.data() + offset, take, chunk.text);
        const bool last = offset + take == bytes.size();
        chunk.flags = (offset == 0 ? Wire::ClipboardFirst : 0U) |
                      (last ? Wire::ClipboardLast : 0U) | Wire::ClipboardDrag |
                      (kind << Wire::ClipboardKindShift);
        if (!ClipboardSet(chunk))
        {
            return false;
        }
        offset += take;
    } while (offset < bytes.size());
    return true;
}

bool Connection::DragAccept(const Window& window, uint32_t drag, uint32_t action)
{
    return SendNow(window.Number(), Wire::DragAccept{drag, action});
}

bool Connection::DragTypes(const Window& window, const std::string& extensions)
{
    Wire::DragTypes types = {};
    if (extensions.size() >= sizeof(types.extensions))
    {
        return false;
    }
    std::copy(extensions.begin(), extensions.end(), types.extensions);
    return SendNow(window.Number(), types);
}

bool Connection::ClipboardGet(uint32_t serial)
{
    return SendNow(0, Wire::ClipboardGet{serial});
}

bool Connection::MenuBegin(uint32_t serial, uint32_t count)
{
    return SendNow(0, Wire::MenuBegin{serial, count});
}

bool Connection::MenuItem(const Wire::MenuItem& item)
{
    return SendNow(0, item);
}

bool Connection::MenuEnd(uint32_t serial)
{
    return SendNow(0, Wire::MenuEnd{serial});
}

bool Connection::MenuState(uint32_t serial, uint32_t id, uint32_t flags)
{
    return SendNow(0, Wire::MenuState{serial, id, flags});
}

bool Connection::AppMenuChoose(uint32_t app, uint32_t serial, uint32_t id)
{
    return SendNow(0, Wire::AppMenuChoose{app, serial, id});
}

bool Connection::Notify(const Wire::Notify& notify)
{
    return SendNow(0, notify);
}

bool Connection::SettingSet(uint32_t serial, const char* text)
{
    Wire::SettingSet body = {};
    body.serial = serial;
    Wire::CopyString(body.text, Wire::SettingTextLength, text);
    return SendNow(0, body);
}

bool Connection::SettingValue(uint32_t serial, const char* text)
{
    Wire::SettingValue body = {};
    body.serial = serial;
    Wire::CopyString(body.text, Wire::SettingTextLength, text);
    return SendNow(0, body);
}

bool Connection::ModesGet()
{
    const bool queued = Alive() && SendBare(Opcode::ModesGet, 0);
    Kick();
    return queued && Alive();
}

bool Connection::ModeSet(uint32_t width, uint32_t height)
{
    return SendNow(0, Wire::ModeSet{width, height});
}

bool Connection::ModeAnswer(bool keep)
{
    return SendNow(0, Wire::ModeAnswer{keep ? 1U : 0U});
}

bool Connection::RaiseWindow(uint32_t window)
{
    return SendNow(0, Wire::RaiseWindow{window, 0});
}

bool Connection::RegisterShortcut(uint32_t id, uint32_t code, uint32_t modifiers, uint32_t flags)
{
    return SendNow(0, Wire::RegisterShortcut{id, code, modifiers, flags});
}

bool Connection::SetLook(const Wire::SetLook& look)
{
    return SendNow(0, look);
}

bool Connection::Alive() const
{
    return m_state == State::Open;
}

bool Connection::Connected() const
{
    return m_state == State::Open || m_state == State::Lost;
}

void Connection::SetReconnect(bool on)
{
    m_reconnect = on;
}

bool Connection::Reconnecting() const
{
    return m_state == State::Lost || m_restoring;
}

DisconnectReason Connection::Reason() const
{
    return m_reason;
}

uint32_t Connection::ErrorCode() const
{
    return m_error_code;
}

const char* Connection::ErrorText() const
{
    return m_error_text;
}

int Connection::Descriptor() const
{
    return m_state != State::Dead ? m_peer->Descriptor() : -1;
}

bool Connection::HasOutput() const
{
    return !m_out.empty();
}

size_t Connection::QueuedBytes() const
{
    return m_out_bytes;
}

int64_t Connection::NowMilliseconds() const
{
    return m_peer->NowMilliseconds();
}

int64_t Connection::CompositorNow() const
{
    return m_compositor_now;
}

bool Connection::CompositorTimed() const
{
    return m_compositor_timed;
}

uint32_t Connection::Received() const
{
    return m_received;
}

uint32_t Connection::RequestsQueued() const
{
    return m_queued;
}

bool Connection::SendWait(uint64_t wake)
{
    // Only a compositor that sent Time before Welcome (a test build) accepts Wait; any other ends
    // the connection with NotPermitted.
    if (!m_compositor_timed)
    {
        return false;
    }
    if (wake != NoWake)
    {
        wake = std::min<uint64_t>(wake, INT64_MAX);
    }
    Wire::Wait wait = {};
    wait.received = m_received;
    wait.wake_low = wake == NoWake ? Wire::NoWake : static_cast<uint32_t>(wake);
    wait.wake_high = wake == NoWake ? Wire::NoWake : static_cast<uint32_t>(wake >> 32);
    return SendNow(0, wait);
}

bool Connection::Advance(uint32_t serial, uint32_t milliseconds)
{
    if (!m_compositor_timed)
    {
        return false;
    }
    return SendNow(0, Wire::Advance{serial, milliseconds});
}

bool Connection::Inject(const Wire::InjectKey& key)
{
    return Wire::ValidInjectKey(key) && SendNow(0, key);
}

bool Connection::Inject(const Wire::InjectPointer& pointer)
{
    return Wire::ValidInjectPointer(pointer) && SendNow(0, pointer);
}

bool Connection::CreateCaptureBuffer(uint32_t width, uint32_t height, CaptureBuffer* buffer)
{
    *buffer = {};
    uint64_t bytes = 0;
    if (!Wire::BufferBytes(width, height, &bytes) || !ReserveBuffer(bytes, false))
    {
        return false;
    }
    int descriptor = -1;
    uint32_t* pixels = nullptr;
    if (!m_peer->CreateMemory(bytes, &descriptor, &pixels) || pixels == nullptr)
    {
        ReturnBuffer(bytes);
        return false;
    }
    const uint32_t number = NextBuffer();
    if (!SendBuffer(number, Wire::CreateBuffer{width, height, Wire::FormatPremultipliedArgb},
                    descriptor))
    {
        m_peer->Unmap(pixels, bytes);
        ReturnBuffer(bytes);
        return false;
    }
    *buffer = {number, pixels, bytes};
    Kick();
    return true;
}

void Connection::DestroyCaptureBuffer(CaptureBuffer* buffer)
{
    if (buffer->pixels == nullptr)
    {
        return;
    }
    if (Alive())
    {
        SendBare(Wire::Opcode::DestroyBuffer, buffer->number);
        Kick();
    }
    m_peer->Unmap(buffer->pixels, buffer->bytes);
    ReturnBuffer(buffer->bytes);
    *buffer = {};
}

bool Connection::Capture(uint32_t serial, uint32_t buffer, const Wire::Capture& what)
{
    Wire::Capture request = what;
    request.serial = serial;
    request.buffer = buffer;
    return Wire::ValidCapture(request) && SendNow(0, request);
}

const ServerLimits& Connection::Limits() const
{
    return m_limits;
}

uint32_t Connection::OutputWidth() const
{
    return m_output_width;
}

uint32_t Connection::OutputHeight() const
{
    return m_output_height;
}

uint32_t Connection::OutputScale() const
{
    return m_output_scale;
}

uint32_t Connection::Theme() const
{
    return m_theme;
}

uint32_t Connection::Accent() const
{
    return m_accent;
}

uint32_t Connection::ThemeFlags() const
{
    return m_theme_flags;
}

Peer* Connection::PeerOf() const
{
    return m_peer;
}

bool Connection::Welcomed() const
{
    return m_state == State::Open && m_welcomed;
}

// A number is never reused: the server keeps a destroyed buffer's number while it still shows it.
uint32_t Connection::NextSurface()
{
    return ++m_last_surface;
}

uint32_t Connection::NextBuffer()
{
    return ++m_last_buffer;
}

void Connection::Register(Window* window)
{
    m_windows.push_back(window);
}

void Connection::Unregister(const Window* window)
{
    m_windows.erase(std::remove(m_windows.begin(), m_windows.end(), window), m_windows.end());
}

Window* Connection::FindWindow(uint32_t surface) const
{
    for (Window* window : m_windows)
    {
        if (window->Number() == surface)
        {
            return window;
        }
    }
    return nullptr;
}

size_t Connection::WindowCount() const
{
    return m_windows.size();
}

// A third buffer for one window must leave every other window room for its first two.
bool Connection::ReserveBuffer(uint64_t bytes, bool third)
{
    if (m_state != State::Open || m_buffers_live >= m_limits.max_buffers ||
        m_mapped_bytes + bytes > m_limits.max_mapped_bytes)
    {
        return false;
    }
    if (third)
    {
        uint32_t missing = 0;
        for (const Window* window : m_windows)
        {
            if (window->BufferCount() < 2)
            {
                missing += 2 - window->BufferCount();
            }
        }
        if (m_buffers_live + missing >= m_limits.max_buffers)
        {
            return false;
        }
    }
    ++m_buffers_live;
    m_mapped_bytes += bytes;
    return true;
}

void Connection::ReturnBuffer(uint64_t bytes)
{
    if (m_buffers_live > 0)
    {
        --m_buffers_live;
    }
    m_mapped_bytes -= std::min(m_mapped_bytes, bytes);
}

// Writing

bool Connection::Queue(const uint8_t* message, size_t size, int descriptor, bool with_descriptor)
{
    if (m_state != State::Open)
    {
        if (with_descriptor && descriptor >= 0)
        {
            m_peer->CloseDescriptor(descriptor);
        }
        return false;
    }
    if (m_out_bytes + size > MaxQueuedBytes)
    {
        if (with_descriptor && descriptor >= 0)
        {
            m_peer->CloseDescriptor(descriptor);
        }
        Fail(DisconnectReason::OutputFull, 0, "");
        return false;
    }
    if (with_descriptor || m_out.empty() || m_out.back().with_descriptor)
    {
        m_out.emplace_back();
    }
    Outgoing& entry = m_out.back();
    entry.bytes.insert(entry.bytes.end(), message, message + size);
    if (with_descriptor)
    {
        entry.descriptor = descriptor;
        entry.with_descriptor = true;
    }
    m_out_bytes += size;
    ++m_queued;
    return true;
}

bool Connection::SendBare(Opcode opcode, uint32_t object)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::EncodeBare(opcode, object, message, sizeof(message));
    return size != 0 && Queue(message, size, -1, false);
}

bool Connection::SendBuffer(uint32_t number, const Wire::CreateBuffer& body, int descriptor)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(number, body, message, sizeof(message));
    if (size == 0)
    {
        m_peer->CloseDescriptor(descriptor);
        return false;
    }
    return Queue(message, size, descriptor, true);
}

bool Connection::SendRaw(const uint8_t* bytes, size_t length)
{
    const bool queued = Queue(bytes, length, -1, false);
    Kick();
    return queued;
}

void Connection::Kick()
{
    if (m_state == State::Open)
    {
        WriteQueued();
    }
}

void Connection::WriteQueued()
{
    while (m_state == State::Open && !m_out.empty())
    {
        Outgoing& entry = m_out.front();
        const size_t left = entry.bytes.size() - entry.sent;
        size_t count = 0;
        const bool descriptor_first = entry.descriptor >= 0 && entry.sent == 0;
        const Peer::Io result =
            descriptor_first
                ? m_peer->WriteWithDescriptor(entry.bytes.data(), left, entry.descriptor, &count)
                : m_peer->Write(entry.bytes.data() + entry.sent, left, &count);
        if (result == Peer::Io::WouldBlock)
        {
            return;
        }
        if (result == Peer::Io::Closed)
        {
            BeginDrain();
            return;
        }
        if (result != Peer::Io::Done || count == 0 || count > left)
        {
            Fail(DisconnectReason::IoError, 0, "");
            return;
        }
        if (descriptor_first)
        {
            // Delivered with the first byte; the server holds its own reference.
            m_peer->CloseDescriptor(entry.descriptor);
            entry.descriptor = -1;
        }
        entry.sent += count;
        m_out_bytes -= count;
        if (entry.sent == entry.bytes.size())
        {
            m_out.pop_front();
        }
    }
}

bool Connection::Flush(int timeout_ms)
{
    if (m_state != State::Open)
    {
        return false;
    }
    WriteQueued();
    if (timeout_ms <= 0)
    {
        return m_state == State::Open && m_out.empty();
    }
    const int64_t deadline = m_peer->NowMilliseconds() + timeout_ms;
    while (m_state == State::Open && !m_out.empty())
    {
        const int64_t left = deadline - m_peer->NowMilliseconds();
        if (left <= 0)
        {
            break;
        }
        const uint32_t ready = m_peer->Wait(Peer::Writable, static_cast<int>(left));
        if ((ready & Peer::Broken) != 0)
        {
            BeginDrain();
            break;
        }
        WriteQueued();
    }
    return m_state == State::Open && m_out.empty();
}

void Connection::Close()
{
    // A failure not yet reported stays unreported: the program ended the connection itself.
    m_notify = false;
    Fail(DisconnectReason::Closed, 0, "");
}

void Connection::DropOutput()
{
    for (Outgoing& entry : m_out)
    {
        if (entry.descriptor >= 0)
        {
            m_peer->CloseDescriptor(entry.descriptor);
            entry.descriptor = -1;
        }
    }
    m_out.clear();
    m_out_bytes = 0;
}

// The server closed the socket, probably after an Error it sent first: nothing more can be written,
// but what it said is still to be read.
void Connection::BeginDrain()
{
    if (m_state != State::Open)
    {
        return;
    }
    m_state = State::Draining;
    DropOutput();
}

// Nothing here calls the listener: Fail runs inside any Window call, whose caller may be a handler
// that is about to destroy the window.
void Connection::Fail(DisconnectReason reason, uint32_t code, const char* text)
{
    if (m_state == State::Dead || Lose(reason))
    {
        return;
    }
    Die(reason, code, text);
}

void Connection::Die(DisconnectReason reason, uint32_t code, const char* text)
{
    m_state = State::Dead;
    m_reason = reason;
    m_error_code = code;
    m_notify = reason != DisconnectReason::Closed;
    Wire::CopyString(m_error_text, Wire::ErrorTextLength, text);
    DropOutput();
    m_peer->Close();
}

// Like Fail, this calls no listener.
bool Connection::Lose(DisconnectReason reason)
{
    if (m_state == State::Lost)
    {
        return reason != DisconnectReason::Closed;
    }
    if (!m_reconnect || m_attached || !(m_welcomed || m_restoring) ||
        (reason != DisconnectReason::PeerClosed && reason != DisconnectReason::IoError))
    {
        return false;
    }
    for (const Window* window : m_windows)
    {
        if (window->Role() == Wire::RoleLayer)
        {
            return false;
        }
    }
    const int64_t now = m_peer->NowMilliseconds();
    // A new compositor that ends before its Welcome is still the same loss.
    if (!m_restoring)
    {
        if (m_loss_count == MaxLosses && now - m_losses[0] < LossWindowMs)
        {
            return false;
        }
        if (m_loss_count == MaxLosses)
        {
            std::copy(m_losses + 1, m_losses + MaxLosses, m_losses);
            --m_loss_count;
        }
        m_losses[m_loss_count++] = now;
        m_give_up_at = now + ReconnectForMs;
        m_retry_delay = 0;
        m_loss_pending = true;
    }
    m_retry_at = now + m_retry_delay;
    m_state = State::Lost;
    m_restoring = false;
    m_welcomed = false;
    DropOutput();
    m_peer->Close();
    m_decoder = Wire::Decoder(Wire::Direction::Events);
    return true;
}

// What the old compositor can no longer say: popups end, the pointer and the keyboard leave.
void Connection::AnnounceLoss()
{
    m_loss_pending = false;
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        m_windows[index]->NoteLost();
    }
    const uint32_t pointer = std::exchange(m_pointer_surface, 0);
    const uint32_t keys = std::exchange(m_key_surface, 0);
    if (Window* window = FindWindow(pointer); window != nullptr && m_listener != nullptr)
    {
        m_listener->OnPointerLeave(window);
    }
    if (Window* window = FindWindow(keys); window != nullptr && m_listener != nullptr)
    {
        m_listener->OnKeyLeave(window);
    }
    // A listener call may destroy or create windows, so each round looks again.
    for (bool ended = true; ended && m_state == State::Lost;)
    {
        ended = false;
        for (Window* window : m_windows)
        {
            if (window->Role() != Wire::RoleWindow && !window->Ended())
            {
                window->NoteEnded();
                ended = true;
                if (m_listener != nullptr)
                {
                    m_listener->OnPopupDone(window);
                }
                break;
            }
        }
    }
}

void Connection::Search(int timeout_ms)
{
    if (m_loss_pending)
    {
        AnnounceLoss();
    }
    if (m_state != State::Lost)
    {
        return;
    }
    const int64_t now = m_peer->NowMilliseconds();
    if (now >= m_give_up_at)
    {
        Die(DisconnectReason::PeerClosed, 0, "");
        return;
    }
    // A draw in progress holds a pointer into a buffer Restore would replace.
    const bool drawing = std::any_of(m_windows.begin(), m_windows.end(), [](const Window* window)
                                     { return window->DrawingBuffer() != 0; });
    if (now < m_retry_at || drawing)
    {
        const int64_t left = std::max<int64_t>(m_retry_at - now, drawing ? 1 : 0);
        const int64_t wait = timeout_ms < 0 ? left : std::min<int64_t>(left, timeout_ms);
        m_watch_ready |= m_peer->Wait(0, static_cast<int>(wait)) &
                         (Peer::WatchReadable | Peer::WatchWritable | Peer::WatchBroken);
        if (drawing || m_peer->NowMilliseconds() < m_retry_at)
        {
            return;
        }
    }
    const Peer::Rejoin joined = m_peer->Reconnect();
    m_retry_delay = std::min<int64_t>(m_retry_delay == 0 ? 50 : m_retry_delay * 2, 1000);
    m_retry_at = m_peer->NowMilliseconds() + m_retry_delay;
    if (joined == Peer::Rejoin::Never)
    {
        Die(DisconnectReason::PeerClosed, 0, "");
    }
    else if (joined == Peer::Rejoin::Joined)
    {
        m_state = State::Open;
        m_restoring = true;
        // Wait messages count from the connection's start.
        m_received = 0;
        m_queued = 0;
        if (SendHello())
        {
            Kick();
        }
    }
}

void Connection::Restore()
{
    m_restoring = false;
    m_buffers_live = 0;
    m_mapped_bytes = 0;
    for (size_t index = 0; index < m_windows.size(); ++index)
    {
        m_windows[index]->Restore();
    }
    Kick();
    if (m_state == State::Open && m_listener != nullptr)
    {
        m_listener->OnReconnected();
    }
}

bool Connection::SendHello()
{
    Wire::Hello hello = {};
    hello.magic = Wire::Magic;
    hello.version = Wire::Version;
    Wire::CopyString(hello.app_id, Wire::AppIdLength, m_app_id);
    return Send(0, hello);
}

void Connection::Deliver()
{
    if (!m_notify)
    {
        return;
    }
    m_notify = false;
    if (m_listener != nullptr)
    {
        m_listener->OnDisconnected(m_reason, m_error_code, m_error_text);
    }
}

// Reading

bool Connection::Open(const char* app_id, int timeout_ms)
{
    if (m_state != State::Open || m_hello_sent)
    {
        return false;
    }
    m_hello_sent = true;
    Wire::CopyString(m_app_id, Wire::AppIdLength, app_id != nullptr ? app_id : "");
    if (!SendHello())
    {
        Deliver();
        return false;
    }
    const int64_t deadline =
        m_peer->NowMilliseconds() + (timeout_ms >= 0 ? timeout_ms : DefaultOpenTimeoutMs);
    while (m_state != State::Dead && !m_welcomed)
    {
        const int64_t left = deadline - m_peer->NowMilliseconds();
        if (left <= 0)
        {
            Fail(DisconnectReason::Timeout, 0, "");
            Deliver();
            return false;
        }
        Dispatch(static_cast<int>(std::min<int64_t>(left, 1 << 30)));
    }
    Deliver();
    return m_state == State::Open && m_welcomed;
}

void Connection::Watch(int descriptor, uint32_t interest)
{
    m_peer->Watch(descriptor, interest);
}

void Connection::WatchReaders(const int* descriptors, size_t count)
{
    m_peer->WatchReaders(descriptors, count);
}

bool Connection::WatchReady() const
{
    return m_watch_ready != 0;
}

uint32_t Connection::TakeWatchReady()
{
    const uint32_t ready = m_watch_ready;
    m_watch_ready = 0;
    return ready;
}

int Connection::Dispatch(int timeout_ms)
{
    int handled = 0;
    if (m_state == State::Lost)
    {
        Search(timeout_ms);
    }
    else
    {
        handled = DispatchOnce(timeout_ms);
        if (m_loss_pending)
        {
            AnnounceLoss();
        }
        if (m_restoring && m_welcomed && m_state == State::Open)
        {
            Restore();
        }
        else if (m_restoring && m_peer->NowMilliseconds() >= m_give_up_at)
        {
            m_restoring = false;
            Die(DisconnectReason::Timeout, 0, "");
        }
    }
    if (m_state == State::Dead)
    {
        Deliver();
        return -1;
    }
    return handled;
}

int Connection::DispatchOnce(int timeout_ms)
{
    if (m_state == State::Open)
    {
        WriteQueued();
    }
    if (m_state == State::Draining)
    {
        return Drain();
    }
    if (m_state == State::Dead)
    {
        return -1;
    }
    const uint32_t interest = Peer::Readable | (m_out.empty() ? 0 : Peer::Writable);
    uint32_t ready = m_peer->Wait(interest, timeout_ms);
    m_watch_ready |= ready & (Peer::WatchReadable | Peer::WatchWritable | Peer::WatchBroken);
    // An error or hang-up may come with a last Error event still to read.
    if ((ready & Peer::Broken) != 0)
    {
        ready |= Peer::Readable;
    }
    if ((ready & Peer::Writable) != 0)
    {
        WriteQueued();
    }
    if (m_state == State::Draining)
    {
        return Drain();
    }
    int handled = 0;
    if (m_state == State::Open && (ready & Peer::Readable) != 0)
    {
        handled = ReadAvailable();
    }
    return handled;
}

// Reads without waiting until the server's Error or the end of the stream. A peer that has
// nothing left to say, whatever it closed, ends the connection here, so this never waits.
int Connection::Drain()
{
    m_read_idle = false;
    const int handled = ReadAvailable();
    if (m_state == State::Draining && m_read_idle)
    {
        Fail(DisconnectReason::PeerClosed, 0, "");
    }
    return handled;
}

int Connection::ReadAvailable()
{
    int handled = 0;
    size_t budget = MaxReadPerDispatch;
    while (m_state != State::Dead && m_state != State::Lost && budget > 0)
    {
        uint8_t bytes[ReadChunk];
        size_t count = 0;
        const Peer::Io result = m_peer->Read(bytes, sizeof(bytes), &count);
        if (result == Peer::Io::WouldBlock)
        {
            m_read_idle = true;
            break;
        }
        if (result == Peer::Io::Closed)
        {
            Fail(DisconnectReason::PeerClosed, 0, "");
            break;
        }
        if (result != Peer::Io::Done || count == 0 || count > sizeof(bytes))
        {
            Fail(DisconnectReason::IoError, 0, "");
            break;
        }
        budget -= std::min(budget, count);
        size_t offset = 0;
        while (m_state != State::Dead && m_state != State::Lost && offset < count)
        {
            const size_t taken = m_decoder.Feed(bytes + offset, count - offset);
            offset += taken;
            bool progressed = taken > 0;
            while (m_state != State::Dead && m_state != State::Lost)
            {
                Wire::Message message;
                const Wire::DecodeStatus status = m_decoder.Next(&message);
                if (status == Wire::DecodeStatus::Need)
                {
                    break;
                }
                progressed = true;
                if (status == Wire::DecodeStatus::Bad)
                {
                    Fail(DisconnectReason::BadMessage, 0, "");
                    break;
                }
                ++handled;
                if (!Handle(message))
                {
                    Fail(DisconnectReason::BadMessage, 0, "");
                }
            }
            if (!progressed && m_state != State::Lost)
            {
                Fail(DisconnectReason::BadMessage, 0, "");
            }
        }
    }
    return handled;
}

bool Connection::OnWelcome(const Wire::Welcome& welcome)
{
    if (welcome.version != Wire::Version)
    {
        return false;
    }
    // The Shell role's limits are the larger ones; the server sends the client's own.
    m_limits.max_surfaces = std::min(welcome.max_surfaces, Wire::MaxShellSurfaces);
    m_limits.max_buffers = std::min(welcome.max_buffers, Wire::MaxShellBuffers);
    m_limits.max_buffer_side = std::min(welcome.max_buffer_side, Wire::MaxBufferSide);
    m_limits.max_buffer_pixels = std::min(welcome.max_buffer_pixels, Wire::MaxBufferPixels);
    m_limits.max_mapped_bytes = std::min(welcome.max_mapped_bytes, Wire::MaxShellMappedBytes);
    m_limits.max_damage = std::min(welcome.max_damage, Wire::MaxPendingDamage);
    if (m_limits.max_surfaces == 0 || m_limits.max_buffers == 0 || m_limits.max_buffer_side == 0 ||
        m_limits.max_buffer_pixels == 0 || m_limits.max_mapped_bytes == 0 ||
        m_limits.max_damage == 0)
    {
        return false;
    }
    m_welcomed = true;
    return true;
}

bool Connection::Handle(const Wire::Message& message)
{
    const Wire::Body& body = message.body;
    ++m_received;
    if (message.opcode == Opcode::Error)
    {
        Fail(DisconnectReason::ServerError, body.error.code, body.error.text);
        return true;
    }
    if (m_state != State::Open)
    {
        return true; // only the server's Error matters once the socket cannot be written
    }
    if (message.opcode == Opcode::Time)
    {
        if (body.time.now_high >= 0x80000000U)
        {
            return false;
        }
        const int64_t now = static_cast<int64_t>((static_cast<uint64_t>(body.time.now_high) << 32) |
                                                 body.time.now_low);
        m_compositor_now = std::max(m_compositor_now, now);
        m_compositor_timed = m_compositor_timed || !m_welcomed;
        return true;
    }
    if (!m_welcomed)
    {
        return message.opcode == Opcode::Welcome && OnWelcome(body.welcome);
    }
    switch (message.opcode)
    {
    case Opcode::Captured:
        if (!Wire::ValidCaptured(body.captured))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnCaptured(body.captured);
        }
        return true;
    case Opcode::Injected:
        if (!Wire::ValidInjected(body.injected))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnInjected(body.injected);
        }
        return true;
    case Opcode::Advanced:
        if (!Wire::ValidAdvanced(body.advanced))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnAdvanced(body.advanced);
        }
        return true;
    case Opcode::Welcome:
        return false;
    case Opcode::Output:
        m_output_width = body.output.width;
        m_output_height = body.output.height;
        m_output_scale = body.output.scale;
        if (m_listener != nullptr)
        {
            m_listener->OnOutput(m_output_width, m_output_height, m_output_scale);
        }
        return true;
    case Opcode::Theme:
        m_theme = body.theme.theme;
        m_accent = body.theme.accent;
        m_theme_flags = body.theme.flags;
        if (m_listener != nullptr)
        {
            m_listener->OnTheme(m_theme, m_accent, m_theme_flags);
        }
        return true;
    case Opcode::Ping:
        Send(0, Wire::Pong{body.ping.serial});
        Kick();
        return true;
    case Opcode::Release:
        for (Window* window : m_windows)
        {
            if (window->NoteRelease(message.object))
            {
                if (m_listener != nullptr)
                {
                    m_listener->OnRelease(window);
                }
                break;
            }
        }
        return true;
    case Opcode::PopupDone:
    case Opcode::LayerDone:
        return HandlePopupDone(message.object);
    case Opcode::QuitRequested:
        if (m_listener != nullptr)
        {
            m_listener->OnQuitRequested();
        }
        return true;
    case Opcode::OpenDocument:
        if (m_listener != nullptr)
        {
            m_listener->OnOpenDocument(message.body.open_document);
        }
        return true;
    case Opcode::OpenWindow:
        if (m_listener != nullptr)
        {
            m_listener->OnOpenWindow();
        }
        return true;
    case Opcode::TaskApp:
        if (m_tasks_listener != nullptr)
        {
            m_tasks_listener->OnTaskApp(message.object, message.body.task_app);
        }
        return true;
    case Opcode::TaskAppGone:
        if (m_tasks_listener != nullptr)
        {
            m_tasks_listener->OnTaskAppGone(message.object);
        }
        return true;
    case Opcode::ShellState:
    case Opcode::ShellWindow:
    case Opcode::ShellWindowGone:
    case Opcode::ShellApp:
    case Opcode::ShellAppGone:
    case Opcode::ShellHint:
    case Opcode::AppMenuBegin:
    case Opcode::AppMenuItem:
    case Opcode::AppMenuEnd:
    case Opcode::AppMenuState:
    case Opcode::Notification:
    case Opcode::AppSetting:
    case Opcode::Shortcut:
    case Opcode::BackgroundPress:
        return DeliverShellEvent(message, m_shell_listener);
    case Opcode::NotifyActivated:
        if (m_listener != nullptr)
        {
            m_listener->OnNotifyActivated(message.body.notify_activated.id);
        }
        return true;
    case Opcode::MenuChosen:
        if (m_listener != nullptr)
        {
            m_listener->OnMenuChosen(message.body.menu_chosen.serial, message.body.menu_chosen.id);
        }
        return true;
    case Opcode::SettingChanged:
        if (m_listener != nullptr && Wire::ValidSettingValue(message.body.setting_value))
        {
            m_listener->OnSettingChanged(message.body.setting_value);
        }
        return true;
    case Opcode::Modes:
        if (!Wire::ValidModes(message.body.modes))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnModes(message.body.modes);
        }
        return true;
    case Opcode::ModeResult:
        if (!Wire::ValidModeResult(message.body.mode_result))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnModeResult(message.body.mode_result);
        }
        return true;
    case Opcode::AccessState:
        if (!Wire::ValidAccessState(message.body.access_state))
        {
            return false;
        }
        if (m_listener != nullptr)
        {
            m_listener->OnAccessState(message.body.access_state.flags);
        }
        return true;
    case Opcode::RelayAccessQuery:
        if (!Wire::ValidAccessQuery(message.body.access_query))
        {
            return false;
        }
        if (m_listener == nullptr ||
            !m_listener->OnAccessQuery(message.object, message.body.access_query))
        {
            RefuseQuery(message.object, message.body.access_query);
            Kick();
        }
        return true;
    case Opcode::RelayAccessAction:
        if (!Wire::ValidAccessAction(message.body.access_action))
        {
            return false;
        }
        if (m_listener == nullptr ||
            !m_listener->OnAccessAction(message.object, message.body.access_action))
        {
            Send(message.object,
                 Wire::AccessDone{message.body.access_action.serial, Wire::AccessRefused});
            Kick();
        }
        return true;
    case Opcode::ClipboardData:
        if (m_listener != nullptr && Wire::ValidClipboardChunk(message.body.clipboard_set))
        {
            m_listener->OnClipboardData(message.body.clipboard_set);
        }
        else if (m_listener != nullptr && Wire::ValidDragChunk(message.body.clipboard_set))
        {
            m_listener->OnDragData(message.body.clipboard_set);
        }
        return true;
    case Opcode::DragEnd:
        if (m_listener != nullptr)
        {
            m_listener->OnDragEnd(message.body.drag_end);
        }
        return true;
    default:
        return HandleWindowEvent(message);
    }
}

// A program with no provider answers the reader's query with its kind of reply and the status
// Refused, so the reader does not wait for the timeout.
void Connection::RefuseQuery(uint32_t surface, const Wire::AccessQuery& query)
{
    const uint32_t serial = query.serial;
    switch (query.kind)
    {
    case Wire::QueryChildren:
    {
        Wire::AccessChildren body = {};
        body.serial = serial;
        body.status = Wire::AccessRefused;
        Send(surface, body);
        break;
    }
    case Wire::QueryString:
    {
        Wire::AccessString body = {};
        body.serial = serial;
        body.status = Wire::AccessRefused;
        Send(surface, body);
        break;
    }
    case Wire::QueryRectangles:
    case Wire::QueryUnitRange:
    {
        Wire::AccessRange body = {};
        body.serial = serial;
        body.status = Wire::AccessRefused;
        Send(surface, body);
        break;
    }
    default:
    {
        Wire::AccessNode body = {};
        body.serial = serial;
        body.status = Wire::AccessRefused;
        Send(surface, body);
        break;
    }
    }
}

bool Connection::HandlePopupDone(uint32_t surface)
{
    Window* window = FindWindow(surface);
    if (window == nullptr)
    {
        return true; // destroyed meanwhile
    }
    if (window->Role() == Wire::RoleWindow)
    {
        return false;
    }
    if (window->Ended())
    {
        return true;
    }
    window->NoteEnded();
    if (m_listener != nullptr)
    {
        m_listener->OnPopupDone(window);
    }
    return true;
}

bool Connection::HandleWindowEvent(const Wire::Message& message)
{
    const Wire::Body& body = message.body;
    Window* window = FindWindow(message.object);
    if (window == nullptr)
    {
        return true; // for a window that is gone: the event was already on its way
    }
    Listener* listener = m_listener;
    switch (message.opcode)
    {
    case Opcode::Configure:
        window->NoteConfigure(body.configure.serial, body.configure.width, body.configure.height,
                              body.configure.state);
        if (listener != nullptr)
        {
            listener->OnConfigure(window, body.configure.serial, body.configure.width,
                                  body.configure.height, body.configure.state);
        }
        return true;
    case Opcode::Close:
        if (listener != nullptr)
        {
            listener->OnCloseRequest(window);
        }
        return true;
    case Opcode::Frame:
        if (listener != nullptr)
        {
            listener->OnFrame(window, body.frame.time);
        }
        return true;
    case Opcode::PointerEnter:
        m_pointer_surface = window->Number();
        if (listener != nullptr)
        {
            listener->OnPointerEnter(window, body.pointer_enter.x, body.pointer_enter.y);
        }
        return true;
    case Opcode::PointerLeave:
        m_pointer_surface = 0;
        if (listener != nullptr)
        {
            listener->OnPointerLeave(window);
        }
        return true;
    case Opcode::PointerMotion:
        if (listener != nullptr)
        {
            listener->OnPointerMotion(window, body.pointer_motion.x, body.pointer_motion.y,
                                      body.pointer_motion.time);
        }
        return true;
    case Opcode::PointerButton:
        if (body.pointer_button.pressed > 1)
        {
            return false;
        }
        if (listener != nullptr)
        {
            listener->OnPointerButton(window, body.pointer_button.button,
                                      body.pointer_button.pressed != 0, body.pointer_button.time,
                                      body.pointer_button.modifiers);
        }
        return true;
    case Opcode::DragEnter:
        if (listener != nullptr)
        {
            listener->OnDragEnter(window, body.drag_enter);
        }
        return true;
    case Opcode::DragMotion:
        if (listener != nullptr)
        {
            listener->OnDragMotion(window, body.drag_motion);
        }
        return true;
    case Opcode::DragLeave:
        if (listener != nullptr)
        {
            listener->OnDragLeave(window);
        }
        return true;
    case Opcode::DragDrop:
        if (listener != nullptr)
        {
            listener->OnDragDrop(window, body.drag_drop);
        }
        return true;
    case Opcode::PointerScroll:
        if (listener != nullptr)
        {
            listener->OnPointerScroll(window, body.pointer_scroll.horizontal,
                                      body.pointer_scroll.vertical, body.pointer_scroll.time);
        }
        return true;
    case Opcode::KeyEnter:
        m_key_surface = window->Number();
        if (listener != nullptr)
        {
            listener->OnKeyEnter(window, body.key_enter.modifiers);
        }
        return true;
    case Opcode::KeyLeave:
        m_key_surface = 0;
        if (listener != nullptr)
        {
            listener->OnKeyLeave(window);
        }
        return true;
    case Opcode::Key:
        if (body.key.kind > Wire::KeyRepeat)
        {
            return false;
        }
        if (listener != nullptr)
        {
            listener->OnKey(window, body.key.code, body.key.kind, body.key.modifiers,
                            body.key.time);
        }
        return true;
    default:
        return false;
    }
}

} // namespace FeatherOS::Desktop
