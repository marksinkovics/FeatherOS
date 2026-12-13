#include "view.h"

#include "user/graphics/canvas.h"
#include "user/ui/document.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/layout.h"

#include <utility>

namespace FeatherOS::ViewerApp
{

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t Key0 = 11;
constexpr uint16_t KeyMinus = 12;
constexpr uint16_t KeyEqual = 13;
constexpr uint16_t KeyF = 33;
constexpr uint16_t KeyKeypadMinus = 74;
constexpr uint16_t KeyKeypadPlus = 78;
constexpr uint16_t KeyKeypad0 = 82;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyPageDown = 109;

std::string Directory(const std::string& path)
{
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos)
    {
        return ".";
    }
    return slash == 0 ? "/" : path.substr(0, slash);
}

std::string BaseName(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder == "/" ? "/" + name : folder + "/" + name;
}

} // namespace

class PictureWidget : public UI::Widget
{
public:
    PictureWidget(Model& model, const Graphics::Surface& surface, const bool& drop_over)
        : m_model(model), m_surface(surface), m_drop_over(drop_over)
    {
        SetRole(UI::Role::Image);
    }

    void Arrange(const UI::Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        m_model.SetViewport(bounds.width, bounds.height);
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Rectangle own = Bounds();
        canvas.FillRectangle({0, 0, own.width, own.height}, context.theme.sunken);
        if (m_model.HasPicture())
        {
            const UI::Point origin = m_model.Origin();
            const UI::Size size = m_model.Displayed();
            canvas.DrawSurfaceScaled(m_surface, {origin.x, origin.y, size.width, size.height});
        }
        if (m_drop_over)
        {
            canvas.StrokeRoundedRectangle({0, 0, own.width, own.height}, 0, Px(3),
                                          context.theme.accent);
        }
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        switch (event.kind)
        {
        case UI::PointerKind::Press:
            if (event.button != UI::Button::Left)
            {
                return false;
            }
            m_dragging = true;
            m_last = event.position;
            return true;
        case UI::PointerKind::Move:
            if (!m_dragging || (event.buttons & static_cast<uint8_t>(UI::Button::Left)) == 0)
            {
                m_dragging = false;
                return false;
            }
            m_model.Pan(event.position.x - m_last.x, event.position.y - m_last.y);
            m_last = event.position;
            Invalidate();
            return true;
        case UI::PointerKind::Release:
        case UI::PointerKind::Cancel:
            m_dragging = false;
            return event.kind == UI::PointerKind::Release;
        case UI::PointerKind::Scroll:
            if (event.scroll_y < 0)
            {
                m_model.ZoomIn(event.position);
            }
            else if (event.scroll_y > 0)
            {
                m_model.ZoomOut(event.position);
            }
            else
            {
                return false;
            }
            Invalidate();
            return true;
        default:
            return false;
        }
    }

private:
    Model& m_model;
    const Graphics::Surface& m_surface;
    const bool& m_drop_over;
    bool m_dragging = false;
    UI::Point m_last{0, 0};
};

namespace
{

// The whole window takes a drop, the picture pane or the line that says why there is none.
class DropBox final : public UI::Box
{
public:
    DropBox(View& view, bool& over) : UI::Box(Direction::Column), m_view(view), m_over(over) {}

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        UI::Box::Paint(canvas, context);
        if (m_over)
        {
            canvas.StrokeRoundedRectangle({0, 0, Bounds().width, Bounds().height}, 0, Px(3),
                                          context.theme.accent);
        }
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        if (info.kind != Desktop::Wire::ClipboardKind::Files)
        {
            return 0;
        }
        SetOver(true);
        return Desktop::Wire::DragCopy;
    }

    void OnDragLeave() override
    {
        SetOver(false);
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        return m_view.OpenDropped(data.files);
    }

private:
    View& m_view;
    bool& m_over;

    void SetOver(bool over)
    {
        if (m_over != over)
        {
            m_over = over;
            Invalidate();
        }
    }
};

} // namespace

View::View(UI::Window& window, Source& source, std::function<void(const std::string&)> set_title,
           std::function<void()> finish)
    : m_window(window), m_source(source), m_set_title(std::move(set_title)),
      m_finish(std::move(finish))
{
    Build();
    BuildShortcuts();
    BuildMenus();
}

View::~View() = default;

void View::Build()
{
    auto content = std::make_unique<DropBox>(*this, m_drop_over);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Viewer");

    UI::LayoutParams grows;
    grows.stretch = 1;
    auto picture = std::make_unique<PictureWidget>(m_model, m_surface, m_drop_over);
    picture->SetLayout(grows);
    m_picture = picture.get();
    content->Add(std::move(picture));

    auto top = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    top->SetLayout(grows);
    m_top = top.get();
    content->Add(std::move(top));

    auto line = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;
    line->SetLayout(centered);
    line->SetWrapping(true);
    m_line = line.get();
    content->Add(std::move(line));

    auto bottom = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    bottom->SetLayout(grows);
    m_bottom = bottom.get();
    content->Add(std::move(bottom));

    m_top->SetVisible(false);
    m_line->SetVisible(false);
    m_bottom->SetVisible(false);
    m_window.GetRoot().SetContent(std::move(content));
}

