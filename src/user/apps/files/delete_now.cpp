#include "user/apps/files/delete_now.h"

#include <string>

namespace FeatherOS::FilesApp
{

DeleteVerdict JudgeDeleteNow(const DeleteInputs& in)
{
    if (in.in_trash)
    {
        return DeleteVerdict::InTrash;
    }
    if (in.job_touches)
    {
        return DeleteVerdict::CopyRunning;
    }
    if (in.read_only)
    {
        return DeleteVerdict::ReadOnly;
    }
    return DeleteVerdict::Allowed;
}

const char* DescribeVerdict(DeleteVerdict verdict)
{
    switch (verdict)
    {
    case DeleteVerdict::Allowed:
        return "";
    case DeleteVerdict::InTrash:
        return "Use Empty Trash to delete what is in the Trash";
    case DeleteVerdict::CopyRunning:
        return "A copy is using this disk. Wait for it or stop it";
    case DeleteVerdict::ReadOnly:
        return "This disk cannot be written to";
    }
    return "That did not work";
}

DeleteQuestion QuestionFor(std::string_view shown_name, Desktop::Trash::NodeKind kind,
                           bool trash_failed)
{
    DeleteQuestion question;
    question.title = "Delete immediately?";
    if (trash_failed)
    {
        question.body = "This item cannot be moved to the Trash from here. ";
    }
    const bool folder = kind == Desktop::Trash::NodeKind::Directory;
    question.body += folder ? "The folder \"" : "\"";
    question.body += shown_name;
    question.body += folder ? "\" and everything in it is deleted for good. This cannot be undone."
                            : "\" is deleted for good. This cannot be undone.";
    return question;
}

DeleteQuestion QuestionForMany(size_t count, bool trash_failed)
{
    DeleteQuestion question;
    question.title = "Delete immediately?";
    if (trash_failed)
    {
        question.body = "These items cannot be moved to the Trash from here. ";
    }
    question.body += "The ";
    question.body += std::to_string(count);
    question.body += " selected items are deleted for good. This cannot be undone.";
    return question;
}

} // namespace FeatherOS::FilesApp
