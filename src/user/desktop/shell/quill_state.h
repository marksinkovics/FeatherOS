#ifndef FEATHEROS_USER_DESKTOP_SHELL_QUILL_STATE_H
#define FEATHEROS_USER_DESKTOP_SHELL_QUILL_STATE_H

#include "user/desktop/client/shell.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/shell/commands.h"
#include "user/desktop/shell/results.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// What Quill searches, and the commands behind its command pool: `pools.commands[i]` is
// `commands[i]`.
struct QuillSources
{
    Pools pools;
    std::vector<Command> commands;
};

// Windows and apps are names of other programs; the shell's own commands and settings are not.
// `recent` is the app ids the shell launched, the latest first.
QuillSources BuildQuillSources(const ShellMirror& mirror, const Session::Registry& registry,
                               const CommandContext& context, bool trash_full,
                               const std::vector<std::string>& recent);

// Design 1.8's keys over `QuillResults`, with no widget: the text, the groups it gives and the
// selected row.
class QuillState
{
public:
    enum class Escape : uint8_t
    {
        Cleared,
        Close,
    };

    void SetPools(Pools pools);
    const Pools& GetPools() const;

    void SetText(std::string_view text);
    const std::string& Text() const;

    const std::vector<Group>& Groups() const;
    size_t Count() const;
    const Item* ItemAt(size_t flat) const;
    // The position of a row among all rows, headers left out.
    size_t FlatIndex(size_t group, size_t item) const;

    size_t Selected() const;
    const Item* Current() const;
    bool Select(size_t flat);
    // Up and Down wrap.
    void Move(int delta);

    // The text Tab puts in the field, empty when the row has none: a calculation, a command to run
    // and a note have no name to complete.
    std::string Completion() const;
    Escape PressEscape();

    // The words of the empty list: "Keep typing" for a short text, else "No result".
    std::string EmptyMessage() const;
    std::string Verb() const;
    std::string Alternate() const;

private:
    void Recompute();

    Pools m_pools;
    std::string m_text;
    std::vector<Group> m_groups;
    std::vector<std::pair<size_t, size_t>> m_flat;
    size_t m_selected = 0;
};

} // namespace FeatherOS::Desktop::Shell

#endif
