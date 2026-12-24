#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

int main(int argc, char** argv)
{
    utsname u;
    if (uname(&u) != 0)
    {
        return 1;
    }
    bool s = argc == 1;
    bool n = false;
    bool r = false;
    bool v = false;
    bool m = false;
    for (int i = 1; i < argc; ++i)
    {
        for (const char* c = argv[i] + 1; *c != '\0'; ++c)
        {
            s = s || *c == 's' || *c == 'a';
            n = n || *c == 'n' || *c == 'a';
            r = r || *c == 'r' || *c == 'a';
            v = v || *c == 'v' || *c == 'a';
            m = m || *c == 'm' || *c == 'a' || *c == 'p';
        }
    }
    const char* parts[5] = {s ? u.sysname : nullptr, n ? u.nodename : nullptr,
                            r ? u.release : nullptr, v ? u.version : nullptr,
                            m ? u.machine : nullptr};
    bool first = true;
    for (const char* part : parts)
    {
        if (part != nullptr)
        {
            printf("%s%s", first ? "" : " ", part);
            first = false;
        }
    }
    printf("\n");
    return 0;
}
