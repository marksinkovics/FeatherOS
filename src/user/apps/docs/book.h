#ifndef FEATHEROS_USER_APPS_DOCS_BOOK_H
#define FEATHEROS_USER_APPS_DOCS_BOOK_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::DocsApp
{

constexpr size_t MaxIndexBytes = size_t{64} * 1024;
constexpr size_t MaxTopics = 1000;
constexpr size_t MaxGroups = 200;
constexpr size_t MaxArticleBytes = size_t{512} * 1024;
constexpr size_t MaxBlocks = 4000;
constexpr size_t MaxListItems = 500;
constexpr size_t MaxCodeBytes = size_t{64} * 1024;
constexpr size_t MaxTitleBytes = 200;
constexpr size_t MaxChips = 12;

enum class Language : unsigned char
{
    Swift,
    Cpp,
};

struct IndexTopic
{
    std::string id;
    std::string title;
    // "new", "soon" or empty.
    std::string tag;
};

struct IndexGroup
{
    std::string title;
    std::vector<IndexTopic> topics;
};

struct Index
{
    std::string title;
    std::vector<IndexGroup> groups;

    size_t TopicCount() const;
    const IndexTopic* Find(std::string_view id) const;
    const IndexTopic* First() const;
};

// Ids are file names: lower-case letters, digits, '-' and '_', at most 64.
bool ValidId(std::string_view id);

// Lines that do not parse are skipped; limits cut the rest.
Index ParseIndex(std::string_view text);

enum class SpanKind : unsigned char
{
    Text,
    Bold,
    Italic,
    Code,
    Link,
};

struct Span
{
    SpanKind kind = SpanKind::Text;
    std::string text;
    // For a link: "topic:<id>" or "https://...".
    std::string target;
};

enum class BlockKind : unsigned char
{
    Heading2,
    Heading3,
    Paragraph,
    Bullets,
    Numbers,
    Code,
    Note,
    Warning,
    Sample,
};

struct Block
{
    BlockKind kind = BlockKind::Paragraph;
    std::vector<Span> spans;
    std::vector<std::vector<Span>> items;
    // Code: "swift", "cpp", "shell", "text".
    std::string language;
    std::string file;
    std::string code;
    // Sample: the project's folder name.
    std::string sample;
};

struct Article
{
    std::string title;
    std::string lede;
    std::vector<std::string> chips;
    std::vector<Block> blocks;
    bool truncated = false;
};

Article ParseArticle(std::string_view text);
std::vector<Span> ParseInline(std::string_view text);
std::string PlainText(const std::vector<Span>& spans);

// A swift or cpp block is shown when it is in the chosen language, or when no block of the chosen
// language sits in its run of consecutive swift and cpp blocks; every other block always.
bool CodeVisible(const std::vector<Block>& blocks, size_t index, Language language);

// ASCII case-insensitive substring search over the title, lede, headings, paragraphs, list items
// and callouts; code is not searched.
bool ArticleMatches(const Article& article, std::string_view query);
bool ContainsFolded(std::string_view text, std::string_view needle);

const char* LanguageName(Language language);
bool ParseLanguage(std::string_view name, Language* language);

struct Settings
{
    Language language = Language::Swift;
    std::string topic;
    int32_t side_width = 0;
};

constexpr int32_t DefaultSideWidth = 248;
constexpr int32_t MinimumSideWidth = 140;
constexpr int32_t MinimumArticleWidth = 320;

// `room` is the width the tree and the article share, in design pixels; the article keeps its
// minimum unless that would push the tree under its own.
int32_t ClampSideWidth(int32_t wanted, int32_t room);

Settings ParseSettings(std::string_view text);
std::string FormatSettings(const Settings& settings);

} // namespace FeatherOS::DocsApp

#endif
