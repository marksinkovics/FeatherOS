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

#ifdef FEATHEROS_EH
// The exception runtime calls the handler get_terminate() returned when the exception was thrown,
// so it cannot be null there.
[[noreturn]] void DefaultTerminate()
{
    FeatherOSTerminateReport();
    abort();
}

terminate_handler OrDefault(terminate_handler handler)
{
    return handler != nullptr ? handler : DefaultTerminate;
}
#else
terminate_handler OrDefault(terminate_handler handler)
{
    return handler;
}
#endif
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
    return OrDefault(TerminateHandler.load());
}

terminate_handler set_terminate(terminate_handler handler) noexcept
{
    return OrDefault(TerminateHandler.exchange(handler));
}

// [terminate.handler]: a handler that returns still ends the program.
void terminate() noexcept
{
    if (const terminate_handler handler = TerminateHandler.load())
    {
        handler();
    }
#ifdef FEATHEROS_EH
    DefaultTerminate();
#else
    abort();
#endif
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
