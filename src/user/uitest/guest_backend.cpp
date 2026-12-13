#include "user/uitest/guest_backend.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <set>
#include <utility>

namespace FeatherOS::UITestCore
{

namespace W = Desktop::Wire;
using Desktop::AccessRef;
using Desktop::AccessResult;

TesterTime::TesterTime(Desktop::TesterClock& clock) : m_clock(clock) {}

bool TesterTime::Advance(uint32_t milliseconds, bool* worked, bool* animating, std::string* why)
{
    W::Advanced answer = {};
    const bool moved = m_clock.Advance(milliseconds, &answer);
    if (!moved)
    {
        switch (answer.status)
        {
        case W::AdvanceStalled:
            *why = std::string("a program did not settle: ") + answer.app_id;
            break;
        case W::AdvanceBusy:
            *why = "another Tester holds the time";
            break;
        case W::AdvanceSteps:
            *why = "too many steps for one advance";
            break;
        default:
            *why = Desktop::AccessResultName(m_clock.Failure());
            break;
        }
    }
    *worked = moved && answer.flags != 0;
    *animating = moved && (answer.flags & (W::AdvancedFrameOwed | W::AdvancedTransition)) != 0;
    return moved;
}

int64_t TesterTime::Now()
{
    return m_clock.Now();
}

GuestBackend::GuestBackend(Desktop::AccessReader& reader, GuestTime& time,
                           Desktop::TesterCamera* camera, Desktop::TesterInput* input)
    : m_reader(reader), m_time(time), m_camera(camera), m_input(input)
{
}

Desktop::TesterCamera* GuestBackend::Camera() const
{
    return m_camera;
}

Desktop::TesterInput* GuestBackend::Input() const
{
    return m_input;
}

void GuestBackend::Settle()
{
    for (size_t step = 0; step < MaxSettleSteps; ++step)
    {
        bool worked = false;
        bool animating = false;
        std::string why;
        if (!m_time.Advance(0, &worked, &animating, &why))
        {
            if (m_failure.empty())
            {
                m_failure = "the compositor's clock: " + why;
            }
            return;
        }
        if (!worked)
        {
            return;
        }
    }
}

bool GuestBackend::Start()
{
    bool worked = false;
    bool animating = false;
    std::string why;
    if (!m_time.Advance(0, &worked, &animating, &why))
    {
        m_failure = "the compositor's clock: " + why;
        return false;
    }
    return true;
}

// A program answers a reader only so many queries in 100 ms of its time (AccessProvider::Admit),
// and time moves only when the Tester says, so a Busy is answered by letting some pass.
AccessResult GuestBackend::Retry(const std::function<AccessResult()>& query)
{
    AccessResult result = query();
    for (size_t attempt = 0; result == AccessResult::Busy && attempt < MaxBusyRetries; ++attempt)
    {
        Step();
        result = query();
    }
    return result;
}

void GuestBackend::Fail(const std::string& what, AccessResult result)
{
    m_vanished = m_vanished || result == AccessResult::NoSuchNode;
    if (m_failure.empty())
    {
        m_failure = what + ": " + Desktop::AccessResultName(result);
    }
}

std::string GuestBackend::TakeFailure()
{
    return std::exchange(m_failure, std::string());
}

std::vector<WindowInfo> GuestBackend::WindowsOf(const std::string& app)
{
    std::vector<WindowInfo> found;
    const AccessRef desktop{W::AccessZeroDesktop, 0};
    for (uint32_t first = 0;;)
    {
        Desktop::AccessChildPage page;
        const AccessResult listed =
            Retry([&] { return m_reader.Children(0, desktop, first, &page); });
        if (listed != AccessResult::Ok)
        {
            Fail("the window list", listed);
            break;
        }
        for (const AccessRef& child : page.children)
        {
            if (child.widget != W::AccessZeroWindow && child.widget != W::AccessZeroLayer)
            {
                continue;
            }
            WindowInfo window;
            window.handle = child.sub;
            AccessResult named = Retry(
                [&]
                { return m_reader.WholeString(0, child, W::StringName, MaxName, &window.title); });
            // A window can close between being listed and being asked.
            if (named == AccessResult::NoSuchNode)
            {
                continue;
            }
            if (named != AccessResult::Ok)
            {
                Fail("a window's name", named);
                continue;
            }
            window.app = window.title;
            if (child.widget == W::AccessZeroWindow)
            {
                std::string id;
                if (Retry(
                        [&]
                        {
                            return m_reader.WholeString(0, child, W::StringDescription, MaxName,
                                                        &id);
                        }) == AccessResult::Ok &&
                    !id.empty())
                {
                    window.app = id;
                }
            }
            if (found.size() < MaxWindows &&
                (app.empty() || window.app == app || window.title == app))
            {
                found.push_back(std::move(window));
            }
        }
        first += static_cast<uint32_t>(page.children.size());
        if (page.children.empty() || first >= page.total || first >= MaxWindowEntries ||
            found.size() >= MaxWindows)
        {
            break;
        }
    }
    return found;
}

bool GuestBackend::Describe(uint32_t window, AccessRef ref, size_t depth, Node* node,
                            uint32_t* child_count)
{
    Desktop::AccessNodeInfo info;
    const AccessResult read = Retry([&] { return m_reader.Node(window, ref, &info); });
    if (read != AccessResult::Ok)
    {
        Fail("a node", read);
        return false;
    }
    *child_count = info.child_count;
    node->id = {info.id.widget, info.id.sub};
    node->role = static_cast<UI::Role>(info.role);
    node->states = info.states;
    node->has_range = info.minimum != info.maximum;
    node->number = info.value;
    node->bounds = {info.x, info.y, info.width, info.height};
    node->depth = depth;
    node->relation = static_cast<UI::Relation>(info.relation);
    node->identifier = info.identifier;
    node->window = window;
    node->surface = window;
    const AccessResult named = Retry(
        [&] { return m_reader.WholeString(window, ref, W::StringName, MaxName, &node->name); });
    if (named != AccessResult::Ok)
    {
        Fail("a node's name", named);
        node->name.clear();
    }
    // A group's value is its selection, so text_length does not say whether there is one.
    if (!node->has_range && (info.states & Desktop::AccessStateProtected) == 0)
    {
        std::string value;
        uint32_t total = 0;
        const AccessResult text = Retry(
            [&]
            {
                return m_reader.WholeString(window, ref, W::StringValue, MaxValue, &value, &total);
            });
        if (text != AccessResult::Ok)
        {
            Fail("a node's value", text);
        }
        else if (total <= MaxValue)
        {
            node->value = std::move(value);
        }
    }
    return true;
}

void GuestBackend::Walk(uint32_t window, AccessRef parent, std::vector<Node>* out)
{
    struct Entry
    {
        AccessRef ref;
        size_t depth;
    };
    // Children are listed after their parent is described and pushed in reverse, so the next one
    // taken is the first child and the order is the tree's.
    std::vector<Entry> stack;
    std::set<uint64_t> seen;
    const auto key = [](AccessRef ref) { return (uint64_t{ref.widget} << 32) | ref.sub; };
    // The stack and the nodes described together stay within the walk's budget, so a program that
    // lists thousands of children for every node cannot make the walk hold or ask for more.
    const auto list = [&](AccessRef of, size_t depth)
    {
        std::vector<AccessRef> children;
        for (uint32_t first = 0;
             stack.size() + out->size() + children.size() < UI::MaximumWalkNodes;)
        {
            Desktop::AccessChildPage page;
            const AccessResult listed =
                Retry([&] { return m_reader.Children(window, of, first, &page); });
            if (listed != AccessResult::Ok)
            {
                Fail("a node's children", listed);
                break;
            }
            for (const AccessRef& child : page.children)
            {
                if (stack.size() + out->size() + children.size() < UI::MaximumWalkNodes &&
                    seen.insert(key(child)).second)
                {
                    children.push_back(child);
                }
            }
            first += static_cast<uint32_t>(page.children.size());
            if (page.children.empty() || first >= page.total)
            {
                break;
            }
        }
        for (size_t index = children.size(); index > 0; --index)
        {
            stack.push_back({children[index - 1], depth});
        }
    };
    list(parent, 0);
    while (!stack.empty() && out->size() < UI::MaximumWalkNodes)
    {
        const Entry entry = stack.back();
        stack.pop_back();
        Node node;
        uint32_t child_count = 0;
        if (!Describe(window, entry.ref, entry.depth, &node, &child_count))
        {
            continue;
        }
        out->push_back(std::move(node));
        if (child_count != 0 && entry.depth + 1 < UI::MaximumWalkDepth)
        {
            list(entry.ref, entry.depth + 1);
        }
    }
}

std::vector<Node> GuestBackend::Tree(const WindowInfo& window)
{
    return ReadTree(static_cast<uint32_t>(window.handle), {});
}

std::vector<Node> GuestBackend::DesktopTree()
{
    return ReadTree(0, {W::AccessZeroDesktop, 0});
}

std::vector<Node> GuestBackend::ReadTree(uint32_t window, AccessRef root)
{
    // A walk takes steps of time when a program answers Busy, so a toast or a menu can end under
    // it; a node that went is a changed tree to read again, not a failed query.
    std::vector<Node> tree;
    for (size_t attempt = 0; attempt < MaxTreeAttempts; ++attempt)
    {
        const std::string kept = m_failure;
        m_vanished = false;
        tree.clear();
        Walk(window, root, &tree);
        if (!m_vanished)
        {
            break;
        }
        if (attempt + 1 < MaxTreeAttempts)
        {
            m_failure = kept;
        }
    }
    return tree;
}

bool GuestBackend::ScreenRect(const Node& node, UI::Rectangle* screen)
{
    const uint32_t surface = static_cast<uint32_t>(node.surface);
    Desktop::AccessNodeInfo origin;
    AccessResult read =
        Retry([&] { return m_reader.Node(0, {W::AccessZeroContent, surface}, &origin); });
    if (read == AccessResult::NoSuchNode)
    {
        read = Retry([&] { return m_reader.Node(0, {W::AccessZeroLayer, surface}, &origin); });
    }
    if (read != AccessResult::Ok)
    {
        return false;
    }
    // Both come from programs and may be anything an int32 holds.
    const auto place = [](int32_t base, int32_t offset)
    {
        return static_cast<int32_t>(std::clamp<int64_t>(int64_t{base} + offset,
                                                        std::numeric_limits<int32_t>::min(),
                                                        std::numeric_limits<int32_t>::max()));
    };
    *screen = {place(origin.x, node.bounds.x), place(origin.y, node.bounds.y), node.bounds.width,
               node.bounds.height};
    return true;
}

bool GuestBackend::Step()
{
    bool worked = false;
    bool animating = false;
    std::string why;
    const int64_t before = m_time.Now();
    if (!m_time.Advance(StepMs, &worked, &animating, &why))
    {
        // A wait on virtual time ends only if time moves, so time that did not is made up.
        if (m_time.Now() == before)
        {
            m_skew += StepMs;
        }
        m_animating = false;
        if (m_failure.empty())
        {
            m_failure = "the compositor's clock: " + why;
        }
        return false;
    }
    m_animating = animating;
    return worked;
}

bool GuestBackend::Animating()
{
    return m_animating;
}

int64_t GuestBackend::Now()
{
    return m_time.Now() + m_skew;
}

AccessResult GuestBackend::Perform(const Node& node, UI::Action action, int32_t value,
                                   const std::string& text)
{
    return Retry(
        [&]
        {
            return m_reader.Action(static_cast<uint32_t>(node.surface),
                                   {node.id.widget, node.id.sub}, UI::Mask(action), value, text);
        });
}

} // namespace FeatherOS::UITestCore
