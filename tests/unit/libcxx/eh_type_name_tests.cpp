#include <catch2/catch_test_macros.hpp>

#include <string>

#include "libcxx/eh/type_name.h"

namespace
{

std::string Demangled(const char* mangled, size_t capacity = 64)
{
    std::string out(capacity, 'x');
    FeatherOS::Eh::DemangleTypeName(mangled, out.data(), capacity);
    return out.c_str();
}

} // namespace

TEST_CASE("DemangleTypeName reads class names", "[libcxx][eh]")
{
    CHECK(Demangled("8AppError") == "AppError");
    CHECK(Demangled("St13runtime_error") == "std::runtime_error");
    CHECK(Demangled("N6Shapes6CircleE") == "Shapes::Circle");
    CHECK(Demangled("N12_GLOBAL__N_18AppErrorE", 64) == "(anonymous namespace)::AppError");
}

TEST_CASE("DemangleTypeName reads builtin and pointer types", "[libcxx][eh]")
{
    CHECK(Demangled("i") == "int");
    CHECK(Demangled("PKc") == "const char*");
    CHECK(Demangled("y") == "unsigned long long");
    CHECK(Demangled("Pi") == "int*");
}

TEST_CASE("DemangleTypeName keeps what it cannot read", "[libcxx][eh]")
{
    CHECK(Demangled("NSt6vectorIiEE") == "NSt6vectorIiEE");
    CHECK(Demangled("9Short") == "9Short");
    CHECK(Demangled("99999x") == "99999x");
    CHECK(Demangled("") == "");
}

TEST_CASE("DemangleTypeName truncates to the buffer", "[libcxx][eh]")
{
    CHECK(Demangled("St13runtime_error", 8) == "St13run");
    CHECK(Demangled("8AppError", 1) == "");
}
