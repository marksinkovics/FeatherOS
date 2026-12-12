#ifndef FEATHEROS_USER_APPS_SETTINGS_MODEL_H
#define FEATHEROS_USER_APPS_SETTINGS_MODEL_H

#include "user/desktop/settings/panes.h"

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SettingsApp
{

// What the shell has said of each key (design M44 1.6), and what is still unanswered. Pure: the
// caller sends each Outgoing as a SettingSet and passes what SettingChanged brings.
enum class RowState : uint8_t
{
    Idle,       // the value is the shell's
    Pending,    // asked, no answer yet
    Refused,    // the shell answered `key=`; the value is the old one
    NotApplied, // no answer in AnswerMs: the shell may be restarting
};

struct Outgoing
{
    uint32_t serial = 0;
    std::string text;
};

class Model
{
public:
    // Asks the compositor allows at once (Wire::MaxPendingSettings).
    static constexpr size_t MaxPending = 8;
    static constexpr int64_t AnswerMs = 2000;
    static constexpr int64_t RetryMs = 5000;
    static constexpr int MaxRetries = 2;
    static constexpr std::string_view NotAppliedText = "Not applied";

    // False, and nothing to send, at MaxPending asks or for a key the wire would refuse.
    bool Ask(std::string_view key, int64_t now_ms, Outgoing* out);
    bool Set(std::string_view key, std::string_view value, int64_t now_ms, Outgoing* out);

    // A SettingChanged: `serial` is the one of an own Outgoing, 0 for another's or a late answer.
    // `-` is an empty value, `key=` a refusal. Keys never asked are ignored.
    void Heard(uint32_t serial, std::string_view text);

    // Pending asks older than AnswerMs become NotApplied.
    void Expire(int64_t now_ms);
    // The asks to send again: a NotApplied row after RetryMs, at most MaxRetries times.
    std::vector<Outgoing> Retries(int64_t now_ms);
    // When Expire or Retries next has work; -1 with none.
    int64_t NextDeadline() const;

    bool HasValue(std::string_view key) const;
    // Empty for a key with no value yet.
    const std::string& Value(std::string_view key) const;
    RowState StateOf(std::string_view key) const;
    size_t PendingCount() const;

    // Empty when the row's control works, else the sentence for it (I20): its own, or "Not
    // available yet" for a key the shell refused to tell.
    std::string_view DisabledReason(const Desktop::SettingsPanes::Row& row) const;

private:
    struct Entry
    {
        std::string value;
        bool has_value = false;
        RowState state = RowState::Idle;
        bool is_set = false;
        std::string wanted;
        uint32_t serial = 0;
        int64_t sent_ms = 0;
        int64_t retry_ms = 0;
        int retries = 0;
        bool unknown = false;
    };

    bool Begin(std::string_view key, std::string_view value, bool is_set, int64_t now_ms,
               Outgoing* out);
    uint32_t NextSerial();
    static std::string TextOf(std::string_view key, const Entry& entry);

    std::map<std::string, Entry, std::less<>> m_entries;
    uint32_t m_serial = 0;
};

// Search (M44 1.6): the query's words, at most MaxSearchWords of them and the first
// MaxSearchBytes bytes, each a part of the text in any case; an empty query finds everything. A
// row's text is its pane's name and group, its label, its hint and its options, so "wrap" finds the
// row and "workspaces wrap" does too.
constexpr size_t MaxSearchBytes = 64;
constexpr size_t MaxSearchWords = 8;

bool PaneFound(const Desktop::SettingsPanes::Pane& pane, std::string_view query);
bool RowShown(const Desktop::SettingsPanes::Pane& pane, const Desktop::SettingsPanes::Row& row,
              std::string_view query);

} // namespace FeatherOS::SettingsApp

#endif
