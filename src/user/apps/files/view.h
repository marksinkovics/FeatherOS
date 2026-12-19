#ifndef FEATHEROS_USER_APPS_FILES_VIEW_H
#define FEATHEROS_USER_APPS_FILES_VIEW_H

#include "user/apps/files/copy.h"
#include "user/apps/files/folder_watch.h"
#include "user/apps/files/model.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/places.h"
#include "user/apps/files/preferences.h"
#include "user/apps/files/transfer_ui.h"
#include "user/ui/controls/bottombar.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/progress.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/controls/toolbar.h"
#include "user/ui/drag.h"
#include "user/ui/clipboard.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <errno.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr UI::Size WindowSize{600, 400};
constexpr int32_t PlacesWidth = 150;
constexpr const char* NotesApp = "notes";
constexpr const char* ViewerApp = "viewer";
constexpr uint32_t PlacesPollMs = 1000;
// One timer tick runs copy steps for this long, then returns to the event loop.
constexpr uint64_t SliceMs = 8;
constexpr int MaxStepsPerTick = 256;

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
    // The text of /proc/partitions, empty when it cannot be read.
    virtual std::string Partitions() = 0;
    // Whether the program holds the right to eject a disk.
    virtual bool MayEject() = 0;
    // Ejects the disk (a name from /proc/partitions); 0 or an errno.
    virtual int Eject(const std::string& disk) = 0;
    // Asks `desktop` to mount a removable volume at /media/<volume>; 0, EPERM for a refusal, or
    // the failed call's errno.
    virtual int Mount(const std::string&)
    {
        return EPERM;
    }
    // A monotonic clock in milliseconds.
    virtual uint64_t NowMs() = 0;
    // The free bytes of the volume that holds the path; false when they are not known.
    virtual bool FreeSpace(const std::string& path, uint64_t* free_bytes) = 0;
    // The first HeadBytes bytes of a file (fewer for a shorter one); false when it cannot be read.
    virtual bool ReadHead(const std::string& path, std::string* head) = 0;
    // Whether the path, with links followed, is a folder.
    virtual bool IsFolder(const std::string& path) = 0;
    // Starts the app (NotesApp or ViewerApp) with the file as its document; false when the
    // session did not start it.
    virtual bool OpenIn(const std::string& app, const std::string& path) = 0;
    // Opens another Files window showing `folder`; false when none could be made.
    virtual bool NewWindow(const std::string& folder) = 0;
    // The text the trash's info file keeps for "now".
    virtual std::string TrashDate() = 0;
    // Starts `trash empty`; false when it could not be started.
    virtual bool StartEmptyTrash() = 0;
    virtual EmptyState PollEmptyTrash() = 0;
    // The effective user, to tell whether the owner is looking at Info.
    virtual uint32_t UserId() = 0;
    // The account name of a user or group number, or the number in decimal when there is none.
    virtual std::string OwnerName(uint32_t user) = 0;
    virtual std::string GroupName(uint32_t group) = 0;
};

// One window of Files (design M44 1.5): the head with Back, Forward, Up, the path and Empty Trash,
// the places on the left and M41's icon grid of the folder on the right. A listing never blocks
// the window: a timer reads NamesPerStep names at a time and the grid shows what has arrived.
// Every change goes through Operations, which names what the grid showed (D18); afterwards, on
// Super+R, when the window gets the keyboard and every two seconds when the folder's change time
// moved, the folder is listed again (D22). The places are
// read again at each listing and once a second (PlacesPollMs), so a plugged or ejected volume
// shows without either; that poll reads only /proc/mounts and never lists a folder.
class View
{
public:
    // `lists` is the file system the copy job plans over; the model's source.
    View(UI::Window& window, Model& model, Operations& operations, DirectorySource& lists,
         Services& services, std::string home, std::function<void()> finish);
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
    // Called after each eject call that was made, once the places were read again.
    void SetOnEjected(std::function<void()> callback);

