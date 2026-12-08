#ifndef FEATHEROS_USER_APPS_NOTES_MODEL_H
#define FEATHEROS_USER_APPS_NOTES_MODEL_H

#include "user/ui/document.h"
#include "user/ui/text_buffer.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <string_view>

namespace FeatherOS::NotesApp
{

// D37: Notes edits only what it can write back unchanged. The text is kept with "\n" line ends;
// a file of "\r\n" ends is written back the same way (I25, I26).
constexpr size_t TextLimit = UI::TextBuffer::AreaLimit;

enum class LineEnding : uint8_t
{
    Lf,
    Crlf,
};

// Why a document that was read cannot be edited; the text shown is then the repaired one.
enum class ReadOnlyReason : uint8_t
{
    None,
    NotUtf8,
    MixedEndings,
    Controls,
    // The document is held, not path-backed (UI::Document::ReadOnly).
    Unsaveable,
};

struct Opening
{
    enum class Result : uint8_t
    {
        Opened,
        // Opened, but not editable: `reason` says why.
        ReadOnly,
        // The three that open nothing; the current document stays.
        TooLarge,
        HasNul,
        Unreadable,
    };

    Result result = Result::Opened;
    ReadOnlyReason reason = ReadOnlyReason::None;
    UI::Document::Error error = UI::Document::Error::None;
};

struct SaveOutcome
{
    enum class Step : uint8_t
    {
        Saved,
        // No file to write to, or one Notes may not write: ask for a name.
        NeedsName,
        Failed,
    };

    Step step = Step::Saved;
    UI::Document::Error error = UI::Document::Error::None;
};

enum class CloseAnswer : uint8_t
{
    Save,
    DontSave,
    Cancel,
};

struct CloseOutcome
{
    enum class Next : uint8_t
    {
        // The text may be left now.
        Proceed,
        Stay,
        // Save needs a name first; SaveAs then finishes the answer.
        NeedsName,
    };

    Next next = Next::Proceed;
    // Set when a save failed and the text stays.
    UI::Document::Error error = UI::Document::Error::None;
};

class Model
{
public:
    Model() = default;

    // Reads `document`; on a refusal nothing changes.
    Opening Open(std::unique_ptr<UI::Document> document);
    // An empty text with no file.
    void New();

    const std::string& Text() const;
    // The area's text after an edit; refused (false) while read-only.
    bool Edit(std::string_view text);
    bool Changed() const;
    bool ReadOnly() const;
    ReadOnlyReason Reason() const;
    LineEnding Ending() const;
    bool HasDocument() const;
    // The file's last component, made safe to draw, or "Untitled".
    std::string Name() const;

    // In place, to the file the text came from. Never for a read-only document.
    SaveOutcome Save();
    // To a file the user chose; it becomes the document. A read-only document is never written
    // over, so its own name is refused.
    SaveOutcome SaveAs(std::unique_ptr<UI::Document> target);

    bool NeedsCloseQuestion() const;
    CloseOutcome Answer(CloseAnswer answer);

    static const char* Describe(const Opening& opening);
    static const char* DescribeReason(ReadOnlyReason reason);

private:
    std::string Encoded(LineEnding ending) const;

    std::unique_ptr<UI::Document> m_document;
    std::string m_text;
    std::string m_saved;
    LineEnding m_ending = LineEnding::Lf;
    ReadOnlyReason m_reason = ReadOnlyReason::None;
};

} // namespace FeatherOS::NotesApp

#endif
