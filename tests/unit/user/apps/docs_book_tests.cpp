#include <catch2/catch_test_macros.hpp>

#include "user/apps/docs/book.h"

#include <random>
#include <string>

using namespace FeatherOS::DocsApp;

TEST_CASE("docs index: title, groups, topics and tags", "[docs]")
{
    const Index index = ParseIndex("title: SDK\n# Start\nfirst | First topic | new\nsecond | Second\n"
                                   "# More\nthird | Third | soon\nfourth | Fourth | odd\n");
    REQUIRE(index.title == "SDK");
    REQUIRE(index.groups.size() == 2);
    REQUIRE(index.groups[0].title == "Start");
    REQUIRE(index.groups[0].topics.size() == 2);
    REQUIRE(index.groups[0].topics[0].tag == "new");
    REQUIRE(index.groups[0].topics[1].tag.empty());
    REQUIRE(index.groups[1].topics[0].tag == "soon");
    REQUIRE(index.groups[1].topics[1].tag.empty());
    REQUIRE(index.TopicCount() == 4);
    REQUIRE(index.Find("third")->title == "Third");
    REQUIRE(index.Find("nope") == nullptr);
    REQUIRE(index.First()->id == "first");
}

TEST_CASE("docs index: malformed lines are skipped", "[docs]")
{
    const Index index = ParseIndex("orphan | Before any group\n# G\nBad Id | Title\nok | \nok2 | T\n"
                                   "ok2 | Duplicate\nno bar\n../x | Escape\n\r\n  # H  \r\nz | Z\r\n");
    REQUIRE(index.title.empty());
    REQUIRE(index.groups.size() == 2);
    REQUIRE(index.groups[0].topics.size() == 1);
    REQUIRE(index.groups[0].topics[0].id == "ok2");
    REQUIRE(index.groups[1].title == "H");
    REQUIRE(index.groups[1].topics[0].id == "z");
}

TEST_CASE("docs index: caps", "[docs]")
{
    std::string text = "# G\n";
    for (int topic = 0; topic < 3000; ++topic)
    {
        text += "t" + std::to_string(topic) + " | Topic\n";
    }
    REQUIRE(ParseIndex(text).TopicCount() <= MaxTopics);
    text.assign(MaxIndexBytes * 3, '#');
    REQUIRE(ParseIndex(text).groups.size() <= MaxGroups);
}

TEST_CASE("docs ids", "[docs]")
{
    REQUIRE(ValidId("first-console_2"));
    REQUIRE_FALSE(ValidId(""));
    REQUIRE_FALSE(ValidId("A"));
    REQUIRE_FALSE(ValidId("a/b"));
    REQUIRE_FALSE(ValidId(".."));
    REQUIRE_FALSE(ValidId(std::string(65, 'a')));
}

TEST_CASE("docs inline: bold, italic, code and links", "[docs]")
{
    const std::vector<Span> spans =
        ParseInline("a **b** *c* `d e` [t](topic:x) [u](https://example.org/p) z");
    REQUIRE(spans.size() == 11);
    REQUIRE(spans[0].text == "a ");
    REQUIRE(spans[1].kind == SpanKind::Bold);
    REQUIRE(spans[1].text == "b");
    REQUIRE(spans[3].kind == SpanKind::Italic);
    REQUIRE(spans[5].kind == SpanKind::Code);
    REQUIRE(spans[5].text == "d e");
    REQUIRE(spans[7].kind == SpanKind::Link);
    REQUIRE(spans[7].target == "topic:x");
    REQUIRE(spans[9].target == "https://example.org/p");
    REQUIRE(PlainText(spans) == "a b c d e t u z");
}

TEST_CASE("docs inline: unmatched markers and bad links stay text", "[docs]")
{
    REQUIRE(PlainText(ParseInline("**open `tick *star [x](bad:y) [z](topic:A/B)")) ==
            "**open `tick *star [x](bad:y) [z](topic:A/B)");
    REQUIRE(ParseInline("**open").size() == 1);
    REQUIRE(ParseInline("[x](bad:y)")[0].kind == SpanKind::Text);
    REQUIRE(ParseInline("a * b * c")[0].kind == SpanKind::Text);
    REQUIRE(ParseInline("\\*not\\*")[0].text == "*not*");
    REQUIRE(ParseInline("").empty());
}

