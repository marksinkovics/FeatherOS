#include "libc/tz.h"

namespace FeatherOS::LibC::Tz
{

namespace
{

constexpr int64_t SecondsPerDay = 86400;
constexpr size_t HeaderBytes = 44;

int64_t FloorDivide(int64_t value, int64_t divisor)
{
    const int64_t quotient = value / divisor;
    return (value % divisor != 0 && (value < 0) != (divisor < 0)) ? quotient - 1 : quotient;
}

int64_t DaysFromCivil(int64_t year, int month, int day)
{
    year -= month <= 2 ? 1 : 0;
    const int64_t era = FloorDivide(year, 400);
    const int64_t year_of_era = year - era * 400;
    const int64_t day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int64_t day_of_era =
        year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

int64_t YearFromDays(int64_t days)
{
    days += 719468;
    const int64_t era = FloorDivide(days, 146097);
    const int64_t day_of_era = days - era * 146097;
    const int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t month_part = (5 * day_of_year + 2) / 153;
    const int64_t month = month_part < 10 ? month_part + 3 : month_part - 9;
    return year_of_era + era * 400 + (month <= 2 ? 1 : 0);
}

bool IsLeap(int64_t year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

uint32_t ReadU32(const uint8_t* at)
{
    return (static_cast<uint32_t>(at[0]) << 24) | (static_cast<uint32_t>(at[1]) << 16) |
           (static_cast<uint32_t>(at[2]) << 8) | at[3];
}

int64_t ReadI64(const uint8_t* at)
{
    uint64_t value = 0;
    for (int index = 0; index < 8; ++index)
    {
        value = (value << 8) | at[index];
    }
    return static_cast<int64_t>(value);
}

struct Counts
{
    uint32_t utc_flags;
    uint32_t standard_flags;
    uint32_t leaps;
    uint32_t transitions;
    uint32_t types;
    uint32_t characters;
};

Counts ReadCounts(const uint8_t* header)
{
    return {ReadU32(header + 20), ReadU32(header + 24), ReadU32(header + 28),
            ReadU32(header + 32), ReadU32(header + 36), ReadU32(header + 40)};
}

bool HasHeader(const uint8_t* bytes, size_t size, size_t at, bool want_version)
{
    return size - at >= HeaderBytes && bytes[at] == 'T' && bytes[at + 1] == 'Z' &&
           bytes[at + 2] == 'i' && bytes[at + 3] == 'f' &&
           (!want_version || (bytes[at + 4] >= '2' && bytes[at + 4] <= '9'));
}

bool GoodAbbreviation(const uint8_t* names, uint32_t count, uint32_t at, char* out)
{
    if (at >= count)
    {
        return false;
    }
    uint32_t length = 0;
    while (at + length < count && names[at + length] != 0)
    {
        ++length;
    }
    if (at + length >= count || length < 3 || length > 6)
    {
        return false;
    }
    for (uint32_t index = 0; index < length; ++index)
    {
        out[index] = static_cast<char>(names[at + index]);
    }
    out[length] = '\0';
    return true;
}

class Text
{
public:
    Text(const char* data, size_t length) : m_data(data), m_length(length) {}

    bool End() const
    {
        return m_at >= m_length;
    }
    char Peek() const
    {
        return End() ? '\0' : m_data[m_at];
    }
    void Skip()
    {
        ++m_at;
    }
    bool Take(char wanted)
    {
        if (Peek() != wanted || End())
        {
            return false;
        }
        ++m_at;
        return true;
    }

    bool Name(char (&out)[AbbreviationCapacity])
    {
        size_t length = 0;
        if (Take('<'))
        {
            while (!End() && Peek() != '>')
            {
                if (length >= 6 || !(IsAlnum(Peek()) || Peek() == '+' || Peek() == '-'))
                {
                    return false;
                }
                out[length++] = Peek();
                Skip();
            }
            if (!Take('>'))
            {
                return false;
            }
        }
        else
        {
            while (!End() && ((Peek() >= 'A' && Peek() <= 'Z') || (Peek() >= 'a' && Peek() <= 'z')))
            {
                if (length >= 6)
                {
                    return false;
                }
                out[length++] = Peek();
                Skip();
            }
        }
        out[length] = '\0';
        return length >= 3;
    }

    bool Number(int32_t maximum, int32_t* value)
    {
        int64_t result = 0;
        size_t digits = 0;
        while (!End() && Peek() >= '0' && Peek() <= '9')
        {
            result = result * 10 + (Peek() - '0');
            if (result > maximum)
            {
                return false;
            }
            ++digits;
            Skip();
        }
        *value = static_cast<int32_t>(result);
        return digits > 0;
    }

    // [+-]hh[:mm[:ss]] in seconds; the sign is the text's.
    bool Clock(int32_t maximum_hours, int32_t* seconds)
    {
        int32_t sign = 1;
        if (Peek() == '+' || Peek() == '-')
        {
            sign = Peek() == '-' ? -1 : 1;
            Skip();
        }
        int32_t hours = 0;
        int32_t minutes = 0;
        int32_t secs = 0;
        if (!Number(maximum_hours, &hours))
        {
            return false;
        }
        if (Take(':'))
        {
            if (!Number(59, &minutes))
            {
                return false;
            }
            if (Take(':') && !Number(59, &secs))
            {
                return false;
            }
        }
        *seconds = sign * (hours * 3600 + minutes * 60 + secs);
        return true;
    }

private:
    static bool IsAlnum(char c)
    {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    }

    const char* m_data;
    size_t m_length;
    size_t m_at = 0;
};

bool ParseRule(Text& text, Rule* rule)
{
    int32_t value = 0;
    if (text.Take('M'))
    {
        int32_t month = 0;
        int32_t week = 0;
        int32_t day = 0;
        if (!text.Number(12, &month) || month < 1 || !text.Take('.') || !text.Number(5, &week) ||
            week < 1 || !text.Take('.') || !text.Number(6, &day))
        {
            return false;
        }
        rule->kind = RuleKind::Month;
        rule->month = static_cast<uint16_t>(month);
        rule->week = static_cast<uint16_t>(week);
        rule->day = static_cast<uint16_t>(day);
    }
    else if (text.Take('J'))
    {
        if (!text.Number(365, &value) || value < 1)
        {
            return false;
        }
        rule->kind = RuleKind::Julian1;
        rule->day = static_cast<uint16_t>(value);
    }
    else
    {
        if (!text.Number(365, &value))
        {
            return false;
        }
        rule->kind = RuleKind::Julian0;
        rule->day = static_cast<uint16_t>(value);
    }
    rule->time = 7200;
    if (text.Take('/'))
    {
        return text.Clock(MaxRuleTimeSeconds / 3600, &rule->time);
    }
    return true;
}

void CopyName(char (&to)[AbbreviationCapacity], const char (&from)[AbbreviationCapacity])
{
    for (size_t index = 0; index < AbbreviationCapacity; ++index)
    {
        to[index] = from[index];
    }
}

} // namespace

void Zone::SetUtc()
{
    m_transition_count = 0;
    m_type_count = 0;
    m_has_rules = false;
    m_has_dst = false;
    m_standard = {0, false, "UTC"};
    m_daylight = {0, true, ""};
}

const char* Zone::StandardName() const
{
    return m_standard.abbreviation;
}

const char* Zone::DaylightName() const
{
    return m_daylight.abbreviation;
}

int32_t Zone::StandardOffset() const
{
    return m_standard.offset;
}

bool Zone::ParseFooter(const char* text, size_t length)
{
    Text input(text, length);
    Type standard = {0, false, ""};
    Type daylight = {0, true, ""};
    int32_t offset = 0;
    if (!input.Name(standard.abbreviation) || !input.Clock(24, &offset))
    {
        return false;
    }
    standard.offset = -offset;
    Rule start;
    Rule end;
    bool has_dst = false;
    if (!input.End())
    {
        has_dst = true;
        if (!input.Name(daylight.abbreviation))
        {
            return false;
        }
        daylight.offset = standard.offset + 3600;
        if (!input.End() && input.Peek() != ',')
        {
            if (!input.Clock(24, &offset))
            {
                return false;
            }
            daylight.offset = -offset;
        }
        if (input.Take(','))
        {
            if (!ParseRule(input, &start) || !input.Take(',') || !ParseRule(input, &end))
            {
                return false;
            }
        }
        else
        {
            start = {RuleKind::Month, 3, 2, 0, 7200};
            end = {RuleKind::Month, 11, 1, 0, 7200};
        }
        if (!input.End())
        {
            return false;
        }
    }
    m_standard = standard;
    m_daylight = daylight;
    m_has_dst = has_dst;
    m_has_rules = has_dst;
    m_start = start;
    m_end = end;
    return true;
}

bool Zone::ParsePosix(const char* text)
{
    size_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    if (length > MaxFooterBytes)
    {
        return false;
    }
    Zone parsed;
    if (!parsed.ParseFooter(text, length))
    {
        return false;
    }
    parsed.m_transition_count = 0;
    parsed.m_type_count = 0;
    *this = parsed;
    return true;
}

bool Zone::ParseFile(const uint8_t* bytes, size_t size)
{
    if (size > MaxFileBytes || !HasHeader(bytes, size, 0, true))
    {
        return false;
    }
    const Counts first = ReadCounts(bytes);
    const uint64_t first_length = static_cast<uint64_t>(first.transitions) * 5 +
                                  static_cast<uint64_t>(first.types) * 6 + first.characters +
                                  static_cast<uint64_t>(first.leaps) * 8 + first.standard_flags +
                                  first.utc_flags;
    if (first_length > size - HeaderBytes)
    {
        return false;
    }
    const size_t second = HeaderBytes + static_cast<size_t>(first_length);
    if (!HasHeader(bytes, size, second, true))
    {
        return false;
    }
    const Counts counts = ReadCounts(bytes + second);
    if (counts.transitions > MaxTransitions || counts.types < 1 || counts.types > MaxTypes ||
        counts.characters > 512 || counts.leaps > MaxFileBytes ||
        counts.standard_flags > counts.types || counts.utc_flags > counts.types)
    {
        return false;
    }
    const uint64_t length = static_cast<uint64_t>(counts.transitions) * 9 +
                            static_cast<uint64_t>(counts.types) * 6 + counts.characters +
                            static_cast<uint64_t>(counts.leaps) * 12 + counts.standard_flags +
                            counts.utc_flags;
    const size_t data = second + HeaderBytes;
    if (length > size - data)
    {
        return false;
    }
    const size_t footer_at = data + static_cast<size_t>(length);

    Zone parsed;
    const uint8_t* at = bytes + data;
    int64_t previous = 0;
    for (uint32_t index = 0; index < counts.transitions; ++index)
    {
        parsed.m_transitions[index] = ReadI64(at + static_cast<size_t>(index) * 8);
        if (index > 0 && parsed.m_transitions[index] <= previous)
        {
            return false;
        }
        previous = parsed.m_transitions[index];
    }
    at += static_cast<size_t>(counts.transitions) * 8;
    for (uint32_t index = 0; index < counts.transitions; ++index)
    {
        if (at[index] >= counts.types)
        {
            return false;
        }
        parsed.m_indices[index] = at[index];
    }
    at += counts.transitions;
    const uint8_t* types = at;
    const uint8_t* names = at + static_cast<size_t>(counts.types) * 6;
    for (uint32_t index = 0; index < counts.types; ++index)
    {
        const uint8_t* entry = types + static_cast<size_t>(index) * 6;
        const auto offset = static_cast<int32_t>(ReadU32(entry));
        if (offset > MaxOffsetSeconds || offset < -MaxOffsetSeconds || entry[4] > 1)
        {
            return false;
        }
        Type& type = parsed.m_types[index];
        type.offset = offset;
        type.dst = entry[4] == 1;
        if (!GoodAbbreviation(names, counts.characters, entry[5], type.abbreviation))
        {
            return false;
        }
    }
    parsed.m_transition_count = counts.transitions;
    parsed.m_type_count = counts.types;
    parsed.m_standard = parsed.m_types[0];
    parsed.m_standard.dst = false;

    if (footer_at >= size || bytes[footer_at] != '\n')
    {
        return false;
    }
    size_t footer_end = footer_at + 1;
    while (footer_end < size && bytes[footer_end] != '\n')
    {
        ++footer_end;
    }
    if (footer_end >= size || footer_end - footer_at - 1 > MaxFooterBytes)
    {
        return false;
    }
    if (footer_end - footer_at - 1 > 0)
    {
        char text[MaxFooterBytes + 1];
        const size_t footer_length = footer_end - footer_at - 1;
        for (size_t index = 0; index < footer_length; ++index)
        {
            text[index] = static_cast<char>(bytes[footer_at + 1 + index]);
        }
        text[footer_length] = '\0';
        Zone rules;
        if (!rules.ParseFooter(text, footer_length))
        {
            return false;
        }
        parsed.m_standard = rules.m_standard;
        parsed.m_daylight = rules.m_daylight;
        parsed.m_has_dst = rules.m_has_dst;
        parsed.m_has_rules = rules.m_has_rules;
        parsed.m_start = rules.m_start;
        parsed.m_end = rules.m_end;
    }
    *this = parsed;
    return true;
}

Local Zone::FromType(const Type& type) const
{
    Local local;
    local.offset = type.offset;
    local.dst = type.dst;
    CopyName(local.abbreviation, type.abbreviation);
    return local;
}

int64_t Zone::RuleInstant(const Rule& rule, int64_t year, int32_t offset) const
{
    const int64_t january = DaysFromCivil(year, 1, 1);
    int64_t day = 0;
    if (rule.kind == RuleKind::Julian1)
    {
        day = january + rule.day - 1 + (IsLeap(year) && rule.day >= 60 ? 1 : 0);
    }
    else if (rule.kind == RuleKind::Julian0)
    {
        day = january + rule.day;
    }
    else
    {
        const int64_t first = DaysFromCivil(year, rule.month, 1);
        const int64_t next = rule.month == 12 ? DaysFromCivil(year + 1, 1, 1)
                                              : DaysFromCivil(year, rule.month + 1, 1);
        const int64_t weekday = ((first + 4) % 7 + 7) % 7;
        day = first + ((rule.day - weekday + 7) % 7) + static_cast<int64_t>(rule.week - 1) * 7;
        while (day >= next)
        {
            day -= 7;
        }
    }
    return day * SecondsPerDay + rule.time - offset;
}

Local Zone::FromRules(int64_t utc) const
{
    if (!m_has_dst)
    {
        return FromType(m_standard);
    }
    const int64_t year = YearFromDays(FloorDivide(utc + m_standard.offset, SecondsPerDay));
    const int64_t start = RuleInstant(m_start, year, m_standard.offset);
    const int64_t end = RuleInstant(m_end, year, m_daylight.offset);
    const bool dst = start < end ? (utc >= start && utc < end) : (utc >= start || utc < end);
    return FromType(dst ? m_daylight : m_standard);
}

Local Zone::At(int64_t utc) const
{
    if (m_transition_count == 0)
    {
        return m_has_rules ? FromRules(utc) : FromType(m_type_count > 0 ? m_types[0] : m_standard);
    }
    if (utc < m_transitions[0])
    {
        return FromType(m_types[0]);
    }
    uint32_t low = 0;
    uint32_t high = m_transition_count;
    while (high - low > 1)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (m_transitions[middle] <= utc)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    if (low == m_transition_count - 1 && m_has_rules)
    {
        return FromRules(utc);
    }
    return FromType(m_types[m_indices[low]]);
}

int64_t Zone::FromLocal(int64_t local, int is_dst) const
{
    const int32_t before = At(local - SecondsPerDay).offset;
    const int32_t after = At(local + SecondsPerDay).offset;
    int64_t found[2];
    int count = 0;
    const int32_t candidates[2] = {before, after};
    for (int32_t candidate : candidates)
    {
        const int64_t utc = local - candidate;
        if (At(utc).offset == candidate && (count == 0 || found[0] != utc))
        {
            found[count++] = utc;
        }
        if (before == after)
        {
            break;
        }
    }
    if (count == 0)
    {
        return local - before;
    }
    if (count == 2)
    {
        if (is_dst >= 0)
        {
            for (int index = 0; index < 2; ++index)
            {
                if (At(found[index]).dst == (is_dst > 0))
                {
                    return found[index];
                }
            }
        }
        return found[0] < found[1] ? found[0] : found[1];
    }
    return found[0];
}

bool ValidZoneName(const char* name)
{
    size_t length = 0;
    for (; name[length] != '\0'; ++length)
    {
        const char c = name[length];
        const bool good = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                          (c >= 'a' && c <= 'z') || c == '_' || c == '+' || c == '-' || c == '/';
        if (!good || length >= 64)
        {
            return false;
        }
    }
    return length > 0 && name[0] != '/';
}

} // namespace FeatherOS::LibC::Tz