    bool Reading() const;
    const std::string& Message() const;
    // The title and sentence of the last alert this window raised.
    const std::string& AlertTitle() const;
    const std::string& AlertBody() const;
    const std::vector<Place>& Places() const;
    // The text under the places: the type and free space of the volume the folder is on.
    const std::string& VolumeText() const;
    UI::IconGrid& Grid();
    UI::TableView& Table();
    // The widget that shows the listing: the table in the list view, else the grid.
    UI::Widget& ListingWidget();
    void SetListView(bool list);
    void SetSort(SortKey key, bool descending);
    UI::ListView& PlaceList();
    UI::TextField& PathField();
    UI::Toolbar& Bar();
    UI::Bottombar& StatusBar();
    UI::Slider& IconSlider();
    // The breadcrumb's row: its buttons and the separators between them.
    UI::Widget& Breadcrumb();
    const std::string& CountText() const;
    const std::string& FreeText() const;
    const Preferences& Prefs() const;
    // Shows `preferences` and calls `save(key, value)` for each change the View menu makes. Call it
    // before Start.
    void SetPreferences(const Preferences& preferences,
                        std::function<void(const std::string& key, const std::string& value)> save);

    void GoTo(const std::string& path);
    void OpenSelected();
    void SelectAll();
    void NewFolder();
    void RenameSelected();
    void TrashSelected();
    // Asks, then deletes for good (D19); also what Move to Trash falls back to for an item that
    // cannot go to the Trash.
    void DeleteSelected();
    void ShowInfo();
    void PutBackSelected();
    void AskEmptyTrash();
    bool Emptying() const;
    // Ejects the disk of the volume the folder is on, or of the volume row at `path`; does
    // nothing for a volume that is not ejectable.
    void EjectCurrent();
    void EjectVolume(const std::string& path);
    void MountVolume(size_t index);
    bool Ejecting() const;
    // Copy puts the selected item on the clipboard; Paste copies what the clipboard holds into
    // the folder, one job at a time.
    void CopySelected();
    // Cut is a copy whose Paste moves the items; any other Copy or Cut forgets it.
    void CutSelected();
    void Paste();
    bool Copying() const;
    // Stops the copy under way; the row reads "Stopping..." until the job ends.
    void CancelCopy();
    // Closes the window. While a copy runs it asks first, and ends the job before it finishes.
    void Close();
    // Drag and drop: `folder` is where the pointer is, `trash` the Trash's place. Over returns
    // the action it would take, 0 for none.
    uint32_t Over(const std::string& folder, bool trash, const UI::DragInfo& info) const;
    void Drop(const UI::DropData& data, const std::string& folder, bool trash, uint32_t action);
    // What a drag starting on the grid's cell offers; none in the Trash.
    std::optional<UI::DragData> DragOf(size_t cell) const;
    // The folder a drop on the cell goes into: the cell's own, or the one shown.
    std::string FolderAt(size_t cell) const;
    bool Dropping() const;
    UI::Widget& CopyRow();
    UI::Label& CopyLabel();
    UI::ProgressBar& CopyBar();

private:
    // What an eject needs after its call, kept from the click that started it.
    struct EjectJob
    {
        std::string disk;
        std::string label;
        std::string prior;
        bool on_disk = false;
        bool stopped = false;
    };

    // The items of one drop, moved or copied one after another.
    struct DropQueue
    {
        std::vector<Subject> items;
        size_t next = 0;
        std::string folder;
        bool copy = false;
        bool copied = false;
        size_t done = 0;
        std::string made;
        std::vector<std::string> lines;
        // The copy under way replaces `seen` with `name` from this folder; empty otherwise.
        std::string stage;
        std::string name;
        FileInfo seen;
    };

