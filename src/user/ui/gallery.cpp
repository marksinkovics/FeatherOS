#include "gallery.h"

#include "art.h"
#include "controls/button.h"
#include "controls/combo_box.h"
#include "controls/icon_grid.h"
#include "controls/label.h"
#include "controls/list_view.h"
#include "controls/bottombar.h"
#include "controls/navigation_stack.h"
#include "controls/progress.h"
#include "controls/scroll_view.h"
#include "controls/segmented.h"
#include "controls/simple.h"
#include "controls/slider.h"
#include "controls/sparkline.h"
#include "controls/table_view.h"
#include "controls/tab_view.h"
#include "controls/tabs.h"
#include "controls/text_area.h"
#include "controls/text_field.h"
#include "controls/toggle.h"
#include "controls/toolbar.h"
#include "file_dialog.h"
#include "fonts.h"
#include "layout.h"
#include "menu.h"
#include "semantic.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr int32_t PageMargin = 12;
constexpr int32_t ColumnGap = 18;
constexpr int32_t RowGap = 14;
constexpr int32_t MinimumColumnWidth = 230;
constexpr int32_t SectionGap = 7;
constexpr int32_t HeadingGap = 3;
constexpr int32_t ButtonGap = 6;
constexpr int32_t SliderMaximum = 100;
constexpr int32_t SliderStart = 62;
constexpr int32_t ProgressStart = 480;
constexpr int32_t SampleHeight = 118;
constexpr int32_t SampleWidth = 520;
constexpr int32_t SampleLines = 14;
constexpr int32_t TileMinimumWidth = 66;
constexpr int32_t TileGap = 4;
constexpr int32_t PointerImage = 24;
constexpr int32_t TablePaneWidth = 300;
constexpr int32_t DropDownMinimumWidth = 160;
constexpr int32_t TableRows = 6;
constexpr int32_t GridPaneHeight = 190;
constexpr int32_t AreaPaneHeight = 110;

using Log = std::function<void(const std::string&)>;

void Say(const Log& log, const std::string& line)
{
    if (log)
    {
        log(line);
    }
}

// A layout the reader looks through: its children are the nodes.
template <typename Base> class Plain : public Base
{
public:
    using Base::Base;

    bool SemanticTransparent() const override
    {
        return true;
    }
};

using Column = Plain<Box>;

std::unique_ptr<Column> MakeColumn(int32_t spacing)
{
    auto column = std::make_unique<Column>(Box::Direction::Column);
    column->SetSpacing(spacing);
    return column;
}

std::unique_ptr<Plain<Flow>> MakeFlow()
{
    auto flow = std::make_unique<Plain<Flow>>();
    flow->SetSpacing(ButtonGap, ButtonGap);
    return flow;
}

LayoutParams StartAligned()
{
    LayoutParams params;
    params.align = Align::Start;
    return params;
}

LayoutParams Spanning()
{
    LayoutParams params;
    params.span = true;
    return params;
}

// A box in `sunken` with the border of a field, for what has none of its own: its child is
// inset by the border.
class Frame final : public Box
{
public:
    static constexpr int32_t Border = 2;

    Frame() : Box(Direction::Column)
    {
        SetPadding({Border, Border, Border, Border});
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        const Rectangle bounds = Bounds();
        const Rectangle box{0, 0, bounds.width, bounds.height};
        canvas.FillRoundedRectangle(box, Px(RadiusSmall), context.theme.sunken);
        canvas.StrokeRoundedRectangle(box, Px(RadiusSmall), BorderWidth(context.theme),
                                      context.theme.line);
    }
};

// A column of a fixed width, as the prototype's 520 px wide list of file names: a scroll view
// finds it wider than its viewport.
class FixedWidth final : public Box
{
public:
    explicit FixedWidth(int32_t width) : Box(Direction::Column), m_width(width) {}

    bool SemanticTransparent() const override
    {
        return true;
    }

    Size Measure(int32_t) override
    {
        Size size = Box::Measure(Px(m_width));
        size.width = Px(m_width);
        return size;
    }

private:
    int32_t m_width;
};

// One of the pointers on the desk colour with its name below; resting the pointer on it makes
// the compositor show that pointer (Widget::SetPointerShape).
class PointerTile final : public Widget
{
public:
    PointerTile(PointerId pointer, std::string caption)
        : m_pointer(pointer), m_caption(std::move(caption))
    {
        SetRole(Role::Image);
        SetLabel(m_caption + " pointer");
        SetPointerShape(pointer);
    }

