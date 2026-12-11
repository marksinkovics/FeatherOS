#ifndef FEATHEROS_USER_UITEST_GUEST_BACKEND_H
#define FEATHEROS_USER_UITEST_GUEST_BACKEND_H

#include "user/desktop/client/access_reader.h"
#include "user/uitest/backend.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::UITestCore
{

// What the guest's clock does for the backend: compositor time moves only when it is asked to.
class GuestTime
{
public:
    virtual ~GuestTime() = default;
    // True when time moved on; `worked` says something ran or was owed, `animating` that a frame
    // or a transition is still to come.
    // False when it did not complete, with `why` saying what the compositor answered; time may
    // still have moved (a program that stalled the advance).
    virtual bool Advance(uint32_t milliseconds, bool* worked, bool* animating,
                         std::string* why) = 0;
    virtual int64_t Now() = 0;
};

// The Tester's clock over the wire.
class TesterTime final : public GuestTime
{
public:
    explicit TesterTime(Desktop::TesterClock& clock);
    bool Advance(uint32_t milliseconds, bool* worked, bool* animating, std::string* why) override;
    int64_t Now() override;

private:
    Desktop::TesterClock& m_clock;
};

// A program's windows and trees by what a reader may ask (access queries) and time by what the
// Tester may ask (Advance): input events only through a TesterInput, and pixels only through a
// camera. A failed query leaves the tree short and is noted in TakeFailure.
class GuestBackend final : public Backend
{
public:
    static constexpr uint32_t StepMs = 20;
    // A name or a value is cut here; a node's value is left out of a dump past it.
    static constexpr size_t MaxName = 1024;
    static constexpr size_t MaxValue = 4096;
    // Steps of time given to a program that answers Busy, per query.
    static constexpr size_t MaxBusyRetries = 10;
    // Times a tree is read again after a node vanished under the walk.
    static constexpr size_t MaxTreeAttempts = 3;
    // Windows listed, and entries of the desktop's list looked at.
    static constexpr size_t MaxWindows = 256;
    static constexpr size_t MaxWindowEntries = 1024;
    static constexpr size_t MaxSettleSteps = 50;

    // Without a camera there are no screenshots, without an input no injected events.
    GuestBackend(Desktop::AccessReader& reader, GuestTime& time,
                 Desktop::TesterCamera* camera = nullptr, Desktop::TesterInput* input = nullptr);

    // Takes the clock's hold and reads its time; the first thing a run does.
    bool Start();

    std::vector<WindowInfo> WindowsOf(const std::string& app) override;
    std::vector<Node> Tree(const WindowInfo& window) override;
    // The compositor's own tree: windows with their frames and buttons, in screen coordinates.
    std::vector<Node> DesktopTree();
    bool ScreenRect(const Node& node, UI::Rectangle* screen) override;
    bool Step() override;
    bool Animating() override;
    int64_t Now() override;

    // `action` is one UI::Action.
    Desktop::AccessResult Perform(const Node& node, UI::Action action, int32_t value,
                                  const std::string& text);
    // Advances of no time until nothing works, is owed or moves, at most MaxSettleSteps.
    void Settle();
    Desktop::TesterCamera* Camera() const;
    Desktop::TesterInput* Input() const;
    // What went wrong since the last call, "" for nothing.
    std::string TakeFailure();

private:
    std::vector<Node> ReadTree(uint32_t window, Desktop::AccessRef root);
    Desktop::AccessResult Retry(const std::function<Desktop::AccessResult()>& query);
    void Fail(const std::string& what, Desktop::AccessResult result);
    void Walk(uint32_t window, Desktop::AccessRef parent, std::vector<Node>* out);
    bool Describe(uint32_t window, Desktop::AccessRef ref, size_t depth, Node* node,
                  uint32_t* child_count);

    Desktop::AccessReader& m_reader;
    GuestTime& m_time;
    Desktop::TesterCamera* m_camera;
    Desktop::TesterInput* m_input;
    bool m_animating = false;
    // Time added for a step that failed, so that a wait on virtual time still ends.
    int64_t m_skew = 0;
    std::string m_failure;
    bool m_vanished = false;
};

} // namespace FeatherOS::UITestCore

#endif
