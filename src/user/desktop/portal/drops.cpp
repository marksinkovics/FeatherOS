#include "user/desktop/portal/drops.h"

#include <string.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Portal
{

namespace
{

constexpr size_t MaxComponentBytes = 255;

std::string Folder(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == 0 || slash == std::string::npos ? std::string("/") : path.substr(0, slash);
}

} // namespace

bool DropPathValid(std::string_view path)
{
    if (path.size() < 2 || path.front() != '/' || path.back() == '/')
    {
        return false;
    }
    size_t start = 1;
    while (start <= path.size())
    {
        size_t end = path.find('/', start);
        end = end == std::string_view::npos ? path.size() : end;
        const std::string_view part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == ".." || part.size() > MaxComponentBytes)
        {
            return false;
        }
        for (const char c : part)
        {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
            {
                return false;
            }
        }
        start = end + 1;
    }
    return true;
}

bool ReadDropGrant(const UI::PortalDropGrant& grant, int64_t now, DropRecord* record)
{
    const void* end = memchr(grant.path, 0, sizeof(grant.path));
    if (grant.process == 0 || grant.drag == 0 || grant.reserved != 0 || end == nullptr)
    {
        return false;
    }
    const std::string path(grant.path, static_cast<const char*>(end) - grant.path);
    if (!DropPathValid(path))
    {
        return false;
    }
    *record = {grant.process, grant.drag, grant.volume, grant.node, path, now};
    return true;
}

void DropBook::Add(DropRecord record)
{
    std::erase_if(m_records, [&record](const DropRecord& entry)
                  { return entry.process == record.process && entry.drag == record.drag; });
    if (m_records.size() >= MaxDropRecords)
    {
        m_records.erase(m_records.begin());
    }
    m_records.push_back(std::move(record));
}

bool DropBook::Take(uint64_t process, uint32_t drag, int64_t now, DropRecord* record)
{
    Expire(now);
    for (auto entry = m_records.begin(); entry != m_records.end(); ++entry)
    {
        if (entry->process == process && entry->drag == drag)
        {
            *record = std::move(*entry);
            m_records.erase(entry);
            return true;
        }
    }
    return false;
}

void DropBook::Expire(int64_t now)
{
    std::erase_if(m_records,
                  [now](const DropRecord& entry)
                  {
                      const int64_t life = (entry.drag & UI::PortalDeliveryGrant) != 0
                                               ? DeliveryRecordMs
                                               : DropRecordMs;
                      return now - entry.at >= life || now < entry.at;
                  });
}

size_t DropBook::Count() const
{
    return m_records.size();
}

PeerRole ClassifyPeer(int result, const User::PeerCredentials& credentials, size_t size,
                      uint32_t uid, uint64_t parent)
{
    if (result != 0 || size < sizeof(credentials) ||
        (credentials.flags & (User::CredentialSetId | User::CredentialPair)) != 0)
    {
        return PeerRole::None;
    }
    if (parent != 0 && credentials.process == parent)
    {
        const bool desktop = (credentials.rights & User::RightService) != 0 &&
                             (credentials.flags & User::CredentialConfined) == 0;
        return desktop ? PeerRole::Desktop : PeerRole::None;
    }
    return CheckApp(result, credentials, size, uid) == PeerVerdict::Accepted ? PeerRole::App
                                                                             : PeerRole::None;
}

bool PeerMaySend(PeerRole role, UI::PortalOp op)
{
    switch (role)
    {
    case PeerRole::Desktop:
        return op == UI::PortalOp::DropGrant;
    case PeerRole::App:
        return op == UI::PortalOp::Open || op == UI::PortalOp::SaveAs ||
               op == UI::PortalOp::SaveBegin || op == UI::PortalOp::SaveChunk ||
               op == UI::PortalOp::SaveEnd || op == UI::PortalOp::TakeDrop ||
               op == UI::PortalOp::AskFullAccess;
    case PeerRole::None:
    default:
        return false;
    }
}

std::string DropName(const DropRecord& record)
{
    const size_t slash = record.path.rfind('/');
    return slash == std::string::npos ? record.path : record.path.substr(slash + 1);
}

bool ValidTakeDrop(const UI::PortalTakeDrop& take)
{
    return take.drag != 0;
}

DropVerdict OpenDropped(PickFiles& files, std::string_view home, const DropRecord& record,
                        int* descriptor, UI::FileError* error)
{
    *descriptor = -1;
    *error = UI::FileError::None;
    if (!DropPathValid(record.path))
    {
        return DropVerdict::Failed;
    }
    std::string real;
    *error = files.Resolve(Folder(record.path), &real);
    if (*error != UI::FileError::None)
    {
        return DropVerdict::Failed;
    }
    if (InLibrary(home, real) || InLibrary(home, record.path))
    {
        return DropVerdict::InLibrary;
    }
    UI::FileStatus listed;
    listed.kind = UI::FileKind::File;
    listed.volume = record.volume;
    listed.node = record.node;
    switch (OpenPicked(files, record.path, listed, descriptor, error))
    {
    case PickVerdict::Opened:
        return DropVerdict::Opened;
    case PickVerdict::Link:
        return DropVerdict::Link;
    case PickVerdict::NotAFile:
        return DropVerdict::NotAFile;
    case PickVerdict::Changed:
        return DropVerdict::Changed;
    case PickVerdict::Failed:
    default:
        return DropVerdict::Failed;
    }
}

} // namespace FeatherOS::Desktop::Portal
