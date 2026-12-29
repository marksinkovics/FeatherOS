#include "view.h"

#include "rich_text.h"

#include "user/ui/clipboard.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/code_view.h"
#include "user/ui/controls/divider.h"
#include "user/ui/controls/panel.h"
#include "user/ui/controls/simple.h"
#include "user/ui/layout.h"

#include <algorithm>

namespace FeatherOS::DocsApp
{

namespace
{

constexpr int32_t BarHeight = 44;
constexpr int32_t OutlineWidth = 200;
constexpr int32_t OutlineThreshold = 900;
constexpr int32_t Margin = 8;
constexpr int32_t WideCodeColumns = 70;

using Direction = UI::Box::Direction;

class FitScroll : public UI::ScrollView
{
public:
    explicit FitScroll(bool wide) : m_wide(wide)
    {
        SetScrollAxes(true, false);
    }

    UI::Size Measure(int32_t available_width) override
    {
        UI::Widget* content = Content();
        const UI::Size natural = content->Measure(UI::Unbounded);
        const int32_t bar = m_wide ? Px(Gutter) : 0;
        return {available_width == UI::Unbounded ? natural.width : available_width,
                natural.height + bar + Px(2)};
    }

private:
    bool m_wide;
};

const char* LanguageLabel(const std::string& language, const std::string& file)
{
    if (!file.empty())
    {
        return file.c_str();
    }
    if (language == "swift")
    {
        return "Swift";
    }
    if (language == "cpp")
    {
        return "C++";
    }
    if (language == "shell")
    {
        return "Shell";
    }
    return "Text";
}

Editor::Language EditorLanguage(const std::string& language)
{
    if (language == "swift")
    {
        return Editor::Language::Swift;
    }
    if (language == "cpp")
    {
        return Editor::Language::Cpp;
    }
    if (language == "shell")
    {
        return Editor::Language::Shell;
    }
    return Editor::Language::Plain;
}

std::unique_ptr<UI::Label> Wrapped(std::string_view text, UI::TypeRole role, UI::Tone tone)
{
    auto label = std::make_unique<UI::Label>(text, role, tone);
    label->SetWrapping(true);
    return label;
}

} // namespace

class SplitBody : public UI::Box
{
public:
    SplitBody(UI::Widget* outline, UI::Panel* side)
        : Box(Direction::Row), m_outline(outline), m_side(side)
    {
    }

    void SetWanted(int32_t design)
    {
        m_wanted = design;
        InvalidateLayout();
    }

    int32_t Wanted() const
    {
        return m_wanted;
    }

    int32_t Effective() const
    {
        return m_effective;
    }

    void Arrange(const UI::Rectangle& bounds) override
    {
        const bool wide = bounds.width >= Px(OutlineThreshold);
        if (m_outline->Visible() != wide)
        {
            m_outline->SetVisible(wide);
        }
        const int32_t scale = std::max(1, Scale());
        const int32_t room =
            static_cast<int32_t>(static_cast<int64_t>(bounds.width) * 1000 / scale) -
            UI::Divider::Thickness - (wide ? OutlineWidth : 0);
        m_effective = ClampSideWidth(m_wanted, room);
        m_side->SetFixedWidth(m_effective);
        Box::Arrange(bounds);
    }

private:
    UI::Widget* m_outline;
    UI::Panel* m_side;
    int32_t m_wanted = DefaultSideWidth;
    int32_t m_effective = DefaultSideWidth;
};

View::View(UI::Window& window, Library& library, Hooks hooks, Settings settings)
    : m_window(window), m_library(library), m_hooks(std::move(hooks)),
      m_settings(std::move(settings))
{
    Build();
    BuildMenus();
}

void View::Build()
{
    UI::LayoutParams grows;
    grows.stretch = 1;
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;
    UI::LayoutParams centered_grows = centered;
    centered_grows.stretch = 1;

    auto content = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::None);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Documentation");

