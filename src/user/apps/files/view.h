#ifndef FEATHEROS_USER_APPS_FILES_VIEW_H
#define FEATHEROS_USER_APPS_FILES_VIEW_H

#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/places.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr UI::Size WindowSize{600, 400};
constexpr int32_t PlacesWidth = 150;
constexpr const char* NotesApp = "notes";
constexpr const char* ViewerApp = "viewer";
constexpr uint32_t PlacesPollMs = 1000;

enum class EmptyState : uint8_t
{
    Running,
    Done,
    Failed,
};

// What the window needs from the system besides the model and the operations, one call each so a
// test can stand in for all of them.
class Services
{
public:
    virtual ~Services() = default;
    // The text of /proc/mounts, empty when it cannot be read.
    virtual std::string Mounts() = 0;
    // The free bytes of the volume that holds the path; false when they are not known.
    virtual bool FreeSpace(const std::string& path, uint64_t* free_bytes) = 0;
    // The first HeadBytes bytes of a file (fewer for a shorter one); false when it cannot be read.
    virtual bool ReadHead(const std::string& path, std::string* head) = 0;
    // Whether the path, with links followed, is a folder.
    virtual bool IsFolder(const std::string& path) = 0;
    // Starts the app (NotesApp or ViewerApp) with the file as its document; false when the
    // session did not start it.
    virtual bool OpenIn(const std::string& app, const std::string& path) = 0;
    virtual bool NewWindow() = 0;
    // The text the trash's info file keeps for "now".
    virtual std::string TrashDate() = 0;
    // Starts `trash empty`; false when it could not be started.
    virtual bool StartEmptyTrash() = 0;
    virtual EmptyState PollEmptyTrash() = 0;
};

// One window of Files (design M44 1.5): the head with Back, Forward, Up, the path and Empty Trash,
// the places on the left and M41's icon grid of the folder on the right. A listing never blocks
// the window: a timer reads NamesPerStep names at a time and the grid shows what has arrived.
// Every change goes through Operations, which names what the grid showed (D18); afterwards, on
// Super+R and when the window gets the keyboard the folder is listed again (D22). The places are
// read again at each listing and once a second (PlacesPollMs), so a plugged or ejected volume
// shows without either; that poll reads only /proc/mounts and never lists a folder.
class View
{
public:
    View(UI::Window& window, Model& model, Operations& operations, Services& services,
         std::string home, std::function<void()> finish);
    ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // The folder to show: Home when it is empty, not absolute or not a folder.
    void Start(const std::string& folder);
    void Reload();
    const UI::MenuBarModel& Menus() const;
    // Called each time a listing ends, with the model.
    void SetOnListed(std::function<void(const Model&)> callback);
    // Called when the places changed and so did the menus (the Go menu lists them).
    void SetOnMenusChanged(std::function<void()> callback);

    bool Reading() const;
    const std::string& Message() const;
    const std::vector<Place>& Places() const;
    // The text under the places: the type and free space of the volume the folder is on.
    const std::string& VolumeText() const;
    UI::IconGrid& Grid();
    UI::ListView& PlaceList();
    UI::TextField& PathField();

    void GoTo(const std::string& path);
    void OpenSelected();
    void NewFolder();
    void RenameSelected();
    void TrashSelected();
    void PutBackSelected();
    void AskEmptyTrash();
    bool Emptying() const;

private:
    void Build();
    void BuildMenus();
    void Begin();
    void GoBack();
    void GoForward();
    void GoUp();
    void StopTimer();
    void Step();
    void Refill();
    void Settled();
    void Refresh();
    void SelectPlace();
    void RefreshPlaces();
    void ShowVolume();
    void Chosen(size_t index);
    void Open(size_t index);
    void OpenWith(const std::string& app);
    void Launch(const std::string& app, const std::string& path);
    void ShowHidden();
    void Alert(const char* title, const char* sentence);
    void Finished(const OpResult& result, const char* title);
    bool SelectedSubject(Subject* subject) const;
    void ContextMenu(UI::Point point);
    bool Key(const UI::KeyEvent& event);
    void StartEmpty();
    void PollEmpty();
    void Navigate(const std::string& typed);
    void MoveFocus();
    bool Typing() const;

    UI::Window& m_window;
    Model& m_model;
    Operations& m_operations;
    Services& m_services;
    std::string m_home;
    std::function<void()> m_finish;
    std::function<void(const Model&)> m_on_listed;
    std::function<void()> m_on_menus_changed;
    UI::MenuBarModel m_menus;
    std::vector<Place> m_places;
    std::string m_message;
    uint32_t m_timer = 0;
    uint32_t m_empty_timer = 0;
    uint32_t m_places_timer = 0;
    bool m_started = false;
    // SetFocus refuses a widget the first layout has not placed yet.
    bool m_focused = false;
    bool m_started_from_note = false;
    UI::Widget* m_content = nullptr;
    UI::IconGrid* m_grid = nullptr;
    UI::ListView* m_list = nullptr;
    UI::TextField* m_path = nullptr;
    UI::Label* m_status = nullptr;
    UI::Label* m_volume = nullptr;
    UI::PushButton* m_back = nullptr;
    UI::PushButton* m_forward = nullptr;
    UI::PushButton* m_empty = nullptr;
};

} // namespace FeatherOS::FilesApp

#endif
