#ifndef FEATHEROS_USER_APPS_FILES_MODEL_H
#define FEATHEROS_USER_APPS_FILES_MODEL_H

#include "user/apps/files/file_info.h"
#include "user/text/foreign.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr size_t MaxItems = 10000;
constexpr size_t NamesPerStep = 256;
// Names read, kept or not, before the listing stops.
constexpr size_t MaxNamesRead = 2 * MaxItems;
constexpr size_t MaxHistory = 64;

enum class SortKey : uint8_t
{
    Name,
    Size,
    Modified,
};

struct Item
{
    // The bytes the file system gave; operations use these, never `display`.
    std::string name;
    Text::Foreign display;
    FileInfo info;
    bool hidden = false;
    bool is_folder = false;
};

enum class Listing : uint8_t
{
    Idle,
    Reading,
    Done,
    // The folder could not be opened or read; Cause() says why.
    Failed,
};

// The window's state without its drawing: the place, its items in order, the one selected, and
// the places visited. Names are read NamesPerStep at a time so a timer can run Step between frames.
class Model
{
public:
    Model(DirectorySource& source, std::string home);
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    // Starts the listing of path, which is one step in the history (a path equal to the current
    // one only lists it again, and Reload does that too).
    void GoTo(const std::string& path);
    void Reload();
    bool Back();
    bool Forward();
    bool Up();
    bool CanBack() const;
    bool CanForward() const;

    // Reads up to `names` more names and returns the state.
    Listing Step(size_t names = NamesPerStep);
    Listing State() const;
    // Closes the folder and ends a listing in progress; what was read stays shown. A Reload or a
    // GoTo lists again.
    void Stop();
    Desktop::Trash::Error Cause() const;
    // The folder has more than MaxItems names; the rest is "and more".
    bool More() const;

    const std::string& Path() const;
    bool InTrash() const;

    // Folders first, then by the key (names with ASCII case folded, then by bytes; a folder has no
    // size, and folders and equal keys fall back to the name ascending); hidden names are left out
    // unless ShowHidden.
    size_t Count() const;
    const Item& At(size_t index) const;
    bool ShowHidden() const;
    void SetShowHidden(bool show);
    SortKey Sort() const;
    bool SortDescending() const;
    void SetSort(SortKey key, bool descending);

    // The selection is names, so that it survives a listing; -1 is none. Selected is the lead
    // name, one of the selected names.
    void Select(const std::string& name);
    // The lead is the first name when it is not one of them.
    void SelectNames(std::vector<std::string> names, const std::string& lead);
    void ClearSelection();
    const Item* Selected() const;
    int64_t SelectedIndex() const;
    // The shown items that are selected, in order.
    std::vector<size_t> SelectedIndices() const;
    size_t SelectedCount() const;

private:
    void Start();
    void CloseHandle();
    void Rebuild();
    void Visit(const std::string& path, bool remember);

    DirectorySource& m_source;
    SortKey m_sort = SortKey::Name;
    bool m_descending = false;
    std::string m_home;
    std::string m_trash;
    std::string m_path;
    std::vector<std::string> m_back;
    std::vector<std::string> m_forward;
    Listing m_state = Listing::Idle;
    Desktop::Trash::Error m_error = Desktop::Trash::Error::None;
    bool m_more = false;
    bool m_show_hidden = false;
    int64_t m_handle = 0;
    size_t m_read = 0;
    std::vector<Item> m_all;
    std::vector<size_t> m_visible;
    std::string m_selected;
    bool m_has_selection = false;
    // Sorted, without the lead.
    std::vector<std::string> m_others;
};

} // namespace FeatherOS::FilesApp

#endif
