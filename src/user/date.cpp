#include "command_line.h"

#include <stdio.h>
#include <time.h>

constexpr char Help[] = "usage: date\n"
                        "Prints the current date and time in the system's time zone (TZ, else "
                        "/etc/timezone, else UTC).";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const time_t now = time(nullptr);
    if (now == static_cast<time_t>(-1))
    {
        puts("date: clock unavailable");
        return 1;
    }
    struct tm local;
    char text[64];
    if (localtime_r(&now, &local) == nullptr ||
        strftime(text, sizeof(text), "%F %T %Z", &local) == 0)
    {
        puts("date: time out of range");
        return 1;
    }
    puts(text);
    return 0;
}
