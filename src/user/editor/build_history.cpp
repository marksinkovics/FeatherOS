#include "build_history.h"

#include "build_timing.h"

#include <stdlib.h>

namespace FeatherOS::Editor
{

namespace
{

constexpr char Header[] = "build-history 1";

bool Number(std::string_view text, uint64_t* value)
{
    if (text.empty() || text.size() > 19)
    {
        return false;
    }
    uint64_t result = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        result = result * 10 + static_cast<uint64_t>(c - '0');
    }
    *value = result;
    return true;
}

} // namespace

void BuildHistory::Add(BuildRecord record)
{
    m_records.insert(m_records.begin(), std::move(record));
    if (m_records.size() > Limit)
    {
        m_records.resize(Limit);
    }
}

const std::vector<BuildRecord>& BuildHistory::Records() const
{
    return m_records;
}

std::string BuildHistory::Serialize() const
{
    std::string text = std::string(Header) + "\n";
    for (const BuildRecord& record : m_records)
    {
        text += std::to_string(record.when) + "\t" + std::to_string(record.ms) + "\t" +
                (record.ok ? "1" : "0") + "\t" + record.config + "\n";
    }
    return text;
}

BuildHistory BuildHistory::Parse(std::string_view text)
{
    BuildHistory history;
    bool first = true;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (first)
        {
            first = false;
            if (line != Header)
            {
                break;
            }
            continue;
        }
        std::string_view fields[4];
        size_t count = 0;
        while (count < 4)
        {
            const size_t tab = line.find('\t');
            fields[count++] = line.substr(0, tab);
            if (tab == std::string_view::npos)
            {
                break;
            }
            line = line.substr(tab + 1);
        }
        uint64_t when = 0;
        uint64_t ms = 0;
        if (count != 4 || !Number(fields[0], &when) || !Number(fields[1], &ms) ||
            (fields[2] != "0" && fields[2] != "1") || fields[3].empty() || fields[3].size() > 16)
        {
            continue;
        }
        if (history.m_records.size() < Limit)
        {
            history.m_records.push_back(
                {static_cast<int64_t>(when), ms, fields[2] == "1", std::string(fields[3])});
        }
    }
    return history;
}

std::string FormatRecord(const BuildRecord& record, const std::string& when_text)
{
    return when_text + "  " + FormatSeconds(record.ms, record.ms >= 10000) + "  " +
           (record.ok ? "ok" : "failed") + "  " + record.config;
}

} // namespace FeatherOS::Editor
