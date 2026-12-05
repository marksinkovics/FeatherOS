#include <catch2/catch_test_macros.hpp>

#include "user/calculator.h"

#include <string>

namespace
{

using FeatherOS::User::CalculationError;

std::string Result(const char* expression)
{
    const FeatherOS::User::Calculation calculation = FeatherOS::User::Calculate(expression);
    REQUIRE(calculation.error == CalculationError::None);
    char text[FeatherOS::User::FormattedRationalLength];
    FeatherOS::User::FormatRational(calculation.value, text);
    return text;
}

CalculationError Error(const char* expression)
{
    return FeatherOS::User::Calculate(expression).error;
}

} // namespace

TEST_CASE("calculator follows precedence, parentheses, and unary signs")
{
    REQUIRE(Result("4 + 66 - (3 / 4)") == "69.25");
    REQUIRE(Result("1 + 2 - 3") == "0");
    REQUIRE(Result("2 + 3 * 4") == "14");
    REQUIRE(Result("(2 + 3) * 4") == "20");
    REQUIRE(Result("8 / 2 / 2") == "2");
    REQUIRE(Result("10 - 2 - 3") == "5");
    REQUIRE(Result("-3 * -(2 + 1)") == "9");
    REQUIRE(Result("+5") == "5");
    REQUIRE(Result("1+2*3") == "7");
    REQUIRE(Result("  7  ") == "7");
}

TEST_CASE("calculator keeps fractions exact and rounds to six places")
{
    REQUIRE(Result("1 / 3") == "0.333333");
    REQUIRE(Result("2 / 3") == "0.666667");
    REQUIRE(Result("1 / 3 * 3") == "1");
    REQUIRE(Result("0.1 + 0.2") == "0.3");
    REQUIRE(Result("-1 / 8") == "-0.125");
    REQUIRE(Result("-1 / 10000000") == "0");
    REQUIRE(Result("0.9999999") == "1");
    REQUIRE(Result("9223372036854775807") == "9223372036854775807");
}

TEST_CASE("calculator reports malformed expressions and arithmetic errors")
{
    REQUIRE(Error("") == CalculationError::UnexpectedEnd);
    REQUIRE(Error("1 +") == CalculationError::UnexpectedEnd);
    REQUIRE(Error("(1 + 2") == CalculationError::UnexpectedEnd);
    REQUIRE(Error("1 2") == CalculationError::UnexpectedCharacter);
    REQUIRE(Error("1 + x") == CalculationError::UnexpectedCharacter);
    REQUIRE(Error("1.2.3") == CalculationError::UnexpectedCharacter);
    REQUIRE(FeatherOS::User::Calculate("2 * ) 1").position == 4);
    REQUIRE(Error("7 / 0") == CalculationError::DivisionByZero);
    REQUIRE(Error("1 / (2 - 2)") == CalculationError::DivisionByZero);
    REQUIRE(Error("9223372036854775808") == CalculationError::Overflow);
    REQUIRE(Error("9223372036854775807 + 1") == CalculationError::Overflow);
    REQUIRE(Error("4294967296 * 4294967296") == CalculationError::Overflow);
}

TEST_CASE("calculator takes the remainder with the sign of its left side")
{
    REQUIRE(Result("10 % 3") == "1");
    REQUIRE(Result("-7 % 3") == "-1");
    REQUIRE(Result("7 % -3") == "1");
    REQUIRE(Result("-7 % -3") == "-1");
    REQUIRE(Result("5.5 % 2") == "1.5");
    REQUIRE(Result("0.5 % 0.2") == "0.1");
    REQUIRE(Result("1 % 3") == "1");
    REQUIRE(Result("6 % 3") == "0");
    // The same level as * and /, to the left.
    REQUIRE(Result("7 % 3 * 2") == "2");
    REQUIRE(Result("2 + 7 % 4") == "5");
    REQUIRE(Result("100 % 7 % 3") == "2");
    REQUIRE(Error("5 % 0") == CalculationError::DivisionByZero);
    REQUIRE(Error("5 % (2 - 2)") == CalculationError::DivisionByZero);
    REQUIRE(Error("5 %") == CalculationError::UnexpectedEnd);
}

