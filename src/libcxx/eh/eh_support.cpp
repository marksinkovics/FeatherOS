#include "type_name.h"

#include <exception>
#include <stdlib.h>
#include <string.h>
#include <typeinfo>
#include <unistd.h>

// What libc++abi's cxa_exception.cpp and cxa_personality.cpp expect from <exception>'s runtime;
// libc++abi's own handlers (cxa_handlers.cpp) are left out because exception.cpp has terminate.

extern "C" std::type_info* __cxa_current_exception_type() noexcept;

namespace std
{

using unexpected_handler = void (*)();

unexpected_handler get_unexpected() noexcept
{
    return terminate;
}

[[noreturn]] void __terminate(terminate_handler handler) noexcept
{
    handler();
    abort();
}

[[noreturn]] void __unexpected(unexpected_handler handler) noexcept
{
    handler();
    terminate();
}

} // namespace std

extern "C" void FeatherOSTerminateReport() noexcept
{
    const std::type_info* type = __cxa_current_exception_type();
    if (type == nullptr)
    {
        static const char None[] = "terminate called without an active exception\n";
        write(STDERR_FILENO, None, sizeof(None) - 1);
        return;
    }
    static const char Prefix[] = "terminate called after throwing an instance of '";
    char name[256];
    FeatherOS::Eh::DemangleTypeName(type->name(), name, sizeof(name));
    write(STDERR_FILENO, Prefix, sizeof(Prefix) - 1);
    write(STDERR_FILENO, name, strlen(name));
    write(STDERR_FILENO, "'\n", 2);
    try
    {
        throw;
    }
    catch (const std::exception& error)
    {
        static const char What[] = "  what():  ";
        const char* text = error.what();
        write(STDERR_FILENO, What, sizeof(What) - 1);
        write(STDERR_FILENO, text, strlen(text));
        write(STDERR_FILENO, "\n", 1);
    }
    catch (...)
    {
    }
}
