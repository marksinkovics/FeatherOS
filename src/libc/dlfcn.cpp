#include <dlfcn.h>

// There is no dynamic loader: programs are linked statically.
void* dlopen(const char* /*path*/, int /*flags*/)
{
    return nullptr;
}

void* dlsym(void* /*handle*/, const char* /*name*/)
{
    return nullptr;
}

int dlclose(void* /*handle*/)
{
    return -1;
}

char* dlerror()
{
    static char message[] = "dynamic loading is not supported";
    return message;
}

int dladdr(const void* /*address*/, Dl_info* /*info*/)
{
    return 0;
}
