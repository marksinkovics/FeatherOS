#include "find_expr.h"

#include "../sh/words.h"

#include <ctype.h>
#include <stdlib.h>

namespace FeatherOS::User::Tools
{

namespace
{

enum class Kind
{
    True,
    Name,
    IName,
    Path,
    Type,
    Mtime,
    Newer,
    Size,
    Prune,
    Print,
    Print0,
    Exec,
    And,
    Or,
    Not,
};

std::string Lower(std::string text)
{
    for (char& c : text)
    {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

} // namespace

struct FindExpr::Node
{
    Kind kind = Kind::True;
    std::string text;
    char compare = '=';
    int64_t number = 0;
    int64_t unit = 1;
    bool batch = false;
    std::vector<std::string> words;
    std::unique_ptr<Node> left;
    std::unique_ptr<Node> right;
};

struct FindParser
{
    using Node = FindExpr::Node;
    FindExpr* owner;
    const std::vector<std::string>& words;
    size_t at = 0;
    std::string* error;
    bool failed = false;

    bool Fail(const std::string& message)
    {
        if (!failed)
        {
            *error = message;
        }
        failed = true;
        return false;
    }
    static std::unique_ptr<Node> Make(Kind kind)
    {
        auto node = std::make_unique<Node>();
        node->kind = kind;
        return node;
    }

    std::unique_ptr<Node> Or()
    {
        auto left = And();
        while (!failed && at < words.size() && (words[at] == "-o" || words[at] == "-or"))
        {
            ++at;
            auto node = Make(Kind::Or);
            node->left = std::move(left);
            node->right = And();
            left = std::move(node);
        }
        return left;
    }
    std::unique_ptr<Node> And()
    {
        auto left = Unary();
        while (!failed && at < words.size() && words[at] != ")" && words[at] != "-o" &&
               words[at] != "-or")
        {
            if (words[at] == "-a" || words[at] == "-and")
            {
                ++at;
            }
            auto node = Make(Kind::And);
            node->left = std::move(left);
            node->right = Unary();
            left = std::move(node);
        }
        return left;
    }
    std::unique_ptr<Node> Unary()
    {
        if (at >= words.size())
        {
            Fail("missing expression");
            return Make(Kind::True);
        }
        if (words[at] == "!" || words[at] == "-not")
        {
            ++at;
            auto node = Make(Kind::Not);
            node->left = Unary();
            return node;
        }
        if (words[at] == "(")
        {
            ++at;
            auto inner = Or();
            if (at >= words.size() || words[at] != ")")
            {
                Fail("missing )");
                return inner;
            }
            ++at;
            return inner;
        }
        return Primary();
    }
    const std::string* Argument(const std::string& option)
    {
        if (at >= words.size())
        {
            Fail("missing argument to " + option);
            return nullptr;
        }
        return &words[at++];
    }
    std::unique_ptr<Node> Primary()
    {
        const std::string word = words[at++];
        auto node = Make(Kind::True);
        if (word == "-name" || word == "-iname" || word == "-path" || word == "-wholename" ||
            word == "-ipath")
        {
            const std::string* value = Argument(word);
            node->kind = word == "-name" ? Kind::Name : word == "-iname" ? Kind::IName : Kind::Path;
            node->text = value == nullptr ? "" : *value;
            if (word == "-iname" || word == "-ipath")
            {
                node->text = Lower(node->text);
                node->unit = 2;
            }
        }
        else if (word == "-type")
        {
            const std::string* value = Argument(word);
            node->kind = Kind::Type;
            node->text = value == nullptr ? "" : *value;
        }
        else if (word == "-mtime" || word == "-mmin" || word == "-size")
        {
            const std::string* value = Argument(word);
            node->kind = word == "-size" ? Kind::Size : Kind::Mtime;
            std::string text = value == nullptr ? "0" : *value;
            if (!text.empty() && (text[0] == '+' || text[0] == '-'))
            {
                node->compare = text[0];
                text.erase(0, 1);
            }
            node->number = strtoll(text.c_str(), nullptr, 10);
            if (word == "-mtime")
            {
                node->unit = 86400;
            }
            else if (word == "-mmin")
            {
                node->unit = 60;
            }
            else
            {
                node->unit = 512;
                if (!text.empty() && !isdigit(static_cast<unsigned char>(text.back())))
                {
                    const char suffix = text.back();
                    node->unit = suffix == 'c'   ? 1
                                 : suffix == 'k' ? 1024
                                 : suffix == 'M' ? 1048576
                                                 : 512;
                }
            }
        }
        else if (word == "-newer")
        {
            const std::string* value = Argument(word);
            node->kind = Kind::Newer;
            node->text = value == nullptr ? "" : *value;
        }
        else if (word == "-prune")
        {
            node->kind = Kind::Prune;
        }
        else if (word == "-print")
        {
            node->kind = Kind::Print;
        }
        else if (word == "-print0")
        {
            node->kind = Kind::Print0;
        }
        else if (word == "-true")
        {
            node->kind = Kind::True;
        }
        else if (word == "-exec" || word == "-ok")
        {
            node->kind = Kind::Exec;
            while (at < words.size() && words[at] != ";" && words[at] != "+")
            {
                node->words.push_back(words[at++]);
            }
            if (at >= words.size() || node->words.empty())
            {
                Fail("missing argument to -exec");
            }
            else
            {
                node->batch = words[at] == "+";
                ++at;
            }
        }
        else if (word == "-maxdepth" || word == "-mindepth")
        {
            const std::string* value = Argument(word);
            const int number =
                value == nullptr ? 0 : static_cast<int>(strtol(value->c_str(), nullptr, 10));
            (word == "-maxdepth" ? owner->max_depth_ : owner->min_depth_) = number;
        }
        else if (word == "-depth")
        {
            owner->depth_first_ = true;
        }
        else if (word == "-xdev" || word == "-mount" || word == "-follow" || word == "-L")
        {
        }
        else
        {
            Fail("unknown predicate `" + word + "'");
        }
        return node;
    }
};

FindExpr::FindExpr() = default;
FindExpr::~FindExpr() = default;

bool FindExpr::Parse(const std::vector<std::string>& words, std::string* error)
{
    root_.reset();
    if (words.empty())
    {
        return true;
    }
    FindParser parser{this, words, 0, error};
    root_ = parser.Or();
    if (!parser.failed && parser.at < words.size())
    {
        parser.Fail("unexpected `" + words[parser.at] + "'");
    }
    if (parser.failed)
    {
        return false;
    }
    bool has_action = false;
    struct Scan
    {
        static void Go(const Node* node, bool* found)
        {
            if (node == nullptr)
            {
                return;
            }
            if (node->kind == Kind::Print || node->kind == Kind::Print0 || node->kind == Kind::Exec)
            {
                *found = true;
            }
            Go(node->left.get(), found);
            Go(node->right.get(), found);
        }
    };
    Scan::Go(root_.get(), &has_action);
    if (!has_action)
    {
        auto both = FindParser::Make(Kind::And);
        both->left = std::move(root_);
        both->right = FindParser::Make(Kind::Print);
        root_ = std::move(both);
    }
    return true;
}

bool FindExpr::Evaluate(const FindFile& file, FindContext* context) const
{
    struct Eval
    {
        static bool Go(const Node* node, const FindFile& file, FindContext* context)
        {
            switch (node->kind)
            {
            case Kind::True:
                return true;
            case Kind::And:
                return Go(node->left.get(), file, context) && Go(node->right.get(), file, context);
            case Kind::Or:
                return Go(node->left.get(), file, context) || Go(node->right.get(), file, context);
            case Kind::Not:
                return !Go(node->left.get(), file, context);
            case Kind::Name:
                return Sh::MatchPattern(node->text, file.name);
            case Kind::IName:
                return Sh::MatchPattern(node->text, Lower(file.name));
            case Kind::Path:
                return Sh::MatchPattern(node->text, node->unit == 2 ? Lower(file.path) : file.path);
            case Kind::Type:
                return !node->text.empty() && node->text[0] == file.type;
            case Kind::Mtime:
            {
                const int64_t age = (context->now - file.mtime) / node->unit;
                return node->compare == '+'   ? age > node->number
                       : node->compare == '-' ? age < node->number
                                              : age == node->number;
            }
            case Kind::Size:
            {
                const int64_t blocks = (file.size + node->unit - 1) / node->unit;
                return node->compare == '+'   ? blocks > node->number
                       : node->compare == '-' ? blocks < node->number
                                              : blocks == node->number;
            }
            case Kind::Newer:
                return context->newer_than != nullptr &&
                       file.mtime > context->newer_than(node->text, context->data);
            case Kind::Prune:
                context->pruned = true;
                return true;
            case Kind::Print:
            case Kind::Print0:
                context->print(file, node->kind == Kind::Print0, context->data);
                return true;
            case Kind::Exec:
                return context->run(node->words, node->batch, file, context->data);
            }
            return true;
        }
    };
    context->pruned = false;
    return root_ == nullptr ? (context->print(file, false, context->data), true)
                            : Eval::Go(root_.get(), file, context);
}

int FindExpr::MaxDepth() const
{
    return max_depth_;
}
int FindExpr::MinDepth() const
{
    return min_depth_;
}
bool FindExpr::DepthFirst() const
{
    return depth_first_;
}

} // namespace FeatherOS::User::Tools
