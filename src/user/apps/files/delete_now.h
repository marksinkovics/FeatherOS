#ifndef FEATHEROS_USER_APPS_FILES_DELETE_NOW_H
#define FEATHEROS_USER_APPS_FILES_DELETE_NOW_H

#include "user/desktop/trash/trash.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::FilesApp
{

enum class DeleteVerdict : uint8_t
{
    Allowed,
    // An item in the Trash goes by Empty Trash.
    InTrash,
    // A copy reads or writes the volume of the folder.
    CopyRunning,
    ReadOnly,
};

struct DeleteInputs
{
    bool in_trash = false;
    bool job_touches = false;
    bool read_only = false;
};

// Checked in this order, so that the question is only asked for an Allowed verdict.
DeleteVerdict JudgeDeleteNow(const DeleteInputs& in);
const char* DescribeVerdict(DeleteVerdict verdict);

struct DeleteQuestion
{
    std::string title;
    std::string body;
};

// trash_failed: the item could not be moved to the Trash, so this is the only way to remove it.
DeleteQuestion QuestionFor(std::string_view shown_name, Desktop::Trash::NodeKind kind,
                           bool trash_failed);
DeleteQuestion QuestionForMany(size_t count, bool trash_failed);

} // namespace FeatherOS::FilesApp

#endif
