#ifndef FEATHEROS_TESTS_UNIT_SCENE_SCENE_H
#define FEATHEROS_TESTS_UNIT_SCENE_SCENE_H

#include "scene/bridge.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/round.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/session/control.h"
#include "user/graphics/surface.h"
#include "user/ui/application.h"
#include "user/ui/clock.h"
#include "user/ui/geometry.h"
#include "user/ui/semantic.h"
#include "user/ui/tokens.h"
#include "user/uitest/backend.h"
#include "user/uitest/chord.h"

#include <stdint.h>

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

// One screen: the compositor's core and toolkit programs on one thread, on compositor time: the
// scene holds the clock as the Tester and moves it with Advance, so what ran is a function of the
// requests alone. At most one Scene at a time, because the desk takes its clock as a plain
// function.
class Scene final : private Desktop::DeskLog, private Desktop::RoundHost
{
public:
    struct Mapped
    {
        Desktop::SurfaceId surface;
        int32_t x;
        int32_t y;
    };

    // A popup's or tooltip's buffer, its shadow margins included.
    struct Popup
    {
        Desktop::SurfaceId surface;
        int32_t x;
        int32_t y;
        int32_t width;
        int32_t height;
    };

    // One node of a program's tree, as it is now; the place on the screen is asked when found.
    struct Element
    {
        UI::Application* application = nullptr;
        UI::Window* window = nullptr;
        // The window's or layer's surface, not a popup's.
        Desktop::SurfaceId surface = 0;
        UI::NodeId id;
        UI::Role role = UI::Role::Generic;
        std::string name;
        uint32_t states = 0;
        bool placed = false;
        // Where it was when found; input asks again.
        UI::Rectangle screen{0, 0, 0, 0};
        // The window itself, as the path of an app alone gives it.
        bool whole = false;

        bool Has(UI::State state) const;
        UI::Point Centre() const;
    };

    using Stroke = UITestCore::Chord;

    // A client with the Assistive role, over the raw wire: the client library is the apps', so a
    // reader writes its requests itself and reads the compositor's events whole. Pings are
    // answered by the scene's rounds.
    class Reader
    {
    public:
        Reader(Bridge& bridge, Desktop::ClientId client, const int64_t& now,
               std::function<void()> pump);
        ~Reader();
        Reader(const Reader&) = delete;
        Reader& operator=(const Reader&) = delete;

        template <typename Body> void Send(uint32_t object, const Body& body)
        {
            uint8_t message[Desktop::Wire::MaxMessageSize];
            const size_t size = Desktop::Wire::Encode(object, body, message, sizeof(message));
            Write(message, size);
        }
        // The oldest event not taken, false with none.
        bool Next(Desktop::Wire::Message* message);
        // Reads what the compositor sent; true when there was something.
        bool Service();
        // One event of this opcode whose first field is `serial`, taken out of the queue.
        bool TakeReply(Desktop::Wire::Opcode opcode, uint32_t serial, Desktop::Wire::Message* out);

    private:
        friend class Scene;
        bool Open(const char* app_id);
        void Write(const uint8_t* bytes, size_t size);

        std::unique_ptr<BridgePeer> m_peer;
        std::unique_ptr<Desktop::Connection> m_connection;
        std::unique_ptr<Desktop::Wire::Decoder> m_events;
        std::deque<Desktop::Wire::Message> m_inbox;
    };

    struct Shot
    {
        Desktop::Wire::Captured answer = {};
        // Empty (invalid) unless Done.
        Graphics::Surface picture{0, 0};
    };

    Scene(int32_t width, int32_t height, int32_t scale = 1000,
          UI::ThemeId theme = UI::ThemeId::Dusk);
    ~Scene() override;

