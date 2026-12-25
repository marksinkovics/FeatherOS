#ifndef FEATHEROS_USER_UI_FILE_DIALOG_H
#define FEATHEROS_USER_UI_FILE_DIALOG_H

#include "document.h"

#include <stddef.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Window;

// What a file dialog is asked (design 1.11). A null `files` is the system's file system.
struct FileDialogOptions
{
    std::string title;
    // Save: the name the field starts with.
    std::string name;
    // Display filter only, like ".txt": files with another ending are not listed.
    std::vector<std::string> extensions;
    // Empty: the last place of an earlier dialog in this process, else the home folder.
    std::string folder;
    // Empty: $HOME when it is an absolute path, else "/".
    std::string home;
    DocumentFiles* files = nullptr;
};

// A listing shows at most this many bytes of a name; the rest is cut and ends in an ellipsis.
constexpr size_t FileDialogNameBytes = 96;
// A name typed for a save is at most this long (a temporary has to fit beside it).
constexpr size_t FileDialogSaveNameBytes = DocumentTempNameBytes;

// A file name as it may be drawn: a control, an invisible or direction-changing code point and a
// byte that is not UTF-8 each become U+FFFD, and a long name is cut at a code point.
std::string DisplayFileName(std::string_view name, size_t limit = FileDialogNameBytes);

// The folder of the last chosen file, process-wide; empty before one.
const std::string& FileDialogLastPlace();
void ForgetFileDialogPlace();

void ShowFileDialog(Window& window, const FileDialogOptions& options, bool save,
                    std::function<void(std::unique_ptr<Document>)> done);

// Choose a folder: `done` gets its path, or an empty string on Cancel. It lists folders only and
// reads the system's file system (`options.files` may be set); it never goes through the portal,
// so a sandboxed process gets an empty answer.
void ShowFolderDialog(Window& window, const FileDialogOptions& options,
                      std::function<void(const std::string&)> done);

} // namespace FeatherOS::UI

#endif
