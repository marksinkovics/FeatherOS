#ifndef FEATHEROS_USER_TOOLS_FIND_EXPR_H
#define FEATHEROS_USER_TOOLS_FIND_EXPR_H

#include <stddef.h>
#include <stdint.h>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

struct FindFile
{
    std::string path;
    std::string name;
    // 'f', 'd', 'l' or 'o'.
    char type = 'f';
    int64_t mtime = 0;
    int64_t size = 0;
    int depth = 0;
};

struct FindContext
{
    int64_t now = 0;
    // mtime of the file named by -newer, looked up by the caller.
    int64_t (*newer_than)(const std::string& path, void* data) = nullptr;
    // Runs a -exec command; returns its success.
    bool (*run)(const std::vector<std::string>& words, bool batch, const FindFile& file,
                void* data) = nullptr;
    void* data = nullptr;
    bool pruned = false;
    bool printed_any = false;
    void (*print)(const FindFile& file, bool nul, void* data) = nullptr;
};

class FindExpr
{
public:
    FindExpr();
    ~FindExpr();
    FindExpr(const FindExpr&) = delete;
    FindExpr& operator=(const FindExpr&) = delete;

    // Parses the words after the paths. Options (-maxdepth, -mindepth, -depth) are removed
    // from the expression and stored.
    bool Parse(const std::vector<std::string>& words, std::string* error);
    bool Evaluate(const FindFile& file, FindContext* context) const;

    int MaxDepth() const;
    int MinDepth() const;
    bool DepthFirst() const;

private:
    struct Node;
    std::unique_ptr<Node> root_;
    int max_depth_ = -1;
    int min_depth_ = 0;
    bool depth_first_ = false;
    friend struct FindParser;
};

} // namespace FeatherOS::User::Tools

#endif
