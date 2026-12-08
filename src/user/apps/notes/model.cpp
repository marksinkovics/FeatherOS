#include "model.h"

#include "user/text/utf8.h"
#include "user/ui/file_dialog.h"

#include <utility>

namespace FeatherOS::NotesApp
{

namespace
{

struct Found
{
    size_t lf = 0;
    size_t crlf = 0;
};

Found CountEndings(const std::string& bytes)
{
    Found found;
    for (size_t index = 0; index < bytes.size(); ++index)
    {
        if (bytes[index] == '\n')
        {
            ++found.lf;
            if (index != 0 && bytes[index - 1] == '\r')
            {
                ++found.crlf;
            }
        }
    }
    return found;
}

std::string DropCarriageReturns(const std::string& bytes)
{
    std::string out;
    out.reserve(bytes.size());
    for (size_t index = 0; index < bytes.size(); ++index)
    {
        if (bytes[index] == '\r' && index + 1 < bytes.size() && bytes[index + 1] == '\n')
        {
            continue;
        }
        out.push_back(bytes[index]);
    }
    return out;
}

std::string LastComponent(std::string_view path)
{
    const size_t slash = path.rfind('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

} // namespace

Opening Model::Open(std::unique_ptr<UI::Document> document)
{
    Opening opening;
    std::string bytes;
    const UI::Document::Error error = document->Read(&bytes, TextLimit);
    if (error == UI::Document::Error::TooLarge)
    {
        opening.result = Opening::Result::TooLarge;
        return opening;
    }
    if (error != UI::Document::Error::None)
    {
        opening.result = Opening::Result::Unreadable;
        opening.error = error;
        return opening;
    }
    if (bytes.find('\0') != std::string::npos)
    {
        opening.result = Opening::Result::HasNul;
        return opening;
    }

    const Found found = CountEndings(bytes);
    const bool mixed = found.crlf != 0 && found.crlf != found.lf;
    const LineEnding ending = found.crlf != 0 && !mixed ? LineEnding::Crlf : LineEnding::Lf;
    const std::string normal = ending == LineEnding::Crlf ? DropCarriageReturns(bytes) : bytes;
    const std::string clean = UI::TextBuffer::Sanitize(normal, true);
    if (clean.size() > TextLimit)
    {
        opening.result = Opening::Result::TooLarge;
        return opening;
    }

    ReadOnlyReason reason = ReadOnlyReason::None;
    if (!Text::IsValidUtf8(bytes.data(), bytes.size()))
    {
        reason = ReadOnlyReason::NotUtf8;
    }
    else if (mixed)
    {
        reason = ReadOnlyReason::MixedEndings;
    }
    else if (clean != normal)
    {
        reason = ReadOnlyReason::Controls;
    }
    else if (document->ReadOnly())
    {
        reason = ReadOnlyReason::Unsaveable;
    }

    m_document = std::move(document);
    m_text = clean;
    m_saved = clean;
    m_ending = ending;
    m_reason = reason;
    if (reason != ReadOnlyReason::None)
    {
        opening.result = Opening::Result::ReadOnly;
        opening.reason = reason;
    }
    return opening;
}

void Model::New()
{
    m_document.reset();
    m_text.clear();
    m_saved.clear();
    m_ending = LineEnding::Lf;
    m_reason = ReadOnlyReason::None;
}

const std::string& Model::Text() const
{
    return m_text;
}

bool Model::Edit(std::string_view text)
{
    if (ReadOnly())
    {
        return false;
    }
    m_text.assign(text);
    return true;
}

bool Model::Changed() const
{
    return !ReadOnly() && m_text != m_saved;
}

bool Model::ReadOnly() const
{
    return m_reason != ReadOnlyReason::None;
}

ReadOnlyReason Model::Reason() const
{
    return m_reason;
}

LineEnding Model::Ending() const
{
    return m_ending;
}

bool Model::HasDocument() const
{
    return m_document != nullptr;
}

std::string Model::Name() const
{
    if (m_document == nullptr)
    {
        return "Untitled";
    }
    return UI::DisplayFileName(LastComponent(m_document->Name().Bytes()));
}

std::string Model::Encoded(LineEnding ending) const
{
    if (ending == LineEnding::Lf)
    {
        return m_text;
    }
    std::string out;
    out.reserve(m_text.size() + m_text.size() / 16);
    for (const char byte : m_text)
    {
        if (byte == '\n')
        {
            out.push_back('\r');
        }
        out.push_back(byte);
    }
    return out;
}

SaveOutcome Model::Save()
{
    SaveOutcome outcome;
    if (m_document == nullptr || ReadOnly())
    {
        outcome.step = SaveOutcome::Step::NeedsName;
        return outcome;
    }
    const UI::Document::Error error = m_document->Save(Encoded(m_ending));
    if (error != UI::Document::Error::None)
    {
        outcome.step = SaveOutcome::Step::Failed;
        outcome.error = error;
        return outcome;
    }
    m_saved = m_text;
    return outcome;
}

SaveOutcome Model::SaveAs(std::unique_ptr<UI::Document> target)
{
    SaveOutcome outcome;
    if (ReadOnly() && m_document != nullptr && !m_document->ReadOnly() &&
        target->SameFile(*m_document))
    {
        outcome.step = SaveOutcome::Step::Failed;
        outcome.error = UI::Document::Error::ReadOnly;
        return outcome;
    }
    const LineEnding ending = m_reason == ReadOnlyReason::MixedEndings ? LineEnding::Lf : m_ending;
    const UI::Document::Error error = target->Save(Encoded(ending));
    if (error != UI::Document::Error::None)
    {
        outcome.step = SaveOutcome::Step::Failed;
        outcome.error = error;
        return outcome;
    }
    m_document = std::move(target);
    m_saved = m_text;
    m_ending = ending;
    m_reason = ReadOnlyReason::None;
    return outcome;
}

bool Model::NeedsCloseQuestion() const
{
    return Changed();
}

CloseOutcome Model::Answer(CloseAnswer answer)
{
    CloseOutcome outcome;
    switch (answer)
    {
    case CloseAnswer::DontSave:
        break;
    case CloseAnswer::Cancel:
        outcome.next = CloseOutcome::Next::Stay;
        break;
    case CloseAnswer::Save:
    {
        const SaveOutcome saved = Save();
        if (saved.step == SaveOutcome::Step::NeedsName)
        {
            outcome.next = CloseOutcome::Next::NeedsName;
        }
        else if (saved.step == SaveOutcome::Step::Failed)
        {
            outcome.next = CloseOutcome::Next::Stay;
            outcome.error = saved.error;
        }
        break;
    }
    }
    return outcome;
}

const char* Model::Describe(const Opening& opening)
{
    switch (opening.result)
    {
    case Opening::Result::Opened:
        return "";
    case Opening::Result::ReadOnly:
        return DescribeReason(opening.reason);
    case Opening::Result::TooLarge:
        return "This file is larger than 256 KiB, the most Notes opens.";
    case Opening::Result::HasNul:
        return "This file contains NUL bytes, so Notes does not take it for text.";
    case Opening::Result::Unreadable:
        break;
    }
    switch (opening.error)
    {
    case UI::Document::Error::NotFound:
        return "The file is not there.";
    case UI::Document::Error::NotPermitted:
        return "You are not allowed to read this file.";
    case UI::Document::Error::NotAFile:
        return "This is not a file.";
    default:
        return "The file could not be read.";
    }
}

const char* Model::DescribeReason(ReadOnlyReason reason)
{
    switch (reason)
    {
    case ReadOnlyReason::None:
        return "";
    case ReadOnlyReason::NotUtf8:
        return "Read-only: the file is not valid UTF-8, so Notes could not write it back "
               "unchanged. Save As keeps a repaired copy.";
    case ReadOnlyReason::MixedEndings:
        return "Read-only: the file mixes line endings. Save As keeps a copy with \\n ends.";
    case ReadOnlyReason::Controls:
        return "Read-only: the file has tabs or control characters that Notes cannot keep. "
               "Save As keeps a copy without them.";
    case ReadOnlyReason::Unsaveable:
        return "Read-only: Notes cannot save this file in place. Use Save As.";
    }
    return "";
}

} // namespace FeatherOS::NotesApp
