#include "library.h"

namespace FeatherOS::DocsApp
{

Library::Library(Reader reader, std::string root)
    : m_reader(std::move(reader)), m_root(std::move(root))
{
}

bool Library::Open(std::string_view book)
{
    m_articles.clear();
    m_index = {};
    m_book.clear();
    if (!ValidId(book))
    {
        return false;
    }
    std::string bytes;
    if (!m_reader(m_root + "/" + std::string(book) + "/index.txt", &bytes))
    {
        return false;
    }
    m_index = ParseIndex(bytes);
    if (m_index.title.empty())
    {
        m_index.title = std::string(book);
    }
    m_book = std::string(book);
    return true;
}

const Index& Library::GetIndex() const
{
    return m_index;
}

const std::string& Library::Book() const
{
    return m_book;
}

const Article* Library::Get(std::string_view id)
{
    if (m_index.Find(id) == nullptr)
    {
        return nullptr;
    }
    const auto found = m_articles.find(id);
    if (found != m_articles.end())
    {
        return found->second.get();
    }
    std::string bytes;
    std::unique_ptr<Article> article;
    if (m_reader(m_root + "/" + m_book + "/" + std::string(id) + ".md", &bytes))
    {
        article = std::make_unique<Article>(ParseArticle(bytes));
        if (article->title.empty())
        {
            article->title = m_index.Find(id)->title;
        }
    }
    return m_articles.emplace(std::string(id), std::move(article)).first->second.get();
}

bool Library::Written(std::string_view id)
{
    return Get(id) != nullptr;
}

std::vector<std::string> Library::Search(std::string_view query)
{
    std::vector<std::string> found;
    for (const IndexGroup& group : m_index.groups)
    {
        for (const IndexTopic& topic : group.topics)
        {
            bool match = ContainsFolded(topic.title, query);
            if (!match)
            {
                const Article* article = Get(topic.id);
                match = article != nullptr && ArticleMatches(*article, query);
            }
            if (match)
            {
                found.push_back(topic.id);
            }
        }
    }
    return found;
}

} // namespace FeatherOS::DocsApp
