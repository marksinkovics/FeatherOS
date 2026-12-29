#include "book.h"

#include <algorithm>

namespace FeatherOS::DocsApp
{

namespace
{

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
    {
        text.remove_suffix(1);
    }
    return text;
}

std::string Limited(std::string_view text, size_t limit)
{
    return std::string(text.substr(0, limit));
}

std::vector<std::string_view> Lines(std::string_view text)
{
    std::vector<std::string_view> lines;
    size_t begin = 0;
    while (begin <= text.size())
    {
        size_t end = text.find('\n', begin);
        if (end == std::string_view::npos)
        {
            end = text.size();
        }
        std::string_view line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        begin = end + 1;
    }
    if (lines.size() > 1 && lines.back().empty())
    {
        lines.pop_back();
    }
    return lines;
}

bool StartsWith(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}

char Fold(char letter)
{
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
}

bool Punctuation(char letter)
{
    return (letter >= '!' && letter <= '/') || (letter >= ':' && letter <= '@') ||
           (letter >= '[' && letter <= '`') || (letter >= '{' && letter <= '~');
}

void Append(std::vector<Span>* spans, SpanKind kind, std::string text, std::string target = {})
{
    if (text.empty() && kind != SpanKind::Link)
    {
        return;
    }
    if (kind == SpanKind::Text && !spans->empty() && spans->back().kind == SpanKind::Text)
    {
        spans->back().text += text;
        return;
    }
    spans->push_back({kind, std::move(text), std::move(target)});
}

bool ValidTarget(std::string_view target)
{
    if (StartsWith(target, "topic:"))
    {
        return ValidId(target.substr(6));
    }
    return StartsWith(target, "https://") && target.size() > 8 && target.size() <= 512;
}

bool OrderedItem(std::string_view line, std::string_view* rest)
{
    size_t digits = 0;
    while (digits < line.size() && line[digits] >= '0' && line[digits] <= '9')
    {
        ++digits;
    }
    if (digits == 0 || digits > 4 || digits + 1 >= line.size() || line[digits] != '.' ||
        line[digits + 1] != ' ')
    {
        return false;
    }
    *rest = Trim(line.substr(digits + 2));
    return true;
}

bool BulletItem(std::string_view line, std::string_view* rest)
{
    if (line.size() >= 2 && (line[0] == '-' || line[0] == '*') && line[1] == ' ')
    {
        *rest = Trim(line.substr(2));
        return true;
    }
    return false;
}

bool StartsBlock(std::string_view line)
{
    std::string_view rest;
    return StartsWith(line, "```") || StartsWith(line, "#") || StartsWith(line, ">") ||
           StartsWith(line, "{{") || BulletItem(line, &rest) || OrderedItem(line, &rest);
}

void ParseFence(std::string_view info, Block* block)
{
    info = Trim(info);
    size_t begin = 0;
    bool first = true;
    while (begin < info.size())
    {
        size_t end = info.find(' ', begin);
        if (end == std::string_view::npos)
        {
            end = info.size();
        }
        const std::string_view word = info.substr(begin, end - begin);
        if (!word.empty())
        {
            if (first)
            {
                block->language = Limited(word, 16);
                first = false;
            }
            else if (StartsWith(word, "file="))
            {
                block->file = Limited(word.substr(5), 120);
            }
        }
        begin = end + 1;
    }
    if (block->language != "swift" && block->language != "cpp" && block->language != "shell")
    {
        block->language = "text";
    }
}

std::string JoinWords(const std::vector<std::string_view>& lines)
{
    std::string joined;
    for (const std::string_view line : lines)
    {
        if (!joined.empty())
        {
            joined += ' ';
        }
        joined += Trim(line);
    }
    return joined;
}

} // namespace

size_t Index::TopicCount() const
{
    size_t count = 0;
    for (const IndexGroup& group : groups)
    {
        count += group.topics.size();
    }
    return count;
}

const IndexTopic* Index::Find(std::string_view id) const
{
    for (const IndexGroup& group : groups)
    {
        for (const IndexTopic& topic : group.topics)
        {
            if (topic.id == id)
            {
                return &topic;
            }
        }
    }
    return nullptr;
}

const IndexTopic* Index::First() const
{
    for (const IndexGroup& group : groups)
    {
        if (!group.topics.empty())
        {
            return &group.topics.front();
        }
    }
    return nullptr;
}

bool ValidId(std::string_view id)
{
    if (id.empty() || id.size() > 64)
    {
        return false;
    }
    return std::all_of(id.begin(), id.end(),
                       [](char letter)
                       {
                           return (letter >= 'a' && letter <= 'z') ||
                                  (letter >= '0' && letter <= '9') || letter == '-' ||
                                  letter == '_';
                       });
}