void View::BuildShortcuts()
{
    const uint8_t shift = UI::Mask(UI::Modifier::Shift);
    struct Binding
    {
        uint16_t code;
        uint8_t modifiers;
        std::function<void()> action;
    };
    const Binding bindings[] = {
        {KeyEqual, 0, [this] { ZoomInStep(); }},
        {KeyEqual, shift, [this] { ZoomInStep(); }},
        {KeyKeypadPlus, 0, [this] { ZoomInStep(); }},
        {KeyMinus, 0, [this] { ZoomOutStep(); }},
        {KeyKeypadMinus, 0, [this] { ZoomOutStep(); }},
        {Key0, 0, [this] { ActualSize(); }},
        {KeyKeypad0, 0, [this] { ActualSize(); }},
        {KeyF, 0, [this] { FitToWindow(); }},
        {KeyRight, 0, [this] { Next(); }},
        {KeyDown, 0, [this] { Next(); }},
        {KeyPageDown, 0, [this] { Next(); }},
        {KeyLeft, 0, [this] { Previous(); }},
        {KeyUp, 0, [this] { Previous(); }},
        {KeyPageUp, 0, [this] { Previous(); }},
        {KeyEscape, 0, [this] { m_finish(); }},
    };
    for (const Binding& binding : bindings)
    {
        m_window.AddShortcut(binding.code, binding.modifiers, binding.action);
    }
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Next Picture", [this] { Next(); }).shortcut = "Right";
    file->AddItem("Previous Picture", [this] { Previous(); }).shortcut = "Left";
    file->AddSeparator();
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
    UI::MenuModel* view = m_menus.AddMenu("View");
    view->AddItem("Zoom In", [this] { ZoomInStep(); }).shortcut = "+";
    view->AddItem("Zoom Out", [this] { ZoomOutStep(); }).shortcut = "-";
    view->AddItem("Actual Size", [this] { ActualSize(); }).shortcut = "0";
    view->AddItem("Fit to Window", [this] { FitToWindow(); }).shortcut = "F";
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

Model& View::GetModel()
{
    return m_model;
}

const std::string& View::Path() const
{
    return m_path;
}

const std::string& View::Message() const
{
    return m_message;
}

void View::ZoomInStep()
{
    m_model.ZoomInCentered();
    m_picture->Invalidate();
}

void View::ZoomOutStep()
{
    m_model.ZoomOutCentered();
    m_picture->Invalidate();
}

void View::ActualSize()
{
    m_model.ActualSize();
    m_picture->Invalidate();
}

void View::FitToWindow()
{
    m_model.Fit();
    m_picture->Invalidate();
}

void View::Show(const std::string& path, Loaded loaded)
{
    m_path = path;
    const std::string name = UI::DisplayFileName(BaseName(path));
    const bool shown = loaded.problem == Problem::None;
    m_message = Sentence(loaded);
    if (shown)
    {
        m_surface = std::move(loaded.surface);
        m_model.SetPicture(m_surface.Width(), m_surface.Height());
        m_picture->SetLabel(name);
        m_set_title(TitleFor(name, loaded.width, loaded.height));
    }
    else
    {
        m_surface = Graphics::Surface(1, 1);
        m_model.SetPicture(0, 0);
        m_picture->SetLabel("");
        m_line->SetText(m_message);
        m_set_title(TitleFor(name, loaded.width, loaded.height));
    }
    m_picture->SetVisible(shown);
    m_top->SetVisible(!shown);
    m_line->SetVisible(!shown);
    m_bottom->SetVisible(!shown);
    m_picture->Invalidate();
}

void View::Next()
{
    Step(1);
}

void View::Previous()
{
    Step(-1);
}

void View::Step(int direction)
{
    if (m_path.empty())
    {
        return;
    }
    const std::string folder = Directory(m_path);
    const std::string current = BaseName(m_path);
    std::vector<std::string> names;
    if (!m_source.List(folder, &names))
    {
        return;
    }
    const std::vector<std::string> pictures = PictureNames(names, current);
    if (pictures.empty())
    {
        return;
    }
    const std::string& next = pictures[Neighbour(pictures, current, direction)];
    if (next == current)
    {
        return;
    }
    Open(Join(folder, next));
}

bool View::OpenDropped(const std::vector<UI::FileListEntry>& files)
{
    for (const UI::FileListEntry& entry : files)
    {
        if (!PictureNames({BaseName(entry.path)}, "").empty() && UI::FileStillThere(entry))
        {
            Open(entry.path);
            return true;
        }
    }
    return false;
}

void View::Open(const std::string& path)
{
    m_surface = Graphics::Surface(1, 1);
    m_model.SetPicture(0, 0);
    Show(path, m_source.Load(path));
}

} // namespace FeatherOS::ViewerApp
