#ifndef FEATHEROS_USER_EDITOR_HIGHLIGHT_H
#define FEATHEROS_USER_EDITOR_HIGHLIGHT_H

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "document.h"
#include "lexer.h"

namespace FeatherOS::Editor
{

// The lexer's state at the start of each line, kept for the lines lexed so far, so that painting
// a screenful in a long file lexes only down to the last visible line. After an edit the states up
// to the edited line stay; the ones below it are lexed again when a line below is asked for, and
// as soon as a line ends in the state it ended in before, the rest of the old states hold.
class Highlighter
{
public:
    void SetLanguage(Language language);
    Language GetLanguage() const;
    // Everything is lexed again.
    void Reset();
    // `removed` lines from `first` on (counted after the first) became `inserted` ones.
    void Edited(size_t first, size_t removed, size_t inserted);
    // The spans of `line`, from the cached states.
    void Spans(const Document& document, size_t line, std::vector<Span>& spans);
    // Lines lexed since the start, for tests of what an edit costs.
    uint64_t LexedLines() const;

private:
    void Advance(const Document& document, size_t line);

    Language m_language = Language::Plain;
    // m_states[i] is the state line i starts in; entries 0..m_clean are valid and entries up to
    // m_known follow an edit and are valid when a line before m_candidate ends in the same state.
    std::vector<LexState> m_states{LexState{}};
    size_t m_clean = 0;
    size_t m_known = 0;
    size_t m_candidate = 0;
    std::vector<Span> m_scratch;
    uint64_t m_lexed = 0;
};

} // namespace FeatherOS::Editor

#endif