TEST_CASE("docs article: front matter", "[docs]")
{
    const Article article =
        ParseArticle("title: T\nlede: A lede.\nchips: a, b ,, c\nunknown: x\n\n## H\n");
    REQUIRE(article.title == "T");
    REQUIRE(article.lede == "A lede.");
    REQUIRE(article.chips == std::vector<std::string>{"a", "b", "c"});
    REQUIRE(article.blocks.size() == 1);
    REQUIRE(ParseArticle("no front matter\n").title.empty());
    REQUIRE(ParseArticle("no front matter\n").blocks.size() == 1);
}

TEST_CASE("docs article: every block kind", "[docs]")
{
    const Article article = ParseArticle(
        "title: T\n\n## Two\n### Three\nA paragraph\nover two lines.\n\n"
        "- one\n- two\n  continued\n\n1. first\n2. second\n\n"
        "```swift file=a/b.swift\nlet x = 1\n\nprint(x)\n```\n"
        "```cpp\nint x;\n```\n```shell\nls\n```\n```other\nraw\n```\n"
        "> **Note** a note\n> second line\n\n> **Warning** careful\n\n> plain quote\n\n"
        "{{sample hello-cpp}}\n{{sample Bad Name}}\n{{other}}\nend\n");
    REQUIRE(article.blocks.size() == 14);
    const std::vector<Block>& blocks = article.blocks;
    REQUIRE(blocks[0].kind == BlockKind::Heading2);
    REQUIRE(PlainText(blocks[0].spans) == "Two");
    REQUIRE(blocks[1].kind == BlockKind::Heading3);
    REQUIRE(PlainText(blocks[2].spans) == "A paragraph over two lines.");
    REQUIRE(blocks[3].kind == BlockKind::Bullets);
    REQUIRE(blocks[3].items.size() == 2);
    REQUIRE(PlainText(blocks[3].items[1]) == "two continued");
    REQUIRE(blocks[4].kind == BlockKind::Numbers);
    REQUIRE(blocks[4].items.size() == 2);
    REQUIRE(blocks[5].kind == BlockKind::Code);
    REQUIRE(blocks[5].language == "swift");
    REQUIRE(blocks[5].file == "a/b.swift");
    REQUIRE(blocks[5].code == "let x = 1\n\nprint(x)\n");
    REQUIRE(blocks[6].language == "cpp");
    REQUIRE(blocks[7].language == "shell");
    REQUIRE(blocks[8].language == "text");
    REQUIRE(blocks[9].kind == BlockKind::Note);
    REQUIRE(PlainText(blocks[9].spans) == "a note second line");
    REQUIRE(blocks[10].kind == BlockKind::Warning);
    REQUIRE(blocks[11].kind == BlockKind::Paragraph);
    REQUIRE(PlainText(blocks[11].spans) == "plain quote");
    REQUIRE(blocks[12].kind == BlockKind::Sample);
    REQUIRE(blocks[12].sample == "hello-cpp");
    REQUIRE(PlainText(blocks[13].spans) == "end");
}

TEST_CASE("docs article: unterminated fence, CRLF and tabs", "[docs]")
{
    const Article open = ParseArticle("```swift\nlet a = 1\n");
    REQUIRE(open.blocks.size() == 1);
    REQUIRE(open.blocks[0].code == "let a = 1\n");
    const Article crlf = ParseArticle("title: T\r\nlede: L\r\n\r\n## H\r\ntext\r\n");
    REQUIRE(crlf.title == "T");
    REQUIRE(crlf.lede == "L");
    REQUIRE(crlf.blocks.size() == 2);
    REQUIRE(PlainText(crlf.blocks[1].spans) == "text");
}

TEST_CASE("docs article: huge input is capped", "[docs]")
{
    std::string big = "```text\n";
    big.append(MaxCodeBytes * 2, 'x');
    big += "\n```\n";
    Article article = ParseArticle(big);
    REQUIRE(article.blocks[0].code.size() <= MaxCodeBytes);
    REQUIRE(article.truncated);

    std::string many;
    for (size_t block = 0; block < MaxBlocks + 100; ++block)
    {
        many += "para\n\n";
    }
    article = ParseArticle(many);
    REQUIRE(article.blocks.size() == MaxBlocks);
    REQUIRE(article.truncated);

    std::string items;
    for (size_t item = 0; item < MaxListItems + 50; ++item)
    {
        items += "- item\n";
    }
    article = ParseArticle(items);
    REQUIRE(article.blocks[0].items.size() == MaxListItems);

    article = ParseArticle(std::string(MaxArticleBytes + 10, 'a'));
    REQUIRE(article.truncated);
}

