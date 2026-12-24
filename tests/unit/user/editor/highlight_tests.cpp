#include <catch2/catch_test_macros.hpp>

#include "user/editor/highlight.h"

#include <string>
#include <vector>

using namespace FeatherOS::Editor;

namespace
{

bool Has(const std::vector<Span>& spans, Token token)
{
    for (const Span& span : spans)
    {
        if (span.token == token)
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("highlight: a block comment colours the lines after its start", "[editor][highlight]")
{
    Document document;
    document.Load("int a;\n/* open\nstill comment\nend */ int b;\n");
    Highlighter highlighter;
    highlighter.SetLanguage(Language::C);
    std::vector<Span> spans;
    highlighter.Spans(document, 2, spans);
    CHECK(Has(spans, Token::Comment));
    highlighter.Spans(document, 3, spans);
    CHECK(Has(spans, Token::Comment));
    CHECK(Has(spans, Token::Type));
}

TEST_CASE("highlight: asking for a line lexes down to it once", "[editor][highlight]")
{
    std::string text;
    for (int line = 0; line < 1000; ++line)
    {
        text += "int x = 1;\n";
    }
    Document document;
    document.Load(text);
    Highlighter highlighter;
    highlighter.SetLanguage(Language::C);
    std::vector<Span> spans;
    highlighter.Spans(document, 20, spans);
    CHECK(highlighter.LexedLines() == 21);
    highlighter.Spans(document, 21, spans);
    CHECK(highlighter.LexedLines() == 22);
    highlighter.Spans(document, 5, spans);
    CHECK(highlighter.LexedLines() == 23);
}

TEST_CASE("highlight: an edit that keeps the state ends the relex at the next line",
          "[editor][highlight]")
{
    std::string text;
    for (int line = 0; line < 500; ++line)
    {
        text += "int x = 1;\n";
    }
    Document document;
    document.Load(text);
    Highlighter highlighter;
    highlighter.SetLanguage(Language::C);
    std::vector<Span> spans;
    highlighter.Spans(document, 400, spans);
    const uint64_t before = highlighter.LexedLines();
    document.Insert(document.LineStart(3) + 3, "q");
    highlighter.Edited(3, 0, 0);
    highlighter.Spans(document, 400, spans);
    CHECK(highlighter.LexedLines() - before < 10);
}

TEST_CASE("highlight: opening a comment re-colours the lines below", "[editor][highlight]")
{
    std::string text = "a;\nb;\nc;\nd;\n";
    Document document;
    document.Load(text);
    Highlighter highlighter;
    highlighter.SetLanguage(Language::C);
    std::vector<Span> spans;
    highlighter.Spans(document, 3, spans);
    CHECK_FALSE(Has(spans, Token::Comment));
    document.Insert(document.LineStart(1), "/*");
    highlighter.Edited(1, 0, 0);
    highlighter.Spans(document, 3, spans);
    CHECK(Has(spans, Token::Comment));
    document.Erase(document.LineStart(1), 2);
    highlighter.Edited(1, 0, 0);
    highlighter.Spans(document, 3, spans);
    CHECK_FALSE(Has(spans, Token::Comment));
}

TEST_CASE("highlight: inserted and removed lines keep the states in step", "[editor][highlight]")
{
    Document document;
    document.Load("a;\n/*\nb;\nc;\n*/\nd;\n");
    Highlighter highlighter;
    highlighter.SetLanguage(Language::C);
    std::vector<Span> spans;
    highlighter.Spans(document, 5, spans);
    document.Insert(document.LineStart(2), "x;\n");
    highlighter.Edited(2, 0, 1);
    highlighter.Spans(document, 4, spans);
    CHECK(Has(spans, Token::Comment));
    highlighter.Spans(document, 6, spans);
    CHECK_FALSE(Has(spans, Token::Comment));
    document.Erase(document.LineStart(2), document.LineStart(4) - document.LineStart(2));
    highlighter.Edited(2, 2, 0);
    highlighter.Spans(document, 4, spans);
    CHECK_FALSE(Has(spans, Token::Comment));
    highlighter.Spans(document, 2, spans);
    CHECK(Has(spans, Token::Comment));
}
