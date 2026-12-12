#ifndef FEATHEROS_LIBC_TZ_H
#define FEATHEROS_LIBC_TZ_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::LibC::Tz
{

// Fixed capacities: a file or string beyond them is refused, so a zone needs no allocation.
constexpr size_t MaxTransitions = 512;
constexpr size_t MaxTypes = 64;
constexpr size_t MaxFileBytes = 16 * 1024;
constexpr size_t MaxFooterBytes = 128;
constexpr size_t AbbreviationCapacity = 8;
constexpr int32_t MaxOffsetSeconds = 26 * 3600;
constexpr int32_t MaxRuleTimeSeconds = 167 * 3600;

enum class RuleKind : uint8_t
{
    Month,   // Mm.w.d
    Julian1, // Jn, 1 to 365, February 29 never counted
    Julian0, // n, 0 to 365, February 29 counted
};

struct Rule
{
    RuleKind kind = RuleKind::Month;
    uint16_t month = 0;
    uint16_t week = 0;
    uint16_t day = 0;
    int32_t time = 7200;
};

struct Local
{
    int32_t offset = 0;
    bool dst = false;
    char abbreviation[AbbreviationCapacity] = "UTC";
};

class Zone
{
public:
    void SetUtc();
    // A TZif file of version 2 or later, with its footer.
    bool ParseFile(const uint8_t* bytes, size_t size);
    // A POSIX TZ string: "std offset [dst [offset] [,start[/time],end[/time]]]".
    bool ParsePosix(const char* text);

    Local At(int64_t utc) const;
    // The instant of a local reading, given as seconds as if the reading were UTC. In a repeated
    // hour `is_dst` picks (negative: the earlier); in a skipped hour the instant after the gap.
    int64_t FromLocal(int64_t local, int is_dst) const;

    const char* StandardName() const;
    const char* DaylightName() const;
    int32_t StandardOffset() const;

private:
    struct Type
    {
        int32_t offset;
        bool dst;
        char abbreviation[AbbreviationCapacity];
    };

    bool ParseFooter(const char* text, size_t length);
    Local FromType(const Type& type) const;
    Local FromRules(int64_t utc) const;
    int64_t RuleInstant(const Rule& rule, int64_t year, int32_t offset) const;

    uint32_t m_transition_count = 0;
    uint32_t m_type_count = 0;
    int64_t m_transitions[MaxTransitions] = {};
    uint8_t m_indices[MaxTransitions] = {};
    Type m_types[MaxTypes] = {};
    bool m_has_rules = false;
    bool m_has_dst = false;
    Type m_standard = {0, false, "UTC"};
    Type m_daylight = {0, true, ""};
    Rule m_start;
    Rule m_end;
};

bool ValidZoneName(const char* name);

} // namespace FeatherOS::LibC::Tz

#endif
