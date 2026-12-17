#ifndef FEATHEROS_USER_APPS_NOTES_VIEW_H
#define FEATHEROS_USER_APPS_NOTES_VIEW_H

#include "markdown.h"
#include "model.h"

#include "user/ui/controls/label.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/drag.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <functional>
#include <memory>
#include <string>

namespace FeatherOS::NotesApp
{

constexpr UI::Size WindowSize{640, 440};

// One window of Notes (design M44 1.8): a head with Open, Save and the name over a text area.
// Whatever would lose a changed text (New, Open, Close) asks Save, Don't Save or Cancel first
// (I26); a save that fails says why and leaves the text where it is. New always goes to a window of
// its own, Open when this one holds a text (SetOpensWindow), so they ask nothing.
class View
{
public:
    // `finish` ends the window; it is called once the text may be left.
    View(UI::Window& window, std::function<void()> finish);
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // The document the program was launched with, or none for an empty text.
    void Start(std::unique_ptr<UI::Document> document);
    // The window's close handler: asks first when the text changed.
    void RequestClose();
    // The first dropped file still there, or the one the portal granted; asks as Open does. False
    // when nothing was taken.
    bool OpenDropped(const UI::DropData& data);
    // The application's quit handler: false while the text changed, with the question on screen.
    bool OnQuitRequested();
    // What the bar shows; the caller gives it to the application.
    const UI::MenuBarModel& Menus() const;
    // Runs after a menu row changed its check mark, so that the caller sends the menus again.
    void SetOnMenusChanged(std::function<void()> callback);
    // Makes a window of the same process for New (no document) or for a document opened in a
    // window that holds something; the callee takes `document` only when it returns true.
    void SetOpensWindow(std::function<bool(std::unique_ptr<UI::Document>&)> opener);
    // Nothing opened, nothing typed: a window that a new document may take.
    bool Pristine() const;
    // As Open does with a file chosen: into this window if pristine, else into a new one.
    void Adopt(std::unique_ptr<UI::Document> document);
    void SetLineNumbers(bool shown);
    void SetWordWrap(bool wrap);

    Model& GetModel();
    UI::TextArea& Area();

private:
    void Build();
    void BuildMenus();
    void Refresh();
    void Edited();
    void Guard(const std::function<void()>& proceed);
    void SaveNow(const std::function<void()>& proceed);
    void ChooseName(const std::function<void()>& proceed);
    void OpenFile();
    void Opened(std::unique_ptr<UI::Document> document);
    void Fresh();
    void NewDocument();
    void Place(std::unique_ptr<UI::Document> document);
    void Failed(const char* title, const char* sentence);
    void EditKey(uint16_t code);
    void MenusChanged();

    UI::Window& m_window;
    std::function<void()> m_finish;
    Model m_model;
    UI::MenuBarModel m_menus;
    MarkdownStyler m_markdown;
    bool m_highlighting = false;
    std::function<void()> m_on_menus_changed;
    std::function<bool(std::unique_ptr<UI::Document>&)> m_open_window;
    UI::TextArea* m_area = nullptr;
    UI::Label* m_name = nullptr;
    UI::Label* m_reason = nullptr;
};

} // namespace FeatherOS::NotesApp

#endif
