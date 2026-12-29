#ifndef FEATHEROS_USER_APPS_DOCS_VIEW_H
#define FEATHEROS_USER_APPS_DOCS_VIEW_H

#include "book.h"
#include "library.h"

#include "user/editor/document.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::DocsApp
{

constexpr UI::Size WindowSize{980, 660};

struct Hooks
{
    std::function<void()> close;
    // Returns an empty string, or the reason the sample could not be opened.
    std::function<std::string(const std::string& name)> open_sample;
    std::function<void(const Settings&)> save;
};

class SplitBody;

class View
{
public:
    View(UI::Window& window, Library& library, Hooks hooks, Settings settings);
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // `topic` empty: the remembered topic, else the first of the book.
    void Start(const std::string& topic);
    const UI::MenuBarModel& Menus() const;

    void ShowTopic(const std::string& id);
    void SetLanguage(Language language);
    void SetQuery(const std::string& query);
    const std::string& CurrentTopic() const;
    Language GetLanguage() const;

private:
    struct Row
    {
        bool header;
        std::string id;
    };
    struct Heading
    {
        std::string title;
        bool minor;
        UI::Widget* widget;
    };

    void Build();
    void BuildMenus();
    void FillList();
    void SelectRow();
    void BuildArticle();
    void AddCode(UI::Widget& column, const Block& block);
    void AddSample(UI::Widget& column, const Block& block);
    void FillOutline();
    void Follow(const std::string& target);
    void Save();
    void SetSideWidth(int32_t design);

    UI::Window& m_window;
    Library& m_library;
    Hooks m_hooks;
    Settings m_settings;
    UI::MenuBarModel m_menus;
    UI::MenuModel* m_view_menu = nullptr;
    std::string m_topic;
    std::string m_query;
    std::vector<Row> m_rows;
    std::vector<Heading> m_headings;
    std::deque<Editor::Document> m_documents;
    UI::TextField* m_search = nullptr;
    UI::ListView* m_list = nullptr;
    UI::ListView* m_outline = nullptr;
    UI::ScrollView* m_scroll = nullptr;
    UI::SegmentedControl* m_language = nullptr;
    SplitBody* m_body = nullptr;
    int32_t m_drag_start = 0;
};

} // namespace FeatherOS::DocsApp

#endif
