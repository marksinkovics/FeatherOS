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
        return;
    }
    static const char Prefix[] = "terminate called after throwing an exception of type ";
    write(STDERR_FILENO, Prefix, sizeof(Prefix) - 1);
    write(STDERR_FILENO, type->name(), strlen(type->name()));
    write(STDERR_FILENO, "\n", 1);
}