    Size Measure(int32_t) override
    {
        const int32_t line = FontSetOf(TextStyle(TypeRole::Body)).LineHeight();
        return {Px(TileMinimumWidth), 2 * Px(Border) + Px(PaddingTop) + Px(PointerImage) +
                                          Px(ImageGap) + IconGrid::LabelLines * line +
                                          Px(PaddingBottom)};
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        const Theme& theme = context.theme;
        const Rectangle bounds = Bounds();
        const Rectangle box{0, 0, bounds.width, bounds.height};
        canvas.FillRoundedRectangle(box, Px(RadiusSmall), theme.desk);
        canvas.StrokeRoundedRectangle(box, Px(RadiusSmall), BorderWidth(theme), theme.line);
        const int32_t left = (bounds.width - Px(PointerImage)) / 2;
        const int32_t top = Px(Border) + Px(PaddingTop);
        const PointerPoint hotspot = PointerHotspot(m_pointer, Px(PointerImage));
        DrawPointer(canvas, m_pointer, left + hotspot.x, top + hotspot.y, Px(PointerImage),
                    theme.accent, 0);
        const Text::Style style = TextStyle(TypeRole::Body);
        const int32_t line = FontSetOf(style).LineHeight();
        const int32_t width = std::max(0, bounds.width - 2 * Px(Border) - 2 * Px(CaptionPaddingX));
        std::string lines[IconGrid::LabelLines];
        IconGrid::SplitLabel(m_caption, width, &lines[0], &lines[1], TextScale());
        for (int32_t index = 0; index < IconGrid::LabelLines; ++index)
        {
            if (lines[index].empty())
            {
                continue;
            }
            const int32_t y = top + Px(PointerImage) + Px(ImageGap) + index * line;
            const Text::Layout& whole = m_cache.Lay(lines[index], style);
            const int32_t extent = whole.Extent().width;
            if (extent <= width)
            {
                whole.Draw(canvas, {(bounds.width - extent) / 2, y}, theme.text);
            }
            else
            {
                canvas.DrawLayout(m_cache.Line(lines[index], style, width),
                                  {Px(Border) + Px(CaptionPaddingX), y, width, line}, theme.text);
            }
        }
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

private:
    static constexpr int32_t Border = 1;
    static constexpr int32_t PaddingTop = 8;
    static constexpr int32_t PaddingBottom = 6;
    static constexpr int32_t ImageGap = 5;
    static constexpr int32_t CaptionPaddingX = 2;

    PointerId m_pointer;
    std::string m_caption;
    TextCache m_cache;
};

MenuModel MakeMenu(const Log& log)
{
    const auto choose = [log](const char* name)
    { return [log, name] { Say(log, std::string("chose ") + name); }; };
    MenuModel model;
    model.AddItem("Open", choose("Open")).shortcut = "Enter";
    model.AddItem("Rename", choose("Rename")).shortcut = "F2";
    model.AddCheckItem("Show hidden", true, choose("Show hidden"));
    model.AddSeparator();
    model.AddItem("Unavailable", choose("Unavailable")).enabled = false;
    model.AddItem("Move to Trash", choose("Move to Trash")).glyph = GlyphId::Trash;
    return model;
}

// The page: the prototype's grid of sections. It answers for every place that has no menu of its
// own, a right press on it included (Widget::OnContextMenu), so one gesture opens one menu.
class Page final : public Plain<GridLayout>
{
public:
    Page(Window& window, Log log) : m_window(window), m_log(std::move(log)) {}

