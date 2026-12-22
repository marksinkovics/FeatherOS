#ifndef FEATHEROS_LIBC_LOCALE_DATA_H
#define FEATHEROS_LIBC_LOCALE_DATA_H

namespace FeatherOS::LibC
{

// "C" for null, "", "C" and "POSIX"; null for any other name.
const char* ResolveLocaleName(const char* name);

// The "C" locale's string for an nl_langinfo item; "" for an unknown one.
const char* LanguageInformation(int item);

} // namespace FeatherOS::LibC

#endif
