#include "user/uitest/run.h"

#include "user/graphics/png.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"
#include "user/uitest/finder.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

namespace FeatherOS::UITestCore
{

namespace
{

namespace D = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;

constexpr int64_t DefaultWaitMs = 5000;

std::string WindowHeader(const WindowInfo& window)
{
    return "== " + UI::DumpEscaped(window.app) + " \"" + UI::DumpEscaped(window.title) + "\"\n";
}

bool Resolve(GuestBackend& backend, const Command& command, int64_t default_ms, Match* match,
             Outcome* outcome)
{
    const int64_t limit = command.timeout_ms >= 0 ? command.timeout_ms : default_ms;
    std::string failure;
    const bool unique = [&]
    {
        if (limit > 0 && !Wait(
                             backend, [&] { return Search(backend, command.path).size() == 1; },
                             limit, command.path, &failure))
        {
            return false;
        }
        return Find(backend, command.path, match, &failure);
    }();
    if (!unique)
    {
        outcome->code = 1;
        outcome->err = failure;
    }
    return unique;
}

void Perform(GuestBackend& backend, const Command& command, UI::Action action, int32_t value,
             const std::string& text, Outcome* outcome)
{
    Match match;
    if (!Resolve(backend, command, 0, &match, outcome))
    {
        return;
    }
    if (match.whole)
    {
        outcome->code = 2;
        outcome->err = "an element's path is needed, not a window's: " + command.path + "\n";
        return;
    }
    const Desktop::AccessResult result = backend.Perform(match.node, action, value, text);
    if (result != Desktop::AccessResult::Ok)
    {
        outcome->code = result == Desktop::AccessResult::NoSuchNode ? 1 : 2;
        outcome->err = command.path + ": " + Desktop::AccessResultName(result) + "\n";
    }
}

void Dump(GuestBackend& backend, const Command& command, Outcome* outcome)
{
    if (command.desktop)
    {
        outcome->out = DumpNodes(backend.DesktopTree(), command.bounds);
        return;
    }
    const std::vector<WindowInfo> windows = backend.WindowsOf(command.app);
    if (windows.empty())
    {
        outcome->code = 1;
        outcome->err = command.app.empty() ? "no window\n"
                                           : "no program or window is named \"" +
                                                 UI::DumpEscaped(command.app) + "\"\n";
        return;
    }
    for (const WindowInfo& window : windows)
    {
        outcome->out += WindowHeader(window) + DumpNodes(backend.Tree(window), command.bounds);
    }
}

void FocusedNodes(GuestBackend& backend, Outcome* outcome)
{
    bool any = false;
    for (const WindowInfo& window : backend.WindowsOf(""))
    {
        std::vector<Node> focused;
        for (const Node& node : backend.Tree(window))
        {
            if ((node.states & UI::Mask(UI::State::Focused)) != 0)
            {
                focused.push_back(node);
            }
        }
        if (!focused.empty())
        {
            any = true;
            outcome->out += WindowHeader(window) + DumpNodes(focused, false);
        }
    }
    if (!any)
    {
        outcome->code = 1;
        outcome->err = "nothing has the focus\n";
    }
}

class FileSink final : public Graphics::ByteSink
{
public:
    explicit FileSink(int descriptor) : m_descriptor(descriptor) {}

    bool Write(const uint8_t* bytes, size_t count) override
    {
        while (count > 0)
        {
            const ssize_t written = write(m_descriptor, bytes, count);
            if (written < 0 && errno == EINTR)
            {
                continue;
            }
            if (written <= 0)
            {
                m_error = written < 0 ? errno : ENOSPC;
                return false;
            }
            bytes += written;
            count -= static_cast<size_t>(written);
        }
        return true;
    }