Index ParseIndex(std::string_view text)
{
    Index index;
    text = text.substr(0, MaxIndexBytes);
    size_t topics = 0;
    bool first = true;
    for (const std::string_view raw : Lines(text))
    {
        const std::string_view line = Trim(raw);
        if (line.empty())
        {
            continue;
        }
        if (first)
        {
            first = false;
            if (StartsWith(line, "title:"))
            {
                index.title = Limited(Trim(line.substr(6)), MaxTitleBytes);
                continue;
            }
        }
        if (line[0] == '#')
        {
            if (index.groups.size() < MaxGroups)
            {
                index.groups.push_back({Limited(Trim(line.substr(1)), MaxTitleBytes), {}});
            }
            continue;
        }
        if (index.groups.empty() || topics >= MaxTopics)
        {
            continue;
        }
        const size_t first_bar = line.find('|');
        if (first_bar == std::string_view::npos)
        {
            continue;
        }
        const size_t second_bar = line.find('|', first_bar + 1);
        const std::string_view id = Trim(line.substr(0, first_bar));
        const std::string_view title = Trim(line.substr(
            first_bar + 1, second_bar == std::string_view::npos ? std::string_view::npos
                                                                : second_bar - first_bar - 1));
        std::string_view tag;
        if (second_bar != std::string_view::npos)
        {
            tag = Trim(line.substr(second_bar + 1));
        }
        if (!ValidId(id) || title.empty() || index.Find(id) != nullptr)
        {
            continue;
        }
        IndexTopic topic{std::string(id), Limited(title, MaxTitleBytes), {}};
        if (tag == "new" || tag == "soon")
        {
            topic.tag = std::string(tag);
        }
        index.groups.back().topics.push_back(std::move(topic));
        ++topics;
    }
    return index;
}

std::vector<Span> ParseInline(std::string_view text)
{
    std::vector<Span> spans;
    std::string plain;
    auto flush = [&]
    {
        Append(&spans, SpanKind::Text, std::move(plain));
        plain.clear();
    };
    size_t at = 0;
    while (at < text.size())
    {
        const char letter = text[at];
        if (letter == '\\' && at + 1 < text.size() && Punctuation(text[at + 1]))
        {
            plain += text[at + 1];
            at += 2;
            continue;
        }
        if (letter == '`')
        {
            const size_t end = text.find('`', at + 1);
            if (end != std::string_view::npos && end > at + 1)
            {
                flush();
                Append(&spans, SpanKind::Code, std::string(text.substr(at + 1, end - at - 1)));
                at = end + 1;
                continue;
            }
        }
        else if (letter == '*' && at + 1 < text.size() && text[at + 1] == '*')
        {
            const size_t end = text.find("**", at + 2);
            if (end != std::string_view::npos && end > at + 2)
            {
                flush();
                Append(&spans, SpanKind::Bold, std::string(text.substr(at + 2, end - at - 2)));
                at = end + 2;
                continue;
            }
        }
        else if (letter == '*' && at + 1 < text.size() && text[at + 1] != ' ')
        {
            const size_t end = text.find('*', at + 1);
            if (end != std::string_view::npos && end > at + 1 && text[end - 1] != ' ')
            {
                flush();
                Append(&spans, SpanKind::Italic, std::string(text.substr(at + 1, end - at - 1)));
                at = end + 1;
                continue;
            }
        }
        else if (letter == '[')
        {
            const size_t close = text.find(']', at + 1);
            if (close != std::string_view::npos && close + 1 < text.size() &&
                text[close + 1] == '(')
            {
                const size_t end = text.find(')', close + 2);
                if (end != std::string_view::npos)
                {
                    const std::string_view target = text.substr(close + 2, end - close - 2);
                    if (ValidTarget(target))
                    {
                        flush();
                        Append(&spans, SpanKind::Link,
                               std::string(text.substr(at + 1, close - at - 1)),
                               std::string(target));
                        at = end + 1;
                        continue;
                    }
                }
            }
        }
        plain += letter;
        ++at;
    }
    flush();
    return spans;
}

std::string PlainText(const std::vector<Span>& spans)
{
    std::string text;
    for (const Span& span : spans)
    {
        text += span.text;
    }
    return text;
}