    // A connected program, owned by the scene; the caller opens its windows.
    UI::Application& Launch(const char* app_id);
    // The same, granted the Shell role as `desktop` grants it.
    UI::Application& LaunchShell(const char* app_id);
    // The same with no role: a program `desktop` started, whose app id is the one it gave.
    UI::Application& LaunchRegistered(const char* app_id);
    // Runs after the programs' steps of this round or the next: for what adds a program, which
    // must not happen inside a step.
    void Later(std::function<void()> work);
    // `roles` are Session::Role* bits; the Tester's cannot be held with the scene's own, whose
    // hold answers an Advance of another AdvanceBusy.
    Reader& LaunchReader(const char* app_id,
                         uint32_t roles = Desktop::Session::RoleAssistive);
    // A client with `roles` and nothing else: the caller runs the wire on the peer, as the `uitest`
    // program does, and the scene's rounds leave it alone.
    Desktop::Peer& LaunchGuest(const char* app_id, uint32_t roles);
    Desktop::Connection& ConnectionOf(const UI::Application& application);
    // The connection ends with no goodbye, as when the process dies.
    void Kill(const UI::Application& application);
    // Advances of 20 ms of compositor time until two in a row end with no program working, no
    // frame owed, no transition and no window animating. A repeating timer (a caret, a clock)
    // does not count. False after `limit_ms` of compositor time; with no `failure` the test fails
    // instead, with the trees printed; with one, it gets that text.
    bool WaitIdle(int64_t limit_ms = 10000, std::string* failure = nullptr);
    // Rounds until `predicate` holds, checked before the first and after each; the same limit and
    // failure as WaitIdle.
    bool WaitFor(const std::function<bool()>& predicate, int64_t limit_ms,
                 std::string* failure = nullptr);
    bool WaitForState(const std::string& path, UI::State state, int64_t limit_ms = 10000,
                      std::string* failure = nullptr);
    // Moves compositor time on by `milliseconds`, the programs running as it goes; the test fails
    // when the compositor does not complete it.
    // True when something worked.
    bool Advance(int64_t milliseconds);
    // The compositor runs between the messages of a program, not only after them.
    void InterleaveWrites(bool on);
    // One round of the compositor and the programs, no time on: what a client's wait stands for.
    void Service();
    // One wake of the compositor, 20 ms of compositor time on; the programs do not run.
    void Wake();
    // The desktop's reduce-motion setting, sent to every program as the compositor sends it. A
    // scene starts with motion reduced, so that nothing animates unless a test asks. A program
    // that is SetStill keeps it reduced whatever is sent.
    void SetReduceMotion(bool reduce);
    // The session's phase as the channel tells it: Locked closes the screen, Active opens it.
    void SetScreenClosed(bool closed);
    // Whether the compositor mapped a client's pixels for writing.
    bool MappedWritable(const uint32_t* pixels) const;
    // As after a console switch: nothing is presented.
    void SetOutputHidden(bool hidden);
    // A Capture of the Tester's, into a buffer of the output's size; `serial` and `buffer` of
    // `what` are replaced.
    Shot Capture(const Desktop::Wire::Capture& what);
    // Round::Timeout as the loop would ask it now.
    int32_t Timeout() const;
    // Called with true as a capture starts and false as it ends.
    void SetCaptureProbe(std::function<void(bool)> probe);
    // Stage::Compose of the whole scene into a fresh surface, without the pointer.
    Graphics::Surface ComposeAfresh();
    bool ReduceMotion() const;

    // Through the seat, as /dev/mouse's tablet reports it.
    void MovePointer(int32_t x, int32_t y);
    // One button change with the Linux code, alone in its report.
    void Press(uint16_t button, bool down);
    void Click(int32_t x, int32_t y);
    void RightClick(int32_t x, int32_t y);
    // The press at `from`, eight moves, the release at `to`.
    void Drag(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y);
    // Wheel notches at x,y; positive `down` moves the content up, as a wheel turned towards the
    // user does, and positive `right` the content left.
    void Scroll(int32_t x, int32_t y, int32_t down, int32_t right = 0);
    // The same on an element's centre, asked at the time of the call.
    void Click(const Element& element);
    void RightClick(const Element& element);
    void Drag(const Element& from, const Element& to);
    void Scroll(const Element& element, int32_t down, int32_t right = 0);
    void Hover(const Element& element);
    // Where the element is now, asked of the desk and the program again.
    UI::Rectangle ScreenOf(const Element& element);

    // A press and a release, as /dev/fb0 reports them, with the Linux key code.
    void Key(uint16_t code, uint32_t modifiers = 0);
    // The same by name, as UITestCore::ParseChord reads it; anything it refuses fails the test.
    void Key(const std::string& chord);
    // Several presses and releases that arrive in one read.
    void Keys(const std::vector<Stroke>& strokes);

    // As `uitest key|click|drag`: the same messages over the Tester's connection, then a settle.
    // Returns InjectDone, or the first other status.
    uint32_t Inject(const std::string& chord);
    uint32_t InjectClick(int32_t x, int32_t y, bool right = false, bool twice = false);
    uint32_t InjectClick(const Element& element, bool right = false, bool twice = false);
    uint32_t InjectDrag(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y);