    auto bar = std::make_unique<UI::Panel>(Direction::Row, UI::Panel::Fill::Bar);
    bar->SetFixedHeight(BarHeight);
    bar->SetEdge(UI::Panel::Edge::Bottom);
    bar->SetPadding({Margin * 2, 0, Margin * 2, 0});
    bar->SetSpacing(Margin);
    auto title = std::make_unique<UI::Label>(m_library.GetIndex().title, UI::TypeRole::Heading);
    title->SetLayout(centered_grows);
    bar->Add(std::move(title));
    auto prompt = std::make_unique<UI::Label>("Language:", UI::TypeRole::Body, UI::Tone::Muted);
    prompt->SetLayout(centered);
    bar->Add(std::move(prompt));
    auto language = std::make_unique<UI::SegmentedControl>();
    language->SetLabel("Language");
    language->AddItem("Swift");
    language->AddItem("C++");
    language->SetSelected(m_settings.language == Language::Cpp ? 1 : 0);
    language->SetLayout(centered);
    language->SetOnChanged([this](size_t index)
                           { SetLanguage(index == 1 ? Language::Cpp : Language::Swift); });
    m_language = language.get();
    bar->Add(std::move(language));
    content->Add(std::move(bar));

    auto side = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Surface);
    side->SetEdge(UI::Panel::Edge::Right);
    side->SetPadding({Margin, Margin, Margin, Margin});
    side->SetSpacing(Margin);
    auto search = std::make_unique<UI::TextField>(m_window);
    search->SetLabel("Search");
    search->SetPlaceholder("Search");
    search->SetOnChanged([this] { SetQuery(m_search->Text()); });
    m_search = search.get();
    side->Add(std::move(search));
    auto list_scroll = std::make_unique<UI::ScrollView>();
    list_scroll->SetLabel("Topics");
    list_scroll->SetLayout(grows);
    list_scroll->SetScrollAxes(false, true);
    auto list = std::make_unique<UI::ListView>(m_window);
    list->SetLabel("Topics");
    list->SetOnChanged(
        [this](size_t row)
        {
            if (row < m_rows.size() && !m_rows[row].header)
            {
                ShowTopic(m_rows[row].id);
            }
            else
            {
                SelectRow();
            }
        });
    m_list = list.get();
    list_scroll->SetContent(std::move(list));
    side->Add(std::move(list_scroll));

    auto outline_panel = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Surface);
    outline_panel->SetFixedWidth(OutlineWidth);
    outline_panel->SetEdge(UI::Panel::Edge::Left);
    outline_panel->SetPadding({Margin, Margin, Margin, Margin});
    outline_panel->SetSpacing(Margin);
    outline_panel->SetVisible(false);
    auto outline_title =
        std::make_unique<UI::Label>("On this page", UI::TypeRole::Body, UI::Tone::Muted);
    outline_panel->Add(std::move(outline_title));
    auto outline_scroll = std::make_unique<UI::ScrollView>();
    outline_scroll->SetLabel("On this page");
    outline_scroll->SetLayout(grows);
    outline_scroll->SetScrollAxes(false, true);
    auto outline = std::make_unique<UI::ListView>(m_window);
    outline->SetLabel("On this page");
    outline->SetOnChanged(
        [this](size_t row)
        {
            if (row < m_headings.size() && m_headings[row].widget != nullptr)
            {
                m_scroll->ScrollTo(0, m_headings[row].widget->Bounds().y);
            }
        });
    m_outline = outline.get();
    outline_scroll->SetContent(std::move(outline));
    outline_panel->Add(std::move(outline_scroll));
    UI::Widget* outline_widget = outline_panel.get();

    auto article = std::make_unique<UI::ScrollView>();
    article->SetLabel("Article");
    article->SetLayout(grows);
    article->SetScrollAxes(false, true);
    article->SetFocusable(true);
    m_scroll = article.get();

    auto divider = std::make_unique<UI::Divider>(
        UI::Divider::Orientation::Vertical, [this](int32_t moved)
        { SetSideWidth(m_drag_start + moved * 1000 / std::max(1, m_body->Scale())); });
    divider->SetLabel("Resize topics");
    divider->SetOnPress([this] { m_drag_start = m_body->Effective(); });
    divider->SetOnRelease([this] { Save(); });
    divider->SetOnDoubleClick(
        [this]
        {
            SetSideWidth(DefaultSideWidth);
            Save();
        });

    auto body = std::make_unique<SplitBody>(outline_widget, side.get());
    m_body = body.get();
    if (m_settings.side_width != 0)
    {
        body->SetWanted(m_settings.side_width);
    }
    body->SetLayout(grows);
    body->Add(std::move(side));
    body->Add(std::move(divider));
    body->Add(std::move(article));
    body->Add(std::move(outline_panel));
    content->Add(std::move(body));
    m_window.GetRoot().SetContent(std::move(content));
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Close Window",
                  [this]
                  {
                      if (m_hooks.close)
                      {
                          m_hooks.close();
                      }
                  })
        .shortcut = "Super+W";
    m_view_menu = m_menus.AddMenu("View");
    m_view_menu->AddItem("Swift", [this] { SetLanguage(Language::Swift); });
    m_view_menu->AddItem("C++", [this] { SetLanguage(Language::Cpp); });
    m_view_menu->AddSeparator();
    m_view_menu->AddItem("Search", [this] { m_window.SetFocus(m_search); }).shortcut = "Super+F";
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

