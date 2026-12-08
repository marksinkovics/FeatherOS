#include <catch2/catch_test_macros.hpp>

#include "user/apps/calc/keypad.h"

#include <string>

using namespace FeatherOS::CalcApp;
using FeatherOS::User::Rational;

namespace
{

bool KeyOf(char c, Key* key)
{
    if (c >= '0' && c <= '9')
    {
        *key = static_cast<Key>(c - '0');
        return true;
    }
    switch (c)
    {
    case '.':
        *key = Key::Point;
        return true;
    case 'C':
        *key = Key::Clear;
        return true;
    case 'n':
        *key = Key::Negate;
        return true;
    case '%':
        *key = Key::Percent;
        return true;
    case '/':
        *key = Key::Divide;
        return true;
    case '*':
        *key = Key::Multiply;
        return true;
    case '-':
        *key = Key::Subtract;
        return true;
    case '+':
        *key = Key::Add;
        return true;
    case '=':
        *key = Key::Equals;
        return true;
    case 'b':
        *key = Key::Backspace;
        return true;
    default:
        return false;
    }
}

std::string Run(Keypad& pad, const std::string& keys)
{
    for (const char c : keys)
    {
        Key key;
        REQUIRE(KeyOf(c, &key));
        pad.Press(key);
    }
    return pad.Display();
}

std::string Run(const std::string& keys)
{
    Keypad pad;
    return Run(pad, keys);
}

struct Case
{
    const char* keys;
    const char* display;
};

constexpr Case Generated[] = {
#include "calc_cases.inc"
};

} // namespace

TEST_CASE("keypad: 500 sequences match the display Python's fractions computed", "[keypad]")
{
    static_assert(sizeof(Generated) / sizeof(Generated[0]) == 500);
    for (const Case& generated : Generated)
    {
        INFO(generated.keys);
        CHECK(Run(generated.keys) == generated.display);
    }
}

TEST_CASE("keypad: the prototype's sequences", "[keypad]")
{
    CHECK(Run("") == "0");
    CHECK(Run("12*12=") == "144");
    CHECK(Run("2+3*4=") == "20");
    CHECK(Run("5+") == "5");
    CHECK(Run("5+6") == "6");
    CHECK(Run("5+6+") == "11");
    CHECK(Run("007") == "7");
    CHECK(Run("0.5") == "0.5");
    CHECK(Run(".5") == "0.5");
    CHECK(Run("1.2.3") == "1.23");
    CHECK(Run("5+=") == "5");
    CHECK(Run("9-3==") == "6");
    CHECK(Run("5*=") == "5");
    CHECK(Run("5=7=") == "7");
    CHECK(Run("8+2=3=") == "3");
    CHECK(Run("50%") == "0.5");
    CHECK(Run("5+50%=") == "5.5");
    CHECK(Run("5%7") == "7");
    CHECK(Run("5n") == "-5");
    CHECK(Run("5nn") == "5");
    CHECK(Run("0n") == "0");
    CHECK(Run("5n+3=") == "-2");
    CHECK(Run("123b") == "12");
    CHECK(Run("1b") == "0");
    CHECK(Run("5nb") == "0");
    CHECK(Run("5+b") == "5");
    CHECK(Run("12=b") == "12");
}

TEST_CASE("keypad: values are exact fractions", "[keypad]")
{
    CHECK(Run("0.1+0.2=") == "0.3");
    CHECK(Run("1/3*3=") == "1");
    CHECK(Run("1/3=") == "0.3333333333");
    CHECK(Run("2/3=") == "0.6666666667");
    CHECK(Run("0.1*3=") == "0.3");
    CHECK(Run("1/8=") == "0.125");
    CHECK(Run("1/3+2/3=") == "0.7777777778");
    CHECK(Run("1/3+2=") == "2.333333333");
    CHECK(Run("1/3+2=*3=") == "7");
    CHECK(Run("0.3-0.1-0.2=") == "0");
}

TEST_CASE("keypad: division by zero is Error until Clear", "[keypad]")
{
    Keypad pad;
    CHECK(Run(pad, "5/0=") == "Error");
    CHECK(pad.Error());
    CHECK(Run(pad, "123+b.n%=") == "Error");
    CHECK(Run(pad, "C") == "0");
    CHECK_FALSE(pad.Error());
    CHECK(Run(pad, "2+3=") == "5");
    CHECK(Run("5/0+") == "Error");
    CHECK(Run("0/0=") == "Error");
    CHECK(Run("0/5=") == "0");
}

TEST_CASE("keypad: Clear forgets the operator and the accumulator", "[keypad]")
{
    CHECK(Run("5+3C=") == "0");
    CHECK(Run("5+3C7=") == "7");
}

TEST_CASE("keypad: an entry holds ten digits", "[keypad]")
{
    CHECK(Run("12345678901234") == "1234567890");
    CHECK(Run("0.123456789012") == "0.123456789");
    CHECK(Run("1234567890.") == "1234567890");
    CHECK(Run("1234567890+1=") == "1234567891");
    CHECK(Run("1234567890b") == "123456789");
}

TEST_CASE("keypad: results show ten significant digits", "[keypad]")
{
    CHECK(Run("99999*99999=") == "9999800001");
    CHECK(Run("1/7=") == "0.1428571429");
    CHECK(Run("100/7=") == "14.28571429");
    CHECK(Run("1000000/7=") == "142857.1429");
    CHECK(Run("9999999999+1=") == "1e+10");
    CHECK(Run("9999999999*3=") == "3e+10");
    CHECK(Run("9999999999*9999=") == "9.998999999e+13");
    CHECK(Run("1/10000=") == "0.0001");
    CHECK(Run("1/100000=") == "1e-5");
    CHECK(Run("1/30000=") == "3.333333333e-5");
    CHECK(Run("1/3n=") == "-0.3333333333");
    CHECK(Run("2.5-5=") == "-2.5");
}

TEST_CASE("keypad: Format rounds half away from zero on ten digits", "[keypad]")
{
    CHECK(Keypad::Format(Rational{0, 1}) == "0");
    CHECK(Keypad::Format(Rational{-5, 2}) == "-2.5");
    CHECK(Keypad::Format(Rational{99999999995, 10}) == "1e+10");
    CHECK(Keypad::Format(Rational{99999999999, 10}) == "1e+10");
    CHECK(Keypad::Format(Rational{12345678905, 10}) == "1234567891");
    CHECK(Keypad::Format(Rational{12345678904, 10}) == "1234567890");
    CHECK(Keypad::Format(Rational{-12345678905, 10}) == "-1234567891");
    CHECK(Keypad::Format(Rational{1, 100000000000000000}) == "1e-17");
    CHECK(Keypad::Format(Rational{INT64_C(9000000000000000000), 1}) == "9e+18");
    CHECK(Keypad::Format(Rational{INT64_C(9223372036854775807), 1}) == "9.223372037e+18");
    CHECK(Keypad::Format(Rational{INT64_C(12345678901), 1}) == "1.23456789e+10");
}

TEST_CASE("keypad: a result that does not fit is Error", "[keypad]")
{
    CHECK(Run("9999999999*9999999999*9999999999=") == "Error");
    CHECK(Run("1/9999999999/9999999999/9999999999=") == "Error");
}

TEST_CASE("keypad: the twenty keys are distinct", "[keypad]")
{
    CHECK(static_cast<size_t>(Key::Backspace) + 1 == KeyCount);
}
