#include "check.h"
#include <sstream>
#include <string>
#include <vector>

TEST_MAIN("stringstream_parse")
{
    std::string csv = "a,bb,,ccc";
    std::istringstream in(csv);
    std::string tok;
    std::vector<std::string> parts;
    while (std::getline(in, tok, ','))
        parts.push_back(tok);
    CHECK(parts.size() == 4 && parts[3] == "ccc" && parts[2].empty());
    std::istringstream nums("  10 0x1f -4");
    int a, b, c;
    nums >> a;
    nums >> std::hex >> b;
    nums >> std::dec >> c;
    CHECK(a == 10 && b == 0x1f && c == -4);
    std::istringstream bad("xyz");
    int z = 0;
    bad >> z;
    CHECK(bad.fail());
    std::ostringstream o;
    o.put('a').write("bcd", 2);
    CHECK(o.str() == "abc");
    CHECK(o.tellp() == 3);
}