    void OnContextMenu(Point point, bool) override
    {
        const Rectangle at = ToSurface(*this, {point.x, point.y, 0, 0});
        if (m_window.OpenMenuAt(MakeMenu(m_log), {at.x, at.y}))
        {
            Say(m_log, "context menu opened");
        }
    }

private:
    Window& m_window;
    Log m_log;
};

// A section: the title in `muted` over a 1 px `line`, then its rows 7 px apart.
class Section final : public Box
{
public:
    explicit Section(const char* title) : Box(Direction::Column)
    {
        SetRole(Role::Group);
        SetLabel(title);
        SetSpacing(SectionGap);
        auto heading = MakeColumn(HeadingGap);
        auto text = std::make_unique<UI::Label>(title, TypeRole::Body, Tone::Muted);
        text->SetRole(Role::Heading);
        text->SetWrapping(true);
        heading->Add(std::move(text));
        auto rule = std::make_unique<Separator>();
        rule->SetRole(Role::Separator);
        heading->Add(std::move(rule));
        Add(std::move(heading));
    }
};

std::unique_ptr<PushButton> MakeButton(const char* text, ButtonKind kind, const Log& log)
{
    auto button = std::make_unique<PushButton>(text, kind);
    const std::string name = text;
    button->SetOnActivated([log, name] { Say(log, "activated " + name); });
    return button;
}

std::unique_ptr<TextField> MakeField(Window& window, const char* label, const Log& log)
{
    auto field = std::make_unique<TextField>(window);
    field->SetLabel(label);
    const std::string name = label;
    field->SetOnActivated([log, name] { Say(log, "entered " + name); });
    return field;
}

std::unique_ptr<CheckBox> MakeCheck(const char* text, bool checked, const Log& log)
{
    auto check = std::make_unique<CheckBox>(text);
    check->SetChecked(checked);
    const std::string name = text;
    check->SetOnToggled([log, name](bool on)
                        { Say(log, "toggled " + name + (on ? " on" : " off")); });
    return check;
}

std::unique_ptr<Switch> MakeSwitch(const char* text, bool checked, const Log& log)
{
    auto toggle = std::make_unique<Switch>(text);
    toggle->SetChecked(checked);
    const std::string name = text;
    toggle->SetOnToggled([log, name](bool on)
                         { Say(log, "toggled " + name + (on ? " on" : " off")); });
    return toggle;
}

std::unique_ptr<Section> ButtonsSection(const Log& log)
{
    auto section = std::make_unique<Section>("Buttons");
    auto buttons = MakeFlow();
    buttons->Add(MakeButton("Primary", ButtonKind::Primary, log));
    buttons->Add(MakeButton("Default", ButtonKind::Default, log));
    buttons->Add(MakeButton("Quiet", ButtonKind::Quiet, log));
    buttons->Add(MakeButton("Delete", ButtonKind::Destructive, log));
    auto disabled = MakeButton("Disabled", ButtonKind::Default, log);
    disabled->SetEnabled(false);
    buttons->Add(std::move(disabled));
    section->Add(std::move(buttons));
    return section;
}

std::unique_ptr<Section> FieldsSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Text fields");
    auto search = MakeField(window, "Search files", log);
    search->SetPlaceholder("Search files");
    section->Add(std::move(search));
    auto name = MakeField(window, "Folder name", log);
    name->SetText("feather");
    section->Add(std::move(name));
    auto rename = MakeField(window, "Rename to", log);
    rename->SetText("bad name/");
    rename->SetError("Names can't contain a slash.");
    section->Add(std::move(rename));
    return section;
}

std::unique_ptr<Section> ChecksSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Checks and radios");
    section->Add(MakeCheck("Show hidden files", true, log));
    section->Add(MakeCheck("Use 24-hour clock", false, log));
    auto radios = std::make_unique<RadioGroup>(window);
    radios->SetLabel("When the lid closes");
    radios->SetSpacing(SectionGap);
    const char* names[] = {"Sleep", "Shut down"};
    for (const char* name : names)
    {
        radios->AddRadio(std::make_unique<RadioButton>(name));
    }
    radios->SetSelected(0);
    RadioGroup* group = radios.get();
    group->SetOnChanged([group, log, names](size_t index)
                        { Say(log, std::string("selected ") + names[index]); });
    section->Add(std::move(radios));
    return section;
}

