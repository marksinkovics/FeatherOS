#include "model.h"

#include "user/text/utf8.h"

#include <string.h>
#include <time.h>

#include <algorithm>
#include <charconv>

namespace FeatherOS::CodeApp
{

namespace
{

constexpr char SessionMagic[] = "code-session 1";

size_t Number(std::string_view text)
{
    size_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

} // namespace

std::string BaseName(std::string_view path)
{
    const size_t slash = path.rfind('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::unique_ptr<Tab> OpenTab(std::unique_ptr<UI::Document> file, std::string* error)
{
    if (file == nullptr)
    {
        *error = "There is no file.";
        return nullptr;
    }
    std::string bytes;
    const UI::Document::Error failure = file->Read(&bytes);
    if (failure != UI::Document::Error::None)
    {
        *error = UI::DescribeDocumentError(failure);
        return nullptr;
    }
    if (std::find(bytes.begin(), bytes.end(), '\0') != bytes.end() ||
        !Text::IsValidUtf8(bytes.data(), bytes.size()))
    {
        *error = "The file is not UTF-8 text.";
        return nullptr;
    }
    auto tab = std::make_unique<Tab>();
    tab->text.Load(bytes);
    UI::RawPath::Of(*file, &tab->path);
    tab->name = tab->path.empty() ? std::string(file->Name().Bytes()) : BaseName(tab->path);
    tab->language = Editor::LanguageForPath(tab->name);
    tab->file = std::move(file);
    return tab;
}

std::unique_ptr<Tab> NewTab()
{
    return std::make_unique<Tab>();
}

bool SaveTab(Tab& tab, std::string* error)
{
    if (tab.file == nullptr)
    {
        return false;
    }
    const UI::Document::Error failure = tab.file->Save(tab.text.Serialize());
    if (failure != UI::Document::Error::None)
    {
        *error = UI::DescribeDocumentError(failure);
        return false;
    }
    tab.text.MarkSaved();
    tab.saved_at = std::max<int64_t>(1, time(nullptr));
    return true;
}

bool SaveTabAs(Tab& tab, std::unique_ptr<UI::Document> file, std::string* error)
{
    if (file == nullptr)
    {
        return false;
    }
    const UI::Document::Error failure = file->Save(tab.text.Serialize());
    if (failure != UI::Document::Error::None)
    {
        *error = UI::DescribeDocumentError(failure);
        return false;
    }
    tab.path.clear();
    UI::RawPath::Of(*file, &tab.path);
    tab.name = tab.path.empty() ? std::string(file->Name().Bytes()) : BaseName(tab.path);
    tab.language = Editor::LanguageForPath(tab.name);
    tab.file = std::move(file);
    tab.text.MarkSaved();
    tab.saved_at = std::max<int64_t>(1, time(nullptr));
    return true;
}

std::string TabTitle(const Tab& tab)
{
    return tab.text.Dirty() ? tab.name + " \xE2\x80\xA2" : tab.name;
}

std::string WindowTitle(const Tab* tab, const std::string& project)
{
    const std::string suffix = project.empty() ? "Code" : project + " - Code";
    return tab == nullptr ? suffix : TabTitle(*tab) + " - " + suffix;
}

std::string SavedAgo(bool dirty, int64_t saved_at, int64_t now)
{
    if (dirty)
    {
        return "Unsaved changes";
    }
    if (saved_at == 0)
    {
        return "No changes";
    }
    const int64_t seconds = std::max<int64_t>(0, now - saved_at);
    if (seconds < 10)
    {
        return "Saved just now";
    }
    if (seconds < 60)
    {
        return "Saved " + std::to_string(seconds) + " s ago";
    }
    if (seconds < 3600)
    {
        return "Saved " + std::to_string(seconds / 60) + " min ago";
    }
    return "Saved " + std::to_string(seconds / 3600) + " h ago";
}

StatusParts StatusPartsOf(const Tab& tab, size_t line, size_t column, int tab_width,
                          bool use_spaces, int64_t now)
{
    StatusParts parts;
    parts.position = "Ln " + std::to_string(line + 1) + ", Col " + std::to_string(column + 1);
    parts.language = Editor::LanguageName(tab.language);
    parts.encoding = "UTF-8";
    parts.line_ending = tab.text.LineEnding() == Editor::Document::Eol::Crlf ? "CRLF" : "LF";
    parts.indent = (use_spaces ? "Spaces: " : "Tab Size: ") + std::to_string(tab_width);
    parts.saved = SavedAgo(tab.text.Dirty(), tab.saved_at, now);
    return parts;
}

std::string DebugScript(const std::vector<Editor::Bookmark>& breakpoints)
{
    std::string text = "break main\n";
    for (const Editor::Bookmark& mark : breakpoints)
    {
        text += "break " + mark.path + ":" + std::to_string(mark.line + 1) + "\n";
    }
    return text + "run\n";
}

std::string SerializeBreakpoints(const std::vector<Editor::Bookmark>& breakpoints,
                                 const std::string& folder)
{
    const std::string prefix = folder.empty() || folder.back() == '/' ? folder : folder + "/";
    std::string text;
    for (const Editor::Bookmark& mark : breakpoints)
    {
        const bool inside = !prefix.empty() && mark.path.compare(0, prefix.size(), prefix) == 0;
        text += std::to_string(mark.line) + "\t" +
                (inside ? mark.path.substr(prefix.size()) : mark.path) + "\n";
    }
    return text;
}

std::vector<Editor::Bookmark> ParseBreakpoints(const std::string& text, const std::string& folder)
{
    const std::string prefix = folder.empty() || folder.back() == '/' ? folder : folder + "/";
    std::vector<Editor::Bookmark> found;
    size_t begin = 0;
    while (begin < text.size())
    {
        size_t end = text.find('\n', begin);
        end = end == std::string::npos ? text.size() : end;
        const std::string row = text.substr(begin, end - begin);
        begin = end + 1;
        const size_t tab = row.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= row.size() ||
            row.find_first_not_of("0123456789") < tab)
        {
            continue;
        }
        Editor::Bookmark mark;
        size_t line = 0;
        if (std::from_chars(row.data(), row.data() + tab, line).ec != std::errc())
        {
            continue;
        }
        mark.line = std::min<size_t>(line, 10000000);
        mark.path = row.substr(tab + 1);
        if (mark.path[0] != '/')
        {
            mark.path = prefix + mark.path;
        }
        found.push_back(std::move(mark));
    }
    return found;
}

std::string SerializeWatches(const std::vector<std::string>& watches)
{
    std::string text;
    for (const std::string& watch : watches)
    {
        text += watch + "\n";
    }
    return text;
}

std::vector<std::string> ParseWatches(const std::string& text)
{
    constexpr size_t MaximumWatches = 64;
    constexpr size_t MaximumLength = 400;
    std::vector<std::string> found;
    size_t begin = 0;
    while (begin < text.size() && found.size() < MaximumWatches)
    {
        size_t end = text.find('\n', begin);
        end = end == std::string::npos ? text.size() : end;
        std::string row = text.substr(begin, end - begin);
        begin = end + 1;
        const size_t first = row.find_first_not_of(" \t\r");
        if (first == std::string::npos)
        {
            continue;
        }
        row = row.substr(first, row.find_last_not_of(" \t\r") - first + 1);
        if (row.size() <= MaximumLength &&
            std::find(found.begin(), found.end(), row) == found.end())
        {
            found.push_back(std::move(row));
        }
    }
    return found;
}

int32_t ClampPanelHeight(int32_t wanted, int32_t room)
{
    const int32_t most = std::max(MinimumBottomHeight, room - MinimumEditorHeight);
    return std::clamp(wanted, MinimumBottomHeight, most);
}

std::string SerializeSession(const Session& session)
{
    std::string text = std::string(SessionMagic) + "\n";
    text += "active\t" + std::to_string(session.active) + "\n";
    text += std::string("panel\t") + (session.panel_open ? "1" : "0") + "\n";
    if (session.panel_height != 0)
    {
        text += "height\t" + std::to_string(session.panel_height) + "\n";
    }
    text += std::string("check\t") + (session.check_on_save ? "1" : "0") + "\n";
    text += std::string("reopen\t") + (session.reopen ? "1" : "0") + "\n";
    for (const Editor::Bookmark& mark : session.bookmarks)
    {
        text += "mark\t" + std::to_string(mark.line) + "\t" + mark.path + "\n";
    }
    for (const Editor::Bookmark& mark : session.breakpoints)
    {
        text += "break\t" + std::to_string(mark.line) + "\t" + mark.path + "\n";
    }
    if (!session.folder.empty())
    {
        text += "folder\t" + session.folder + "\n";
    }
    text += session.workspace;
    for (const SessionTab& tab : session.tabs)
    {
        text += "tab\t" + std::to_string(tab.caret) + "\t" + std::to_string(tab.scroll_y) + "\t" +
                tab.path + "\n";
    }
    return text;
}

Session ParseSession(std::string_view text)
{
    Session session;
    bool first = true;
    while (!text.empty())
    {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (first)
        {
            first = false;
            if (line != SessionMagic)
            {
                return {};
            }
            continue;
        }
        if (line.starts_with("active\t"))
        {
            session.active = Number(line.substr(7));
        }
        else if (line.starts_with("panel\t"))
        {
            session.panel_open = line.substr(6) != "0";
        }
        else if (line.starts_with("height\t"))
        {
            session.panel_height =
                static_cast<int32_t>(std::min<size_t>(Number(line.substr(7)), 100000));
        }
        else if (line.starts_with("root\t") || line.starts_with("selected\t"))
        {
            session.workspace += std::string(line) + "\n";
        }
        else if (line.starts_with("reopen\t"))
        {
            session.reopen = line.substr(7) != "0";
        }
        else if (line.starts_with("check\t"))
        {
            session.check_on_save = line.substr(6) != "0";
        }
        else if (line.starts_with("mark\t"))
        {
            const std::string_view rest = line.substr(5);
            const size_t split = rest.find('\t');
            if (split != std::string_view::npos && split + 1 < rest.size())
            {
                session.bookmarks.push_back(
                    {std::string(rest.substr(split + 1)), Number(rest.substr(0, split))});
            }
        }
        else if (line.starts_with("break\t"))
        {
            const std::string_view rest = line.substr(6);
            const size_t split = rest.find('\t');
            if (split != std::string_view::npos && split + 1 < rest.size())
            {
                session.breakpoints.push_back(
                    {std::string(rest.substr(split + 1)), Number(rest.substr(0, split))});
            }
        }
        else if (line.starts_with("folder\t"))
        {
            session.folder = std::string(line.substr(7));
        }
        else if (line.starts_with("tab\t"))
        {
            std::string_view rest = line.substr(4);
            const size_t first_tab = rest.find('\t');
            const size_t second_tab =
                first_tab == std::string_view::npos ? first_tab : rest.find('\t', first_tab + 1);
            if (second_tab == std::string_view::npos)
            {
                continue;
            }
            SessionTab tab;
            tab.caret = Number(rest.substr(0, first_tab));
            tab.scroll_y = static_cast<int32_t>(
                Number(rest.substr(first_tab + 1, second_tab - first_tab - 1)));
            tab.path = std::string(rest.substr(second_tab + 1));
            if (!tab.path.empty())
            {
                session.tabs.push_back(std::move(tab));
            }
        }
    }
    session.active = session.tabs.empty() ? 0 : std::min(session.active, session.tabs.size() - 1);
    return session;
}

} // namespace FeatherOS::CodeApp
