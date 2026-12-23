#include <libgen.h>

#include "path_name.h"

char* basename(char* path)
{
    return FeatherOS::LibC::PathBaseName(path);
}

char* dirname(char* path)
{
    return FeatherOS::LibC::PathDirName(path);
}