std::unique_ptr<Section> SwitchesSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Switches and segments");
    section->Add(MakeSwitch("Wi-Fi", true, log));
    section->Add(MakeSwitch("Do Not Disturb", false, log));
    auto segments = std::make_unique<SegmentedControl>();
    segments->SetLabel("Range");
    for (const char* name : {"Day", "Week", "Month"})
    {
        segments->AddItem(name);
    }
    segments->SetSelected(0);
    SegmentedControl* control = segments.get();
    segments->SetOnChanged([control, log](size_t index)
                           { Say(log, "selected " + control->ItemText(index)); });
    segments->SetLayout(StartAligned());
    section->Add(std::move(segments));
    auto order = std::make_unique<ComboBox>(window);
    order->SetLabel("Sort order");
    for (const char* name : {"Name", "Date modified", "Size", "Kind"})
    {
        order->AddItem(name);
    }
    order->SetSelected(0);
    order->SetMinimumWidth(DropDownMinimumWidth);
    ComboBox* drop = order.get();
    order->SetOnChanged([drop, log](size_t index) { Say(log, "chose " + drop->ItemText(index)); });
    order->SetLayout(StartAligned());
    section->Add(std::move(order));
    return section;
}

std::unique_ptr<Section> SlidersSection(const Log& log)
{
    auto section = std::make_unique<Section>("Sliders and progress");
    auto slider = std::make_unique<Slider>();
    slider->SetRange(0, SliderMaximum);
    slider->SetValue(SliderStart);
    slider->SetLabel("Sample slider");
    slider->SetOnChanged([log](int32_t value)
                         { Say(log, "changed Slider " + std::to_string(value)); });
    section->Add(std::move(slider));
    auto progress = std::make_unique<ProgressBar>();
    progress->SetValue(ProgressStart);
    progress->SetLabel("Copying");
    section->Add(std::move(progress));
    auto working = std::make_unique<ProgressBar>();
    working->SetIndeterminate(true);
    working->SetLabel("Working");
    section->Add(std::move(working));
    section->Add(std::make_unique<Label>("Copying 48 of 100 MiB", TypeRole::Body, Tone::Muted));
    return section;
}

std::unique_ptr<Section> TabsSection(const Log& log)
{
    auto section = std::make_unique<Section>("Tabs");
    auto tabs = std::make_unique<TabBar>();
    tabs->SetLabel("Sample tabs");
    for (const char* name : {"General", "Sharing", "Details"})
    {
        tabs->AddTab(name);
    }
    auto pane = std::make_unique<Label>("General pane", TypeRole::Body, Tone::Muted);
    Label* shown = pane.get();
    TabBar* bar = tabs.get();
    tabs->SetOnChanged(
        [bar, shown, log](size_t index)
        {
            shown->SetText(bar->TabText(index) + " pane");
            Say(log, "selected tab " + bar->TabText(index));
        });
    section->Add(std::move(tabs));
    section->Add(std::move(pane));
    return section;
}

std::unique_ptr<Section> TabViewSection(const Log& log)
{
    auto section = std::make_unique<Section>("Tab view");
    auto position = std::make_unique<SegmentedControl>();
    position->SetLabel("Tab position");
    for (const char* name : {"Top", "Bottom", "Left", "Right"})
    {
        position->AddItem(name);
    }
    position->SetSelected(0);
    position->SetLayout(StartAligned());
    auto view = std::make_unique<TabView>();
    view->Bar().SetLabel("View tabs");
    for (const char* name : {"General", "Sharing", "Details"})
    {
        view->AddTab(name, std::make_unique<Label>(std::string(name) + " page", TypeRole::Body,
                                                   Tone::Muted));
    }
    TabView* shown = view.get();
    view->SetOnChanged([shown, log](size_t index)
                       { Say(log, "selected page " + shown->Bar().TabText(index)); });
    position->SetOnChanged(
        [shown, log](size_t index)
        {
            constexpr TabPosition Positions[] = {TabPosition::Top, TabPosition::Bottom,
                                                 TabPosition::Left, TabPosition::Right};
            shown->SetPosition(Positions[std::min<size_t>(index, 3)]);
            Say(log, "tab position " + std::to_string(index));
        });
    section->Add(std::move(position));
    section->Add(std::move(view));
    return section;
}

std::unique_ptr<Section> NavigationSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Navigation stack");
    auto stack = std::make_unique<NavigationStack>(window);
    NavigationStack* shown = stack.get();
    auto home = std::make_unique<Box>(Box::Direction::Column);
    home->SetPadding({PageMargin, PageMargin, PageMargin, PageMargin});
    auto open = std::make_unique<PushButton>("Open details");
    open->SetLayout(StartAligned());
    open->SetOnActivated(
        [shown]
        {
            auto text = std::make_unique<Label>("The back button, Escape and Super+[ return.",
                                                TypeRole::Body, Tone::Muted);
            text->SetWrapping(true);
            shown->Push("Details", std::move(text));
        });
    home->Add(std::move(open));
    stack->SetRoot("Sample stack", std::move(home));
    stack->SetOnChanged([shown, log](size_t) { Say(log, "navigated to " + shown->TopTitle()); });
    section->Add(std::move(stack));
    return section;
}