TEST_CASE("calculator raises to whole powers from -63 to 63")
{
    REQUIRE(Result("2^10") == "1024");
    REQUIRE(Result("2 ^ -2") == "0.25");
    REQUIRE(Result("(1 / 2) ^ 3") == "0.125");
    REQUIRE(Result("(-2) ^ 3") == "-8");
    REQUIRE(Result("0 ^ 0") == "1");
    REQUIRE(Result("0 ^ 5") == "0");
    REQUIRE(Result("10 ^ 0") == "1");
    REQUIRE(Result("2 ^ 62") == "4611686018427387904");
    // As in the prototype: ^ binds tighter than a sign on its left, takes a sign on its right
    // and groups to the right.
    REQUIRE(Result("-2^2") == "-4");
    REQUIRE(Result("2^-1") == "0.5");
    REQUIRE(Result("2^3^2") == "512");
    REQUIRE(Result("2^-1^2") == "0.5");
    REQUIRE(Result("2 * 3 ^ 2") == "18");
    REQUIRE(Result("3 ^ 2 * 2") == "18");
    REQUIRE(Result("2 ^ (1 + 2)") == "8");
    REQUIRE(Error("0 ^ -1") == CalculationError::DivisionByZero);
    REQUIRE(Error("2 ^ 0.5") == CalculationError::BadExponent);
    REQUIRE(Error("2 ^ (1 / 2)") == CalculationError::BadExponent);
    REQUIRE(Error("2 ^ 64") == CalculationError::BadExponent);
    REQUIRE(Error("2 ^ -64") == CalculationError::BadExponent);
    REQUIRE(Error("2 ^ 63") == CalculationError::Overflow);
    REQUIRE(Error("10 ^ 19") == CalculationError::Overflow);
    REQUIRE(Error("2 ^") == CalculationError::UnexpectedEnd);
    REQUIRE(Error("^ 2") == CalculationError::UnexpectedCharacter);
    REQUIRE(FeatherOS::User::Calculate("2 ^ x").position == 4);
}

TEST_CASE("calculator reads hexadecimal and binary numbers")
{
    REQUIRE(Result("0x1F") == "31");
    REQUIRE(Result("0XfF") == "255");
    REQUIRE(Result("0b101") == "5");
    REQUIRE(Result("0B11") == "3");
    REQUIRE(Result("0x10 + 0b10") == "18");
    REQUIRE(Result("-0x10") == "-16");
    REQUIRE(Result("2 ^ 0x3") == "8");
    REQUIRE(Result("0x7FFFFFFFFFFFFFFF") == "9223372036854775807");
    REQUIRE(Error("0x8000000000000000") == CalculationError::Overflow);
    REQUIRE(Error("0xFFFFFFFFFFFFFFFFF") == CalculationError::Overflow);
    REQUIRE(Error("0b1111111111111111111111111111111111111111111111111111111111111111") ==
            CalculationError::Overflow);
    // A prefix with no digit is the number 0 and a stray letter; a digit that is not one of the
    // base ends the number.
    REQUIRE(FeatherOS::User::Calculate("0x").position == 1);
    REQUIRE(Error("0x") == CalculationError::UnexpectedCharacter);
    REQUIRE(Error("0xg") == CalculationError::UnexpectedCharacter);
    REQUIRE(Error("0b") == CalculationError::UnexpectedCharacter);
    REQUIRE(Error("0b2") == CalculationError::UnexpectedCharacter);
    REQUIRE(FeatherOS::User::Calculate("0b12").position == 3);
    REQUIRE(FeatherOS::User::Calculate("0x1.5").position == 3);
    REQUIRE(Result("0.5") == "0.5");
    REQUIRE(Result("0") == "0");
}

TEST_CASE("calculator bounds the nesting of what it is given")
{
    const std::string open(63, '(');
    const std::string close(63, ')');
    REQUIRE(Result((open + "1" + close).c_str()) == "1");
    REQUIRE(Error((open + "(1" + close + ")").c_str()) == CalculationError::TooDeep);
    REQUIRE(Result((std::string(63, '-') + "1").c_str()) == "-1");
    REQUIRE(Error((std::string(64, '-') + "1").c_str()) == CalculationError::TooDeep);
    REQUIRE(Error(std::string(100000, '(').c_str()) == CalculationError::TooDeep);
    REQUIRE(Error((std::string(100000, '2') + "^").c_str()) == CalculationError::Overflow);
    // The power's exponent counts too.
    std::string chain;
    for (int index = 0; index < 100; ++index)
    {
        chain += "1^";
    }
    REQUIRE(Error((chain + "1").c_str()) == CalculationError::TooDeep);
}

TEST_CASE("calculator writes whole numbers in base 16 and 2")
{
    char text[FeatherOS::User::FormattedBaseLength];
    const auto based = [&](int64_t value, uint32_t base)
    { return FeatherOS::User::FormatBase({value, 1}, base, text); };
    REQUIRE(based(255, 16));
    REQUIRE(std::string(text) == "0xff");
    REQUIRE(based(255, 2));
    REQUIRE(std::string(text) == "0b11111111");
    REQUIRE(based(0, 16));
    REQUIRE(std::string(text) == "0x0");
    REQUIRE(based(0, 2));
    REQUIRE(std::string(text) == "0b0");
    REQUIRE(based(FeatherOS::User::MaximumBaseValue, 16));
    REQUIRE(std::string(text) == "0x1fffffffffffff");
    REQUIRE(based(FeatherOS::User::MaximumBaseValue, 2));
    REQUIRE(std::string(text) == "0b" + std::string(53, '1'));
    REQUIRE(!based(FeatherOS::User::MaximumBaseValue + 1, 16));
    REQUIRE(!based(-1, 16));
    REQUIRE(!based(5, 10));
    REQUIRE(!FeatherOS::User::FormatBase({1, 2}, 16, text));
}
