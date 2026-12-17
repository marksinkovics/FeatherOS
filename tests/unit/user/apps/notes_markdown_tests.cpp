#include <catch2/catch_test_macros.hpp>

#include "user/apps/notes/markdown.h"

#include <string>
#include <vector>

using namespace FeatherOS::NotesApp;
namespace UI = FeatherOS::UI;

namespace
{

std::vector<MarkdownSpan> Tokens(const std::string& line, bool in_fence = false)
{
    std::vector<MarkdownSpan> spans;
    TokenizeMarkdownLine(line, in_fence, spans);
    return spans;
}

using Spans = std::vector<MarkdownSpan>;

} // namespace

TEST_CASE("notes markdown: names", "[notes][markdown]")
{
    CHECK(IsMarkdownName("a.md"));
    CHECK(IsMarkdownName("README.MD"));
    CHECK(IsMarkdownName("notes.markdown"));
    CHECK_FALSE(IsMarkdownName("a.txt"));
    CHECK_FALSE(IsMarkdownName("md"));
    CHECK_FALSE(IsMarkdownName("a.md.txt"));
    CHECK_FALSE(IsMarkdownName(""));
}

TEST_CASE("notes markdown: headings", "[notes][markdown]")
{
    CHECK(Tokens("# Title") == Spans{{0, 7, MarkdownKind::Heading}});
    CHECK(Tokens("###### six") == Spans{{0, 10, MarkdownKind::Heading}});
    CHECK(Tokens("   ## indented") == Spans{{0, 14, MarkdownKind::Heading}});
    CHECK(Tokens("#").size() == 1);
    CHECK(Tokens("####### seven").empty());
    CHECK(Tokens("#hashtag").empty());
    CHECK(Tokens("").empty());
}

TEST_CASE("notes markdown: emphasis markers", "[notes][markdown]")
{
    CHECK(Tokens("a **bold** b") == Spans{{2, 4, MarkdownKind::Marker}, {8, 10, MarkdownKind::Marker}});
    CHECK(Tokens("*it*") == Spans{{0, 1, MarkdownKind::Marker}, {3, 4, MarkdownKind::Marker}});
    CHECK(Tokens("_it_") == Spans{{0, 1, MarkdownKind::Marker}, {3, 4, MarkdownKind::Marker}});
    CHECK(Tokens("***both***") ==
          Spans{{0, 3, MarkdownKind::Marker}, {7, 10, MarkdownKind::Marker}});
    CHECK(Tokens("an unclosed *star").empty());
    CHECK(Tokens("2 * 3 * 4").empty());
    CHECK(Tokens("snake_case_name").empty());
    CHECK(Tokens("\\*escaped\\*").empty());
}

TEST_CASE("notes markdown: inline code hides its contents from emphasis", "[notes][markdown]")
{
    CHECK(Tokens("use `a *b* c` now") == Spans{{4, 13, MarkdownKind::Code}});
    CHECK(Tokens("``a ` b``") == Spans{{0, 9, MarkdownKind::Code}});
    CHECK(Tokens("`open").empty());
}

TEST_CASE("notes markdown: bullets", "[notes][markdown]")
{
    CHECK(Tokens("- item") == Spans{{0, 1, MarkdownKind::Bullet}});
    CHECK(Tokens("  * item") == Spans{{2, 3, MarkdownKind::Bullet}});
    CHECK(Tokens("+ item") == Spans{{0, 1, MarkdownKind::Bullet}});
    CHECK(Tokens("12. item") == Spans{{0, 3, MarkdownKind::Bullet}});
    CHECK(Tokens("3) item") == Spans{{0, 2, MarkdownKind::Bullet}});
    CHECK(Tokens("- a **b**") ==
          Spans{{0, 1, MarkdownKind::Bullet},
                {4, 6, MarkdownKind::Marker},
                {7, 9, MarkdownKind::Marker}});
    CHECK(Tokens("-item").empty());
    CHECK(Tokens("---").empty());
    CHECK(Tokens("1.5 apples").empty());
}

TEST_CASE("notes markdown: links", "[notes][markdown]")
{
    CHECK(Tokens("see [the docs](http://x.y/z) now") == Spans{{4, 28, MarkdownKind::Link}});
    CHECK(Tokens("[no url]").empty());
    CHECK(Tokens("[a](b").empty());
}

