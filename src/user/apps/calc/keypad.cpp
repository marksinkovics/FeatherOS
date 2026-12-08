#include "keypad.h"

#include <algorithm>

namespace FeatherOS::CalcApp
{

namespace
{

using User::Rational;

constexpr int PlainLowestExponent = -4;

size_t CountDigits(const std::string& text)
{
    return static_cast<size_t>(
        std::count_if(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }));
}

// The entry is at most ten digits, so the numerator and 10^places fit.
Rational Parse(const std::string& text)
{
    int64_t numerator = 0;
    int64_t denominator = 1;
    bool after_point = false;
    for (const char c : text)
    {
        if (c == '.')
        {
            after_point = true;
        }
        else if (c >= '0' && c <= '9')
        {
            numerator = numerator * 10 + (c - '0');
            denominator = after_point ? denominator * 10 : denominator;
        }
    }
    Rational value;
    User::CalculatorDetail::Make(text[0] == '-' ? -numerator : numerator, denominator, &value);
    return value;
}

} // namespace

const std::string& Keypad::Display() const
{
    return m_text;
}

bool Keypad::Error() const
{
    return m_error;
}

std::string Keypad::Format(const Rational& value)
{
    if (value.numerator == 0)
    {
        return "0";
    }
    const bool negative = value.numerator < 0;
    const uint64_t magnitude = User::CalculatorDetail::Magnitude(value.numerator);
    const uint64_t denominator = static_cast<uint64_t>(value.denominator);
    std::string whole = std::to_string(magnitude / denominator);
    uint64_t remainder = magnitude % denominator;

    // One digit more than shown decides the rounding.
    std::string digits;
    int exponent = 0;
    if (whole != "0")
    {
        digits = whole.substr(0, EntryDigits + 1);
        exponent = static_cast<int>(whole.size()) - 1;
    }
    else
    {
        exponent = -1;
    }
    // The remainder is below the denominator (at most 10^17), so ten times it fits.
    while (digits.size() < EntryDigits + 1)
    {
        remainder *= 10;
        const char digit = static_cast<char>('0' + remainder / denominator);
        remainder %= denominator;
        if (digits.empty() && digit == '0')
        {
            --exponent;
            continue;
        }
        digits += digit;
    }
    const bool round_up = digits[EntryDigits] >= '5';
    digits.resize(EntryDigits);
    if (round_up)
    {
        size_t at = EntryDigits;
        while (at > 0 && digits[at - 1] == '9')
        {
            digits[--at] = '0';
        }
        if (at == 0)
        {
            digits[0] = '1';
            ++exponent;
        }
        else
        {
            ++digits[at - 1];
        }
    }
    while (digits.size() > 1 && digits.back() == '0')
    {
        digits.pop_back();
    }

    std::string text = negative ? "-" : "";
    if (exponent >= static_cast<int>(EntryDigits) || exponent < PlainLowestExponent)
    {
        text += digits[0];
        if (digits.size() > 1)
        {
            text += '.';
            text.append(digits, 1, std::string::npos);
        }
        text += exponent < 0 ? "e-" : "e+";
        text += std::to_string(exponent < 0 ? -exponent : exponent);
    }
    else if (exponent >= 0)
    {
        const size_t integer_digits = static_cast<size_t>(exponent) + 1;
        if (digits.size() <= integer_digits)
        {
            text += digits;
            text.append(integer_digits - digits.size(), '0');
        }
        else
        {
            text.append(digits, 0, integer_digits);
            text += '.';
            text.append(digits, integer_digits, std::string::npos);
        }
    }
    else
    {
        text += "0.";
        text.append(static_cast<size_t>(-exponent - 1), '0');
        text += digits;
    }
    return text;
}

void Keypad::SetText(std::string text)
{
    m_text = std::move(text);
    m_value = Parse(m_text);
}

void Keypad::Fail()
{
    m_error = true;
    m_text = "Error";
}

void Keypad::Press(Key key)
{
    if (key == Key::Clear)
    {
        *this = Keypad();
        return;
    }
    if (m_error)
    {
        return;
    }
    switch (key)
    {
    case Key::Point:
        Point();
        break;
    case Key::Negate:
        Negate();
        break;
    case Key::Percent:
        Percent();
        break;
    case Key::Backspace:
        Backspace();
        break;
    case Key::Divide:
    case Key::Multiply:
    case Key::Subtract:
    case Key::Add:
    case Key::Equals:
        Apply(key);
        break;
    default:
        Digit(static_cast<uint8_t>(key));
        break;
    }
}

void Keypad::Digit(uint8_t digit)
{
    const char character = static_cast<char>('0' + digit);
    if (m_fresh || m_replace || m_text == "0")
    {
        SetText(std::string(1, character));
    }
    else if (CountDigits(m_text) < EntryDigits)
    {
        SetText(m_text + character);
    }
    m_fresh = false;
    m_replace = false;
}

void Keypad::Point()
{
    if (m_fresh || m_replace)
    {
        SetText("0.");
    }
    else if (m_text.find('.') == std::string::npos && CountDigits(m_text) < EntryDigits)
    {
        SetText(m_text + ".");
    }
    m_fresh = false;
    m_replace = false;
}

void Keypad::Negate()
{
    if (m_value.numerator == 0)
    {
        return;
    }
    m_value.numerator = -m_value.numerator;
    if (m_text[0] == '-')
    {
        m_text.erase(0, 1);
    }
    else
    {
        m_text.insert(0, "-");
    }
}

void Keypad::Percent()
{
    Rational result;
    if (!User::CalculatorDetail::Multiply(m_value, Rational{1, 100}, &result))
    {
        Fail();
        return;
    }
    m_value = result;
    m_text = Format(m_value);
    m_replace = true;
}

void Keypad::Backspace()
{
    if (m_fresh || m_replace)
    {
        return;
    }
    m_text.pop_back();
    if (m_text.empty() || m_text == "-")
    {
        m_text = "0";
    }
    m_value = Parse(m_text);
}

bool Keypad::Compute(Rational* result) const
{
    using namespace User::CalculatorDetail;
    switch (m_operator)
    {
    case Operator::Add:
        return Add(m_accumulator, m_value, result);
    case Operator::Subtract:
        return Add(m_accumulator, Rational{-m_value.numerator, m_value.denominator}, result);
    case Operator::Multiply:
        return Multiply(m_accumulator, m_value, result);
    case Operator::Divide:
    {
        Rational inverse;
        return m_value.numerator != 0 && Make(m_value.denominator, m_value.numerator, &inverse) &&
               Multiply(m_accumulator, inverse, result);
    }
    case Operator::None:
        break;
    }
    return false;
}

void Keypad::Apply(Key key)
{
    if (m_operator != Operator::None && !m_fresh)
    {
        Rational result;
        if (!Compute(&result))
        {
            Fail();
            return;
        }
        m_value = result;
        m_text = Format(m_value);
    }
    m_accumulator = m_value;
    switch (key)
    {
    case Key::Add:
        m_operator = Operator::Add;
        break;
    case Key::Subtract:
        m_operator = Operator::Subtract;
        break;
    case Key::Multiply:
        m_operator = Operator::Multiply;
        break;
    case Key::Divide:
        m_operator = Operator::Divide;
        break;
    default:
        m_operator = Operator::None;
        break;
    }
    m_fresh = true;
    m_replace = false;
}

} // namespace FeatherOS::CalcApp
