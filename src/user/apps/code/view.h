#ifndef FEATHEROS_USER_APPS_CODE_VIEW_H
#define FEATHEROS_USER_APPS_CODE_VIEW_H

#include "model.h"
#include "user/editor/search.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/code_view.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/tabs.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::CodeApp
{

constexpr UI::Size WindowSize{960, 640};

// The window of the code editor (design d3-editor, E1): tabs over a CodeView, a find bar, a status
// bar and a folder list. Whatever would lose a changed document asks Save, Don't Save or Cancel.
class View
{
public:
    View(UI::Window& window, std::function<void()> finish,
         std::function<void(const std::string&)> set_title);
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // `paths` open as tabs; without any, the last session comes back.
    void Start(const std::vector<std::string>& paths, const std::string& session_file);
    void RequestClose();
    bool OnQuitRequested();
    void Adopt(std::unique_ptr<UI::Document> document);
    bool OpenPath(const std::string& path);
    const UI::MenuBarModel& Menus() const;

    size_t TabCount() const;
    size_t ActiveTab() const;
    Tab* Active() const;
    UI::CodeView& Code();
    void ShowFind();
    void FindStep(bool forward);
    void SetFindText(const std::string& needle);
    void ReplaceAllWith(const std::string& needle, const std::string& replacement);
    void SaveActive(const std::function<void()>& proceed = {});
    void NewTab();
    void CloseActive();
    std::string FolderPath() const;
    void SetFolder(const std::string& path);
    void StoreSession();

private:
    void Build();
    void BuildMenus();
    void Place(std::unique_ptr<Tab> tab);
    void Activate(size_t index);
    void SaveState();
    void RebuildTabs();
    void Refresh();
    void Edited();
    void Fail(const char* title, const std::string& sentence);
    void Guard(size_t index, const std::function<void()>& proceed);
    void ChooseName(const std::function<void()>& proceed);
    void OpenDialog();
    void Remove(size_t index);
    void CloseAll();
    bool AnyDirty() const;
    void HideBars();
    void ShowGoTo();
    void UpdateMatches();
    void ReplaceOne();
    void ReplaceEverything();
    Editor::SearchOptions Options() const;
    void Send(uint16_t code, uint8_t modifiers);
    void TreeActivated(size_t row);

    struct Row
    {
        std::string name;
        bool folder;
    };

    UI::Window& m_window;
    std::function<void()> m_finish;
    std::function<void(const std::string&)> m_set_title;
    UI::MenuBarModel m_menus;
    std::vector<std::unique_ptr<Tab>> m_tabs;
    size_t m_active = 0;
    std::string m_session_file;
    std::string m_folder;
    std::vector<Row> m_rows;
    UI::Box* m_tab_holder = nullptr;
    UI::TabBar* m_tab_bar = nullptr;
    UI::Box* m_find_bar = nullptr;
    UI::TextField* m_find = nullptr;
    UI::TextField* m_replace = nullptr;
    UI::CheckBox* m_case = nullptr;
    UI::CheckBox* m_word = nullptr;
    UI::Label* m_count = nullptr;
    UI::Box* m_goto_bar = nullptr;
    UI::TextField* m_goto = nullptr;
    UI::ListView* m_tree = nullptr;
    UI::Label* m_folder_label = nullptr;
    UI::ScrollView* m_scroll = nullptr;
    UI::CodeView* m_code = nullptr;
    UI::Label* m_status = nullptr;
    std::string m_shown_title;
};

std::string DefaultSessionFile();

} // namespace FeatherOS::CodeApp

#endif
