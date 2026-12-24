#ifndef FEATHEROS_USER_APPS_CODE_MODEL_H
#define FEATHEROS_USER_APPS_CODE_MODEL_H

#include "user/editor/document.h"
#include "user/editor/lexer.h"
#include "user/ui/document.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::CodeApp
{

// One open document of the editor; `file` is null for an untitled one.
struct Tab
{
    std::unique_ptr<UI::Document> file;
    Editor::Document text;
    Editor::Language language = Editor::Language::Plain;
    std::string path;
    std::string name = "Untitled";
    size_t caret = 0;
    size_t anchor = 0;
    int32_t scroll_y = 0;
    // Closing was chosen over saving; the tab is not asked about again.
    bool discard = false;
};

// Null with `*error` set when the file cannot be shown: unreadable, too large, NUL bytes or not
// UTF-8.
std::unique_ptr<Tab> OpenTab(std::unique_ptr<UI::Document> file, std::string* error);
std::unique_ptr<Tab> NewTab();
// Saves into the tab's own file; false with `*error` set. A tab without a file does nothing.
bool SaveTab(Tab& tab, std::string* error);
// Gives an untitled tab (or Save As) its file and saves it.
bool SaveTabAs(Tab& tab, std::unique_ptr<UI::Document> file, std::string* error);

std::string BaseName(std::string_view path);
std::string TabTitle(const Tab& tab);
std::string WindowTitle(const Tab* tab);
std::string StatusText(const Tab& tab, size_t line, size_t column, int tab_width, bool use_spaces);

struct SessionTab
{
    std::string path;
    size_t caret = 0;
    int32_t scroll_y = 0;
};

struct Session
{
    std::vector<SessionTab> tabs;
    size_t active = 0;
    std::string folder;
};

std::string SerializeSession(const Session& session);
Session ParseSession(std::string_view text);

} // namespace FeatherOS::CodeApp

#endif
