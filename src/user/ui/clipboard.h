#ifndef FEATHEROS_USER_UI_CLIPBOARD_H
#define FEATHEROS_USER_UI_CLIPBOARD_H

#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// The text Ctrl+X and Ctrl+C leave and Ctrl+V takes: one per process, shared by every window and
// field in it, and gone with it (a system clipboard is M45's). Callable from any thread.
class Clipboard
{
public:
    static void Set(std::string_view text);
    static std::string Get();
    static bool Empty();
    static void Clear();
};

} // namespace FeatherOS::UI

#endif