std::unique_ptr<Section> BarsSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Toolbar and bottom bar");
    auto toolbar = std::make_unique<Toolbar>();
    toolbar->SetLabel("Sample toolbar");
    for (const char* text : {"Back", "Forward", "Up"})
    {
        toolbar->AddLeading(MakeButton(text, ButtonKind::Default, log));
    }
    toolbar->SetMiddle(MakeField(window, "Sample path", log));
    section->Add(std::move(toolbar));
    auto bottom = std::make_unique<Bottombar>();
    bottom->SetLabel("Sample bottom bar");
    bottom->SetMiddle(std::make_unique<Label>("12 items", TypeRole::Body, Tone::Muted));
    auto size = std::make_unique<Slider>();
    size->SetRange(0, SliderMaximum);
    size->SetValue(SliderStart);
    size->SetLabel("Sample icon size");
    size->SetOnChanged([log](int32_t value)
                       { Say(log, "changed Slider " + std::to_string(value)); });
    bottom->AddTrailing(std::move(size));
    section->Add(std::move(bottom));
    return section;
}

std::unique_ptr<Section> ListSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("List");
    auto list = std::make_unique<ListView>(window);
    list->SetLabel("Sample list");
    list->AddItem("home", GlyphId::Folder);
    list->AddItem("system", GlyphId::Folder);
    list->AddItem("notes.txt", GlyphId::File);
    list->SetSelected(0);
    ListView* rows = list.get();
    list->SetOnChanged([rows, log](size_t index)
                       { Say(log, "selected " + rows->ItemText(index)); });
    section->Add(std::move(list));
    return section;
}

std::unique_ptr<Section> MenuSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Menu and tooltip");
    auto buttons = MakeFlow();
    auto open_menu = std::make_unique<PushButton>("Open menu");
    PushButton* anchor = open_menu.get();
    Window* owner = &window;
    open_menu->SetOnActivated(
        [owner, anchor, log]
        {
            if (owner->OpenMenu(MakeMenu(log), *anchor))
            {
                Say(log, "menu opened");
            }
        });
    buttons->Add(std::move(open_menu));
    auto tip = std::make_unique<PushButton>("Hover for tip");
    tip->SetTip("Tooltips wait 500 ms");
    buttons->Add(std::move(tip));
    section->Add(std::move(buttons));
    return section;
}

std::unique_ptr<Section> DialogsSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Dialogs and notifications");
    Window* owner = &window;
    auto buttons = MakeFlow();
    auto dialog = std::make_unique<PushButton>("Show dialog");
    dialog->SetOnActivated(
        [owner, log]
        {
            owner->ShowDialog(
                "Replace notes.txt?", "A file with this name already exists in /home.",
                {{"Cancel", ButtonKind::Default, [log] { Say(log, "dialog chose Cancel"); }},
                 {"Replace", ButtonKind::Primary, [log] { Say(log, "dialog chose Replace"); }}},
                [log] { Say(log, "dialog cancelled"); });
            Say(log, "dialog opened");
        });
    buttons->Add(std::move(dialog));
    auto kinds = std::make_unique<SegmentedControl>();
    kinds->SetLabel("Alert type");
    for (const char* name : {"OK", "Warning", "Error", "Info"})
    {
        kinds->AddItem(name);
    }
    kinds->SetSelected(1);
    kinds->SetLayout(StartAligned());
    SegmentedControl* kind = kinds.get();
    kinds->SetOnChanged([kind, log](size_t index)
                        { Say(log, "selected " + kind->ItemText(index)); });
    auto alert = std::make_unique<PushButton>("Show alert");
    alert->SetOnActivated(
        [owner, log, kind]
        {
            constexpr AlertType Types[] = {AlertType::Ok, AlertType::Warning, AlertType::Error,
                                           AlertType::Info};
            owner->ShowAlert("The disk is almost full",
                             "Only 3% is left. Move files to the Trash or to another disk.",
                             {{"OK", ButtonKind::Primary, [log] { Say(log, "alert chose OK"); }}},
                             Types[std::min<size_t>(kind->Selected(), 3)]);
            Say(log, "alert opened");
        });
    buttons->Add(std::move(alert));
    auto toast = std::make_unique<PushButton>("Show notification");
    toast->SetOnActivated(
        [owner, log]
        {
            owner->ShowToast(GlyphId::Check, "Copy finished", "12 files to /home");
            Say(log, "toast shown");
        });
    buttons->Add(std::move(toast));
    section->Add(std::move(buttons));
    section->Add(std::move(kinds));
    auto badges = MakeFlow();
    badges->Add(std::make_unique<Badge>("OK", Tone::Ok));
    badges->Add(std::make_unique<Badge>("Warning", Tone::Warn));
    badges->Add(std::make_unique<Badge>("Error", Tone::Bad));
    badges->Add(std::make_unique<Badge>("Info", Tone::Info));
    section->Add(std::move(badges));
    return section;
}