    // Paths are `APP/Role:Name/Role:Name...`. APP is a program's app id or a window's title, and
    // names every window and layer that matches. Each later segment is a node of UI::RoleName
    // and name, anywhere below the one before it (a menu's rows and a tooltip count as below
    // their window); a segment without a colon matches any name. A segment `#id` is a node whose
    // Widget::Identifier is id. The app alone is the window's root.
    std::vector<Element> Search(const std::string& path);
    // Exactly one match, else the test fails with every candidate window's tree printed.
    Element Find(const std::string& path);
    bool Exists(const std::string& path);
    // The element's window moves to x,y; its popups end.
    void MoveWindow(const Element& element, int32_t x, int32_t y);

    // The windows in the order they were mapped, with their content's place on the screen.
    const std::vector<Mapped>& Windows() const;
    // The popups and tooltips that are open now, oldest first.
    std::vector<Popup> OpenPopups() const;
    const Graphics::Surface& Screen() const;
    Desktop::SceneFile Describe() const;
    // Compositor time.
    int64_t Now() const;
    // From now on, counts the presented frames in which the pixels of `area` differ from those of
    // the frame before; a caret's blinks, a spinner's turns.
    void WatchArea(const UI::Rectangle& area);
    uint64_t AreaChanges() const;

private:
    UI::Application& Start(const char* app_id, std::optional<uint32_t> granted_roles);

    struct Root
    {
        UI::Application* application;
        UI::Window* window;
        Desktop::SurfaceId surface;
    };

    std::vector<Root> RootsOf(const std::string& app) const;
    Desktop::SurfaceId OpenPopupOf(Desktop::SurfaceId window, uint32_t role) const;
    std::vector<Desktop::SurfaceId> SurfacesOf(const Root& root,
                                               const std::vector<UI::WalkedNode>& walked) const;
    // One round of the compositor, the programs and the Tester's connection.
    void RunRound();
    // `milliseconds` more compositor time through the Tester; true when something worked.
    bool Move(int64_t milliseconds);
    bool WaitAnswer();
    UI::Point CentreOf(const Element& element);
    bool Pending() const;
    std::string TreesOf(const std::string& app) const;

    class Host;
    class Driver;
    template <typename Body> uint32_t InjectAll(const std::vector<Body>& events);

    struct Program
    {
        Desktop::ClientId client;
        std::unique_ptr<BridgePeer> peer;
        std::unique_ptr<Desktop::Connection> connection;
        std::unique_ptr<UI::Application> application;
        std::unique_ptr<Reader> reader;
        bool exited = false;
    };

    // One wake of the compositor, after the clock moved on. True while there is more to do.
    bool Pump();
    void Report(uint16_t type, uint16_t code, int32_t value);

    int64_t Time() override;
    Graphics::Surface* Target() override;
    bool Present(const Graphics::Region& changed) override;
    bool MayPresent() override;
    void CaptureStarts() override;
    void CaptureEnded() override;
    bool ApplyNextInput() override;
    void ReadClient(Desktop::ClientId client, int64_t now) override;

    void WindowMapped(Desktop::SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                      uint32_t height) override;
    void WindowUnmapped(Desktop::SurfaceId surface) override;
    void WindowCloseRequested(Desktop::SurfaceId surface) override;
    void PopupMapped(Desktop::SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override;

    uint64_t HashOfWatched() const;

    int32_t m_width;
    int32_t m_height;
    int32_t m_scale;
    UI::ThemeId m_theme;
    bool m_hidden = false;
    std::function<void(bool)> m_capture_probe;
    Graphics::Surface m_screen;
    Bridge m_bridge;
    Desktop::Stage m_stage;
    Desktop::Server m_server;
    Desktop::Desk m_desk;
    Desktop::ShellLink m_shell_link;
    Desktop::Seat m_seat;
    Desktop::Round m_round;
    // Input the seat has not had yet, oldest first.
    std::deque<std::function<void()>> m_input;
    std::vector<std::function<void()>> m_later;
    std::vector<Mapped> m_windows;
    std::vector<Popup> m_popups;
    std::vector<std::unique_ptr<Program>> m_programs;
    Desktop::ClientId m_next_client = 1;
    bool m_reduce_motion = true;
    // Whether a program stepped to some effect since the last Move began.
    bool m_program_worked = false;
    UI::Rectangle m_watched{0, 0, 0, 0};
    uint64_t m_watched_hash = 0;
    uint64_t m_area_changes = 0;
    std::unique_ptr<Driver> m_driver;
    std::unique_ptr<Host> m_host;
};

} // namespace FeatherOS::Testing

#endif
