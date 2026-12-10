#include "user/uitest/run.h"

#include "user/uitest/finder.h"

namespace FeatherOS::UITestCore
{

namespace
{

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
