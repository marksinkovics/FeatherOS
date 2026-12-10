#include "user/uitest/finder.h"

namespace FeatherOS::UITestCore
{

std::string Trees(Backend& backend, const std::string& app)
{
    std::vector<WindowInfo> windows = backend.WindowsOf(app);
    std::string text = windows.empty() ? "no program or window is named \"" + UI::DumpEscaped(app) +
                                             "\"; every window follows\n"
                                       : "";
    if (windows.empty())
    {
        windows = backend.WindowsOf("");
    }
    for (const WindowInfo& window : windows)
    {
        text += "== " + UI::DumpEscaped(window.app) + " \"" + UI::DumpEscaped(window.title) +
                "\"\n" + DumpNodes(backend.Tree(window));
    }
    return text;
}

std::vector<Match> Search(Backend& backend, const std::string& path)
{
    const Path parsed = ParsePath(path);
    std::vector<Match> found;
    for (const WindowInfo& window : backend.WindowsOf(parsed.app))
    {
        if (parsed.segments.empty())
        {
            Match match;
            match.window = window;
            match.whole = true;
            match.node.role = UI::Role::Window;
            match.node.name = window.title;
            match.node.window = window.handle;
            found.push_back(match);
            continue;
        }
        const std::vector<Node> tree = backend.Tree(window);
        const std::vector<bool> hit = MatchPath(parsed, tree);
        for (size_t at = 0; at < tree.size(); ++at)
        {
            if (hit[at] && tree[at].surface != 0)
            {
                Match match;
                match.window = window;
                match.node = tree[at];
                found.push_back(match);
            }
        }
    }
    return found;
}

bool Find(Backend& backend, const std::string& path, Match* match, std::string* failure)
{
    const std::vector<Match> found = Search(backend, path);
    if (found.size() != 1)
    {
        if (failure != nullptr)
        {
            *failure =
                (found.empty() ? "no element at "
                               : "ambiguous, " + std::to_string(found.size()) + " elements at ") +
                path + "\n" + Trees(backend, path.substr(0, path.find('/')));
        }
        return false;
    }
    if (match != nullptr)
    {
        *match = found.front();
    }
    return true;
}

bool Exists(Backend& backend, const std::string& path)
{
    return !Search(backend, path).empty();
}

bool Wait(Backend& backend, const std::function<bool()>& done, int64_t limit_ms,
          const std::string& what, std::string* failure)
{
    const int64_t start = backend.Now();
    while (!done())
    {
        if (backend.Now() - start >= limit_ms)
        {
            if (failure != nullptr)
            {
                *failure = what + " did not happen within " + std::to_string(limit_ms) +
                           " ms of virtual time\n" + Trees(backend, "");
            }
            return false;
        }
        backend.Step();
    }
    return true;
}

bool WaitFor(Backend& backend, const std::function<bool()>& predicate, int64_t limit_ms,
             std::string* failure)
{
    return Wait(backend, predicate, limit_ms, "the condition", failure);
}

bool WaitForState(Backend& backend, const std::string& path, UI::State state, int64_t limit_ms,
                  std::string* failure)
{
    return Wait(
        backend,
        [&]
        {
            const std::vector<Match> found = Search(backend, path);
            return found.size() == 1 && (found.front().node.states & UI::Mask(state)) != 0;
        },
        limit_ms, path + " in state " + UI::StateName(state), failure);
}

bool WaitIdle(Backend& backend, int64_t limit_ms, std::string* failure)
{
    int quiet = 0;
    return Wait(
        backend,
        [&]
        {
            if (quiet == 2)
            {
                return true;
            }
            const bool busy = backend.Step() || backend.Animating();
            quiet = busy ? 0 : quiet + 1;
            return quiet == 2;
        },
        limit_ms, "quiet", failure);
}

} // namespace FeatherOS::UITestCore
