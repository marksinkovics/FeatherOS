#ifndef FEATHEROS_LIBC_DLFCN_H
#define FEATHEROS_LIBC_DLFCN_H

#include <sys/cdefs.h>

// Linux's values.
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_NOLOAD 4
#define RTLD_NODELETE 0x1000
#define RTLD_GLOBAL 0x100
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void*)0)
#define RTLD_NEXT ((void*)-1)

typedef struct
{
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;

__BEGIN_DECLS

// Programs are linked statically: dlopen and dlsym return null, dlclose -1, and dlerror then
// gives "dynamic loading is not supported", once per failure.
void* dlopen(const char* path, int flags);
void* dlsym(void* handle, const char* name);
int dlclose(void* handle);
char* dlerror(void);
// Always 0: no address belongs to a loaded object.
int dladdr(const void* address, Dl_info* info);

__END_DECLS

#endif
