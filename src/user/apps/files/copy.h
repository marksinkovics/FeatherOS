#ifndef FEATHEROS_USER_APPS_FILES_COPY_H
#define FEATHEROS_USER_APPS_FILES_COPY_H

#include "user/apps/files/file_info.h"
#include "user/apps/files/operations.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::FilesApp
{

constexpr size_t MaxCopyItems = 64;
constexpr size_t MaxCopyEntries = 10000;
constexpr size_t MaxCopyProblems = 64;
constexpr int MaxCopyNumber = 999;

// The name of the next candidate after a taken one: "name copy", then "name copy 2" and on. A
// file's suffix goes before the last dot unless that dot starts the name; a name made too long
// loses characters from the end of its stem, never half of a UTF-8 sequence. Empty when it cannot
// be made to fit.
std::string CopyName(std::string_view name, int number, bool file, size_t max_bytes);

bool NameFits(std::string_view name, VolumeKind kind);

enum class CopyState : uint8_t
{
    Planning,
    Copying,
    Asking,
    Ending,
    Done,
    Stopped,
    Cancelled,
};

struct CopyProgress
{
    CopyState state = CopyState::Done;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;
    uint32_t entries_done = 0;
    uint32_t entries_total = 0;
    uint32_t item = 0;
};

struct CopyQuestion
{
    uint32_t item = 0;
    std::string relative;
    Failure failure = Failure::None;
};

struct EntryProblem
{
    uint32_t item = 0;
    std::string relative;
    Failure failure = Failure::None;
};

struct ItemResult
{
    std::string name;
    std::string made;
    bool whole = false;
    // A file in progress that could not be removed, below the destination.
    std::string left;
    Failure failure = Failure::None;
    uint32_t skipped = 0;
};

// What Operations::Copy hands over after its checks: real paths, taken identities.
struct CopySource
{
    std::string path;
    std::string name;
    FileInfo info;
};

struct CopyRequest
{
    std::vector<CopySource> items;
    std::string destination;
    FileInfo destination_info;
    VolumeInfo volume;
};

class CopyJob
{
public:
    // False once Done, Stopped or Cancelled.
    bool Step();
    // Takes effect at the next Step, between chunks.
    void Cancel();
    // Continue or Stop, only while Asking.
    void Answer(CopyAnswer answer);
    const CopyQuestion* Question() const;
    CopyProgress Progress() const;
    // Why the job stopped; Cancelled after a Cancel, None for a job that finished.
    Failure Stop() const;
    const std::vector<ItemResult>& Results() const;
    // At most MaxCopyProblems are kept; ProblemsTotal counts them all.
    const std::vector<EntryProblem>& Problems() const;
    uint32_t ProblemsTotal() const;

private:
    friend class Operations;

    struct PlanEntry
    {
        std::string relative;
        FileInfo info;
        uint32_t item = 0;
        uint32_t depth = 0;
        uint64_t need = 0;
    };

    enum class WalkStage : uint8_t
    {
        Open,
        Read,
        Verify,
        Walk,
    };

    // A folder of the plan's walk; its listing is closed before its entries are looked at.
    struct Frame
    {
        std::string relative;
        uint32_t depth = 0;
        FileInfo info;
        WalkStage stage = WalkStage::Open;
        int64_t handle = 0;
        std::vector<std::string> names;
        size_t next = 0;
    };

    enum class Stage : uint8_t
    {
        Entry,
        OpenSource,
        Create,
        Pump,
        Close,
        Finish,
        LinkRead,
        LinkMake,
        DirMake,
        DirVerify,
    };

    // What happens once the file in progress is gone.
    enum class After : uint8_t
    {
        Skip,
        Ask,
        SourceGone,
        Stop,
    };

    struct OpenFolder
    {
        uint32_t depth = 0;
        std::string path;
        FileInfo made;
        uint32_t mode = 0;
        uint32_t item = 0;
        std::string relative;
    };

    struct Budget
    {
        int lstats = 0;
        int names = 0;
    };

    void Start(OperationFiles& files, DirectorySource& lists, CopyRequest request, CopyAsk ask);

    void StepPlan();
    bool Seen();
    void StartItem(Budget& budget);
    void StepFrame(Budget& budget);
    void ListFolder(Budget& budget);
    void Classify(const std::string& relative, uint32_t depth, const FileInfo& info,
                  uint64_t parent_volume);
    void AddEntry(const std::string& relative, uint32_t depth, const FileInfo& info);
    void SkipInPlan(uint32_t item, const std::string& relative, Failure failure);
    void PlanError(Desktop::Trash::Error error, const std::string& relative, bool frame);
    void FinishPlan();

    void StepCopy();
    void Advance();
    void DoEntry();
    void DoOpenSource(const PlanEntry& entry);
    void DoCreate(const PlanEntry& entry);
    void DoPump(const PlanEntry& entry);
    void DoClose();
    void DoFinish(const PlanEntry& entry);
    void DoLinkRead(const PlanEntry& entry);
    void DoLinkMake(const PlanEntry& entry);
    void DoDirMake(const PlanEntry& entry);
    void DoDirVerify(const PlanEntry& entry);
    void FinishFolder(bool ending);
    void FinishEntry(const PlanEntry& entry);
    void SkipEntry(Failure failure);
    bool RoomFor(uint64_t written);
    std::string Candidate(const PlanEntry& entry, bool file) const;
    void NameTaken();
    void Made(const PlanEntry& entry, const std::string& name);
    void NoteModeFailed(uint32_t item, const std::string& relative);

    void SourceError(Desktop::Trash::Error error);
    void DestError(Desktop::Trash::Error error);
    void Abort(Failure failure, After after);
    void Cleanup();
    void Dispose();
    void Raise(CopyQuestion question, Failure skip, bool pop_frame);
    void Resume(CopyAnswer answer);
    void Note(uint32_t item, const std::string& relative, Failure failure);

    void BeginEnding(Failure failure);
    void StepEnding();

    bool CanWork() const;
    uint32_t WalkItem() const;
    std::string SourcePath(uint32_t item, const std::string& relative) const;
    std::string DestRelative(const std::string& path) const;
    std::string Name(const PlanEntry& entry) const;

    OperationFiles* m_files = nullptr;
    DirectorySource* m_lists = nullptr;
    CopyAsk m_ask;
    CopyRequest m_request;
    CopyState m_state = CopyState::Done;
    CopyState m_asked_from = CopyState::Copying;
    CopyState m_final = CopyState::Done;
    CopyProgress m_progress;
    Failure m_stop = Failure::None;
    std::vector<ItemResult> m_results;
    std::vector<EntryProblem> m_problems;
    uint32_t m_problem_total = 0;
    uint32_t m_partial = 0;
    CopyQuestion m_question;
    Failure m_question_skip = Failure::None;
    bool m_question_pop = false;
    bool m_cancel = false;
    bool m_made_any = false;
    bool m_dest_gone = false;

    std::vector<PlanEntry> m_plan;
    std::vector<Frame> m_frames;
    size_t m_walk_item = 0;
    size_t m_seen = 0;
    uint64_t m_need_total = 0;
    uint64_t m_need_left = 0;

    Stage m_stage = Stage::Entry;
    size_t m_index = 0;
    size_t m_item_checked = SIZE_MAX;
    std::vector<OpenFolder> m_open;
    uint32_t m_skip_depth = 0;
    bool m_skipping = false;
    int m_tries = 0;
    std::string m_link_target;
    std::string m_dest_path;
    int64_t m_source = 0;
    int64_t m_dest = 0;
    bool m_dest_created = false;
    FileInfo m_created;
    uint64_t m_read = 0;
    uint64_t m_since_room = 0;
    bool m_room_due = false;
    std::vector<char> m_buffer;

    bool m_cleaning = false;
    After m_after = After::Skip;
    Failure m_abort = Failure::None;

    int m_ops = 0;
    uint64_t m_data = 0;
    bool m_yield = false;
};

} // namespace FeatherOS::FilesApp

#endif