TEST_CASE("docs article: garbage never crashes", "[docs]")
{
    std::mt19937 random(7);
    const std::string alphabet = "`*[]()#>-{}\n\r 1.:|abc\\\"=";
    for (int round = 0; round < 300; ++round)
    {
        std::string text;
        const size_t length = random() % 400;
        for (size_t at = 0; at < length; ++at)
        {
            text += random() % 5 == 0 ? static_cast<char>(random() % 256)
                                      : alphabet[random() % alphabet.size()];
        }
        const Article article = ParseArticle(text);
        for (size_t block = 0; block < article.blocks.size(); ++block)
        {
            CodeVisible(article.blocks, block, Language::Swift);
        }
        ParseIndex(text);
        ParseInline(text);
        ParseSettings(text);
    }
    REQUIRE(ParseArticle(std::string(1000, '\0')).blocks.size() <= 1);
}

TEST_CASE("docs code visibility follows the language", "[docs]")
{
    const Article article = ParseArticle("```swift\na\n```\n```cpp\nb\n```\ntext\n"
                                         "```shell\nc\n```\n```swift\nonly swift\n```\n");
    const std::vector<Block>& blocks = article.blocks;
    REQUIRE(blocks.size() == 5);
    REQUIRE(CodeVisible(blocks, 0, Language::Swift));
    REQUIRE_FALSE(CodeVisible(blocks, 1, Language::Swift));
    REQUIRE_FALSE(CodeVisible(blocks, 0, Language::Cpp));
    REQUIRE(CodeVisible(blocks, 1, Language::Cpp));
    REQUIRE(CodeVisible(blocks, 2, Language::Cpp));
    REQUIRE(CodeVisible(blocks, 3, Language::Cpp));
    REQUIRE(CodeVisible(blocks, 3, Language::Swift));
    REQUIRE(CodeVisible(blocks, 4, Language::Cpp));
    REQUIRE(CodeVisible(blocks, 4, Language::Swift));
    REQUIRE(CodeVisible(blocks, 99, Language::Swift));
}

TEST_CASE("docs search matches titles, headings and text but not code", "[docs]")
{
    const Article article = ParseArticle("title: Windows\nlede: About frames\n\n## Painting\n"
                                         "Draw with **Canvas**.\n\n- a list ITEM\n\n"
                                         "```cpp\nsecretcode();\n```\n");
    REQUIRE(ArticleMatches(article, "windows"));
    REQUIRE(ArticleMatches(article, "frame"));
    REQUIRE(ArticleMatches(article, "PAINT"));
    REQUIRE(ArticleMatches(article, "canvas"));
    REQUIRE(ArticleMatches(article, "item"));
    REQUIRE_FALSE(ArticleMatches(article, "secretcode"));
    REQUIRE_FALSE(ArticleMatches(article, "absent"));
    REQUIRE(ContainsFolded("abc", ""));
    REQUIRE_FALSE(ContainsFolded("ab", "abc"));
}

TEST_CASE("docs settings round trip and reject junk", "[docs]")
{
    Settings settings;
    settings.language = Language::Cpp;
    settings.topic = "window";
    const Settings back = ParseSettings(FormatSettings(settings));
    REQUIRE(back.language == Language::Cpp);
    REQUIRE(back.topic == "window");
    REQUIRE(ParseSettings("language=cobol\ntopic=../x\n").language == Language::Swift);
    REQUIRE(ParseSettings("language=cobol\ntopic=../x\n").topic.empty());
    REQUIRE(ParseSettings("").language == Language::Swift);
}

TEST_CASE("docs side width is clamped and saved", "[docs]")
{
    REQUIRE(ClampSideWidth(10, 1000) == MinimumSideWidth);
    REQUIRE(ClampSideWidth(300, 1000) == 300);
    REQUIRE(ClampSideWidth(900, 1000) == 1000 - MinimumArticleWidth);
    REQUIRE(ClampSideWidth(900, 200) == MinimumSideWidth);
    Settings settings;
    REQUIRE(FormatSettings(settings).find("side") == std::string::npos);
    settings.side_width = 321;
    REQUIRE(ParseSettings(FormatSettings(settings)).side_width == 321);
    REQUIRE(ParseSettings("side=50\n").side_width == 0);
    REQUIRE(ParseSettings("side=9999999999999999999\n").side_width == 0);
    REQUIRE(ParseSettings("side=abc\n").side_width == 0);
}
