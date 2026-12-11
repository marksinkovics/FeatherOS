#include "user/apps/tasks/feed.h"

#include <string.h>

namespace FeatherOS::TasksApp
{

Feed::Feed(View& view, AppNames names) : m_view(view), m_names(std::move(names)) {}

void Feed::OnTaskApp(uint32_t app, const Desktop::Wire::TaskApp& body)
{
    const std::string id(body.app_id, strnlen(body.app_id, sizeof(body.app_id)));
    const uint64_t process =
        static_cast<uint64_t>(body.process_low) | static_cast<uint64_t>(body.process_high) << 32;
    m_view.SetApp(app, process, m_names(id),
                  (body.flags & Desktop::Wire::ShellAppUnresponsive) != 0);
}

void Feed::OnTaskAppGone(uint32_t app)
{
    m_view.ForgetApp(app);
}

} // namespace FeatherOS::TasksApp