    int Error() const
    {
        return m_error;
    }

private:
    int m_descriptor;
    int m_error = 0;
};

const char* CaptureReason(uint32_t status)
{
    switch (status)
    {
    case W::CaptureClosed:
        return "the screen is closed";
    case W::CaptureNoWindow:
        return "no such window on the screen";
    case W::CaptureEmpty:
        return "the area is off the screen";
    default:
        return "no picture";
    }
}

bool SavePng(const std::string& path, const Graphics::PngImage& image, std::string* why)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (descriptor < 0)
    {
        *why = strerror(errno);
        return false;
    }
    FileSink sink(descriptor);
    const Graphics::PngResult result = Graphics::WritePng(image, &sink);
    const int closed = close(descriptor) == 0 ? 0 : errno;
    const int error = sink.Error() != 0 ? sink.Error() : closed;
    if (error != 0)
    {
        *why = strerror(error);
        return false;
    }
    if (result != Graphics::PngResult::Ok)
    {
        *why = "the picture cannot be encoded";
        return false;
    }
    return true;
}

void Screenshot(GuestBackend& backend, const Command& command, Outcome* outcome)
{
    D::TesterCamera* camera = backend.Camera();
    if (camera == nullptr)
    {
        outcome->code = 2;
        outcome->err = "uitest: no screenshots here\n";
        return;
    }
    backend.Settle();
    W::Capture what = {};
    what.kind = W::CaptureScreen;
    if (!command.app.empty())
    {
        const std::vector<WindowInfo> windows = backend.WindowsOf(command.app);
        if (windows.size() != 1)
        {
            outcome->code = 1;
            outcome->err = "uitest: " + std::to_string(windows.size()) + " windows of " +
                           command.app + ", one is needed\n";
            return;
        }
        what.kind = W::CaptureWindow;
        what.window = windows.front().handle;
        what.flags = command.shadow ? 0 : W::CaptureNoShadow;
    }
    W::Captured answer = {};
    const D::AccessResult took = camera->Take(what, &answer);
    if (took != D::AccessResult::Ok || answer.status != W::CaptureDone)
    {
        const bool refused = took == D::AccessResult::Refused ||
                             (took == D::AccessResult::Ok && answer.status == W::CaptureClosed);
        outcome->code = refused ? 2 : 1;
        outcome->err = std::string("uitest: screenshot: ") +
                       (took == D::AccessResult::Ok ? CaptureReason(answer.status)
                                                    : D::AccessResultName(took)) +
                       "\n";
        return;
    }
    const auto width = static_cast<int32_t>(answer.width);
    const auto height = static_cast<int32_t>(answer.height);
    const Graphics::PngImage image = {camera->Pixels(), width, height, width,
                                      (answer.flags & W::CapturedOpaque) != 0
                                          ? Graphics::PixelFormat::Xrgb
                                          : Graphics::PixelFormat::PremultipliedArgb};
    std::string why;
    if (!SavePng(command.file, image, &why))
    {
        outcome->code = 1;
        outcome->err = "uitest: cannot write " + command.file + ": " + why + "\n";
        return;
    }
    // Every byte counts, as in the host harness' picture of the same window.
    const Graphics::Surface picture = Graphics::Surface::View(
        camera->Pixels(), width, height, Graphics::PixelFormat::PremultipliedArgb);
    char line[80];
    snprintf(line, sizeof(line), "uitest: screenshot %dx%d checksum 0x%08x\n", width, height,
             static_cast<unsigned>(picture.Checksum()));
    outcome->out = line;
}

bool PlaceOf(GuestBackend& backend, const Command& command, const Target& target, UI::Point* at,
             Outcome* outcome)
{
    if (target.path.empty())
    {
        *at = {target.x, target.y};
        return true;
    }
    Command one = command;
    one.path = target.path;
    Match match;
    if (!Resolve(backend, one, 0, &match, outcome))
    {
        return false;
    }
    if (match.whole)
    {
        outcome->code = 2;
        outcome->err = "an element's path is needed, not a window's: " + target.path + "\n";
        return false;
    }
    UI::Rectangle screen{0, 0, 0, 0};
    if (!backend.ScreenRect(match.node, &screen))
    {
        outcome->code = 1;
        outcome->err = target.path + ": not on the screen\n";
        return false;
    }
    const auto centre = [](int32_t from, int32_t length)
    {
        return static_cast<int32_t>(std::clamp<int64_t>(
            int64_t{from} + length / 2, -Graphics::Region::Limit, Graphics::Region::Limit));
    };
    *at = {centre(screen.x, screen.width), centre(screen.y, screen.height)};
    return true;
}

// Every event is sent even after one that was not done, so that what was pressed is released.
template <typename Body>
void Send(D::TesterInput& input, const std::vector<Body>& events, Outcome* outcome)
{
    for (const Body& event : events)
    {
        uint32_t status = 0;
        const D::AccessResult sent = input.Send(event, &status);
        const char* why = nullptr;
        if (sent != D::AccessResult::Ok)
        {
            why = D::AccessResultName(sent);
        }
        else if (status == W::InjectHidden)
        {
            why = "the screen is hidden";
        }
        else if (status == W::InjectRefused)
        {
            why = "refused on a Full Disk Access dialog";
        }
        else if (status != W::InjectDone)
        {
            why = "another tester is injecting";
        }
        if (why != nullptr && outcome->code == 0)
        {
            outcome->code = 2;
            outcome->err = std::string("uitest: input: ") + why + "\n";
        }
        if (sent != D::AccessResult::Ok)
        {
            return;
        }
    }
}

void Inject(GuestBackend& backend, const Command& command, Outcome* outcome)
{
    D::TesterInput* input = backend.Input();
    if (input == nullptr)
    {
        outcome->code = 2;
        outcome->err = "uitest: no input here\n";
        return;
    }
    backend.Settle();
    if (command.verb == Verb::Key)
    {
        for (const Chord& chord : command.chords)
        {
            Send(*input, ChordEvents(chord), outcome);
        }
    }
    else
    {
        // Both places are found before anything is pressed.
        std::vector<UI::Point> places(command.targets.size());
        for (size_t at = 0; at < command.targets.size(); ++at)
        {
            if (!PlaceOf(backend, command, command.targets[at], &places[at], outcome))
            {
                return;
            }
        }
        if (command.verb == Verb::Click)
        {
            Send(*input, ClickEvents(places[0].x, places[0].y, command.right, command.twice),
                 outcome);
        }
        else
        {
            Send(*input, DragEvents(places[0].x, places[0].y, places[1].x, places[1].y), outcome);
        }
    }
    backend.Settle();
}

} // namespace