std::unique_ptr<Section> CursorsSection()
{
    auto section = std::make_unique<Section>("Cursors: hover a tile to try it");
    section->SetLayout(Spanning());
    auto tiles = std::make_unique<Plain<GridLayout>>();
    tiles->SetMinimumColumnWidth(TileMinimumWidth);
    tiles->SetGaps(TileGap, TileGap);
    struct Entry
    {
        PointerId pointer;
        const char* caption;
    };
    const Entry entries[] = {
        {PointerId::Arrow, "Arrow"},
        {PointerId::Link, "Link"},
        {PointerId::Text, "Text"},
        {PointerId::Working, "Working"},
        {PointerId::Busy, "Busy"},
        {PointerId::Move, "Move"},
        {PointerId::Moving, "Moving"},
        {PointerId::ResizeVertical, "Resize \xE2\x86\x95"},
        {PointerId::ResizeHorizontal, "Resize \xE2\x86\x94"},
        {PointerId::ResizeNwse, "Resize \xE2\x86\x98"},
        {PointerId::ResizeNesw, "Resize \xE2\x86\x97"},
        {PointerId::NotAllowed, "Not allowed"},
        {PointerId::Precise, "Precise"},
    };
    for (const Entry& entry : entries)
    {
        tiles->Add(std::make_unique<PointerTile>(entry.pointer, entry.caption));
    }
    section->Add(std::move(tiles));
    return section;
}

std::unique_ptr<Section> ScrollSection()
{
    auto section = std::make_unique<Section>("Scroll bars");
    auto frame = std::make_unique<Frame>();
    auto scroll = std::make_unique<ScrollView>();
    scroll->SetLabel("Scroll bar sample");
    scroll->SetFocusable(true);
    scroll->SetPreferredSize({0, SampleHeight - 2 * Frame::Border});
    auto lines = std::make_unique<FixedWidth>(SampleWidth);
    lines->SetPadding({8, 6, 8, 6});
    for (int32_t index = 1; index <= SampleLines; ++index)
    {
        lines->Add(std::make_unique<Label>(
            "/home/screenshots/desktop-" + std::to_string(index) + ".bmp", TypeRole::Mono));
    }
    scroll->SetContent(std::move(lines));
    frame->Add(std::move(scroll));
    section->Add(std::move(frame));
    section->Add(std::make_unique<Label>("Thin until hovered, accent while dragged", TypeRole::Body,
                                         Tone::Muted));
    return section;
}

std::unique_ptr<Section> TypeSection()
{
    auto section = std::make_unique<Section>("Type: Inter and JetBrains Mono, regular only");
    section->Add(std::make_unique<Label>("Display 32", TypeRole::Display));
    section->Add(std::make_unique<Label>("Title 24", TypeRole::Title));
    section->Add(std::make_unique<Label>("Heading 20", TypeRole::Heading));
    section->Add(std::make_unique<Label>("Body 16", TypeRole::Body));
    section->Add(std::make_unique<Label>("mono 16 $ ls /bin", TypeRole::Mono));
    return section;
}

