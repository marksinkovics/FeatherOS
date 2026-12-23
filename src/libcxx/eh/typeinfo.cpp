#include <new>
#include <string.h>
#include <typeinfo>

namespace std
{

type_info::~type_info() = default;

bool type_info::name_equal(const type_info& other) const noexcept
{
    return type_name_[0] != '*' && other.type_name_[0] != '*' &&
           strcmp(type_name_, other.type_name_) == 0;
}

bool type_info::before(const type_info& other) const noexcept
{
    return strcmp(name(), other.name()) < 0;
}

size_t type_info::hash_code() const noexcept
{
    size_t hash = 14695981039346656037ULL;
    for (const char* text = name(); *text != '\0'; ++text)
    {
        hash = (hash ^ static_cast<unsigned char>(*text)) * 1099511628211ULL;
    }
    return hash;
}

bad_cast::bad_cast() noexcept = default;
bad_cast::~bad_cast() = default;

const char* bad_cast::what() const noexcept
{
    return "std::bad_cast";
}

bad_typeid::bad_typeid() noexcept = default;
bad_typeid::~bad_typeid() = default;

const char* bad_typeid::what() const noexcept
{
    return "std::bad_typeid";
}

bad_alloc::bad_alloc() noexcept = default;
bad_alloc::~bad_alloc() = default;

const char* bad_alloc::what() const noexcept
{
    return "std::bad_alloc";
}

bad_array_new_length::bad_array_new_length() noexcept = default;
bad_array_new_length::~bad_array_new_length() = default;

const char* bad_array_new_length::what() const noexcept
{
    return "std::bad_array_new_length";
}

} // namespace std