Article ParseArticle(std::string_view text)
{
    Article article;
    if (text.size() > MaxArticleBytes)
    {
        text = text.substr(0, MaxArticleBytes);
        article.truncated = true;
    }
    const std::vector<std::string_view> lines = Lines(text);
    size_t at = 0;
    const auto key_of = [](std::string_view line, std::string_view* value)
    {
        for (const std::string_view key : {"title", "lede", "chips"})
        {
            if (StartsWith(line, key) && line.size() > key.size() && line[key.size()] == ':')
            {
                *value = Trim(line.substr(key.size() + 1));
                return key;
            }
        }
        return std::string_view{};
    };
    std::string_view value;
    if (!lines.empty() && !key_of(lines[0], &value).empty())
    {
        for (; at < lines.size() && !Trim(lines[at]).empty(); ++at)
        {
            const std::string_view key = key_of(lines[at], &value);
            if (key == "title")
            {
                article.title = Limited(value, MaxTitleBytes);
            }
            else if (key == "lede")
            {
                article.lede = Limited(value, 1000);
            }
            else if (key == "chips")
            {
                size_t begin = 0;
                while (begin <= value.size() && article.chips.size() < MaxChips)
                {
                    size_t end = value.find(',', begin);
                    if (end == std::string_view::npos)
                    {
                        end = value.size();
                    }
                    const std::string_view chip = Trim(value.substr(begin, end - begin));
                    if (!chip.empty())
                    {
                        article.chips.push_back(Limited(chip, 40));
                    }
                    begin = end + 1;
                }
            }
        }
    }
    while (at < lines.size())
    {
        if (article.blocks.size() >= MaxBlocks)
        {
            article.truncated = true;
            break;
        }
        const std::string_view line = lines[at];
        const std::string_view trimmed = Trim(line);
        if (trimmed.empty())
        {
            ++at;
            continue;
        }
        Block block;
        std::string_view rest;
        if (StartsWith(trimmed, "```"))
        {
            block.kind = BlockKind::Code;
            ParseFence(trimmed.substr(3), &block);
            ++at;
            while (at < lines.size() && !StartsWith(Trim(lines[at]), "```"))
            {
                if (block.code.size() + lines[at].size() + 1 > MaxCodeBytes)
                {
                    article.truncated = true;
                }
                else
                {
                    block.code.append(lines[at]);
                    block.code += '\n';
                }
                ++at;
            }
            if (at < lines.size())
            {
                ++at;
            }
        }
        else if (StartsWith(trimmed, "#"))
        {
            size_t level = 0;
            while (level < trimmed.size() && trimmed[level] == '#')
            {
                ++level;
            }
            block.kind = level >= 3 ? BlockKind::Heading3 : BlockKind::Heading2;
            block.spans = ParseInline(Limited(Trim(trimmed.substr(level)), MaxTitleBytes));
            ++at;
        }
        else if (StartsWith(trimmed, "{{") && trimmed.size() >= 4 &&
                 trimmed.substr(trimmed.size() - 2) == "}}")
        {
            std::string_view inner = Trim(trimmed.substr(2, trimmed.size() - 4));
            ++at;
            if (!StartsWith(inner, "sample "))
            {
                continue;
            }
            inner = Trim(inner.substr(7));
            if (!ValidId(inner))
            {
                continue;
            }
            block.kind = BlockKind::Sample;
            block.sample = std::string(inner);
        }
        else if (StartsWith(trimmed, ">"))
        {
            std::vector<std::string_view> quoted;
            for (; at < lines.size() && StartsWith(Trim(lines[at]), ">"); ++at)
            {
                std::string_view part = Trim(lines[at]).substr(1);
                quoted.push_back(Trim(part));
            }
            std::string body = JoinWords(quoted);
            block.kind = BlockKind::Paragraph;
            for (const auto& [marker, kind] :
                 {std::pair<std::string_view, BlockKind>{"**Note**", BlockKind::Note},
                  std::pair<std::string_view, BlockKind>{"**Warning**", BlockKind::Warning}})
            {
                if (StartsWith(body, marker))
                {
                    block.kind = kind;
                    body = std::string(Trim(std::string_view(body).substr(marker.size())));
                    break;
                }
            }
            block.spans = ParseInline(body);
        }
        else if (BulletItem(trimmed, &rest) || OrderedItem(trimmed, &rest))
        {
            const bool ordered = !BulletItem(trimmed, &rest);
            block.kind = ordered ? BlockKind::Numbers : BlockKind::Bullets;
            std::vector<std::string> raw;
            while (at < lines.size())
            {
                const std::string_view current = Trim(lines[at]);
                std::string_view item;
                const bool starts =
                    ordered ? OrderedItem(current, &item) : BulletItem(current, &item);
                if (starts)
                {
                    if (raw.size() >= MaxListItems)
                    {
                        article.truncated = true;
                    }
                    else
                    {
                        raw.emplace_back(item);
                    }
                    ++at;
                }
                else if (!current.empty() && !StartsBlock(current) && !raw.empty() &&
                         lines[at][0] == ' ')
                {
                    raw.back() += ' ';
                    raw.back() += current;
                    ++at;
                }
                else
                {
                    break;
                }
            }
            for (const std::string& item : raw)
            {
                block.items.push_back(ParseInline(item));
            }
        }
        else
        {
            std::vector<std::string_view> paragraph;
            while (at < lines.size() && !Trim(lines[at]).empty() &&
                   (paragraph.empty() || !StartsBlock(Trim(lines[at]))))
            {
                paragraph.push_back(lines[at]);
                ++at;
            }
            block.kind = BlockKind::Paragraph;
            block.spans = ParseInline(JoinWords(paragraph));
        }
        article.blocks.push_back(std::move(block));
    }
    return article;
}

