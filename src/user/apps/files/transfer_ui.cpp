#include "user/apps/files/transfer_ui.h"

#include "user/apps/files/format.h"
#include "user/ui/file_dialog.h"

#include <utility>

namespace FeatherOS::FilesApp
{

EjectVerdict JudgeEject(const Place& place, bool has_mount_right, bool job_touches)
{
    if (place.disk.empty())
    {
        return EjectVerdict::NotRemovable;
    }
    if (!has_mount_right)
    {
        return EjectVerdict::NeedsRight;
    }
    return job_touches ? EjectVerdict::CopyRunning : EjectVerdict::Allowed;
}

bool EntryOf(const Subject& subject, UI::FileListEntry* entry)
{
    if (subject.name.empty() || subject.name.find('/') != std::string::npos)
    {
        return false;
    }
    std::string path =
        subject.folder == "/" ? "/" + subject.name : subject.folder + "/" + subject.name;
    UI::FileListEntry made{subject.shown.volume, subject.shown.node, std::move(path)};
    if (UI::EncodeFileList({made}).empty())
    {
        return false;
    }
    *entry = std::move(made);
    return true;
}

MenuState MenusFor(const MenuInputs& in)
{
    MenuState state;
    state.copy = in.selected && !in.in_trash && !in.dialog_open;
    state.cut = state.copy && !in.read_only;
    state.paste =
        !in.in_trash && !in.read_only && !in.job_running && !in.paste_pending && !in.dialog_open;
    state.eject = in.ejectable && !in.job_touches;
    return state;
}

namespace
{

std::string Items(uint32_t count)
{
    return std::to_string(count) + (count == 1 ? " item" : " items");
}

} // namespace

std::string ProgressText(const CopyProgress& progress)
{
    switch (progress.state)
    {
    case CopyState::Planning:
        return "Preparing to copy...";
    case CopyState::Ending:
        return "Stopping...";
    default:
        break;
    }
    std::string text =
        "Copying " + std::to_string(progress.entries_done) + " of " + Items(progress.entries_total);
    if (progress.bytes_total != 0)
    {
        text += ", " + FormatSize(progress.bytes_done) + " of " + FormatSize(progress.bytes_total);
    }
    return text;
}

int32_t ProgressMilli(const CopyProgress& progress)
{
    if (progress.state == CopyState::Planning)
    {
        return 0;
    }
    if (progress.bytes_total != 0)
    {
        uint64_t done =
            progress.bytes_done < progress.bytes_total ? progress.bytes_done : progress.bytes_total;
        uint64_t total = progress.bytes_total;
        while (total > UINT64_MAX / 1000)
        {
            total >>= 1;
            done >>= 1;
        }
        return static_cast<int32_t>(done * 1000 / total);
    }
    if (progress.entries_total != 0)
    {
        const uint64_t done = progress.entries_done < progress.entries_total
                                  ? progress.entries_done
                                  : progress.entries_total;
        return static_cast<int32_t>(done * 1000 / progress.entries_total);
    }
    return 0;
}

std::vector<std::string> ReportLines(const CopyJob& job, size_t limit,
                                     const std::vector<std::string>& changed)
{
    std::vector<std::string> lines;
    if (job.Progress().state == CopyState::Stopped)
    {
        lines.push_back(Describe(job.Stop()));
    }
    for (const ItemResult& result : job.Results())
    {
        if (result.whole)
        {
            continue;
        }
        if (!result.left.empty())
        {
            lines.push_back(UI::DisplayFileName(result.left) + " was left partly written");
            continue;
        }
        std::string line = UI::DisplayFileName(result.name) + ": ";
        if (result.failure != Failure::None)
        {
            line += Describe(result.failure);
        }
        else
        {
            line += result.skipped != 0 ? "some files were not copied" : "not copied";
        }
        lines.push_back(std::move(line));
    }
    for (const EntryProblem& problem : job.Problems())
    {
        lines.push_back(UI::DisplayFileName(problem.relative) + ": " + Describe(problem.failure));
    }
    for (const std::string& name : changed)
    {
        lines.push_back(UI::DisplayFileName(name) + ": " + Describe(Failure::Changed));
    }
    size_t more = job.ProblemsTotal() > job.Problems().size()
                      ? job.ProblemsTotal() - job.Problems().size()
                      : 0;
    if (lines.size() > limit)
    {
        more += lines.size() - limit;
        lines.resize(limit);
    }
    if (more != 0)
    {
        lines.push_back("and " + std::to_string(more) + " more");
    }
    return lines;
}

std::string QuestionBody(const CopyQuestion& question, const std::vector<std::string>& names)
{
    std::string text;
    if (question.item < names.size())
    {
        text = UI::DisplayFileName(names[question.item]);
    }
    if (!question.relative.empty())
    {
        text += (text.empty() ? "" : "\n") + UI::DisplayFileName(question.relative);
    }
    text += (text.empty() ? "" : "\n") + std::string(Describe(question.failure));
    return text;
}

} // namespace FeatherOS::FilesApp