TEST_CASE("notes markdown: block quotes", "[notes][markdown]")
{
    CHECK(Tokens("> quoted **text**") == Spans{{0, 17, MarkdownKind::Quote}});
    CHECK(Tokens(">tight") == Spans{{0, 6, MarkdownKind::Quote}});
}

TEST_CASE("notes markdown: fences", "[notes][markdown]")
{
    CHECK(IsMarkdownFence("```"));
    CHECK(IsMarkdownFence("```cpp"));
    CHECK(IsMarkdownFence("~~~"));
    CHECK(IsMarkdownFence("   ```"));
    CHECK_FALSE(IsMarkdownFence("    ```"));
    CHECK_FALSE(IsMarkdownFence("``"));
    CHECK_FALSE(IsMarkdownFence("text ```"));
    CHECK(Tokens("```cpp") == Spans{{0, 6, MarkdownKind::Code}});
    CHECK(Tokens("# not a heading", true) == Spans{{0, 15, MarkdownKind::Code}});
    CHECK(Tokens("", true).empty());
}

TEST_CASE("notes markdown: spans are sorted and inside the line", "[notes][markdown]")
{
    const std::string line = "- **a** `b` [c](d) *e* > f # g";
    const Spans spans = Tokens(line);
    size_t last = 0;
    for (const MarkdownSpan& span : spans)
    {
        CHECK(span.begin >= last);
        CHECK(span.end > span.begin);
        CHECK(span.end <= line.size());
        last = span.end;
    }
    CHECK(spans.size() >= 6);
}

TEST_CASE("notes markdown: the styler follows fences across lines", "[notes][markdown]")
{
    const std::string text = "# T\n```\n# code\n```\n# H\n";
    MarkdownStyler styler;
    const auto style = [&](size_t begin, size_t end)
    {
        std::vector<UI::TextArea::StyleSpan> spans;
        styler.Style(text, begin, end, spans);
        return spans;
    };
    CHECK(style(0, 3).at(0).tone == UI::Tone::Accent);
    CHECK(style(4, 7).at(0).tone == UI::Tone::Ok);
    const auto inside = style(8, 14);
    REQUIRE(inside.size() == 1);
    CHECK(inside[0].tone == UI::Tone::Ok);
    CHECK(inside[0].begin == 8);
    CHECK(inside[0].end == 14);
    CHECK(style(15, 18).at(0).tone == UI::Tone::Ok);
    CHECK(style(19, 22).at(0).tone == UI::Tone::Accent);
}

TEST_CASE("notes markdown: the styler clips to a wrapped line and sees the whole hard line",
          "[notes][markdown]")
{
    const std::string text = "aa `bb cc` dd";
    MarkdownStyler styler;
    std::vector<UI::TextArea::StyleSpan> spans;
    styler.Style(text, 6, 13, spans);
    REQUIRE(spans.size() == 1);
    CHECK(spans[0].begin == 6);
    CHECK(spans[0].end == 10);
    CHECK(spans[0].tone == UI::Tone::Ok);
}

TEST_CASE("notes markdown: the styler rescans after the text changes", "[notes][markdown]")
{
    std::string text = "a\n```\nb\n";
    MarkdownStyler styler;
    std::vector<UI::TextArea::StyleSpan> spans;
    styler.Style(text, 6, 7, spans);
    CHECK(spans.size() == 1);
    text = "a\nb\n";
    spans.clear();
    styler.Style(text, 2, 3, spans);
    CHECK(spans.empty());
}

TEST_CASE("notes markdown: a very long line is tokenized from the visual line", "[notes][markdown]")
{
    const std::string text = std::string(MarkdownStyler::MaxContext + 100, 'x') + " `c` end";
    MarkdownStyler styler;
    std::vector<UI::TextArea::StyleSpan> spans;
    const size_t begin = MarkdownStyler::MaxContext + 98;
    styler.Style(text, begin, text.size(), spans);
    REQUIRE(spans.size() == 1);
    CHECK(spans[0].tone == UI::Tone::Ok);
}
