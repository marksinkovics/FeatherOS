#include "user/uitest/path.h"

namespace FeatherOS::UITestCore
{

Path ParsePath(const std::string& text)
{
    std::vector<std::string> parts;
    size_t from = 0;
    for (size_t slash; (slash = text.find('/', from)) != std::string::npos; from = slash + 1)
    {
        parts.push_back(text.substr(from, slash - from));
    }
    parts.push_back(text.substr(from));

    Path path;
    path.app = parts.front();
    for (size_t part = 1; part < parts.size(); ++part)
    {
        Segment segment;
        segment.by_identifier = parts[part].starts_with('#');
        if (segment.by_identifier)
        {
            segment.identifier = parts[part].substr(1);
        }
        const size_t colon = parts[part].find(':');
        segment.role = parts[part].substr(0, colon);
        segment.any_name = colon == std::string::npos;
        if (!segment.any_name)
        {
            segment.name = parts[part].substr(colon + 1);
        }
        path.segments.push_back(segment);
    }
    return path;
}

std::vector<bool> MatchPath(const Path& path, const std::vector<Node>& tree)
{
    if (path.segments.empty())
    {
        return std::vector<bool>(tree.size(), false);
    }
    std::vector<bool> hit(tree.size(), true);
    std::vector<bool> below(tree.size(), true);
    for (const Segment& segment : path.segments)
    {
        std::vector<bool> next(tree.size(), false);
        for (size_t at = 0; at < tree.size(); ++at)
        {
            const Node& node = tree[at];
            next[at] = segment.by_identifier
                           ? below[at] && !segment.identifier.empty() &&
                                 node.identifier == segment.identifier
                           : below[at] && segment.role == UI::RoleName(node.role) &&
                                 (segment.any_name || segment.name == node.name);
        }
        hit = next;
        below.assign(tree.size(), false);
        for (size_t top = 0; top < tree.size(); ++top)
        {
            for (size_t at = top + 1;
                 hit[top] && at < tree.size() && tree[at].depth > tree[top].depth; ++at)
            {
                below[at] = true;
            }
        }
    }
    return hit;
}

std::string DumpNodes(const std::vector<Node>& tree, bool with_bounds)
{
    std::string text;
    for (const Node& node : tree)
    {
        UI::WalkedNode walked;
        walked.node.id = node.id;
        walked.node.role = node.role;
        walked.node.name = node.name;
        walked.node.value = node.value;
        walked.node.states = node.states;
        walked.node.bounds = node.bounds;
        walked.node.has_range = node.has_range;
        walked.node.number = node.number;
        walked.node.relation = node.relation;
        walked.depth = node.depth;
        walked.identifier = node.identifier;
        text += UI::DumpNodeLine(walked, with_bounds);
        text += '\n';
    }
    return text;
}

} // namespace FeatherOS::UITestCore