void View::Start(const std::string& topic)
{
    FillList();
    std::string chosen = topic;
    if (m_library.GetIndex().Find(chosen) == nullptr)
    {
        chosen = m_settings.topic;
    }
    if (m_library.GetIndex().Find(chosen) == nullptr)
    {
        const IndexTopic* first = m_library.GetIndex().First();
        chosen = first != nullptr ? first->id : std::string();
    }
    ShowTopic(chosen);
}

const std::string& View::CurrentTopic() const
{
    return m_topic;
}

Language View::GetLanguage() const
{
    return m_settings.language;
}

void View::Save()
{
    m_settings.topic = m_topic;
    if (m_hooks.save)
    {
        m_hooks.save(m_settings);
    }
}

void View::SetSideWidth(int32_t design)
{
    m_body->SetWanted(std::max(MinimumSideWidth, design));
    m_settings.side_width = m_body->Wanted() == DefaultSideWidth ? 0 : m_body->Wanted();
}

void View::SetLanguage(Language language)
{
    m_language->SetSelected(language == Language::Cpp ? 1 : 0);
    if (language == m_settings.language)
    {
        return;
    }
    m_settings.language = language;
    const int32_t offset = m_scroll->OffsetY();
    BuildArticle();
    m_window.AddTimer(1, [this, offset] { m_scroll->ScrollTo(0, offset); });
    Save();
}

void View::SetQuery(const std::string& query)
{
    if (m_search->Text() != query)
    {
        m_search->SetText(query);
    }
    m_query = query;
    FillList();
}

void View::FillList()
{
    std::vector<std::string> shown;
    const bool filtering = !m_query.empty();
    if (filtering)
    {
        shown = m_library.Search(m_query);
    }
    m_list->Clear();
    m_rows.clear();
    for (const IndexGroup& group : m_library.GetIndex().groups)
    {
        std::vector<const IndexTopic*> topics;
        for (const IndexTopic& topic : group.topics)
        {
            if (!filtering || std::find(shown.begin(), shown.end(), topic.id) != shown.end())
            {
                topics.push_back(&topic);
            }
        }
        if (topics.empty())
        {
            continue;
        }
        const size_t header = m_list->AddItem(group.title);
        m_list->SetItemTone(header, UI::Tone::Muted);
        m_rows.push_back({true, {}});
        for (const IndexTopic* topic : topics)
        {
            std::string text = topic->title;
            if (!topic->tag.empty())
            {
                text += "  [" + topic->tag + "]";
            }
            m_list->AddItem(text);
            m_rows.push_back({false, topic->id});
        }
    }
    if (m_rows.empty())
    {
        m_list->AddItem("No topics match");
        m_list->SetItemTone(0, UI::Tone::Muted);
        m_rows.push_back({true, {}});
    }
    SelectRow();
}

