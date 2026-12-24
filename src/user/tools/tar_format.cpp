#include "tar_format.h"

#include <stdlib.h>
#include <string.h>

namespace FeatherOS::User::Tools
{

namespace
{

constexpr size_t Block = 512;

void PutOctal(char* field, size_t width, uint64_t value)
{
    for (size_t i = width - 1; i-- > 0;)
    {
        field[i] = static_cast<char>('0' + (value & 7));
        value >>= 3;
    }
    field[width - 1] = '\0';
}

uint64_t GetOctal(const char* field, size_t width)
{
    if ((static_cast<unsigned char>(field[0]) & 0x80) != 0)
    {
        uint64_t value = static_cast<unsigned char>(field[0]) & 0x7f;
        for (size_t i = 1; i < width; ++i)
        {
            value = (value << 8) | static_cast<unsigned char>(field[i]);
        }
        return value;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < width && field[i] != '\0'; ++i)
    {
        if (field[i] >= '0' && field[i] <= '7')
        {
            value = (value << 3) | static_cast<uint64_t>(field[i] - '0');
        }
        else if (field[i] != ' ')
        {
            break;
        }
    }
    return value;
}

std::string FieldText(const char* field, size_t width)
{
    return std::string(field, strnlen(field, width));
}

void Checksum(char* header)
{
    memset(header + 148, ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < Block; ++i)
    {
        sum += static_cast<unsigned char>(header[i]);
    }
    char text[8];
    PutOctal(text, 7, sum);
    memcpy(header + 148, text, 6);
    header[154] = '\0';
    header[155] = ' ';
}

std::string PaxRecord(const std::string& key, const std::string& value)
{
    const std::string body = " " + key + "=" + value + "\n";
    size_t length = body.size() + 1;
    while (std::to_string(length).size() + body.size() != length)
    {
        length = std::to_string(length).size() + body.size();
    }
    return std::to_string(length) + body;
}

std::string RawHeader(const std::string& name, const std::string& prefix, const TarEntry& entry,
                      char type, uint64_t size, const std::string& link)
{
    char header[Block];
    memset(header, 0, sizeof(header));
    // NOLINTBEGIN(bugprone-not-null-terminated-result)
    memcpy(header, name.data(), std::min<size_t>(name.size(), 100));
    PutOctal(header + 100, 8, entry.mode & 07777);
    PutOctal(header + 108, 8, entry.uid & 07777777);
    PutOctal(header + 116, 8, entry.gid & 07777777);
    PutOctal(header + 124, 12, size);
    PutOctal(header + 136, 12, entry.mtime < 0 ? 0 : static_cast<uint64_t>(entry.mtime));
    header[156] = type;
    memcpy(header + 157, link.data(), std::min<size_t>(link.size(), 100));
    memcpy(header + 257,
           "ustar\0"
           "00",
           8);
    memcpy(header + 345, prefix.data(), std::min<size_t>(prefix.size(), 155));
    // NOLINTEND(bugprone-not-null-terminated-result)
    Checksum(header);
    return std::string(header, Block);
}

} // namespace

std::string TarPadding(uint64_t size)
{
    return std::string((Block - size % Block) % Block, '\0');
}

std::string TarEnd()
{
    return std::string(2 * Block, '\0');
}

std::string TarHeader(const TarEntry& entry)
{
    std::string name = entry.name;
    if (entry.type == '5' && (name.empty() || name.back() != '/'))
    {
        name += '/';
    }
    std::string prefix;
    std::string out;
    std::string pax;
    if (name.size() > 100)
    {
        size_t slash = name.rfind('/', std::min<size_t>(name.size() - 2, 155));
        while (slash != std::string::npos && name.size() - slash - 1 > 100)
        {
            slash = slash == 0 ? std::string::npos : name.rfind('/', slash - 1);
        }
        if (slash != std::string::npos && slash <= 155 && slash > 0)
        {
            prefix = name.substr(0, slash);
            name = name.substr(slash + 1);
        }
        else
        {
            pax += PaxRecord("path", name);
            name = name.substr(0, 100);
        }
    }
    if (entry.link.size() > 100)
    {
        pax += PaxRecord("linkpath", entry.link);
    }
    if (!pax.empty())
    {
        TarEntry meta;
        meta.mode = 0644;
        meta.mtime = entry.mtime;
        out += RawHeader("PaxHeader/" + name.substr(0, 80), "", meta, 'x', pax.size(), "");
        out += pax;
        out += TarPadding(pax.size());
    }
    const bool has_data = entry.type == '0';
    out += RawHeader(name, prefix, entry, entry.type, has_data ? entry.size : 0, entry.link);
    return out;
}

bool TarParse(const std::string& archive, std::vector<TarEntry>* entries, std::string* error)
{
    size_t at = 0;
    std::string long_name;
    std::string long_link;
    std::string pax_path;
    std::string pax_link;
    uint64_t pax_size = 0;
    bool have_pax_size = false;
    while (at + Block <= archive.size())
    {
        const char* header = archive.data() + at;
        bool empty = true;
        for (size_t i = 0; i < Block && empty; ++i)
        {
            empty = header[i] == '\0';
        }
        if (empty)
        {
            return true;
        }
        char copy[Block];
        memcpy(copy, header, Block);
        const uint64_t stored = GetOctal(header + 148, 8);
        memset(copy + 148, ' ', 8);
        unsigned sum = 0;
        for (size_t i = 0; i < Block; ++i)
        {
            sum += static_cast<unsigned char>(copy[i]);
        }
        if (sum != stored)
        {
            *error = "bad header checksum";
            return false;
        }
        TarEntry entry;
        entry.name = FieldText(header, 100);
        entry.mode = static_cast<uint32_t>(GetOctal(header + 100, 8));
        entry.uid = static_cast<uint32_t>(GetOctal(header + 108, 8));
        entry.gid = static_cast<uint32_t>(GetOctal(header + 116, 8));
        entry.size = GetOctal(header + 124, 12);
        entry.mtime = static_cast<int64_t>(GetOctal(header + 136, 12));
        entry.type = header[156] == '\0' ? '0' : header[156];
        entry.link = FieldText(header + 157, 100);
        if (memcmp(header + 257, "ustar", 5) == 0)
        {
            const std::string prefix = FieldText(header + 345, 155);
            if (!prefix.empty())
            {
                entry.name = prefix + "/" + entry.name;
            }
        }
        at += Block;
        const uint64_t data_size =
            have_pax_size && entry.type != 'x' && entry.type != 'g' ? pax_size : entry.size;
        if (entry.type == 'x' || entry.type == 'g' || entry.type == 'L' || entry.type == 'K')
        {
            if (at + data_size > archive.size())
            {
                *error = "unexpected end of archive";
                return false;
            }
            const std::string body = archive.substr(at, data_size);
            at += data_size + (Block - data_size % Block) % Block;
            if (entry.type == 'L')
            {
                long_name = body.substr(0, body.find('\0'));
            }
            else if (entry.type == 'K')
            {
                long_link = body.substr(0, body.find('\0'));
            }
            else if (entry.type == 'x')
            {
                size_t cursor = 0;
                while (cursor < body.size())
                {
                    const size_t space = body.find(' ', cursor);
                    if (space == std::string::npos)
                    {
                        break;
                    }
                    const size_t length = strtoul(body.c_str() + cursor, nullptr, 10);
                    if (length == 0 || cursor + length > body.size())
                    {
                        break;
                    }
                    const std::string record = body.substr(space + 1, cursor + length - space - 2);
                    const size_t equals = record.find('=');
                    if (equals != std::string::npos)
                    {
                        const std::string key = record.substr(0, equals);
                        const std::string value = record.substr(equals + 1);
                        if (key == "path")
                        {
                            pax_path = value;
                        }
                        else if (key == "linkpath")
                        {
                            pax_link = value;
                        }
                        else if (key == "size")
                        {
                            pax_size = strtoull(value.c_str(), nullptr, 10);
                            have_pax_size = true;
                        }
                    }
                    cursor += length;
                }
            }
            continue;
        }
        if (!long_name.empty())
        {
            entry.name = long_name;
        }
        if (!pax_path.empty())
        {
            entry.name = pax_path;
        }
        if (!long_link.empty())
        {
            entry.link = long_link;
        }
        if (!pax_link.empty())
        {
            entry.link = pax_link;
        }
        entry.size = data_size;
        long_name.clear();
        long_link.clear();
        pax_path.clear();
        pax_link.clear();
        have_pax_size = false;
        entry.offset = at;
        if (entry.type == '0' || entry.type == '7')
        {
            entry.type = '0';
            if (at + entry.size > archive.size())
            {
                *error = "unexpected end of archive";
                return false;
            }
            at += entry.size + (Block - entry.size % Block) % Block;
        }
        else
        {
            entry.size = 0;
        }
        if (entry.type == '0' && !entry.name.empty() && entry.name.back() == '/')
        {
            entry.type = '5';
        }
        entries->push_back(std::move(entry));
    }
    return true;
}

} // namespace FeatherOS::User::Tools
