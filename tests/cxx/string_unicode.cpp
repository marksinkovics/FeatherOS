#include "check.h"
#include <string>
#include <uchar.h>

TEST_MAIN("string_unicode")
{
    std::u16string a = u"hi";
    std::u32string b = U"yo";
    std::u8string c = u8"ok";
    CHECK(a.size() == 2 && b.size() == 2 && c.size() == 2);
    std::wstring w = L"wide";
    CHECK(w.size() == 4);
}