std::unique_ptr<Section> SparklineSection()
{
    auto section = std::make_unique<Section>("History graphs");
    // A wave of 40 points, 0 to 100, and a graph that has only begun.
    uint64_t wave[Sparkline::MaximumPoints];
    for (size_t index = 0; index < Sparkline::MaximumPoints; ++index)
    {
        const uint64_t phase = index % 20;
        wave[index] = (phase < 10 ? phase : 20 - phase) * 10;
    }
    auto busy = std::make_unique<Sparkline>();
    busy->SetLabel("Sample history");
    busy->SetMaximum(100);
    busy->SetPoints(wave, Sparkline::MaximumPoints);
    section->Add(std::move(busy));
    auto started = std::make_unique<Sparkline>(Tone::Ok);
    started->SetLabel("Short history");
    started->SetAutoMaximum(50);
    started->SetPoints(wave, 6);
    section->Add(std::move(started));
    section->Add(std::make_unique<Label>("The last 40 values", TypeRole::Body, Tone::Muted));
    return section;
}

std::unique_ptr<TableView> MakeTable(const Log& log)
{
    auto table = std::make_unique<TableView>();
    table->SetLabel("Sample table");
    table->SetVisibleRows(TableRows);
    table->AddColumn("Name");
    table->AddColumn("Size (KiB)", TableView::ColumnKind::Number);
    table->AddColumn("Age (days)", TableView::ColumnKind::Number);
    table->AddRow({"wickdeep", "812", "3"});
    table->AddRow({"featherfall", "640", "12"});
    table->AddRow({"notes.txt", "4", "1"});
    table->AddRow({"kernel.elf", "2048", "7"});
    table->AddRow({"readme.md", "2", "40"});
    table->AddRow({"fontview", "96", "21"});
    table->AddRow({"screenshot.bmp", "2304", "2"});
    table->AddRow({"calc", "28", "90"});
    TableView* rows = table.get();
    table->SetOnChanged([rows, log](size_t row) { Say(log, "selected " + rows->Cell(row, 0)); });
    table->SetOnActivated([rows, log](size_t row) { Say(log, "opened " + rows->Cell(row, 0)); });
    table->SetOnSorted(
        [rows, log](size_t column, bool ascending)
        {
            Say(log,
                "sorted " + rows->ColumnTitle(column) + (ascending ? " ascending" : " descending"));
        });
    return table;
}

std::unique_ptr<Frame> MakeIcons(const Log& log)
{
    auto frame = std::make_unique<Frame>();
    auto scroll = std::make_unique<ScrollView>();
    scroll->SetLabel("Icons");
    scroll->SetPreferredSize({0, GridPaneHeight});
    auto grid = std::make_unique<IconGrid>();
    grid->SetLabel("Sample icons");
    grid->AddAppItem("Files", AppId::Files);
    grid->AddAppItem("Notes", AppId::Notes);
    grid->AddAppItem("Calculator", AppId::Calculator);
    grid->AddItem("Documents", GlyphId::Folder);
    grid->AddItem("notes.txt", GlyphId::File, IconGrid::Tone::Muted);
    grid->AddItem("Pictures", GlyphId::Folder);
    grid->AddItem("Trash", GlyphId::Trash, IconGrid::Tone::Muted);
    grid->AddAppItem("Terminal", AppId::Terminal);
    IconGrid* cells = grid.get();
    grid->SetOnChanged([cells, log](size_t index)
                       { Say(log, "selected " + cells->ItemText(index)); });
    grid->SetOnActivated([cells, log](size_t index)
                         { Say(log, "opened " + cells->ItemText(index)); });
    scroll->SetContent(std::move(grid));
    frame->Add(std::move(scroll));
    return frame;
}

std::unique_ptr<ScrollView> MakeArea(Window& window, const Log& log)
{
    auto scroll = std::make_unique<ScrollView>();
    scroll->SetLabel("Text");
    scroll->SetPreferredSize({0, AreaPaneHeight});
    auto area = std::make_unique<TextArea>(window);
    area->SetLabel("Sample text");
    area->SetPlaceholder("Write something");
    area->SetText("FeatherOS is a small kernel with a desktop of its own.\n"
                  "Every control here is drawn by the program itself, from outlines and "
                  "tokens; nothing is a picture.\n\n"
                  "Select a line, wrap it, edit it, scroll it.");
    area->SetOnChanged([log] { Say(log, "edited Sample text"); });
    scroll->SetContent(std::move(area));
    return scroll;
}

