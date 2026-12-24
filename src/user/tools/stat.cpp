#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char** argv)
{
    const char* format = nullptr;
    int status = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc)
        {
            format = argv[++i];
            continue;
        }
        struct stat s;
        if (lstat(argv[i], &s) != 0)
        {
            perror(argv[i]);
            status = 1;
            continue;
        }
        if (format == nullptr)
        {
            printf("  File: %s\n  Size: %lld\tMode: %04o\n", argv[i],
                   static_cast<long long>(s.st_size), s.st_mode & 07777);
            continue;
        }
        for (const char* c = format; *c != '\0'; ++c)
        {
            if (*c != '%' || c[1] == '\0')
            {
                putchar(*c);
                continue;
            }
            switch (*++c)
            {
            case 'n':
                printf("%s", argv[i]);
                break;
            case 's':
                printf("%lld", static_cast<long long>(s.st_size));
                break;
            case 'a':
                printf("%o", s.st_mode & 07777);
                break;
            case 'F':
                printf("%s", S_ISDIR(s.st_mode)   ? "directory"
                             : S_ISLNK(s.st_mode) ? "symbolic link"
                                                  : "regular file");
                break;
            case 'Y':
                printf("%lld", static_cast<long long>(s.st_mtime));
                break;
            case 'u':
                printf("%u", static_cast<unsigned>(s.st_uid));
                break;
            case 'g':
                printf("%u", static_cast<unsigned>(s.st_gid));
                break;
            case '%':
                putchar('%');
                break;
            default:
                printf("%%%c", *c);
            }
        }
        putchar('\n');
    }
    return status;
}
