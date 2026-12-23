#include <any>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <new>
#include <optional>
#include <regex>
#include <stdexcept>
#include <variant>

namespace std
{

namespace __detail
{
void ThrowStringConversion(const char* message, bool outOfRange)
{
    if (outOfRange)
    {
        throw out_of_range(message);
    }
    throw invalid_argument(message);
}
void ThrowOutOfRange(const char* message)
{
    throw out_of_range(message);
}
void ThrowLengthError(const char* message)
{
    throw length_error(message);
}
void ThrowBadOptionalAccess()
{
    throw bad_optional_access();
}
void ThrowBadVariantAccess()
{
    throw bad_variant_access();
}
void ThrowBadFunctionCall()
{
    throw bad_function_call();
}
void ThrowBadWeakPtr()
{
    throw bad_weak_ptr();
}
void ThrowBadAnyCast()
{
    throw bad_any_cast();
}
void ThrowBadArrayNewLength()
{
    throw bad_array_new_length();
}
void ThrowRegexError(int code)
{
    throw regex_error(static_cast<regex_constants::error_type>(code));
}
void ThrowFutureError(int code)
{
    throw future_error(make_error_code(static_cast<future_errc>(code)));
}
} // namespace __detail

namespace filesystem::__detail
{
void ThrowFilesystemError(const char* what, const char* path1, const char* path2, int error)
{
    throw filesystem_error(what, path(path1), path(path2), error_code(error, system_category()));
}
} // namespace filesystem::__detail

} // namespace std
