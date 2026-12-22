#include "libc/locale_data.h"

#include <langinfo.h>
#include <limits.h>
#include <locale.h>

char* setlocale(int category, const char* locale)
{
    if (category < LC_CTYPE || category > LC_ALL)
    {
        return nullptr;
    }
    return const_cast<char*>(FeatherOS::LibC::ResolveLocaleName(locale));
}

struct lconv* localeconv()
{
    static char empty[] = "";
    static char point[] = ".";
    static struct lconv conventions = {point,    empty,    empty,    empty,    empty,    empty,
                                       empty,    empty,    empty,    empty,    CHAR_MAX, CHAR_MAX,
                                       CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
                                       CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX};
    return &conventions;
}

char* nl_langinfo(nl_item item)
{
    return const_cast<char*>(FeatherOS::LibC::LanguageInformation(item));
}
