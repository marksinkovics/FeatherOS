#ifndef FEATHEROS_USER_EDITOR_BUILD_HISTORY_H
#define FEATHEROS_USER_EDITOR_BUILD_HISTORY_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Editor
{

struct BuildRecord
{
    int64_t when = 0;
    uint64_t ms = 0;
    bool ok = true;
    std::string config;
};

// The last builds of one root, most recent first.
class BuildHistory
{
public:
    static constexpr size_t Limit = 20;

    void Add(BuildRecord record);
    const std::vector<BuildRecord>& Records() const;

    std::string Serialize() const;
    static BuildHistory Parse(std::string_view text);

private:
    std::vector<BuildRecord> m_records;
};

// "05-12 14:03  190 s  ok  Debug"; `when_text` is the record's time as the caller shows it.
std::string FormatRecord(const BuildRecord& record, const std::string& when_text);

} // namespace FeatherOS::Editor

#endif