std::unique_ptr<Plain<Flow>> FileDialogButtons(Window& window, const Log& log)
{
    Window* owner = &window;
    auto buttons = MakeFlow();
    // The chosen file is read, or written with a fixed text, so that the dialogs can be tried
    // on a real file system.
    const auto chosen = [log](bool save)
    {
        return [log, save](std::unique_ptr<Document> document)
        {
            const std::string verb = save ? "save" : "open";
            if (document == nullptr)
            {
                Say(log, verb + " cancelled");
                return;
            }
            const std::string name(document->Name().Bytes());
            std::string bytes;
            const Document::Error error =
                save ? document->Save("Saved by elements.\n") : document->Read(&bytes);
            Say(log, verb + " chose " + name +
                         (error == Document::Error::None
                              ? (save ? " saved" : " read " + std::to_string(bytes.size()))
                              : std::string(" failed: ") + DescribeDocumentError(error)));
        };
    };
    auto open = std::make_unique<PushButton>("Open file");
    open->SetOnActivated(
        [owner, log, chosen]
        {
            FileDialogOptions options;
            options.title = "Open file";
            owner->ShowOpenDialog(options, chosen(false));
            Say(log, "open dialog opened");
        });
    buttons->Add(std::move(open));
    auto save = std::make_unique<PushButton>("Save file");
    save->SetOnActivated(
        [owner, log, chosen]
        {
            FileDialogOptions options;
            options.title = "Save file";
            options.name = "untitled.txt";
            owner->ShowSaveDialog(options, chosen(true));
            Say(log, "save dialog opened");
        });
    buttons->Add(std::move(save));
    return buttons;
}

std::unique_ptr<Section> DataSection(Window& window, const Log& log)
{
    auto section = std::make_unique<Section>("Table, icons and text area");
    section->SetLayout(Spanning());
    section->Add(FileDialogButtons(window, log));
    auto panes = std::make_unique<Plain<GridLayout>>();
    panes->SetMinimumColumnWidth(TablePaneWidth);
    panes->SetGaps(ColumnGap, RowGap);
    panes->Add(MakeTable(log));
    panes->Add(MakeIcons(log));
    auto area = MakeArea(window, log);
    area->SetLayout(Spanning());
    panes->Add(std::move(area));
    section->Add(std::move(panes));
    return section;
}

} // namespace

void BuildGallery(Window& window, const GalleryOptions& options)
{
    const Log& log = options.log;
    auto page = std::make_unique<Page>(window, log);
    page->SetMinimumColumnWidth(MinimumColumnWidth);
    page->SetGaps(ColumnGap, RowGap);
    page->SetPadding({PageMargin, PageMargin, PageMargin, PageMargin});
    page->Add(ButtonsSection(log));
    page->Add(FieldsSection(window, log));
    page->Add(ChecksSection(window, log));
    page->Add(SwitchesSection(window, log));
    page->Add(SlidersSection(log));
    page->Add(TabsSection(log));
    page->Add(TabViewSection(log));
    page->Add(ListSection(window, log));
    page->Add(MenuSection(window, log));
    page->Add(DialogsSection(window, log));
    page->Add(CursorsSection());
    page->Add(ScrollSection());
    page->Add(TypeSection());
    page->Add(DataSection(window, log));
    page->Add(SparklineSection());
    page->Add(NavigationSection(window, log));
    page->Add(BarsSection(window, log));

    auto scroll = std::make_unique<ScrollView>();
    scroll->SetLabel("Gallery");
    if (options.page_scroll != nullptr)
    {
        *options.page_scroll = scroll.get();
    }
    LayoutParams grows;
    grows.stretch = 1;
    scroll->SetLayout(grows);
    scroll->SetContent(std::move(page));
    auto content = std::make_unique<Box>(Box::Direction::Column);
    content->SetRole(Role::Window);
    content->SetLabel("UI Elements");
    content->Add(std::move(scroll));
    window.GetRoot().SetContent(std::move(content));

    if (log)
    {
        window.SetAccessListener(
            [&window, log](NodeId id, SemanticEvent event)
            {
                SemanticNode node;
                if (event == SemanticEvent::Focus &&
                    DescribeNode(window, id, &node) == AccessStatus::Ok &&
                    (node.states & Mask(State::Focused)) != 0)
                {
                    Say(log,
                        std::string("focus ") + RoleName(node.role) + " " + std::string(node.name));
                }
            });
    }
}

} // namespace FeatherOS::UI
