#include "path_name.h"

#include <string.h>

namespace FeatherOS::LibC
{

namespace
{

char current_directory[] = ".";

} // namespace

char* PathBaseName(char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return current_directory;
    }
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/')
    {
        --end;
    }
    if (end == 1 && path[0] == '/')
    {
        path[1] = '\0';
        return path;
    }
    path[end] = '\0';
    size_t start = end;
    while (start > 0 && path[start - 1] != '/')
    {
        --start;
    }
    return path + start;
}

char* PathDirName(char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return current_directory;
    }
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/')
    {
        --end;
    }
    while (end > 0 && path[end - 1] != '/')
    {
        --end;
    }
    if (end == 0)
    {
        return current_directory;
    }
    while (end > 1 && path[end - 1] == '/')
    {
        --end;
    }
    path[end] = '\0';
    return path;
}

} // namespace FeatherOS::LibC
