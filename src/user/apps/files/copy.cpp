#include "user/apps/files/copy.h"

#include <algorithm>

namespace FeatherOS::FilesApp
{

namespace Trash = Desktop::Trash;
using Trash::Error;
using Trash::NodeKind;

namespace
{

constexpr uint64_t Chunk = 64 * 1024;
constexpr int NameOps = 8;
constexpr uint64_t RoomEvery = 4 * 1024 * 1024;
constexpr uint64_t Fat16Limit = uint64_t{1} << 32;
constexpr int PlanLstats = 64;
constexpr int PlanNames = 256;
constexpr size_t Fat16NameBytes = 63;
constexpr uint32_t NoItem = UINT32_MAX;

std::string Join(const std::string& folder, std::string_view name)
{
    std::string path = folder;
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;
    return path;
}

uint64_t RoundUp(uint64_t bytes, uint32_t block)
{
    const uint64_t size = block == 0 ? 1 : block;
    return (bytes + size - 1) / size * size;
}

size_t MaxName(VolumeKind kind)
{
    return kind == VolumeKind::Fat16 ? Fat16NameBytes : Trash::MaxNameBytes;
}

bool SameNode(const FileInfo& left, const FileInfo& right)
{
    return left.node == right.node && left.volume == right.volume && left.kind == right.kind;
}

Failure StopFor(Error error)
{
    switch (error)
    {
    case Error::NoSpace:
        return Failure::NoSpace;
    case Error::ReadOnly:
        return Failure::ReadOnly;
    case Error::Io:
        return Failure::DriveGone;
    case Error::Denied:
        return Failure::Denied;
    case Error::NotFound:
        return Failure::NotFound;
    default:
        return Failure::Failed;
    }
}

} // namespace

std::string CopyName(std::string_view name, int number, bool file, size_t max_bytes)
{
    std::string suffix = " copy";
    if (number > 1)
    {
        suffix += " " + std::to_string(number);
    }
    size_t dot = file ? name.rfind('.') : std::string_view::npos;
    if (dot == 0)
    {
        dot = std::string_view::npos;
    }
    std::string_view stem = dot == std::string_view::npos ? name : name.substr(0, dot);
    const std::string_view extension =
        dot == std::string_view::npos ? std::string_view() : name.substr(dot);
    const size_t fixed = suffix.size() + extension.size();
    const size_t room = max_bytes > fixed ? max_bytes - fixed : 0;
    if (stem.size() > room)
    {
        size_t keep = room;
        while (keep > 0 && (static_cast<unsigned char>(stem[keep]) & 0xC0) == 0x80)
        {
            --keep;
        }
        stem = stem.substr(0, keep);
    }
    if (stem.empty())
    {
        return {};
    }
    std::string made(stem);
    made += suffix;
    made += extension;
    return made;
}

bool NameFits(std::string_view name, VolumeKind kind)
{
    if (name.empty() || name == "." || name == ".." ||
        name.find_first_of(std::string_view("/\0", 2)) != std::string_view::npos)
    {
        return false;
    }
    if (kind != VolumeKind::Fat16)
    {
        return name.size() <= Trash::MaxNameBytes;
    }
    if (name.size() > Fat16NameBytes || name.back() == ' ' || name.back() == '.')
    {
        return false;
    }
    for (const char letter : name)
    {
        if (letter < 0x20 || letter > 0x7E ||
            std::string_view("\\/:*?\"<>|").find(letter) != std::string_view::npos)
        {
            return false;
        }
    }
    return true;
}

void CopyJob::Start(OperationFiles& files, DirectorySource& lists, CopyRequest request, CopyAsk ask)
{
    *this = CopyJob();
    m_files = &files;
    m_lists = &lists;
    m_ask = std::move(ask);
    m_request = std::move(request);
    for (const CopySource& source : m_request.items)
    {
        ItemResult result;
        result.name = source.name;
        m_results.push_back(std::move(result));
    }
    m_buffer.resize(Chunk);
    m_state = CopyState::Planning;
}

bool CopyJob::Step()
{
    m_ops = NameOps;
    m_data = Chunk;
    m_yield = false;
    switch (m_state)
    {
    case CopyState::Planning:
        StepPlan();
        break;
    case CopyState::Copying:
        StepCopy();
        break;
    case CopyState::Asking:
        if (m_cancel)
        {
            m_state = m_asked_from;
            BeginEnding(Failure::Cancelled);
        }
        break;
    case CopyState::Ending:
        StepEnding();
        break;
    default:
        break;
    }
    return m_state != CopyState::Done && m_state != CopyState::Stopped &&
           m_state != CopyState::Cancelled;
}

void CopyJob::Cancel()
{
    m_cancel = true;
}

void CopyJob::Answer(CopyAnswer answer)
{
    if (m_state != CopyState::Asking || answer == CopyAnswer::Later)
    {
        return;
    }
    m_state = m_asked_from;
    Resume(answer);
}

const CopyQuestion* CopyJob::Question() const
{
    return m_state == CopyState::Asking ? &m_question : nullptr;
}

CopyProgress CopyJob::Progress() const
{
    CopyProgress progress = m_progress;
    progress.state = m_state;
    return progress;
}

Failure CopyJob::Stop() const
{
    return m_stop;
}

const std::vector<ItemResult>& CopyJob::Results() const
{
    return m_results;
}

const std::vector<EntryProblem>& CopyJob::Problems() const
{
    return m_problems;
}

uint32_t CopyJob::ProblemsTotal() const
{
    return m_problem_total;
}

uint32_t CopyJob::WalkItem() const
{
    return static_cast<uint32_t>(m_walk_item - 1);
}

std::string CopyJob::SourcePath(uint32_t item, const std::string& relative) const
{
    const std::string& base = m_request.items[item].path;
    return relative.empty() ? base : Join(base, relative);
}

std::string CopyJob::Name(const PlanEntry& entry) const
{
    if (entry.depth == 0)
    {
        return m_request.items[entry.item].name;
    }
    return entry.relative.substr(entry.relative.rfind('/') + 1);
}

std::string CopyJob::DestRelative(const std::string& path) const
{
    const std::string& root = m_request.destination;
    if (path.compare(0, root.size(), root) != 0)
    {
        return path;
    }
    const size_t from =
        root.size() + (path.size() > root.size() && path[root.size()] == '/' ? 1 : 0);
    return path.substr(from);
}

void CopyJob::Note(uint32_t item, const std::string& relative, Failure failure)
{
    ++m_problem_total;
    if (m_problems.size() < MaxCopyProblems)
    {
        m_problems.push_back({item, relative, failure});
    }
}

void CopyJob::Raise(CopyQuestion question, Failure skip, bool pop_frame)
{
    m_question = std::move(question);
    m_question_skip = skip;
    m_question_pop = pop_frame;
    m_yield = true;
    const CopyAnswer answer = m_ask ? m_ask(m_question) : CopyAnswer::Stop;
    if (answer == CopyAnswer::Later)
    {
        m_asked_from = m_state;
        m_state = CopyState::Asking;
        return;
    }
    Resume(answer);
}

void CopyJob::Resume(CopyAnswer answer)
{
    if (answer != CopyAnswer::Continue)
    {
        BeginEnding(m_question.failure);
        return;
    }
    if (m_state == CopyState::Planning)
    {
        SkipInPlan(m_question.item, m_question.relative, m_question_skip);
        if (m_question_pop && !m_frames.empty())
        {
            m_frames.pop_back();
        }
        return;
    }
    SkipEntry(m_question_skip);
}

// The plan: a walk that follows no link, one folder open at a time, nothing written.

void CopyJob::StepPlan()
{
    Budget budget{PlanLstats, PlanNames};
    while (m_state == CopyState::Planning && !m_yield && budget.lstats > 0 && budget.names > 0)
    {
        if (m_cancel)
        {
            BeginEnding(Failure::Cancelled);
            return;
        }
        if (!m_frames.empty())
        {
            StepFrame(budget);
        }
        else if (m_walk_item == m_request.items.size())
        {
            FinishPlan();
            return;
        }
        else
        {
            StartItem(budget);
        }
    }
}

bool CopyJob::Seen()
{
    if (++m_seen > MaxCopyEntries)
    {
        BeginEnding(Failure::TooMany);
        return false;
    }
    return true;
}

void CopyJob::StartItem(Budget& budget)
{
    ++m_walk_item;
    if (!Seen())
    {
        return;
    }
    const CopySource& source = m_request.items[WalkItem()];
    FileInfo now;
    --budget.lstats;
    const Error error = m_files->Lstat(source.path, &now);
    if (error != Error::None)
    {
        PlanError(error, "", false);
        return;
    }
    if (!SameNode(now, source.info))
    {
        SkipInPlan(WalkItem(), "", Failure::Changed);
        return;
    }
    Classify("", 0, now, now.volume);
}

void CopyJob::StepFrame(Budget& budget)
{
    Frame& frame = m_frames.back();
    if (frame.stage != WalkStage::Walk)
    {
        ListFolder(budget);
        return;
    }
    if (frame.next == frame.names.size())
    {
        m_frames.pop_back();
        return;
    }
    const std::string name = frame.names[frame.next++];
    const std::string relative = frame.relative.empty() ? name : Join(frame.relative, name);
    const uint32_t depth = frame.depth + 1;
    const uint64_t volume = frame.info.volume;
    if (!Seen())
    {
        return;
    }
    if (!NameFits(name, VolumeKind::Other))
    {
        SkipInPlan(WalkItem(), relative, Failure::NameNotAllowed);
        return;
    }
    FileInfo info;
    --budget.lstats;
    const Error error = m_files->Lstat(SourcePath(WalkItem(), relative), &info);
    if (error != Error::None)
    {
        PlanError(error, relative, false);
        return;
    }
    Classify(relative, depth, info, volume);
}

void CopyJob::ListFolder(Budget& budget)
{
    Frame& frame = m_frames.back();
    const std::string relative = frame.relative;
    const std::string path = SourcePath(WalkItem(), relative);
    switch (frame.stage)
    {
    case WalkStage::Open:
    {
        --budget.names;
        const Error error = m_lists->Open(path, &frame.handle);
        if (error != Error::None)
        {
            frame.handle = 0;
            PlanError(error, relative, true);
            return;
        }
        frame.stage = WalkStage::Read;
        return;
    }
    case WalkStage::Read:
    {
        const size_t before = frame.names.size();
        const size_t want =
            std::min(static_cast<size_t>(budget.names), Trash::MaxListedNames + 1 - before);
        const Error error = m_lists->ReadNames(frame.handle, want, &frame.names);
        const size_t got = frame.names.size() - before;
        budget.names -= static_cast<int>(std::max<size_t>(got, 1));
        if (error != Error::None)
        {
            m_lists->Close(frame.handle);
            frame.handle = 0;
            PlanError(error, relative, true);
            return;
        }
        if (frame.names.size() > Trash::MaxListedNames)
        {
            BeginEnding(Failure::TooMany);
            return;
        }
        if (got == 0)
        {
            m_lists->Close(frame.handle);
            frame.handle = 0;
            frame.stage = WalkStage::Verify;
        }
        return;
    }
    default:
    {
        --budget.lstats;
        FileInfo now;
        const Error error = m_files->Lstat(path, &now);
        if (error != Error::None)
        {
            PlanError(error, relative, true);
            return;
        }
        if (!SameNode(now, frame.info))
        {
            SkipInPlan(WalkItem(), relative, Failure::Changed);
            m_frames.pop_back();
            return;
        }
        AddEntry(relative, frame.depth, frame.info);
        frame.stage = WalkStage::Walk;
        return;
    }
    }
}

void CopyJob::Classify(const std::string& relative, uint32_t depth, const FileInfo& info,
                       uint64_t parent_volume)
{
    const uint32_t item = WalkItem();
    if (depth + 1 > Trash::MaxDepth)
    {
        BeginEnding(Failure::TooDeep);
        return;
    }
    const CopySource& source = m_request.items[item];
    const size_t below = relative.empty() ? 0 : relative.size() + 1;
    if (source.path.size() + below > Trash::MaxPathBytes ||
        m_request.destination.size() + 1 + source.name.size() + below > Trash::MaxPathBytes)
    {
        BeginEnding(Failure::NameTooLong);
        return;
    }
    const std::string name =
        relative.empty() ? source.name : relative.substr(relative.rfind('/') + 1);
    const VolumeKind kind = m_request.volume.kind;
    switch (info.kind)
    {
    case NodeKind::Other:
        SkipInPlan(item, relative, Failure::Special);
        return;
    case NodeKind::Link:
        if (kind == VolumeKind::Fat16 || kind == VolumeKind::Fat32 || kind == VolumeKind::ExFat)
        {
            SkipInPlan(item, relative, Failure::NoLinksHere);
        }
        else if (!NameFits(name, kind))
        {
            SkipInPlan(item, relative, Failure::NameNotAllowed);
        }
        else
        {
            AddEntry(relative, depth, info);
        }
        return;
    case NodeKind::File:
        if (!NameFits(name, kind))
        {
            SkipInPlan(item, relative, Failure::NameNotAllowed);
        }
        else if ((kind == VolumeKind::Fat16 || kind == VolumeKind::Fat32) &&
                 info.size >= Fat16Limit)
        {
            SkipInPlan(item, relative, Failure::TooLarge);
        }
        else
        {
            AddEntry(relative, depth, info);
        }
        return;
    case NodeKind::Directory:
        break;
    }
    if (depth > 0 && info.volume != parent_volume)
    {
        SkipInPlan(item, relative, Failure::OtherDisk);
    }
    else if (SameNode(info, m_request.destination_info))
    {
        BeginEnding(Failure::IntoItself);
    }
    else if (!NameFits(name, kind))
    {
        SkipInPlan(item, relative, Failure::NameNotAllowed);
    }
    else
    {
        Frame frame;
        frame.relative = relative;
        frame.depth = depth;
        frame.info = info;
        m_frames.push_back(std::move(frame));
    }
}

void CopyJob::AddEntry(const std::string& relative, uint32_t depth, const FileInfo& info)
{
    PlanEntry entry;
    entry.relative = relative;
    entry.info = info;
    entry.item = WalkItem();
    entry.depth = depth;
    const uint32_t block = m_request.volume.block_bytes;
    entry.need = info.kind == NodeKind::File ? RoundUp(info.size, block) : RoundUp(1, block);
    if (info.kind == NodeKind::File)
    {
        m_progress.bytes_total += info.size;
    }
    m_need_total += entry.need;
    m_plan.push_back(std::move(entry));
}

void CopyJob::SkipInPlan(uint32_t item, const std::string& relative, Failure failure)
{
    Note(item, relative, failure);
    if (relative.empty())
    {
        m_results[item].failure = failure;
    }
    else
    {
        ++m_results[item].skipped;
    }
}

void CopyJob::PlanError(Error error, const std::string& relative, bool frame)
{
    const uint32_t item = WalkItem();
    if (error == Error::Denied)
    {
        Raise({item, relative, Failure::Denied}, Failure::Denied, frame);
        return;
    }
    if (error == Error::Io)
    {
        FileInfo top;
        if (m_files->Lstat(m_request.items[item].path, &top) != Error::None)
        {
            BeginEnding(Failure::DriveGone);
            return;
        }
        Raise({item, relative, Failure::DriveGone}, Failure::DriveGone, frame);
        return;
    }
    SkipInPlan(item, relative, error == Error::NotFound ? Failure::Changed : Failure::Failed);
    if (frame && !m_frames.empty())
    {
        m_frames.pop_back();
    }
}

void CopyJob::FinishPlan()
{
    VolumeInfo volume;
    const Error error = m_files->Volume(m_request.destination, &volume);
    if (error != Error::None)
    {
        BeginEnding(StopFor(error));
        return;
    }
    if (volume.read_only)
    {
        BeginEnding(Failure::ReadOnly);
        return;
    }
    if (m_need_total > volume.free_bytes)
    {
        BeginEnding(Failure::NoSpace);
        return;
    }
    m_progress.entries_total = static_cast<uint32_t>(m_plan.size());
    m_need_left = m_need_total;
    if (m_plan.empty())
    {
        BeginEnding(Failure::None);
        return;
    }
    m_state = CopyState::Copying;
    m_stage = Stage::Entry;
}

// The copy: one entry at a time, in the plan's order, every node made under its final name.

bool CopyJob::CanWork() const
{
    return m_state == CopyState::Copying && !m_yield && !m_cleaning && m_ops > 0 && m_data > 0;
}

void CopyJob::StepCopy()
{
    if (m_cleaning)
    {
        Cleanup();
        Dispose();
        return;
    }
    while (CanWork())
    {
        if (m_cancel)
        {
            Abort(Failure::Cancelled, After::Stop);
            return;
        }
        Advance();
    }
}

void CopyJob::Advance()
{
    if (m_stage == Stage::Entry)
    {
        DoEntry();
        return;
    }
    const PlanEntry& entry = m_plan[m_index];
    switch (m_stage)
    {
    case Stage::OpenSource:
        DoOpenSource(entry);
        break;
    case Stage::Create:
        DoCreate(entry);
        break;
    case Stage::Pump:
        DoPump(entry);
        break;
    case Stage::Close:
        DoClose();
        break;
    case Stage::Finish:
        DoFinish(entry);
        break;
    case Stage::LinkRead:
        DoLinkRead(entry);
        break;
    case Stage::LinkMake:
        DoLinkMake(entry);
        break;
    case Stage::DirMake:
        DoDirMake(entry);
        break;
    case Stage::DirVerify:
        DoDirVerify(entry);
        break;
    case Stage::Entry:
        break;
    }
}

void CopyJob::DoEntry()
{
    const PlanEntry* next = m_index < m_plan.size() ? &m_plan[m_index] : nullptr;
    if (!m_open.empty() && (next == nullptr || m_open.back().depth >= next->depth))
    {
        if (m_ops < 2)
        {
            m_yield = true;
            return;
        }
        FinishFolder(false);
        return;
    }
    if (next == nullptr)
    {
        BeginEnding(Failure::None);
        return;
    }
    if (m_skipping)
    {
        if (next->depth > m_skip_depth)
        {
            FinishEntry(*next);
            return;
        }
        m_skipping = false;
    }
    if (next->depth == 0 && m_item_checked != m_index)
    {
        m_item_checked = m_index;
        m_progress.item = next->item;
        if (!RoomFor(0))
        {
            return;
        }
    }
    if (next->depth > 0 && m_open.empty())
    {
        SkipEntry(Failure::Failed);
        return;
    }
    m_tries = 0;
    m_read = 0;
    switch (next->info.kind)
    {
    case NodeKind::File:
        m_stage = Stage::OpenSource;
        break;
    case NodeKind::Link:
        m_stage = Stage::LinkRead;
        break;
    default:
        m_stage = Stage::DirMake;
        break;
    }
}

bool CopyJob::RoomFor(uint64_t written)
{
    --m_ops;
    VolumeInfo volume;
    const Error error = m_files->Volume(m_request.destination, &volume);
    if (error != Error::None)
    {
        DestError(error);
        return false;
    }
    if (volume.read_only)
    {
        Abort(Failure::ReadOnly, After::Stop);
        return false;
    }
    const uint64_t held = RoundUp(written, volume.block_bytes);
    const uint64_t needed = m_need_left > held ? m_need_left - held : 0;
    if (needed > volume.free_bytes)
    {
        Abort(Failure::NoSpace, After::Stop);
        return false;
    }
    return true;
}

std::string CopyJob::Candidate(const PlanEntry& entry, bool file) const
{
    const std::string name = Name(entry);
    return m_tries == 0 ? name : CopyName(name, m_tries, file, MaxName(m_request.volume.kind));
}

void CopyJob::NameTaken()
{
    if (++m_tries > MaxCopyNumber)
    {
        Abort(Failure::TooMany, After::Skip);
    }
}

void CopyJob::Made(const PlanEntry& entry, const std::string& name)
{
    m_made_any = true;
    if (entry.depth == 0)
    {
        m_results[entry.item].made = name;
    }
    else if (m_tries > 0)
    {
        Note(entry.item, entry.relative, Failure::Renamed);
    }
}

void CopyJob::DoOpenSource(const PlanEntry& entry)
{
    --m_ops;
    int64_t handle = 0;
    FileInfo opened;
    const Error error = m_files->OpenRead(SourcePath(entry.item, entry.relative), &handle, &opened);
    if (error != Error::None)
    {
        SourceError(error);
        return;
    }
    m_source = handle;
    if (opened.kind != NodeKind::File || !SameNode(opened, entry.info))
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    m_stage = Stage::Create;
}

void CopyJob::DoCreate(const PlanEntry& entry)
{
    const std::string name = Candidate(entry, true);
    if (name.empty())
    {
        Abort(Failure::TooMany, After::Skip);
        return;
    }
    const std::string path =
        Join(entry.depth == 0 ? m_request.destination : m_open.back().path, name);
    --m_ops;
    int64_t handle = 0;
    FileInfo created;
    const Error error = m_files->CreateExclusive(path, 0600, &handle, &created);
    if (error == Error::Exists)
    {
        NameTaken();
        return;
    }
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    m_dest = handle;
    m_dest_created = true;
    m_created = created;
    m_dest_path = path;
    Made(entry, name);
    m_stage = Stage::Pump;
}

void CopyJob::DoPump(const PlanEntry& entry)
{
    if (m_room_due)
    {
        m_room_due = false;
        if (!RoomFor(m_read))
        {
            return;
        }
    }
    --m_ops;
    const uint64_t remaining = entry.info.size > m_read ? entry.info.size - m_read : 0;
    const size_t want =
        static_cast<size_t>(remaining == 0 ? 1 : std::min<uint64_t>({remaining, Chunk, m_data}));
    size_t got = 0;
    Error error = m_files->ReadChunk(m_source, m_buffer.data(), want, &got);
    if (error != Error::None)
    {
        SourceError(error);
        return;
    }
    if (got == 0)
    {
        if (m_read != entry.info.size)
        {
            Abort(Failure::Changed, After::Skip);
            return;
        }
        m_stage = Stage::Close;
        return;
    }
    if (remaining == 0 || got > want)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    error = m_files->WriteChunk(m_dest, m_buffer.data(), got);
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    m_read += got;
    m_progress.bytes_done += got;
    m_data -= std::min<uint64_t>(m_data, got);
    m_since_room += got;
    if (m_since_room >= RoomEvery)
    {
        m_since_room = 0;
        m_room_due = true;
    }
}

void CopyJob::DoClose()
{
    if (m_ops < 2)
    {
        m_yield = true;
        return;
    }
    m_ops -= 2;
    m_files->CloseFile(m_source);
    m_source = 0;
    const int64_t handle = m_dest;
    m_dest = 0;
    const Error error = m_files->CloseFile(handle);
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    m_stage = Stage::Finish;
}

void CopyJob::DoFinish(const PlanEntry& entry)
{
    if (m_ops < 2)
    {
        m_yield = true;
        return;
    }
    m_ops -= 2;
    FileInfo now;
    Error error = m_files->Lstat(m_dest_path, &now);
    if (error == Error::NotFound)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    if (!SameNode(now, m_created) || now.size != entry.info.size)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    error = m_files->SetMode(m_dest_path, entry.info.mode & 0777);
    if (error == Error::NotFound)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    if (error == Error::Io || error == Error::ReadOnly)
    {
        DestError(error);
        return;
    }
    if (error != Error::None && error != Error::NotSupported)
    {
        NoteModeFailed(entry.item, entry.relative);
    }
    m_dest_created = false;
    FinishEntry(entry);
}

void CopyJob::DoLinkRead(const PlanEntry& entry)
{
    if (m_ops < 2)
    {
        m_yield = true;
        return;
    }
    m_ops -= 2;
    const std::string path = SourcePath(entry.item, entry.relative);
    FileInfo now;
    Error error = m_files->Lstat(path, &now);
    if (error != Error::None)
    {
        SourceError(error);
        return;
    }
    if (!SameNode(now, entry.info))
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    error = m_files->ReadLink(path, &m_link_target);
    if (error == Error::NameRefused)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    if (error != Error::None)
    {
        SourceError(error);
        return;
    }
    m_stage = Stage::LinkMake;
}

void CopyJob::DoLinkMake(const PlanEntry& entry)
{
    const std::string name = Candidate(entry, false);
    if (name.empty())
    {
        Abort(Failure::TooMany, After::Skip);
        return;
    }
    --m_ops;
    const std::string path =
        Join(entry.depth == 0 ? m_request.destination : m_open.back().path, name);
    const Error error = m_files->MakeLink(m_link_target, path);
    if (error == Error::Exists)
    {
        NameTaken();
        return;
    }
    if (error == Error::NotSupported)
    {
        Abort(Failure::NoLinksHere, After::Skip);
        return;
    }
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    Made(entry, name);
    FinishEntry(entry);
}

void CopyJob::DoDirMake(const PlanEntry& entry)
{
    const std::string name = Candidate(entry, false);
    if (name.empty())
    {
        Abort(Failure::TooMany, After::Skip);
        return;
    }
    --m_ops;
    const std::string path =
        Join(entry.depth == 0 ? m_request.destination : m_open.back().path, name);
    const Error error = m_files->MakeDirectory(path);
    if (error == Error::Exists)
    {
        NameTaken();
        return;
    }
    if (error != Error::None)
    {
        DestError(error);
        return;
    }
    m_dest_path = path;
    Made(entry, name);
    m_stage = Stage::DirVerify;
}

void CopyJob::DoDirVerify(const PlanEntry& entry)
{
    --m_ops;
    FileInfo now;
    const Error error = m_files->Lstat(m_dest_path, &now);
    if (error != Error::None && error != Error::NotFound)
    {
        DestError(error);
        return;
    }
    if (error == Error::NotFound || now.kind != NodeKind::Directory)
    {
        Abort(Failure::Changed, After::Skip);
        return;
    }
    OpenFolder folder;
    folder.depth = entry.depth;
    folder.path = m_dest_path;
    folder.made = now;
    folder.mode = entry.info.mode;
    folder.item = entry.item;
    folder.relative = entry.relative;
    m_open.push_back(std::move(folder));
    FinishEntry(entry);
}

void CopyJob::FinishFolder(bool ending)
{
    OpenFolder folder = std::move(m_open.back());
    m_open.pop_back();
    if (m_dest_gone)
    {
        return;
    }
    m_ops -= 2;
    FileInfo now;
    Error error = m_files->Lstat(folder.path, &now);
    if (error == Error::None && !SameNode(now, folder.made))
    {
        error = Error::NotFound;
    }
    if (error == Error::None)
    {
        error = m_files->SetMode(folder.path, folder.mode & 0777);
    }
    if (error == Error::None || error == Error::NotSupported)
    {
        return;
    }
    if (error == Error::Io)
    {
        if (ending)
        {
            m_dest_gone = true;
        }
        else
        {
            Abort(Failure::DriveGone, After::Stop);
        }
        return;
    }
    if (error == Error::NotFound)
    {
        Note(folder.item, folder.relative, Failure::Changed);
        if (m_results[folder.item].failure == Failure::None)
        {
            m_results[folder.item].failure = Failure::Changed;
        }
        return;
    }
    NoteModeFailed(folder.item, folder.relative);
}

void CopyJob::NoteModeFailed(uint32_t item, const std::string& relative)
{
    Note(item, relative, Failure::Failed);
    if (m_results[item].failure == Failure::None)
    {
        m_results[item].failure = Failure::Failed;
    }
}

void CopyJob::FinishEntry(const PlanEntry& entry)
{
    ++m_progress.entries_done;
    m_need_left -= std::min(m_need_left, entry.need);
    ++m_index;
    m_stage = Stage::Entry;
    m_tries = 0;
    m_read = 0;
    m_since_room = 0;
    m_room_due = false;
}

void CopyJob::SkipEntry(Failure failure)
{
    const PlanEntry& entry = m_plan[m_index];
    Note(entry.item, entry.relative, failure);
    ItemResult& result = m_results[entry.item];
    if (entry.depth == 0)
    {
        if (result.failure == Failure::None)
        {
            result.failure = failure;
        }
    }
    else
    {
        ++result.skipped;
    }
    if (entry.info.kind == NodeKind::Directory)
    {
        m_skipping = true;
        m_skip_depth = entry.depth;
    }
    FinishEntry(entry);
}

// Failures. Anything that goes wrong closes the files first (Cleanup), then decides (Dispose).

void CopyJob::SourceError(Error error)
{
    switch (error)
    {
    case Error::Denied:
        Abort(Failure::Denied, After::Ask);
        break;
    case Error::Io:
        Abort(Failure::DriveGone, After::SourceGone);
        break;
    case Error::NotFound:
        Abort(Failure::Changed, After::Skip);
        break;
    default:
        Abort(Failure::Failed, After::Skip);
        break;
    }
}

void CopyJob::DestError(Error error)
{
    switch (error)
    {
    case Error::NameRefused:
        Abort(Failure::NameNotAllowed, After::Skip);
        break;
    case Error::TooBig:
        Abort(Failure::TooLarge, After::Skip);
        break;
    default:
        Abort(StopFor(error), After::Stop);
        break;
    }
}

void CopyJob::Abort(Failure failure, After after)
{
    m_cleaning = true;
    m_after = after;
    m_abort = failure;
    m_yield = true;
}

void CopyJob::Cleanup()
{
    m_cleaning = false;
    if (m_dest != 0)
    {
        m_files->CloseFile(m_dest);
        m_dest = 0;
    }
    if (m_source != 0)
    {
        m_files->CloseFile(m_source);
        m_source = 0;
    }
    if (!m_dest_created)
    {
        return;
    }
    m_dest_created = false;
    bool removed = false;
    if (!m_dest_gone)
    {
        FileInfo now;
        Error error = m_files->Lstat(m_dest_path, &now);
        if (error == Error::NotFound)
        {
            removed = true;
        }
        else if (error == Error::None && SameNode(now, m_created))
        {
            error = m_files->Unlink(m_dest_path);
            removed = error == Error::None || error == Error::NotFound;
        }
        m_dest_gone = error == Error::Io;
    }
    const PlanEntry& entry = m_plan[m_index];
    if (removed)
    {
        if (entry.depth == 0)
        {
            m_results[entry.item].made.clear();
        }
        return;
    }
    m_results[entry.item].left = DestRelative(m_dest_path);
}

void CopyJob::Dispose()
{
    switch (m_after)
    {
    case After::Skip:
        SkipEntry(m_abort);
        return;
    case After::Stop:
        BeginEnding(m_abort);
        return;
    case After::SourceGone:
    {
        FileInfo top;
        if (m_files->Lstat(m_request.items[m_plan[m_index].item].path, &top) != Error::None)
        {
            BeginEnding(Failure::DriveGone);
            return;
        }
        break;
    }
    case After::Ask:
        break;
    }
    const PlanEntry& entry = m_plan[m_index];
    Raise({entry.item, entry.relative, m_abort}, m_abort, false);
}

// The end: folders still open get their modes, one sync, then the final state.

void CopyJob::BeginEnding(Failure failure)
{
    for (Frame& frame : m_frames)
    {
        if (frame.handle != 0)
        {
            m_lists->Close(frame.handle);
        }
    }
    m_frames.clear();
    m_partial = NoItem;
    if (m_state == CopyState::Copying && !m_plan.empty())
    {
        m_partial = m_plan[std::min(m_index, m_plan.size() - 1)].item;
    }
    m_stop = failure;
    m_final = failure == Failure::None        ? CopyState::Done
              : failure == Failure::Cancelled ? CopyState::Cancelled
                                              : CopyState::Stopped;
    m_state = CopyState::Ending;
    m_cancel = false;
    m_cleaning = false;
    m_yield = true;
}

void CopyJob::StepEnding()
{
    while (!m_open.empty() && m_ops >= 2)
    {
        FinishFolder(true);
    }
    if (m_dest_gone)
    {
        m_open.clear();
    }
    if (!m_open.empty() || m_ops == 0)
    {
        return;
    }
    if (m_made_any && !m_dest_gone)
    {
        m_files->Sync();
    }
    const bool stopped = m_stop != Failure::None;
    for (uint32_t index = 0; index < m_results.size(); ++index)
    {
        ItemResult& result = m_results[index];
        if (stopped && result.failure == Failure::None &&
            (result.made.empty() || index == m_partial))
        {
            result.failure = m_stop;
        }
        result.whole = !result.made.empty() && result.failure == Failure::None &&
                       result.skipped == 0 && result.left.empty();
    }
    m_state = m_final;
}

} // namespace FeatherOS::FilesApp
