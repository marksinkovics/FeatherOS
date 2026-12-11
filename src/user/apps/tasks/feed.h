#ifndef FEATHEROS_USER_APPS_TASKS_FEED_H
#define FEATHEROS_USER_APPS_TASKS_FEED_H

#include "user/apps/tasks/view.h"
#include "user/desktop/client/shell.h"

#include <functional>
#include <string>

namespace FeatherOS::TasksApp
{

// An app's name from its ID; empty when the ID says nothing.
using AppNames = std::function<std::string(const std::string& app_id)>;

// What the compositor says to the Tasks role, given to the view (D35).
class Feed final : public Desktop::TasksListener
{
public:
    Feed(View& view, AppNames names);

    void OnTaskApp(uint32_t app, const Desktop::Wire::TaskApp& body) override;
    void OnTaskAppGone(uint32_t app) override;

private:
    View& m_view;
    AppNames m_names;
};

} // namespace FeatherOS::TasksApp

#endif
