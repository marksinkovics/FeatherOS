#include <catch2/catch_test_macros.hpp>

#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/security/view.h"
#include "user/syscall_abi.h"

#include <cstdint>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

using Security::ViewResult;

constexpr uint32_t R = User::ViewRead;
constexpr uint32_t W = User::ViewWrite;
constexpr uint32_t X = User::ViewExecute;

using Spec = std::vector<std::pair<std::string, uint32_t>>;

const Security::View* Build(const Spec& spec)
{
    std::vector<Security::ViewPath> entries;
    for (const auto& [path, access] : spec)
    {
        entries.push_back({path.c_str(), static_cast<uint32_t>(path.size()), access});
    }
    return Security::MakeView(entries.data(), static_cast<uint32_t>(entries.size()));
}

class Owned
{
public:
    explicit Owned(const Spec& spec) : view(Build(spec)) { REQUIRE(view != nullptr); }
    ~Owned() { Security::Release(view); }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    const Security::View* Get() const { return view; }

private:
    const Security::View* view;
};

ViewResult Check(const Owned& view, const char* path, uint32_t bits)
{
    return Security::CheckView(view.Get(), path, bits);
}

std::vector<std::string> Components(const std::string& path)
{
    std::vector<std::string> result;
    std::string current;
    for (char letter : path)
    {
        if (letter == '/')
        {
            if (!current.empty())
            {
                result.push_back(current);
            }
            current.clear();
        }
        else
        {
            current += letter;
        }
    }
    if (!current.empty())
    {
        result.push_back(current);
    }
    return result;
}

bool IsPrefix(const std::vector<std::string>& shorter, const std::vector<std::string>& longer)
{
    if (shorter.size() > longer.size())
    {
        return false;
    }
    for (size_t index = 0; index < shorter.size(); ++index)
    {
        if (shorter[index] != longer[index])
        {
            return false;
        }
    }
    return true;
}

ViewResult Model(const Spec& spec, const std::string& path, uint32_t bits)
{
    const auto wanted = Components(path);
    uint32_t given = 0;
    bool inside = false;
    bool above = false;
    for (const auto& [entry, access] : spec)
    {
        const auto parts = Components(entry);
        if (IsPrefix(parts, wanted))
        {
            inside = true;
            given |= access;
        }
        else if (IsPrefix(wanted, parts))
        {
            above = true;
        }
    }
    if (!inside && !above)
    {
        return ViewResult::Outside;
    }
    if (bits == 0 || (inside && (given & bits) == bits))
    {
        return ViewResult::Allowed;
    }
    return ViewResult::Denied;
}

} // namespace

