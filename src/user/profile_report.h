#ifndef FEATHEROS_USER_PROFILE_REPORT_H
#define FEATHEROS_USER_PROFILE_REPORT_H

#include "user/profile_abi.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::Profile
{

// Names a link-time address (an absolute address minus the image base).
class Symbolizer
{
public:
    virtual ~Symbolizer() = default;
    virtual std::string Name(uint64_t file_address) const = 0;
};

// A sorted table of function start addresses; the name of an address is that of the last start at
// or below it, or its hexadecimal form below the first.
class TableSymbolizer : public Symbolizer
{
public:
    void Add(uint64_t address, const std::string& name);
    // Call once after the last Add.
    void Finish();
    std::string Name(uint64_t file_address) const override;

private:
    std::vector<std::pair<uint64_t, std::string>> entries_;
};

struct Profile
{
    User::ProfileFileHeader header;
    std::vector<User::ProfileRecord> records;
};

std::vector<uint8_t> Serialize(const Profile& profile);
// False for a short file, a wrong magic or a record count the file cannot hold.
bool Parse(const uint8_t* bytes, size_t size, Profile* profile);

struct Entry
{
    std::string name;
    uint64_t self = 0;
    // Samples whose stack holds the function at least once.
    uint64_t inclusive = 0;
};

// Sorted by self, then name; the callers' addresses are looked up one byte below the return
// address, the sample's own at the address.
std::vector<Entry> Aggregate(const Profile& profile, const Symbolizer& symbols);

// "samples N", then the top `count` by self time and by inclusive time, one line each with the
// count and its share.
std::string FormatTop(const std::vector<Entry>& entries, uint64_t total, size_t count);

// The call tree from the outermost caller down, children by count, nodes under `minimum_percent`
// of the samples left out, at most `maximum_depth` deep.
std::string FormatTree(const Profile& profile, const Symbolizer& symbols, double minimum_percent,
                       size_t maximum_depth);

// One line per distinct stack for tools/profile_symbolize.py: "fprof-stack <count> <hex> ...".
std::string FormatStacks(const Profile& profile);

} // namespace FeatherOS::Profile

#endif
