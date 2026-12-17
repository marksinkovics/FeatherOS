#include "scene/shell_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <utility>

namespace FeatherOS::Testing
{

namespace Session = Desktop::Session;

NoHome::NoHome()
{
    const char* home = std::getenv("HOME");
    if (home != nullptr)
    {
        m_home = home;
    }
    unsetenv("HOME");
}

NoHome::~NoHome()
{
    if (m_home)
    {
        setenv("HOME", m_home->c_str(), 1);
    }
}

FakeDesktop::FakeDesktop(Scene& scene) : m_scene(scene) {}

void FakeDesktop::Install(const std::string& app_id, std::function<void(UI::Application&)> open)
{
    m_installed[app_id] = std::move(open);
}

void FakeDesktop::Answer(Session::LaunchStatus status)
{
    m_status = status;
}

const std::vector<FakeDesktop::Launched>& FakeDesktop::Launches() const
{
    return m_launches;
}

const std::vector<uint32_t>& FakeDesktop::EndRequests() const
{
    return m_ends;
}

Session::AskError FakeDesktop::Launch(const char* app_id, const Session::LaunchWith& with,
                                      Session::Answer* answer)
{
    Launched launched{app_id, with.note, {}};
    for (const Session::LaunchWithDocument& document : with.documents)
    {
        launched.documents.push_back(document.path);
    }
    m_launches.push_back(std::move(launched));
    answer->status = m_status;
    const auto installed = m_installed.find(app_id);
    if (m_status == Session::LaunchStatus::Started && installed != m_installed.end())
    {
        m_scene.Later([this, id = installed->first, open = installed->second]
                      { open(m_scene.LaunchRegistered(id.c_str())); });
    }
    return Session::AskError::None;
}

Session::AskError FakeDesktop::EndSession(uint32_t kind, Session::Answer* answer)
{
    m_ends.push_back(kind);
    answer->status = m_status;
    return Session::AskError::None;
}

ShellScene::ShellScene(int32_t width, int32_t height, const std::vector<std::string>& pinned,
                       Desktop::Shell::DockPosition position, bool icons,
                       const std::string& settings, int32_t scale)
    : scene(width, height, scale), desktop(scene)
{
    program = &scene.LaunchShell("shell");
    program->SetStill(true);
    Desktop::Shell::ShellOptions options;
    options.apps = FEATHEROS_APPS_DIRECTORY;
    options.dock = true;
    options.icons = icons;
    options.settings_path = settings;
    options.pinned = pinned;
    options.dock_position = position;
    options.clock = "2026-11-30 09:41";
    options.cpu = 18;
    options.net = "10.0.2.15";
    options.desktop = &desktop;
    options.disk_stats.clear();
    options.mounts.clear();
    shell =
        std::make_unique<Desktop::Shell::ShellApp>(*program, scene.ConnectionOf(*program), options);
    REQUIRE(shell->Start());
    REQUIRE(scene.WaitIdle());
}

} // namespace FeatherOS::Testing