    void NextDrop();
    void AskClash(const Subject& subject, const DropPlan& plan);
    void Transfer(OnClash clash, const FileInfo& seen, bool copy);
    void EndDrop();
    void CommitDrop(const CopyJob& job);
    void DiscardDropStage();
    void DropLine(const std::string& name, Failure failure);
    void Build();
    void BuildMenus();
    void Begin();
    void ApplyPreferences();
    void Toggle(bool Preferences::* part, const char* key);
    void ShowIcons();
    void ShowList();
    void Save(const char* key, const char* value);
    // Reads the selection from the grid or the table that shows.
    void Picked();
    void FillTable();
    void FillGrid();
    void SetIconStep(size_t step);
    void UpdateStatus();
    void UpdateFree();
    void UpdateCrumbs();
    void GoBack();
    void GoForward();
    void GoUp();
    void StopTimer();
    void Step();
    void Refill();
    void Settled();
    void Refresh();
    void SelectPlace();
    void FillPlaces(UI::ListView& list);
    void RefreshPlaces();
    bool PollPlaces();
    void GoHome(const std::string& status);
    bool EjectableHere() const;
    void SyncMenus();
    MenuState CurrentMenuState() const;
    bool CanCopy() const;
    bool CanPaste() const;
    bool CanCut() const;
    void PutOnClipboard(bool cut);
    void Pasted(const UI::ClipboardContent& content);
    Failure StartCopy(const std::vector<Subject>& subjects, const std::vector<std::string>& parents,
                      const std::string& destination);
    void StepCopy();
    void FinishCopy();
    void UpdateRow();
    void AskQuestion();
    void StopAndFinish();
    bool JobTouches(const Place& place) const;
    bool EditChord(const UI::KeyEvent& event);
    void PlaceMenu(const Place& place, UI::Point point);
    void RunEject(const EjectJob& job);
    void RestoreAfterEject(const EjectJob& job);
    void AdminAlert(const std::string& disk);
    void ShowVolume();
    void Chosen(size_t index);
    void Open(size_t index);
    void OpenWith(const std::string& app);
    void Launch(const std::string& app, const std::string& path);
    void ShowHidden();
    void Alert(const char* title, const char* sentence);
    void Finished(const OpResult& result, const char* title);
    // Only with exactly one item selected.
    bool SelectedSubject(Subject* subject) const;
    std::vector<Subject> SelectedSubjects() const;
    bool ListEntries(const std::vector<Subject>& subjects,
                     std::vector<UI::FileListEntry>* entries) const;
    void ContextMenu(UI::Point point);
    bool Key(const UI::KeyEvent& event);
    void StartEmpty();
    void PollEmpty();
    void AskDelete(const std::vector<Subject>& subjects, bool trash_failed);
    void CheckFolder();
    void Navigate(const std::string& typed);
    void MoveFocus();
    bool Typing() const;

    UI::Window& m_window;
    Model& m_model;
    Operations& m_operations;
    DirectorySource& m_lists;
    Services& m_services;
    std::string m_home;
    std::function<void()> m_finish;
    std::function<void(const Model&)> m_on_listed;
    std::function<void()> m_on_menus_changed;
    std::function<void()> m_on_ejected;
    std::string m_alert_title;
    std::string m_alert_body;
    // Shown instead of the listing's own sentence once the listing under way ends.
    std::string m_carry;
    uint32_t m_eject_timer = 0;
    // The place row a right click was on, for the one ContextMenu call it leads to.
    size_t m_context_row = UI::ListView::None;
    MenuState m_menu_state;
    std::unique_ptr<CopyJob> m_job;
    uint32_t m_copy_timer = 0;
    bool m_paste_pending = false;
    std::vector<UI::FileListEntry> m_cut;
    bool m_question_open = false;
    bool m_close_asked = false;
    std::unique_ptr<DropQueue> m_queue;
    bool m_stopping = false;
    std::string m_job_folder;
    // Pasted entries that changed since they were copied, for the report.
    std::vector<std::string> m_changed;
    // The mount points of the volumes the job reads or writes.
    std::vector<std::string> m_job_points;
    UI::MenuBarModel m_menus;
    std::vector<Place> m_places;
    std::string m_message;
    uint32_t m_timer = 0;
    uint32_t m_empty_timer = 0;
    uint32_t m_places_timer = 0;
    uint32_t m_watch_timer = 0;
    FolderWatch m_watch;
    bool m_started = false;
    // SetFocus refuses a widget the first layout has not placed yet.
    bool m_focused = false;
    bool m_started_from_note = false;
    UI::Widget* m_content = nullptr;
    UI::IconGrid* m_grid = nullptr;
    UI::TableView* m_table = nullptr;
    UI::Widget* m_icons = nullptr;
    UI::ListView* m_list = nullptr;
    UI::TextField* m_path = nullptr;
    UI::Label* m_status = nullptr;
    UI::Label* m_volume = nullptr;
    UI::PushButton* m_back = nullptr;
    UI::PushButton* m_forward = nullptr;
    UI::PushButton* m_empty = nullptr;
    UI::Toolbar* m_toolbar = nullptr;
    UI::Bottombar* m_bottombar = nullptr;
    UI::Label* m_count = nullptr;
    UI::Label* m_free = nullptr;
    UI::Widget* m_crumbs = nullptr;
    UI::Slider* m_size = nullptr;
    std::string m_crumb_path;
    Preferences m_prefs;
    std::function<void(const std::string&, const std::string&)> m_save;
    // False in the list view, which has no icons to scale.
    bool m_icon_view = true;
    UI::Widget* m_row = nullptr;
    UI::Label* m_row_label = nullptr;
    UI::ProgressBar* m_row_bar = nullptr;
    UI::PushButton* m_row_cancel = nullptr;
};

} // namespace FeatherOS::FilesApp

#endif
