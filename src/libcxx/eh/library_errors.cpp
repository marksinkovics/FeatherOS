#include <any>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <variant>

namespace std
{

namespace __detail
{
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
} // namespace __detail

} // namespace std
