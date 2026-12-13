#ifndef FEATHEROS_USER_APPS_VIEWER_VIEW_H
#define FEATHEROS_USER_APPS_VIEWER_VIEW_H

#include "load.h"
#include "model.h"

#include "user/ui/controls/label.h"
#include "user/ui/drag.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::ViewerApp
{

constexpr UI::Size WindowSize{640, 480};

// What the window needs from the system, so that a test can stand in for it.
class Source
{
public:
    virtual ~Source() = default;
    // The names in a folder; false when it cannot be read.
    virtual bool List(const std::string& folder, std::vector<std::string>* names) = 0;
    // Reads and decodes the file at the path; never throws, never aborts.
    virtual Loaded Load(const std::string& path) = 0;
};

class PictureWidget;

// One window of the Viewer: a picture in a pane that fits, zooms and pans, or one line saying why
// there is none. The picture before is freed before the next is read, so a window never holds
// two.
class View
{
public:
    View(UI::Window& window, Source& source, std::function<void(const std::string&)> set_title,
         std::function<void()> finish);
    ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // `loaded` is what the program decoded for `path`, before it made the window.
    void Show(const std::string& path, Loaded loaded);
    void Next();
    void Previous();
    // Opens the first of the files that is a picture and is still the file the drag named; false
    // when none is.
    bool OpenDropped(const std::vector<UI::FileListEntry>& files);
    const UI::MenuBarModel& Menus() const;

    Model& GetModel();
    const std::string& Path() const;
    const std::string& Message() const;

private:
    void Build();
    void BuildMenus();
    void BuildShortcuts();
    void Step(int direction);
    void Open(const std::string& path);
    void ZoomInStep();
    void ZoomOutStep();
    void ActualSize();
    void FitToWindow();

    UI::Window& m_window;
    Source& m_source;
    std::function<void(const std::string&)> m_set_title;
    std::function<void()> m_finish;
    Model m_model;
    UI::MenuBarModel m_menus;
    Graphics::Surface m_surface{1, 1};
    std::string m_path;
    std::string m_message;
    bool m_drop_over = false;
    PictureWidget* m_picture = nullptr;
    UI::Widget* m_top = nullptr;
    UI::Widget* m_bottom = nullptr;
    UI::Label* m_line = nullptr;
};

} // namespace FeatherOS::ViewerApp

#endif