void View::SelectRow()
{
    for (size_t row = 0; row < m_rows.size(); ++row)
    {
        if (!m_rows[row].header && m_rows[row].id == m_topic)
        {
            m_list->SetSelected(row);
            return;
        }
    }
    m_list->SetSelected(UI::ListView::None);
}

void View::ShowTopic(const std::string& id)
{
    if (m_library.GetIndex().Find(id) == nullptr)
    {
        return;
    }
    const bool changed = id != m_topic;
    m_topic = id;
    SelectRow();
    BuildArticle();
    m_scroll->ScrollTo(0, 0);
    if (changed)
    {
        Save();
    }
}

void View::Follow(const std::string& target)
{
    if (target.compare(0, 6, "topic:") == 0)
    {
        ShowTopic(target.substr(6));
    }
}

void View::BuildArticle()
{
    auto column = std::make_unique<UI::Box>(Direction::Column);
    column->SetSpacing(12);
    column->SetPadding({32, 24, 32, 32});
    std::deque<Editor::Document> documents;
    std::swap(documents, m_documents);
    m_headings.clear();
    const Article* article = m_library.Get(m_topic);
    const IndexTopic* topic = m_library.GetIndex().Find(m_topic);
    UI::Widget& root = *column;
    if (topic == nullptr)
    {
        column->Add(Wrapped("No topics", UI::TypeRole::Title, UI::Tone::Text));
    }
    else if (article == nullptr)
    {
        column->Add(Wrapped(topic->title, UI::TypeRole::Title, UI::Tone::Text));
        column->Add(Wrapped("Not written yet", UI::TypeRole::Heading, UI::Tone::Muted));
        column->Add(Wrapped("This topic is planned and has no article.", UI::TypeRole::Body,
                            UI::Tone::Muted));
    }
    else
    {
        column->Add(Wrapped(article->title, UI::TypeRole::Title, UI::Tone::Text));
        if (!article->lede.empty())
        {
            column->Add(Wrapped(article->lede, UI::TypeRole::Heading, UI::Tone::Muted));
        }
        if (!article->chips.empty())
        {
            auto chips = std::make_unique<UI::Flow>();
            chips->SetSpacing(6, 6);
            for (const std::string& chip : article->chips)
            {
                chips->Add(std::make_unique<UI::Badge>(chip, UI::Tone::Info));
            }
            column->Add(std::move(chips));
        }
        const auto link = [this](const std::string& target) { Follow(target); };
        for (size_t index = 0; index < article->blocks.size(); ++index)
        {
            const Block& block = article->blocks[index];
            if (!CodeVisible(article->blocks, index, m_settings.language))
            {
                continue;
            }
            switch (block.kind)
            {
            case BlockKind::Heading2:
            case BlockKind::Heading3:
            {
                auto heading = Wrapped(
                    PlainText(block.spans),
                    block.kind == BlockKind::Heading2 ? UI::TypeRole::Heading : UI::TypeRole::Body,
                    block.kind == BlockKind::Heading2 ? UI::Tone::Text : UI::Tone::Accent);
                heading->SetRole(UI::Role::Heading);
                m_headings.push_back(
                    {heading->Text(), block.kind == BlockKind::Heading3, heading.get()});
                column->Add(std::move(heading));
                break;
            }
            case BlockKind::Paragraph:
            {
                auto text = std::make_unique<RichText>(block.spans);
                text->SetOnLink(link);
                column->Add(std::move(text));
                break;
            }
            case BlockKind::Bullets:
            case BlockKind::Numbers:
            {
                auto list = std::make_unique<UI::Box>(Direction::Column);
                list->SetSpacing(4);
                for (size_t item = 0; item < block.items.size(); ++item)
                {
                    auto text = std::make_unique<RichText>(block.items[item]);
                    text->SetMarker(block.kind == BlockKind::Bullets
                                        ? std::string("\xE2\x80\xA2")
                                        : std::to_string(item + 1) + ".");
                    text->SetOnLink(link);
                    list->Add(std::move(text));
                }
                column->Add(std::move(list));
                break;
            }
            case BlockKind::Note:
            case BlockKind::Warning:
            {
                const bool warning = block.kind == BlockKind::Warning;
                auto card = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Raised);
                card->SetCard(true);
                card->SetPadding({12, 8, 12, 8});
                card->SetSpacing(4);
                card->Add(std::make_unique<UI::Label>(warning ? "Warning" : "Note",
                                                      UI::TypeRole::Body,
                                                      warning ? UI::Tone::Warn : UI::Tone::Info));
                auto text = std::make_unique<RichText>(block.spans);
                text->SetOnLink(link);
                card->Add(std::move(text));
                column->Add(std::move(card));
                break;
            }
            case BlockKind::Code:
                AddCode(root, block);
                break;
            case BlockKind::Sample:
                AddSample(root, block);
                break;
            }
        }
        if (article->truncated)
        {
            column->Add(Wrapped("This article is longer than the viewer shows.", UI::TypeRole::Body,
                                UI::Tone::Muted));
        }
    }
    m_scroll->SetContent(std::move(column));
    documents.clear();
    FillOutline();
}