Outcome Run(GuestBackend& backend, const Command& command)
{
    Outcome outcome;
    switch (command.verb)
    {
    case Verb::Dump:
        Dump(backend, command, &outcome);
        break;
    case Verb::Wait:
    {
        const int64_t limit = command.timeout_ms >= 0 ? command.timeout_ms : DefaultWaitMs;
        std::string failure;
        const bool done = command.has_state
                              ? WaitForState(backend, command.path, command.state, limit, &failure)
                              : Wait(
                                    backend, [&] { return Exists(backend, command.path); }, limit,
                                    command.path, &failure);
        if (done)
        {
            Match match;
            if (Find(backend, command.path, &match, nullptr) && !match.whole)
            {
                outcome.out = DumpNodes({match.node}, false);
            }
        }
        else
        {
            outcome.code = 1;
            outcome.err = failure;
        }
        break;
    }
    case Verb::Do:
        Perform(backend, command, command.action, command.value, command.text, &outcome);
        break;
    case Verb::Focus:
        if (command.path.empty())
        {
            FocusedNodes(backend, &outcome);
        }
        else
        {
            Perform(backend, command, UI::Action::Focus, 0, std::string(), &outcome);
        }
        break;
    case Verb::Advance:
    {
        const int64_t start = backend.Now();
        // Every step moves time or adds skew; the bound keeps a backend that does neither from
        // hanging the run.
        const int64_t bound = command.timeout_ms / GuestBackend::StepMs + 8;
        for (int64_t steps = 0; steps < bound && backend.Now() - start < command.timeout_ms;
             ++steps)
        {
            backend.Step();
        }
        break;
    }
    case Verb::Text:
    {
        Match match;
        if (Resolve(backend, command, 0, &match, &outcome))
        {
            const Node& node = match.node;
            outcome.out = (node.states & UI::Mask(UI::State::Protected)) != 0
                              ? std::string("\n")
                              : (node.value.empty() ? node.name : node.value) + "\n";
        }
        break;
    }
    case Verb::Screenshot:
        Screenshot(backend, command, &outcome);
        break;
    case Verb::Key:
    case Verb::Click:
    case Verb::Drag:
        Inject(backend, command, &outcome);
        break;
    }
    const std::string failure = backend.TakeFailure();
    if (!failure.empty())
    {
        outcome.err += "uitest: " + failure + "\n";
        // What was read may be short because a query failed, so "not found" would be a guess.
        outcome.code = 2;
    }
    return outcome;
}

} // namespace FeatherOS::UITestCore
