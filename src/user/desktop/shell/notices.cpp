#include "user/desktop/shell/notices.h"

#include <algorithm>
#include <string.h>
#include <string>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

std::string HintNoticeText(uint32_t kind, uint32_t value, std::string_view app_name)
{
    switch (kind)
    {
    case Wire::HintNoWindows:
        return "No windows";
    case Wire::HintMovedToWorkspace:
        return "Moved to Workspace " + std::to_string(value);
    case Wire::HintAppEndedBadly:
        return std::string(app_name) + " quit unexpectedly";
    default:
        return {};
    }
}

std::string LaunchFailedText(std::string_view name, std::string_view reason)
{
    return "Could not open " + std::string(name) + "\n" + std::string(reason);
}

std::string NoticeAge(int64_t age_ms)
{
    const int64_t minutes = age_ms / 60000;
    if (minutes < 1)
    {
        return "now";
    }
    if (minutes < 60)
    {
        return std::to_string(minutes) + " min ago";
    }
    if (minutes < 24 * 60)
    {
        return std::to_string(minutes / 60) + " h ago";
    }
    return std::to_string(minutes / (24 * 60)) + " d ago";
}

void NoticeModel::SetSeconds(uint32_t seconds)
{
    m_seconds = seconds == 0 || seconds == 10 ? seconds : 5;
}

void NoticeModel::SetDnd(bool on)
{
    m_dnd = on;
    if (on)
    {
        m_toasts.clear();
    }
}

bool NoticeModel::Dnd() const
{
    return m_dnd;
}

void NoticeModel::Drop(uint64_t serial)
{
    m_notices.erase(std::remove_if(m_notices.begin(), m_notices.end(),
                                   [serial](const Notice& n) { return n.serial == serial; }),
                    m_notices.end());
    m_toasts.erase(std::remove_if(m_toasts.begin(), m_toasts.end(),
                                  [serial](const Toast& t) { return t.serial == serial; }),
                   m_toasts.end());
}

template <typename Match> void NoticeModel::DropWhere(Match match)
{
    std::vector<uint64_t> doomed;
    for (const Notice& notice : m_notices)
    {
        if (match(notice))
        {
            doomed.push_back(notice.serial);
        }
    }
    for (const uint64_t serial : doomed)
    {
        Drop(serial);
    }
}

void NoticeModel::Add(Notice notice, int64_t now_ms, bool* toasted)
{
    notice.serial = ++m_serial;
    notice.posted_ms = now_ms;
    const uint64_t serial = notice.serial;
    m_notices.insert(m_notices.begin(), std::move(notice));
    while (m_notices.size() > MaxNotices)
    {
        Drop(m_notices.back().serial);
    }
    *toasted = false;
    if (m_dnd)
    {
        return;
    }
    if (m_toasts.size() >= MaxToasts)
    {
        m_toasts.erase(m_toasts.begin());
    }
    Toast toast;
    toast.serial = serial;
    toast.shown_ms = now_ms;
    toast.expires_ms = m_seconds == 0 ? -1 : now_ms + int64_t{m_seconds} * 1000;
    m_toasts.push_back(toast);
    *toasted = true;
}

bool NoticeModel::Post(uint32_t app, const Wire::Notify& notify, int64_t now_ms)
{
    // The sender's text need not end in a NUL.
    const size_t length = strnlen(notify.text, Wire::NoticeTextLength);
    if (length == 0)
    {
        return false;
    }
    const std::string_view text(notify.text, length);
    const size_t newline = text.find('\n');
    Notice notice;
    notice.app = app;
    notice.id = notify.id;
    notice.glyph = notify.glyph;
    notice.title = Text::Foreign(text.substr(0, newline), NoticeTitleBytes);
    if (newline != std::string_view::npos)
    {
        notice.body = Text::Foreign(text.substr(newline + 1));
    }
    if ((notify.flags & Wire::NoticeReplaces) != 0)
    {
        DropWhere([&](const Notice& old) { return old.app == app && old.id == notify.id; });
    }
    bool toasted = false;
    Add(std::move(notice), now_ms, &toasted);
    return toasted;
}

bool NoticeModel::PostOwn(std::string_view text, int64_t now_ms)
{
    Wire::Notify notify = {};
    memcpy(notify.text, text.data(), std::min<size_t>(text.size(), Wire::NoticeTextLength));
    const std::string_view own(notify.text, strnlen(notify.text, Wire::NoticeTextLength));
    const Text::Foreign title(own.substr(0, own.find('\n')), NoticeTitleBytes);
    DropWhere([&](const Notice& old)
              { return old.app == 0 && old.title.Bytes() == title.Bytes(); });
    return Post(0, notify, now_ms);
}

bool NoticeModel::Advance(int64_t now_ms)
{
    const size_t before = m_toasts.size();
    m_toasts.erase(std::remove_if(m_toasts.begin(), m_toasts.end(), [now_ms](const Toast& t)
                                  { return t.expires_ms >= 0 && t.expires_ms <= now_ms; }),
                   m_toasts.end());
    return m_toasts.size() != before;
}

bool NoticeModel::NextDeadline(int64_t* deadline_ms) const
{
    bool any = false;
    for (const Toast& toast : m_toasts)
    {
        if (toast.expires_ms >= 0 && (!any || toast.expires_ms < *deadline_ms))
        {
            *deadline_ms = toast.expires_ms;
            any = true;
        }
    }
    return any;
}

NoticePress NoticeModel::Press(size_t toast, int64_t now_ms)
{
    NoticePress press;
    if (toast >= m_toasts.size() || now_ms - m_toasts[toast].shown_ms < ToastPressGuardMs)
    {
        return press;
    }
    const Notice* notice = Find(m_toasts[toast].serial);
    press.handled = true;
    if (notice != nullptr && notice->app != 0)
    {
        press.activate = true;
        press.app = notice->app;
        press.id = notice->id;
    }
    m_toasts.erase(m_toasts.begin() + static_cast<std::ptrdiff_t>(toast));
    return press;
}

void NoticeModel::DismissToast(size_t toast)
{
    if (toast < m_toasts.size())
    {
        m_toasts.erase(m_toasts.begin() + static_cast<std::ptrdiff_t>(toast));
    }
}

void NoticeModel::Remove(uint64_t serial)
{
    Drop(serial);
}

void NoticeModel::Clear()
{
    m_notices.clear();
    m_toasts.clear();
}

const std::vector<Notice>& NoticeModel::Notices() const
{
    return m_notices;
}

const std::vector<Toast>& NoticeModel::Toasts() const
{
    return m_toasts;
}

const Notice* NoticeModel::Find(uint64_t serial) const
{
    for (const Notice& notice : m_notices)
    {
        if (notice.serial == serial)
        {
            return &notice;
        }
    }
    return nullptr;
}

} // namespace FeatherOS::Desktop::Shell
