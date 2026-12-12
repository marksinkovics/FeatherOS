#ifndef FEATHEROS_USER_UI_FILE_LIST_H
#define FEATHEROS_USER_UI_FILE_LIST_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

constexpr size_t MaxFileListLines = 64;
constexpr size_t MaxFileListBytes = size_t{16} * 1024;

struct FileListEntry
{
    uint64_t volume = 0;
    uint64_t node = 0;
    // Absolute and normal: no empty, "." or ".." component, no trailing slash, no control
    // character, at most 1023 bytes and 255 a component.
    std::string path;
};

// Lines "VOLUME:NODE PATH\n", decimal numbers. Returns "" when nothing can be written: no entry,
// too many entries, too many bytes or an entry with a path that Decode would refuse. It never
// writes part of the list.
std::string EncodeFileList(const std::vector<FileListEntry>& entries);

// The text comes from another program, so it is checked whole. False, with *entries untouched,
// for anything but a list of 1 to MaxFileListLines well-formed lines in at most MaxFileListBytes.
bool DecodeFileList(std::string_view text, std::vector<FileListEntry>* entries);

} // namespace FeatherOS::UI

#endif
