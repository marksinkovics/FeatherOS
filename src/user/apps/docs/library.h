#ifndef FEATHEROS_USER_APPS_DOCS_LIBRARY_H
#define FEATHEROS_USER_APPS_DOCS_LIBRARY_H

#include "book.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::DocsApp
{

constexpr char BookRoot[] = "/system/share/doc";

// Reads a whole file; false when it cannot be read.
using Reader = std::function<bool(const std::string& path, std::string* bytes)>;

// One book: its index and its articles, read on first use. A topic without a file has no article.
class Library
{
public:
    Library(Reader reader, std::string root);

    // False when the book has no readable index.
    bool Open(std::string_view book);
    const Index& GetIndex() const;
    const std::string& Book() const;

    // Null for a topic that is not in the index or has no file.
    const Article* Get(std::string_view id);
    bool Written(std::string_view id);

    // Ids of the topics whose title or article contains `query`, in index order; all for an empty
    // query.
    std::vector<std::string> Search(std::string_view query);

private:
    Reader m_reader;
    std::string m_root;
    std::string m_book;
    Index m_index;
    std::map<std::string, std::unique_ptr<Article>, std::less<>> m_articles;
};

} // namespace FeatherOS::DocsApp

#endif
