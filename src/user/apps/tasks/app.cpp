#include "user/apps/tasks/app.h"

namespace FeatherOS::TasksApp
{

namespace
{

class ProcSource final : public Source
{
public:
    bool Read(Sample* sample) override
    {
        return ReadSample(sample);
    }
};

} // namespace

std::unique_ptr<View> Open(UI::Application& application, Source& source, UserNames names,
                           System* system)
{
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Task Manager", WindowSize);
    if (window == nullptr)
    {
        return nullptr;
    }
    auto view = std::make_unique<View>(
        *window, source, std::move(names), [&application, window] { application.Close(window); },
        system);
    application.SetMenus(view->Menus());
    return view;
}

Source& SystemSource()
{
    static ProcSource source;
    return source;
}

} // namespace FeatherOS::TasksApp
