#ifndef FEATHEROS_USER_APPS_CODE_MODEL_H
#define FEATHEROS_USER_APPS_CODE_MODEL_H

#include "user/editor/bookmarks.h"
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
    // Seconds of the last save by this editor; 0 when none.
    int64_t saved_at = 0;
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
// "name - project - Code": the project names the window among those of one process.
std::string WindowTitle(const Tab* tab, const std::string& project = {});

// The cells of the status bar.
struct StatusParts
{
    std::string position;
    std::string language;
    std::string encoding;
    std::string line_ending;
    std::string indent;
    std::string saved;
};

StatusParts StatusPartsOf(const Tab& tab, size_t line, size_t column, int tab_width,
                          bool use_spaces, int64_t now);
// "Unsaved changes", "No changes" for a file never saved here, or how long ago the save was.
std::string SavedAgo(bool dirty, int64_t saved_at, int64_t now);

struct SessionTab
{
    std::string path;
    size_t caret = 0;
    int32_t scroll_y = 0;
};

constexpr int32_t MinimumBottomHeight = 96;
constexpr int32_t MinimumEditorHeight = 120;

// Keeps the editor at least MinimumEditorHeight tall and the panel at least MinimumBottomHeight;
// `room` is the height of the editor and panel together.
int32_t ClampPanelHeight(int32_t wanted, int32_t room);

struct Session
{
    std::vector<SessionTab> tabs;
    size_t active = 0;
    std::string folder;
    // Workspace::Serialize() text: the roots of a multi-folder workspace.
    std::string workspace;
    bool panel_open = true;
    // The bottom panel's height in design pixels; 0 keeps the default for each tab.
    int32_t panel_height = 0;
    bool check_on_save = true;
    // The "Reopen Last Project on Launch" preference.
    bool reopen = true;
    std::vector<Editor::Bookmark> bookmarks;
    std::vector<Editor::Bookmark> breakpoints;
};

// The fdb commands of a debug run: a stop at main, each breakpoint (0-based lines) as
// `break <path>:<line>`, then run.
std::string DebugScript(const std::vector<Editor::Bookmark>& breakpoints);
// The project's `.code/breakpoints`: one "line<TAB>path" per breakpoint (0-based line), the path
// relative to the folder when it is inside it.
std::string SerializeBreakpoints(const std::vector<Editor::Bookmark>& breakpoints,
                                 const std::string& folder);
std::vector<Editor::Bookmark> ParseBreakpoints(const std::string& text, const std::string& folder);

// The project's `.code/watches`: one expression per line.
std::string SerializeWatches(const std::vector<std::string>& watches);
std::vector<std::string> ParseWatches(const std::string& text);

std::string SerializeSession(const Session& session);
Session ParseSession(std::string_view text);

} // namespace FeatherOS::CodeApp

#endif