void View::AddCode(UI::Widget& column, const Block& block)
{
    m_documents.emplace_back();
    Editor::Document& document = m_documents.back();
    document.Load(block.code);
    auto box = std::make_unique<UI::Box>(Direction::Column);
    box->SetSpacing(4);
    auto header = std::make_unique<UI::Box>(Direction::Row);
    header->SetSpacing(Margin);
    UI::LayoutParams centered_grows;
    centered_grows.align = UI::Align::Center;
    centered_grows.stretch = 1;
    auto name = std::make_unique<UI::Label>(LanguageLabel(block.language, block.file),
                                            UI::TypeRole::Body, UI::Tone::Muted);
    name->SetLayout(centered_grows);
    header->Add(std::move(name));
    auto copy = std::make_unique<UI::PushButton>("Copy", UI::ButtonKind::Quiet);
    copy->SetLabel("Copy");
    const std::string text = block.code;
    copy->SetOnActivated([text] { UI::Clipboard::Set(text); });
    header->Add(std::move(copy));
    box->Add(std::move(header));

    size_t widest = 0;
    size_t line = 0;
    for (const char letter : block.code)
    {
        line = letter == '\n' ? 0 : line + 1;
        widest = std::max(widest, line);
    }
    auto scroll = std::make_unique<FitScroll>(widest > WideCodeColumns);
    scroll->SetLabel("Code");
    auto view = std::make_unique<UI::CodeView>(m_window);
    view->SetLabel(block.file.empty() ? "Code" : block.file);
    view->SetReadOnly(true);
    view->SetShowGutter(false);
    view->SetLanguage(EditorLanguage(block.language));
    view->SetDocument(&document);
    scroll->SetContent(std::move(view));
    box->Add(std::move(scroll));
    column.Add(std::move(box));
}

void View::AddSample(UI::Widget& column, const Block& block)
{
    auto row = std::make_unique<UI::Box>(Direction::Row);
    row->SetSpacing(Margin);
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;
    auto button = std::make_unique<UI::PushButton>("Open this project in Code");
    button->SetLayout(centered);
    const std::string name = block.sample;
    button->SetOnActivated(
        [this, name]
        {
            const std::string error = m_hooks.open_sample ? m_hooks.open_sample(name) : "no hook";
            if (!error.empty())
            {
                m_window.ShowAlert("The project was not opened", error,
                                   {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                                   UI::AlertType::Error);
            }
        });
    row->Add(std::move(button));
    auto label = std::make_unique<UI::Label>(name, UI::TypeRole::Mono, UI::Tone::Muted);
    label->SetLayout(centered);
    row->Add(std::move(label));
    column.Add(std::move(row));
}

void View::FillOutline()
{
    m_outline->Clear();
    for (const Heading& heading : m_headings)
    {
        m_outline->AddItem(std::string(heading.minor ? "    " : "") + heading.title);
    }
    m_outline->SetSelected(UI::ListView::None);
}

} // namespace FeatherOS::DocsApp
