#ifdef FEATHEROS_HOST_TEST
#include "libcxx/include/atomic"
#include "libcxx/include/exception"
#else
#include <atomic>
#include <exception>
#endif

#include <stdlib.h>

#ifdef FEATHEROS_EH
// Built into libfeatheros_eh.a, which also has the unwinder.
extern "C" unsigned int __cxa_uncaught_exceptions() noexcept;
extern "C" void FeatherOSTerminateReport() noexcept;
#endif

// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace FEATHEROS_STD_NAMESPACE
{

namespace
{
constinit atomic<terminate_handler> TerminateHandler{nullptr};
} // namespace

exception::~exception() = default;

const char* exception::what() const noexcept
{
    return "std::exception";
}

bad_exception::~bad_exception() = default;

const char* bad_exception::what() const noexcept
{
    return "std::bad_exception";
}

terminate_handler get_terminate() noexcept
{
    return TerminateHandler.load();
}

terminate_handler set_terminate(terminate_handler handler) noexcept
{
    return TerminateHandler.exchange(handler);
}

// [terminate.handler]: a handler that returns still ends the program.
void terminate() noexcept
{
    if (const terminate_handler handler = TerminateHandler.load())
    {
        handler();
    }
#ifdef FEATHEROS_EH
    FeatherOSTerminateReport();
#endif
    abort();
}

int uncaught_exceptions() noexcept
{
#ifdef FEATHEROS_EH
    return static_cast<int>(__cxa_uncaught_exceptions());
#else
    return 0;
#endif
}

} // namespace FEATHEROS_STD_NAMESPACE
// NOLINTEND(bugprone-std-namespace-modification)
