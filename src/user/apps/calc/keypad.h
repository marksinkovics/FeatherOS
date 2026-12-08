#ifndef FEATHEROS_USER_APPS_CALC_KEYPAD_H
#define FEATHEROS_USER_APPS_CALC_KEYPAD_H

#include "user/calculator.h"

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace FeatherOS::CalcApp
{

// The prototype's twenty keys; the digits are their own values.
enum class Key : uint8_t
{
    Digit0,
    Digit1,
    Digit2,
    Digit3,
    Digit4,
    Digit5,
    Digit6,
    Digit7,
    Digit8,
    Digit9,
    Point,
    Clear,
    Negate,
    Percent,
    Divide,
    Multiply,
    Subtract,
    Add,
    Equals,
    Backspace,
};

constexpr size_t KeyCount = 20;

// The most digits one entry holds, and the significant digits a display shows.
constexpr size_t EntryDigits = 10;

// The prototype's `renderCalc` as a machine (design M44 1.8, D38): the entry, the value of the
// last operand, the pending operator, and whether the next digit starts a new entry. Values are
// exact fractions, so 0.1 + 0.2 shows 0.3; an operation that does not fit or divides by zero
// shows "Error" until Clear, and every other key is ignored meanwhile.
class Keypad
{
public:
    void Press(Key key);

    const std::string& Display() const;
    bool Error() const;

    // At most EntryDigits significant digits, rounded half away from zero, without trailing
    // zeros; a magnitude from 1e-4 up to 1e10 (exclusive) in plain digits, anything else, as
    // "1.5e+12" or "2.5e-7".
    static std::string Format(const User::Rational& value);

private:
    enum class Operator : uint8_t
    {
        None,
        Add,
        Subtract,
        Multiply,
        Divide,
    };

    void Digit(uint8_t digit);
    void Point();
    void Negate();
    void Percent();
    void Backspace();
    void Apply(Key key);
    void SetText(std::string text);
    void Fail();
    bool Compute(User::Rational* result) const;

    std::string m_text = "0";
    User::Rational m_value;
    User::Rational m_accumulator;
    Operator m_operator = Operator::None;
    // The next digit starts a new entry, and an operator does not combine yet.
    bool m_fresh = true;
    // The next digit starts a new entry although the displayed number is still the operand.
    bool m_replace = false;
    bool m_error = false;
};

} // namespace FeatherOS::CalcApp

#endif
