#include <string.h>

#ifdef FEATHEROS_HOST_TEST
#include "libcxx/include/future"
#include "libcxx/include/system_error"
#else
#include <future>
#include <system_error>
#endif

// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace FEATHEROS_STD_NAMESPACE
{

error_category::~error_category() = default;

error_condition error_category::default_error_condition(int value) const noexcept
{
    return error_condition(value, *this);
}

bool error_category::equivalent(int value, const error_condition& condition) const noexcept
{
    return default_error_condition(value) == condition;
}

bool error_category::equivalent(const error_code& code, int value) const noexcept
{
    return *this == code.category() && code.value() == value;
}

namespace
{
class GenericCategory final : public error_category
{
public:
    const char* name() const noexcept override
    {
        return "generic";
    }
    string message(int value) const override
    {
        return strerror(value);
    }
};

class SystemCategory final : public error_category
{
public:
    const char* name() const noexcept override
    {
        return "system";
    }
    string message(int value) const override
    {
        return strerror(value);
    }
    error_condition default_error_condition(int value) const noexcept override
    {
        return error_condition(value, generic_category());
    }
};

class FutureCategory final : public error_category
{
public:
    const char* name() const noexcept override
    {
        return "future";
    }
    string message(int value) const override
    {
        switch (static_cast<future_errc>(value))
        {
        case future_errc::broken_promise:
            return "The associated promise has been destroyed prior to the associated state "
                   "becoming ready.";
        case future_errc::future_already_retrieved:
            return "The future has already been retrieved from the promise or packaged_task.";
        case future_errc::promise_already_satisfied:
            return "The state of the promise has already been set.";
        case future_errc::no_state:
            return "Operation not permitted on an object without an associated state.";
        }
        return "unspecified future_errc value";
    }
};

constinit const GenericCategory GenericInstance;
constinit const FutureCategory FutureInstance;
constinit const SystemCategory SystemInstance;
} // namespace

const error_category& generic_category() noexcept
{
    return GenericInstance;
}

const error_category& future_category() noexcept
{
    return FutureInstance;
}

const error_category& system_category() noexcept
{
    return SystemInstance;
}

} // namespace FEATHEROS_STD_NAMESPACE
// NOLINTEND(bugprone-std-namespace-modification)