TEST_CASE("view 1: the prefix test is at a '/' and a trailing '/' is never stored",
          "[security][view]")
{
    const Owned view({{"/home/u", R}});
    CHECK(Check(view, "/home/u", R) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/x", R) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/x/y/z", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/user", R) == ViewResult::Outside);
    CHECK(Check(view, "/home/user", 0) == ViewResult::Outside);
    CHECK(Check(view, "/home/user/x", 0) == ViewResult::Outside);
    CHECK(Check(view, "/home", 0) == ViewResult::Allowed);

    const Owned everything({{"/", R | W}});
    CHECK(Check(everything, "/", W) == ViewResult::Allowed);
    CHECK(Check(everything, "/a", W) == ViewResult::Allowed);
    CHECK(Check(everything, "/a/b/c", R | W) == ViewResult::Allowed);
    CHECK(Check(everything, "/a", X) == ViewResult::Denied);

    const Owned trailing({{"/tmp/v/", R}, {"//", W}});
    CHECK(trailing.Get()->entries[0].length == 6);
    CHECK(std::string(trailing.Get()->entries[0].path) == "/tmp/v");
    CHECK(trailing.Get()->entries[1].length == 1);
    CHECK(std::string(trailing.Get()->entries[1].path) == "/");
    CHECK(Check(trailing, "/tmp/vx", W) == ViewResult::Allowed);
}

TEST_CASE("view 2: a path above an entry needs no bits, a sibling is outside",
          "[security][view]")
{
    const Owned view({{"/home/u/Library/notes", R | W}});
    CHECK(Check(view, "/", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library/notes", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/other", 0) == ViewResult::Outside);
    CHECK(Check(view, "/home/u/Library/notes2", 0) == ViewResult::Outside);
    CHECK(Check(view, "/etc", 0) == ViewResult::Outside);

    for (const uint32_t bits : {R, W, X, R | W})
    {
        CHECK(Check(view, "/", bits) == ViewResult::Denied);
        CHECK(Check(view, "/home", bits) == ViewResult::Denied);
        CHECK(Check(view, "/home/u/Library", bits) == ViewResult::Denied);
        CHECK(Check(view, "/etc", bits) == ViewResult::Outside);
    }
    CHECK(Check(view, "/home/u/Library/notes/a", R | W) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library/notes/a", X) == ViewResult::Denied);
    CHECK_FALSE(Security::ViewAllows(view.Get(), "/home", R));
    CHECK(Security::ViewAllows(view.Get(), "/home", 0));
    CHECK(Security::ViewAllows(nullptr, "/etc/shadow", W));
    CHECK(Security::CheckView(nullptr, "/etc/shadow", W) == ViewResult::Allowed);
}

TEST_CASE("view 3: bits add across overlapping entries, the longest does not win",
          "[security][view]")
{
    const Owned view({{"/a", R}, {"/a/b", W}});
    CHECK(Check(view, "/a/b/c", R | W) == ViewResult::Allowed);
    CHECK(Check(view, "/a/b", R) == ViewResult::Allowed);
    CHECK(Check(view, "/a/x", W) == ViewResult::Denied);
    CHECK(Check(view, "/a/x", R) == ViewResult::Allowed);

    const Owned narrow({{"/a/b", W}});
    CHECK(Check(narrow, "/a/b/c", W) == ViewResult::Allowed);
    CHECK(Check(narrow, "/a/b/c", R) == ViewResult::Denied);

    const Owned twice({{"/a", R}, {"/a", W}});
    CHECK(Check(twice, "/a/z", R | W) == ViewResult::Allowed);
}

namespace
{

// Reads files.cpp's ViewBitsOf: the cases that fall through to a return give its bits, the cases
// that reach a break give 0.
std::map<std::string, uint32_t> WantBitsInSource()
{
    std::ifstream file(FEATHEROS_FILES_SOURCE);
    REQUIRE(file.good());
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    const size_t begin = source.find("uint32_t ViewBitsOf(Want want)");
    REQUIRE(begin != std::string::npos);
    const size_t end = source.find("\n}\n", begin);
    REQUIRE(end != std::string::npos);
    std::istringstream body(source.substr(begin, end - begin));
    std::map<std::string, uint32_t> result;
    std::vector<std::string> pending;
    std::string line;
    const std::string label = "case Want::";
    while (std::getline(body, line))
    {
        const size_t at = line.find(label);
        uint32_t bits = 0;
        bool closes = false;
        if (at != std::string::npos)
        {
            pending.push_back(line.substr(at + label.size(), line.find(':', at + label.size()) -
                                                                 (at + label.size())));
        }
        else if (line.find("return User::ViewRead") != std::string::npos)
        {
            bits = R;
            closes = true;
        }
        else if (line.find("return User::ViewWrite") != std::string::npos)
        {
            bits = W;
            closes = true;
        }
        else if (line.find("return User::ViewExecute") != std::string::npos)
        {
            bits = X;
            closes = true;
        }
        else if (line.find("break;") != std::string::npos)
        {
            closes = true;
        }
        if (closes)
        {
            for (const std::string& name : pending)
            {
                result[name] = bits;
            }
            pending.clear();
        }
    }
    return result;
}

} // namespace

TEST_CASE("view 4: ViewBitsOf asks read for Read and List, write for the changing calls, "
          "execute for Execute, nothing for Lookup, Stat and Search",
          "[security][view][files]")
{
    const std::map<std::string, uint32_t> expected = {
        {"Lookup", 0},   {"Stat", 0},     {"Search", 0},     {"List", R},       {"Read", R},
        {"Write", W},    {"Execute", X},  {"CreateIn", W},   {"RemoveFrom", W}, {"Attributes", W},
    };
    CHECK(WantBitsInSource() == expected);
}

TEST_CASE("view 5: ViewWithin", "[security][view]")
{
    const Owned outer({{"/a", R | W}, {"/b/c", R}, {"/d", R}, {"/d/e", W}});
    CHECK(Security::ViewWithin(outer.Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/a/x", R | W}}).Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/a", R}}).Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/a", W}, {"/b/c/d", R}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/a", R | X}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/b/c", W}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/b", R}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/", R}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/e", R}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/a", R}, {"/x", R}}).Get(), outer.Get()));
    // R from "/d" and W from "/d/e": the two outer entries together give one inner entry.
    CHECK(Security::ViewWithin(Owned({{"/d/e", R | W}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/d", R | W}}).Get(), outer.Get()));

    CHECK(Security::ViewWithin(outer.Get(), nullptr));
    CHECK(Security::ViewWithin(nullptr, nullptr));
    CHECK_FALSE(Security::ViewWithin(nullptr, outer.Get()));
}

TEST_CASE("view 6: 50 000 random paths and views agree with a plain model", "[security][view]")
{
    std::mt19937 random(20261211);
    const std::vector<std::string> names = {"a", "b", "ab", "ba", "c"};
    auto path = [&](size_t most) {
        std::string text;
        const size_t depth = random() % (most + 1);
        for (size_t index = 0; index < depth; ++index)
        {
            text += "/" + names[random() % names.size()];
        }
        return text.empty() ? std::string("/") : text;
    };
    const uint32_t accesses[] = {R, W, X, R | W, R | X, W | X, R | W | X};
    const uint32_t asks[] = {0, 0, R, W, X, R | W, R | W | X};
    for (int round = 0; round < 50000; ++round)
    {
        Spec spec;
        const size_t count = 1 + random() % 4;
        for (size_t index = 0; index < count; ++index)
        {
            spec.emplace_back(path(3), accesses[random() % 7]);
        }
        const Owned view(spec);
        const std::string wanted = path(4);
        const uint32_t bits = asks[random() % 7];
        INFO(wanted << " " << bits << " entries " << spec.size() << " first " << spec[0].first);
        CHECK(Security::CheckView(view.Get(), wanted.c_str(), bits) == Model(spec, wanted, bits));
    }
}

TEST_CASE("view 7: MakeView refuses what is not a view, FormatView fits or writes nothing",
          "[security][view]")
{
    const auto refused = [](const std::vector<Security::ViewPath>& entries) {
        const Security::View* view =
            Security::MakeView(entries.data(), static_cast<uint32_t>(entries.size()));
        Security::Release(view);
        return view == nullptr;
    };
    const Security::ViewPath good{"/a", 2, R};
    CHECK(refused({}));
    CHECK(Security::MakeView(nullptr, 1) == nullptr);
    CHECK(refused(std::vector<Security::ViewPath>(17, good)));
    CHECK_FALSE(refused(std::vector<Security::ViewPath>(16, good)));
    CHECK_FALSE(refused({good}));
    CHECK(refused({{"/a", 2, 0}}));
    CHECK(refused({{"/a", 2, 32}}));
    CHECK(refused({{"/a", 2, R | User::ViewHide}}));
    CHECK(refused({{"/a", 2, User::ViewLift}}));
    CHECK(refused({{"/a", 2, User::ViewHide | User::ViewLift}}));
    CHECK_FALSE(refused({{"/a", 2, User::ViewHide}}));
    CHECK_FALSE(refused({{"/a", 2, R | User::ViewLift}}));
    CHECK(refused({{"a", 1, R}}));
    CHECK(refused({{"", 0, R}}));
    CHECK(refused({{"/a", 0, R}}));
    CHECK(refused({{nullptr, 2, R}}));
    CHECK(refused({{"/a\0b", 4, R}}));
    CHECK(refused({good, {"b", 1, R}}));

    const Owned view({{"/tmp/v", R | W}, {"/system", R | X}, {"/dev/null", W}});
    const std::string expected = "rw- /tmp/v\nr-x /system\n-w- /dev/null\n";
    char buffer[64] = {};
    CHECK(Security::FormatView(view.Get(), buffer, sizeof(buffer)) == expected.size());
    CHECK(std::string(buffer, expected.size()) == expected);
    char exact[64];
    CHECK(Security::FormatView(view.Get(), exact, expected.size()) == expected.size());
    char untouched[64];
    for (char& byte : untouched)
    {
        byte = 'z';
    }
    CHECK(Security::FormatView(view.Get(), untouched, expected.size() - 1) == 0);
    CHECK(untouched[0] == 'z');
    CHECK(Security::FormatView(nullptr, buffer, sizeof(buffer)) == 0);
}

TEST_CASE("view 8: credentials hold the view's count and give it back once",
          "[security][view][credentials]")
{
    const uint64_t views = Security::LiveViewCount();
    const uint64_t objects = Security::LiveCount();
    const Security::View* view = Build({{"/tmp/v", R | W}});
    REQUIRE(view != nullptr);
    CHECK(Security::LiveViewCount() == views + 1);
    CHECK(view->references.load() == 1);

    Security::Fields fields{};
    fields.user = 1000;
    fields.permitted = fields.base = User::RightIpc;
    fields.view = view;
    const Security::Credentials* parent = Security::Create(fields);
    REQUIRE(parent != nullptr);
    CHECK(view->references.load() == 2);
    // The caller's own reference goes; the credentials keep the view alive.
    Security::Release(view);
    CHECK(Security::LiveViewCount() == views + 1);
    CHECK(view->references.load() == 1);

    // Two children share one view; a copy through FieldsOf takes its own reference.
    const Security::Derived first = Security::DeriveForSpawn(*parent);
    const Security::Derived second = Security::Derive(*parent, Security::SpawnChoice{});
    REQUIRE(first.credentials != nullptr);
    REQUIRE(second.credentials != nullptr);
    CHECK(first.credentials->view == parent->view);
    CHECK(second.credentials->view == parent->view);
    CHECK(Security::SameIds(*first.credentials, *second.credentials));
    const Security::Credentials* copy = Security::Create(Security::FieldsOf(*parent));
    REQUIRE(copy != nullptr);
    CHECK(copy->view == parent->view);
    CHECK(Security::LiveViewCount() == views + 1);
    CHECK(Security::LiveCount() >= objects + 3);

    const User::ProcessCredentials shown = Security::ToProcessCredentials(*copy, 022);
    CHECK(shown.view_count == 1);
    CHECK(shown.flags == User::CredentialConfined);

    Security::Release(first.credentials);
    Security::Release(parent);
    Security::Release(copy);
    CHECK(Security::LiveViewCount() == views + 1);
    Security::Release(second.credentials);
    CHECK(Security::LiveViewCount() == views);
    CHECK(Security::LiveCount() == objects);
}

TEST_CASE("view 9: a hide makes what it holds outside but for a lift strictly inside it",
          "[security][view]")
{
    constexpr uint32_t H = User::ViewHide;
    constexpr uint32_t L = User::ViewLift;
    const Owned view({{"/system", R | X},
                      {"/home/u/Library/app", R | W | L},
                      {"/home/u/Library", H},
                      {"/home", R}});
    CHECK(Check(view, "/home/u/doc", R) == ViewResult::Allowed);
    CHECK(Check(view, "/home", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library", 0) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library", R) == ViewResult::Outside);
    CHECK(Check(view, "/home/u/Library/other", 0) == ViewResult::Outside);
    CHECK(Check(view, "/home/u/Library/other/f", R) == ViewResult::Outside);
    CHECK(Check(view, "/home/u/Library/application", 0) == ViewResult::Outside);
    CHECK(Check(view, "/home/u/Library/app", W) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/Library/app/f", R | W) == ViewResult::Allowed);
    CHECK(Check(view, "/home/u/doc", W) == ViewResult::Denied);

    // Only a lift lifts, and only one strictly inside the hide.
    const Owned plain({{"/home/u/Library", H}, {"/home/u/Library/other", R}});
    CHECK(Check(plain, "/home/u/Library/other/f", R) == ViewResult::Outside);
    CHECK(Check(plain, "/home/u/Library/other", 0) == ViewResult::Outside);
    const Owned beside({{"/a", H}, {"/b", R | W | L}, {"/", R}});
    CHECK(Check(beside, "/a/x", R) == ViewResult::Outside);
    CHECK(Check(beside, "/a", 0) == ViewResult::Outside);
    CHECK(Check(beside, "/b/x", W) == ViewResult::Allowed);
    CHECK(Check(beside, "/c", R) == ViewResult::Allowed);
    const Owned same({{"/a", H}, {"/a", R | L}});
    CHECK(Check(same, "/a/x", R) == ViewResult::Outside);
    const Owned nested({{"/a", H}, {"/a/b", H}, {"/a/b/c", R | L}});
    CHECK(Check(nested, "/a/b/c/d", R) == ViewResult::Allowed);
    CHECK(Check(nested, "/a/b", 0) == ViewResult::Allowed);
    CHECK(Check(nested, "/a/x", 0) == ViewResult::Outside);
}

TEST_CASE("view 10: a child keeps every hide of its parent", "[security][view]")
{
    constexpr uint32_t H = User::ViewHide;
    constexpr uint32_t L = User::ViewLift;
    const Owned outer({{"/home", R}, {"/home/u/Library", H}, {"/home/u/Library/app", R | W | L}});
    CHECK(Security::ViewWithin(outer.Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/home", R}}).Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/home/u/doc", R}}).Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/home/u/Library/app", R}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/home/u/Library/other", R}}).Get(), outer.Get()));
    CHECK(Security::ViewWithin(Owned({{"/home", R}, {"/home/u", H}}).Get(), outer.Get()));
    CHECK_FALSE(
        Security::ViewWithin(Owned({{"/home", R}, {"/home/u", H}, {"/home/u/Library/x", R | L}}).Get(),
                             outer.Get()));
    CHECK_FALSE(Security::ViewWithin(
        Owned({{"/home", R}, {"/home/u/Library", H}, {"/home/u", R | L}}).Get(), outer.Get()));
    CHECK_FALSE(Security::ViewWithin(Owned({{"/home", R}, {"/home/u/Library/app", R | W | L},
                                            {"/home/u/Library", H}, {"/etc", R}})
                                         .Get(),
                                     outer.Get()));

    const Owned shown({{"/home/u/Library", H}, {"/home/u/Library/app", R | W | L}});
    const std::string expected = "h-- /home/u/Library\nRW- /home/u/Library/app\n";
    char buffer[96] = {};
    CHECK(Security::FormatView(shown.Get(), buffer, sizeof(buffer)) == expected.size());
    CHECK(std::string(buffer, expected.size()) == expected);
}
