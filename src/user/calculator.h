#ifndef FEATHEROS_USER_CALCULATOR_H
#define FEATHEROS_USER_CALCULATOR_H

#include <stdint.h>

// Exact arithmetic on fractions, because user programs build without floating-point registers.
namespace FeatherOS::User
{

struct Rational
{
    int64_t numerator = 0;
    // Always positive, and coprime with the numerator.
    int64_t denominator = 1;
};

enum class CalculationError : uint8_t
{
    None,
    UnexpectedCharacter,
    UnexpectedEnd,
    DivisionByZero,
    Overflow,
    // An exponent that is not a whole number from -63 to 63.
    BadExponent,
    TooDeep,
};

struct Calculation
{
    CalculationError error;
    Rational value;
    // Where an UnexpectedCharacter error was found.
    uint32_t position;
};

namespace CalculatorDetail
{

// Larger denominators could overflow while FormatRational divides out decimal digits.
constexpr int64_t MaximumDenominator = 1000000000000000000 / 10;

uint64_t Magnitude(int64_t value);
int64_t GreatestCommonDivisor(int64_t left, int64_t right);
bool Make(int64_t numerator, int64_t denominator, Rational* result);
bool Add(const Rational& left, const Rational& right, Rational* result);
bool Multiply(const Rational& left, const Rational& right, Rational* result);
bool Remainder(const Rational& left, const Rational& right, Rational* result);
bool Raise(const Rational& base, int64_t exponent, Rational* result);

constexpr uint32_t MaximumDepth = 64;
constexpr int64_t MaximumExponent = 63;

// Recursive descent over: expression = term (('+' | '-') term)*,
// term = unary (('*' | '/' | '%') unary)*, unary = ('+' | '-') unary | power,
// power = atom ('^' unary)?, atom = number | '(' expression ')'.
// As in the prototype, '^' ends the right side at a unary, so -2^2 is -4 and 2^-1 is 1/2.
class Parser
{
public:
    explicit Parser(const char* text);
    Calculation Run();

private:
    const char* m_text;
    uint32_t m_position = 0;
    uint32_t m_depth = 0;
    CalculationError m_error = CalculationError::None;

    char Peek();
    bool Fail(CalculationError error);
    bool Expression(Rational* value);
    bool Term(Rational* value);
    bool Unary(Rational* value);
    bool Power(Rational* value);
    bool Atom(Rational* value);
    bool Number(Rational* value);
    bool RadixNumber(Rational* value, uint32_t radix);
};

} // namespace CalculatorDetail

Calculation Calculate(const char* text);

// Sign, 19 integer digits, a point, six decimals, and a terminator.
constexpr uint32_t FormattedRationalLength = 28;

// Writes a decimal rounded to six places, without trailing zeros.
void FormatRational(const Rational& value, char (&buffer)[FormattedRationalLength]);

// "0x" or "0b", then 53 binary digits at most, and a terminator.
constexpr uint32_t FormattedBaseLength = 2 + 53 + 1;
// The largest whole number written in base 16 and 2 (2^53 - 1, the prototype's safe integers).
constexpr int64_t MaximumBaseValue = (int64_t{1} << 53) - 1;

// For a whole number from 0 to MaximumBaseValue only; false for any other value.
bool FormatBase(const Rational& value, uint32_t base, char (&buffer)[FormattedBaseLength]);

} // namespace FeatherOS::User

#endif
