#include "model.h"

#include "user/desktop/wire/messages.h"

#include <algorithm>

namespace FeatherOS::SettingsApp
{

namespace
{

const std::string NoValue;

bool Plain(std::string_view text)
{
    return std::none_of(text.begin(), text.end(),
                        [](char letter)
                        {
                            const auto byte = static_cast<unsigned char>(letter);
                            return byte < 0x20 || byte == 0x7F;
                        });
}

char Lower(char letter)
{
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
}

std::string Folded(std::string_view text)
{
    std::string folded(text);
    std::transform(folded.begin(), folded.end(), folded.begin(), Lower);
    return folded;
}

bool HasAllWords(const std::string& haystack, std::string_view query)
{
    query = query.substr(0, MaxSearchBytes);
    size_t words = 0;
    size_t at = 0;
    while (words < MaxSearchWords)
    {
        while (at < query.size() && (query[at] == ' ' || query[at] == '\t'))
        {
            ++at;
        }
        if (at == query.size())
        {
            break;
        }
        size_t end = at;
        while (end < query.size() && query[end] != ' ' && query[end] != '\t')
        {
            ++end;
        }
        if (haystack.find(Folded(query.substr(at, end - at))) == std::string::npos)
        {
            return false;
        }
        ++words;
        at = end;
    }
    return true;
}

std::string PaneText(const Desktop::SettingsPanes::Pane& pane)
{
    return Folded(pane.name) + '\n' + Folded(Desktop::SettingsPanes::GroupName(pane.group));
}

std::string RowText(const Desktop::SettingsPanes::Pane& pane,
                    const Desktop::SettingsPanes::Row& row)
{
    std::string text = PaneText(pane) + '\n' + Folded(row.label) + '\n' + Folded(row.hint);
    for (const Desktop::SettingsPanes::Option& option : row.options)
    {
        text += '\n' + Folded(option.label);
    }
    return text;
}

} // namespace

uint32_t Model::NextSerial()
{
    ++m_serial;
    if (m_serial == 0)
    {
        m_serial = 1;
    }
    return m_serial;
}

std::string Model::TextOf(std::string_view key, const Entry& entry)
{
    std::string text(key);
    if (entry.is_set)
    {
        text += '=';
        text += entry.wanted.empty() ? "-" : entry.wanted;
    }
    return text;
}

bool Model::Begin(std::string_view key, std::string_view value, bool is_set, int64_t now_ms,
                  Outgoing* out)
{
    if (key.empty() || key.size() > Desktop::Wire::MaxSettingKey || !Plain(value))
    {
        return false;
    }
    auto found = m_entries.find(key);
    const bool pending = found != m_entries.end() && found->second.state == RowState::Pending;
    if (!pending && PendingCount() >= MaxPending)
    {
        return false;
    }
    if (found == m_entries.end())
    {
        found = m_entries.emplace(std::string(key), Entry{}).first;
    }
    Entry& entry = found->second;
    entry.state = RowState::Pending;
    entry.is_set = is_set;
    entry.wanted = std::string(value);
    entry.serial = NextSerial();
    entry.sent_ms = now_ms;
    entry.retries = 0;
    const std::string text = TextOf(key, entry);
    if (text.size() >= Desktop::Wire::SettingTextLength)
    {
        m_entries.erase(found);
        return false;
    }
    out->serial = entry.serial;
    out->text = text;
    return true;
}

bool Model::Ask(std::string_view key, int64_t now_ms, Outgoing* out)
{
    return Begin(key, {}, false, now_ms, out);
}

bool Model::Set(std::string_view key, std::string_view value, int64_t now_ms, Outgoing* out)
{
    return Begin(key, value, true, now_ms, out);
}

void Model::Heard(uint32_t serial, std::string_view text)
{
    const size_t equals = text.find('=');
    if (equals == std::string_view::npos)
    {
        return;
    }
    const auto found = m_entries.find(text.substr(0, equals));
    if (found == m_entries.end())
    {
        return;
    }
    Entry& entry = found->second;
    std::string_view value = text.substr(equals + 1);
    const bool own = serial != 0 && serial == entry.serial && entry.state == RowState::Pending;
    if (value.empty())
    {
        if (own)
        {
            entry.state = RowState::Refused;
            entry.unknown = !entry.is_set && !entry.has_value;
        }
        return;
    }
    entry.value = value == "-" ? std::string() : std::string(value);
    entry.has_value = true;
    entry.unknown = false;
    const bool late =
        entry.state == RowState::NotApplied && (!entry.is_set || entry.wanted == entry.value);
    if (own || late)
    {
        entry.state = RowState::Idle;
    }
}

void Model::Expire(int64_t now_ms)
{
    for (auto& [key, entry] : m_entries)
    {
        if (entry.state == RowState::Pending && now_ms - entry.sent_ms >= AnswerMs)
        {
            entry.state = RowState::NotApplied;
            entry.retry_ms = now_ms + RetryMs;
        }
    }
}

std::vector<Outgoing> Model::Retries(int64_t now_ms)
{
    std::vector<Outgoing> again;
    for (auto& [key, entry] : m_entries)
    {
        if (entry.state != RowState::NotApplied || entry.retries >= MaxRetries ||
            now_ms < entry.retry_ms || PendingCount() >= MaxPending)
        {
            continue;
        }
        entry.state = RowState::Pending;
        entry.serial = NextSerial();
        entry.sent_ms = now_ms;
        ++entry.retries;
        again.push_back({entry.serial, TextOf(key, entry)});
    }
    return again;
}

int64_t Model::NextDeadline() const
{
    int64_t next = -1;
    const auto consider = [&next](int64_t when)
    {
        if (next < 0 || when < next)
        {
            next = when;
        }
    };
    for (const auto& [key, entry] : m_entries)
    {
        if (entry.state == RowState::Pending)
        {
            consider(entry.sent_ms + AnswerMs);
        }
        else if (entry.state == RowState::NotApplied && entry.retries < MaxRetries)
        {
            consider(entry.retry_ms);
        }
    }
    return next;
}

bool Model::HasValue(std::string_view key) const
{
    const auto found = m_entries.find(key);
    return found != m_entries.end() && found->second.has_value;
}

const std::string& Model::Value(std::string_view key) const
{
    const auto found = m_entries.find(key);
    return found == m_entries.end() ? NoValue : found->second.value;
}

RowState Model::StateOf(std::string_view key) const
{
    const auto found = m_entries.find(key);
    return found == m_entries.end() ? RowState::Idle : found->second.state;
}

size_t Model::PendingCount() const
{
    return static_cast<size_t>(std::count_if(m_entries.begin(), m_entries.end(),
                                             [](const auto& item)
                                             { return item.second.state == RowState::Pending; }));
}

std::string_view Model::DisabledReason(const Desktop::SettingsPanes::Row& row) const
{
    if (!row.disabled.empty())
    {
        return row.disabled;
    }
    const auto found = m_entries.find(row.key);
    if (found != m_entries.end() && found->second.unknown)
    {
        return Desktop::SettingsPanes::NotAvailableYet;
    }
    return {};
}

bool PaneFound(const Desktop::SettingsPanes::Pane& pane, std::string_view query)
{
    if (HasAllWords(PaneText(pane), query))
    {
        return true;
    }
    return std::any_of(pane.rows.begin(), pane.rows.end(),
                       [&](const Desktop::SettingsPanes::Row& row)
                       { return HasAllWords(RowText(pane, row), query); });
}

bool RowShown(const Desktop::SettingsPanes::Pane& pane, const Desktop::SettingsPanes::Row& row,
              std::string_view query)
{
    return HasAllWords(RowText(pane, row), query);
}

} // namespace FeatherOS::SettingsApp
