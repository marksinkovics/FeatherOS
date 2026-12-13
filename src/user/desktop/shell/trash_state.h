#ifndef FEATHEROS_USER_DESKTOP_SHELL_TRASH_STATE_H
#define FEATHEROS_USER_DESKTOP_SHELL_TRASH_STATE_H

#include "user/desktop/trash/trash.h"

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::Desktop::Shell
{

// How often the shell looks again while the dock shows its Trash item (M42 1.13).
constexpr uint32_t TrashPollMilliseconds = 5000;

enum class TrashContents : uint8_t
{
    Unknown,
    Empty,
    Full,
};

// Reads one entry of the trash's folders, never the whole listing: the dock only needs to know
// whether the icon is full. A home that is not usable or a damaged layout is Unknown.
TrashContents ReadTrashContents(Trash::Files& files, std::string_view home);

// The sentences of the trash's notices and its question.
constexpr char TrashEmptyTitle[] = "Empty the Trash?";
constexpr char TrashEmptyBody[] = "Everything in the Trash will be deleted. This can't be undone.";
std::string TrashAlreadyEmptyText();
std::string TrashEmptiedText();
std::string TrashEmptyFailedText();
std::string TrashDropFailedText(std::string_view name, std::string_view reason);

} // namespace FeatherOS::Desktop::Shell

#endif