bool CodeVisible(const std::vector<Block>& blocks, size_t index, Language language)
{
    if (index >= blocks.size() || blocks[index].kind != BlockKind::Code)
    {
        return true;
    }
    const auto chosen = [language](const Block& block)
    { return block.language == (language == Language::Swift ? "swift" : "cpp"); };
    const auto in_run = [](const Block& block)
    {
        return block.kind == BlockKind::Code &&
               (block.language == "swift" || block.language == "cpp");
    };
    if (!in_run(blocks[index]))
    {
        return true;
    }
    size_t first = index;
    while (first > 0 && in_run(blocks[first - 1]))
    {
        --first;
    }
    size_t last = index;
    while (last + 1 < blocks.size() && in_run(blocks[last + 1]))
    {
        ++last;
    }
    for (size_t at = first; at <= last; ++at)
    {
        if (chosen(blocks[at]))
        {
            return chosen(blocks[index]);
        }
    }
    return true;
}

bool ContainsFolded(std::string_view text, std::string_view needle)
{
    if (needle.empty())
    {
        return true;
    }
    if (needle.size() > text.size())
    {
        return false;
    }
    for (size_t at = 0; at + needle.size() <= text.size(); ++at)
    {
        size_t offset = 0;
        while (offset < needle.size() && Fold(text[at + offset]) == Fold(needle[offset]))
        {
            ++offset;
        }
        if (offset == needle.size())
        {
            return true;
        }
    }
    return false;
}

bool ArticleMatches(const Article& article, std::string_view query)
{
    if (ContainsFolded(article.title, query) || ContainsFolded(article.lede, query))
    {
        return true;
    }
    for (const Block& block : article.blocks)
    {
        if (block.kind == BlockKind::Code || block.kind == BlockKind::Sample)
        {
            continue;
        }
        if (ContainsFolded(PlainText(block.spans), query))
        {
            return true;
        }
        for (const std::vector<Span>& item : block.items)
        {
            if (ContainsFolded(PlainText(item), query))
            {
                return true;
            }
        }
    }
    return false;
}

const char* LanguageName(Language language)
{
    return language == Language::Cpp ? "cpp" : "swift";
}

bool ParseLanguage(std::string_view name, Language* language)
{
    if (name == "swift")
    {
        *language = Language::Swift;
        return true;
    }
    if (name == "cpp" || name == "c++")
    {
        *language = Language::Cpp;
        return true;
    }
    return false;
}

Settings ParseSettings(std::string_view text)
{
    Settings settings;
    for (const std::string_view raw : Lines(text.substr(0, 4096)))
    {
        const std::string_view line = Trim(raw);
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos)
        {
            continue;
        }
        const std::string_view key = Trim(line.substr(0, equals));
        const std::string_view value = Trim(line.substr(equals + 1));
        if (key == "language")
        {
            ParseLanguage(value, &settings.language);
        }
        else if (key == "topic" && ValidId(value))
        {
            settings.topic = std::string(value);
        }
        else if (key == "side")
        {
            int64_t width = 0;
            for (const char c : value)
            {
                if (c < '0' || c > '9' || width > 100000)
                {
                    width = 0;
                    break;
                }
                width = width * 10 + (c - '0');
            }
            settings.side_width =
                width >= MinimumSideWidth && width <= 4000 ? static_cast<int32_t>(width) : 0;
        }
    }
    return settings;
}

std::string FormatSettings(const Settings& settings)
{
    std::string text = std::string("language=") + LanguageName(settings.language) + "\n";
    if (ValidId(settings.topic))
    {
        text += "topic=" + settings.topic + "\n";
    }
    if (settings.side_width != 0)
    {
        text += "side=" + std::to_string(settings.side_width) + "\n";
    }
    return text;
}

int32_t ClampSideWidth(int32_t wanted, int32_t room)
{
    const int32_t most = std::max(MinimumSideWidth, room - MinimumArticleWidth);
    return std::clamp(wanted, MinimumSideWidth, most);
}

} // namespace FeatherOS::DocsApp
