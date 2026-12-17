#ifndef FEATHEROS_TESTS_UNIT_SCENE_SHELL_FIXTURE_H
#define FEATHEROS_TESTS_UNIT_SCENE_SHELL_FIXTURE_H

#include "scene/scene.h"

#include "user/desktop/shell/shell_app.h"

#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

// The shell reads its settings and the trash under $HOME.
class NoHome
{
public:
    NoHome();
    ~NoHome();
    NoHome(const NoHome&) = delete;
    NoHome& operator=(const NoHome&) = delete;

private:
    std::optional<std::string> m_home;
};

// `desktop` as the shell asks it: every request is recorded and answered, and a launch of an
// installed app starts a program of the scene.
class FakeDesktop final : public Desktop::Shell::DesktopRequests
{
public:
    struct Launched
    {
        std::string app;
        std::string note;
        std::vector<std::string> documents;
    };

    explicit FakeDesktop(Scene& scene);

    // `open` gives the new program its windows.
    void Install(const std::string& app_id, std::function<void(UI::Application&)> open);
    // The answer to every request from now on; only Started starts a program.
    void Answer(Desktop::Session::LaunchStatus status);
    const std::vector<Launched>& Launches() const;
    // Session::End* kinds.
    const std::vector<uint32_t>& EndRequests() const;

    Desktop::Session::AskError Launch(const char* app_id, const Desktop::Session::LaunchWith& with,
                                      Desktop::Session::Answer* answer) override;
    Desktop::Session::AskError EndSession(uint32_t kind,
                                          Desktop::Session::Answer* answer) override;

private:
    Scene& m_scene;
    std::map<std::string, std::function<void(UI::Application&)>> m_installed;
    Desktop::Session::LaunchStatus m_status = Desktop::Session::LaunchStatus::Started;
    std::vector<Launched> m_launches;
    std::vector<uint32_t> m_ends;
};

// A scene with the desktop's shell as the guest starts it (`deskshell --dock`) over the repo's
// .app files, with a fixed clock, no $HOME and no disk statistics. `pinned` replaces the dock's
// default items; `position` is the default of `dock.position`; `settings` is the path of a settings file.
struct ShellScene
{
    ShellScene(int32_t width, int32_t height, const std::vector<std::string>& pinned = {},
               Desktop::Shell::DockPosition position = Desktop::Shell::DockPosition::Bottom,
               bool icons = false, const std::string& settings = {},
               int32_t scale = 1000);

    NoHome no_home;
    Scene scene;
    FakeDesktop desktop;
    UI::Application* program = nullptr;
    std::unique_ptr<Desktop::Shell::ShellApp> shell;
};

} // namespace FeatherOS::Testing

#endif
