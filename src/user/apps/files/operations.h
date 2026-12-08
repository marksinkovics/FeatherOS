#ifndef FEATHEROS_USER_APPS_FILES_OPERATIONS_H
#define FEATHEROS_USER_APPS_FILES_OPERATIONS_H

#include "user/apps/files/file_info.h"
#include "user/desktop/trash/trash.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::FilesApp
{

constexpr std::string_view NewFolderName = "untitled folder";
constexpr int MaxNewFolderTries = 999;

// The closed list of what an operation can say. Nothing here removes a file: a trashed item is
// removed by `trash empty` alone (I12).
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

private:
    // The folder with its links followed; every check and call uses this name, not the shown one.
    Failure Folder(const std::string& folder, std::string* real);
    Failure CheckSubject(const Subject& subject, std::string* path);
    Failure Identity(const Subject& subject, const std::string& path);

    OperationFiles& m_files;
    std::string m_items;
    Desktop::Trash::Trash m_trash;
};

} // namespace FeatherOS::FilesApp

#endif
