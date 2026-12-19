#ifndef FEATHEROS_USER_APPS_FILES_TRANSFER_UI_H
#define FEATHEROS_USER_APPS_FILES_TRANSFER_UI_H

#include "user/apps/files/copy.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/places.h"
#include "user/ui/file_list.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::FilesApp
{

enum class EjectVerdict : uint8_t
{
    Allowed,
    NotRemovable,
    NeedsRight,
    CopyRunning,
};

// Checked in this order, so the syscall is only ever made for an Allowed verdict.
EjectVerdict JudgeEject(const Place& place, bool has_mount_right, bool job_touches);

// The clipboard entry of a listed item. False when folder and name do not make a path the codec
// accepts (a control character, too long).
bool EntryOf(const Subject& subject, UI::FileListEntry* entry);

struct MenuInputs
{
    bool selected = false;
    bool in_trash = false;
    bool job_running = false;
    bool paste_pending = false;
    bool dialog_open = false;
    bool read_only = false;
    bool ejectable = false;
    // The job reads or writes the volume of the current folder.
    bool job_touches = false;
};

struct MenuState
{
    bool copy = false;
    bool cut = false;
    bool paste = false;
    bool eject = false;

    bool operator==(const MenuState& other) const
    {
        return copy == other.copy && cut == other.cut && paste == other.paste &&
               eject == other.eject;
    }
};

MenuState MenusFor(const MenuInputs& in);

// The label over the progress bar.
std::string ProgressText(const CopyProgress& progress);

// The bar's fill in thousandths: by bytes, by entries when the job has no bytes, 0 while planning.
int32_t ProgressMilli(const CopyProgress& progress);

// "<name>: <sentence>" for what was not copied, at most `limit` of them, then "and <k> more". The
// stop reason comes first for a Stopped job. `changed` names pasted entries that were no longer
// what was copied. Empty for a job that did everything.
std::vector<std::string> ReportLines(const CopyJob& job, size_t limit = 8,
                                     const std::vector<std::string>& changed = {});

// What the question dialog says: the item, its path in it, then why.
std::string QuestionBody(const CopyQuestion& question, const std::vector<std::string>& names);

} // namespace FeatherOS::FilesApp

#endif
