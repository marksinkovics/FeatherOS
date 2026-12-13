#ifndef FEATHEROS_USER_APPS_FILES_OPERATIONS_H
#define FEATHEROS_USER_APPS_FILES_OPERATIONS_H

#include "user/apps/files/file_info.h"
#include "user/desktop/trash/trash.h"

#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr std::string_view NewFolderName = "untitled folder";
constexpr int MaxNewFolderTries = 999;

// The closed list of what an operation can say. A file is removed in DeleteNow and by `trash
// empty`, nowhere else (I12).
enum class Failure : uint8_t
{
    None,
    BadName,
    NameTooLong,
    Exists,
    // The listing no longer matches the file system (D18).
    Changed,
    NotFound,
    Protected,
    OtherVolume,
    Busy,
    NotSupported,
    TooMany,
    TrashBroken,
    NoOrigin,
    Failed,
    // From here on: what a copy can say (files-copy.md).
    NoSpace,
    ReadOnly,
    DriveGone,
    Denied,
    IntoItself,
    TooDeep,
    TooLarge,
    NameNotAllowed,
    NoLinksHere,
    Special,
    OtherDisk,
    Cancelled,
    // The nine mode bits are offered for a file or folder only.
    NoMode,
    // A note in a copy's problems only: the item was copied under a new name.
    Renamed,
    KindMismatch,
    // Replaced, but the old folder could not be removed entirely.
    LeftBehind,
};

// A sentence for the window, never with a name in it.
const char* Describe(Failure failure);

// What the user saw: the folder, the name and the identity the listing took from `lstat` (D18).
struct Subject
{
    std::string folder;
    std::string name;
    FileInfo shown;
};

struct OpResult
{
    Failure failure = Failure::None;
    // The name made or chosen: the new folder, the new name, the item in the trash, the place an
    // item went back to.
    std::string name;

    bool Ok() const;
};

// What to do about a name already taken at the destination of a drop.
enum class OnClash : uint8_t
{
    Report,
    KeepBoth,
    Replace,
};

struct DropPlan
{
    Failure failure = Failure::None;
    // Asked for, or the only way: the destination is on another volume.
    bool copy = false;
    bool same_folder = false;
    // Another item holds the name; `present` is what `lstat` said of it.
    bool taken = false;
    bool replaceable = false;
    FileInfo present;
};

enum class CopyAnswer : uint8_t
{
    Later,
    Continue,
    Stop,
};

struct CopyQuestion;
class CopyJob;

// Called from CopyJob::Step for an unreadable source entry.
using CopyAsk = std::function<CopyAnswer(const CopyQuestion&)>;

class Operations
{
public:
    Operations(OperationFiles& files, std::string home);

    OpResult NewFolder(const std::string& shown);
    OpResult Rename(const Subject& subject, std::string_view new_name);
    // date is the text kept in the trash's info file.
    OpResult MoveToTrash(const Subject& subject, std::string_view date);
    // subject is an item of the trash's files folder.
    OpResult PutBack(const Subject& subject);
    // Removes the item for good: a file or link, or a folder with everything in it (links inside
    // are removed, not followed; a folder that is another volume's mount point is left). The
    // caller has asked the question.
    OpResult DeleteNow(const Subject& subject);
    // Sets the nine permission bits; the set-id and sticky bits stay as they are.
    OpResult SetMode(const Subject& subject, uint32_t permissions);
    // Changes nothing.
    DropPlan PlanDrop(const Subject& subject, const std::string& destination, bool copy);
    // Within one volume. Replace needs `seen`, what the user was asked about.
    OpResult Move(const Subject& subject, const std::string& destination, OnClash clash,
                  const FileInfo& seen = {});
    // A copy that replaces is made in a new folder of the destination first. The name of the
    // result is that folder's path.
    OpResult Stage(const std::string& destination);
    // Puts the whole copy `stage`/`name` in place of `seen`; on failure the old item is untouched.
    OpResult CommitStaged(const std::string& stage, const std::string& name,
                          const std::string& destination, const FileInfo& seen);
    OpResult DiscardStage(const std::string& stage);
    // Checks the destination and the items, then fills job; the plan runs in the job's steps.
    Failure Copy(const std::vector<Subject>& items, const std::string& destination,
                 DirectorySource& lists, CopyAsk ask, CopyJob* job);

private:
    // The folder with its links followed; every check and call uses this name, not the shown one.
    Failure Folder(const std::string& folder, std::string* real);
    Failure CheckSubject(const Subject& subject, std::string* path);
    Failure Identity(const Subject& subject, const std::string& path);
    Failure Destination(const std::string& destination, std::string* real, FileInfo* info,
                        VolumeInfo* volume);
    // Whether `folder` is the folder `source` or below it.
    bool Inside(const std::string& folder, const std::string& source, const FileInfo& info);
    bool LinksTo(const std::string& link, const std::string& target);
    OpResult Swap(const std::string& from, const std::string& destination, const std::string& name,
                  bool directory);

    OperationFiles& m_files;
    std::string m_items;
    Desktop::Trash::Trash m_trash;
};

} // namespace FeatherOS::FilesApp

#endif
