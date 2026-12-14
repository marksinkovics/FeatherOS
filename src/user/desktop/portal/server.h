#ifndef FEATHEROS_USER_DESKTOP_PORTAL_SERVER_H
#define FEATHEROS_USER_DESKTOP_PORTAL_SERVER_H

#include "user/desktop/portal/drops.h"
#include "user/desktop/portal/full_access.h"
#include "user/desktop/portal/grants.h"
#include "user/ui/document.h"
#include "user/ui/portal_wire.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Portal
{

constexpr size_t MaxConnections = 16;

struct PickedFile
{
    bool chosen = false;
    std::string path;
    // What the dialog's listing said of `path`, taken from DialogFiles.
    UI::FileStatus listed;
};

// The portal's windows, one dialog at a time; the server knows no toolkit.
class PortalUi
{
public:
    virtual ~PortalUi() = default;

    virtual bool Busy() const = 0;
    virtual void Pick(bool save, std::string title, std::vector<std::string> extensions,
                      std::string name, std::function<void(PickedFile)> done) = 0;
    virtual void Notice(std::string text, std::function<void()> done) = 0;
    // The Full Disk Access dialog, in a guarded window; `done` gets true only for Allow.
    virtual void AskFullAccess(std::string app_id, std::function<void(bool)> done) = 0;
};

// The portal's own file system for what it opens and lists, with no path of an app in it (P4).
class SystemPick final : public PickFiles
{
public:
    UI::FileError Resolve(const std::string& path, std::string* real) override;
    UI::FileError Stat(const std::string& path, bool follow, UI::FileStatus* status) override;
    UI::FileError OpenNoFollow(const std::string& path, int* descriptor) override;
    UI::FileError StatDescriptor(int descriptor, UI::FileStatus* status) override;
    void CloseDescriptor(int descriptor) override;
};

// What the file dialog sees: nothing in `<home>/Library` (item 7), and the identity of every name
// it listed, for the check after the open (P2). It lets the dialog read no file.
class DialogFiles final : public UI::DocumentFiles
{
public:
    DialogFiles(UI::DocumentFiles& base, std::string home);

    bool Listed(const std::string& path, UI::FileStatus* status) const;

    UI::FileError Resolve(const std::string& path, std::string* real) override;
    UI::FileError Stat(const std::string& path, bool follow, UI::FileStatus* status) override;
    UI::FileError OpenRead(const std::string& path, Handle* handle) override;
    UI::FileError Adopt(int descriptor, Handle* handle, UI::FileStatus* status) override;
    UI::FileError Read(Handle handle, char* buffer, size_t count, size_t* got) override;
    UI::FileError CreateTemp(const std::string& path, uint32_t mode, Handle* handle) override;
    UI::FileError Write(Handle handle, const char* data, size_t count, size_t* written) override;
    UI::FileError SetMode(Handle handle, uint32_t mode) override;
    UI::FileError Sync(Handle handle) override;
    UI::FileError Close(Handle handle) override;
    UI::FileError Rename(const std::string& from, const std::string& to) override;
    UI::FileError Unlink(const std::string& path) override;
    UI::FileError MakeDirectory(const std::string& path, uint32_t mode) override;
    UI::FileError OpenDirectory(const std::string& path, Handle* handle) override;
    UI::FileError ReadName(Handle handle, std::string* name, bool* end) override;
    UI::FileError CloseDirectory(Handle handle) override;
    uint32_t ProcessId() override;
    uint32_t CurrentUser() override;

private:
    UI::DocumentFiles& m_base;
    std::string m_home;
    std::map<Handle, std::string> m_folders;
    std::map<std::string, UI::FileStatus> m_listed;
};

// `feather-user-portal-<uid>`: the connections, the frames and the grants. Nothing blocks.
class PortalServer
{
public:
    PortalServer(PortalUi& ui, PickFiles& pick, UI::DocumentFiles& files, FullAccessDesk& desk,
                 std::string home, uint32_t uid);
    ~PortalServer();
    PortalServer(const PortalServer&) = delete;
    PortalServer& operator=(const PortalServer&) = delete;

    bool Listen();
    void Poll();

    size_t Count() const;
    std::vector<int> Descriptors() const;

private:
    struct Connection
    {
        int descriptor = -1;
        GrantBook::Connection id = 0;
        std::string input;
        bool waiting = false;
        bool dead = false;
        bool saving = false;
        uint32_t grant = 0;
        uint32_t bytes = 0;
        UI::PortalError error = UI::PortalError::None;
        std::string data;
        PeerRole role = PeerRole::None;
        uint64_t process = 0;
        // A TakeDrop waiting for `desktop`'s record, until `drop_until`.
        uint32_t drop = 0;
        int64_t drop_until = 0;
    };

    void Accept();
    void Serve(Connection& connection);
    bool Take(Connection& connection);
    void Request(Connection& connection, UI::PortalOp op, const char* record);
    void Begin(Connection& connection, const UI::PortalSaveBegin& begin);
    void End(Connection& connection);
    void Opened(GrantBook::Connection id, const PickedFile& picked);
    void Named(GrantBook::Connection id, const PickedFile& picked);
    void Refuse(GrantBook::Connection id, UI::PortalError error, const std::string& text);
    void AskedFullAccess(GrantBook::Connection id, UI::PortalError error);
    void ServeDrops();
    void Dropped(Connection& connection, const DropRecord& record);
    void Answer(Connection& connection, uint32_t grant, UI::PortalError error,
                const std::string& name, int descriptor);
    Connection* Find(GrantBook::Connection id);
    void Drop(Connection& connection);

    PortalUi& m_ui;
    PickFiles& m_pick;
    UI::DocumentFiles& m_files;
    FullAccessDesk& m_desk;
    std::string m_home;
    uint32_t m_uid;
    int m_listener = -1;
    uint32_t m_listen_tries = 0;
    GrantBook m_book;
    DropBook m_drops;
    std::vector<std::unique_ptr<Connection>> m_connections;
};

} // namespace FeatherOS::Desktop::Portal

#endif
