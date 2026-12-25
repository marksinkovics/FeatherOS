#include "git_remote_support.h"

#include "git_pktline.h"
#include "http_message.h"

#include <string.h>
#include <strings.h>

namespace FeatherOS::User::Git
{

namespace
{

int HexDigit(char character)
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F')
    {
        return character - 'A' + 10;
    }
    return -1;
}

bool IsObjectId(const std::string& text)
{
    if (text.size() != 40 && text.size() != 64)
    {
        return false;
    }
    for (const char character : text)
    {
        if (HexDigit(character) < 0)
        {
            return false;
        }
    }
    return true;
}

std::string Chomp(const char* data, size_t length)
{
    if (length > 0 && data[length - 1] == '\n')
    {
        --length;
    }
    return std::string(data, length);
}

} // namespace

std::string PercentDecode(const std::string& text)
{
    std::string decoded;
    for (size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '%' && index + 2 < text.size() && HexDigit(text[index + 1]) >= 0 &&
            HexDigit(text[index + 2]) >= 0)
        {
            decoded.push_back(
                static_cast<char>(HexDigit(text[index + 1]) * 16 + HexDigit(text[index + 2])));
            index += 2;
        }
        else
        {
            decoded.push_back(text[index]);
        }
    }
    return decoded;
}

bool SplitUserInfo(const std::string& url, std::string* stripped, UserInfo* info)
{
    *stripped = url;
    *info = UserInfo();
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
    {
        return false;
    }
    const size_t authority = scheme_end + 3;
    const size_t authority_end = url.find_first_of("/?#", authority);
    const size_t end = authority_end == std::string::npos ? url.size() : authority_end;
    const size_t at = url.rfind('@', end == 0 ? 0 : end - 1);
    if (at == std::string::npos || at < authority || at >= end)
    {
        return true;
    }
    const std::string userinfo = url.substr(authority, at - authority);
    const size_t colon = userinfo.find(':');
    info->has_user = true;
    info->user = PercentDecode(userinfo.substr(0, colon));
    if (colon != std::string::npos)
    {
        info->has_password = true;
        info->password = PercentDecode(userinfo.substr(colon + 1));
    }
    *stripped = url.substr(0, authority) + url.substr(at + 1);
    return true;
}

std::string Base64Encode(const std::string& data)
{
    static const char Alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    size_t index = 0;
    for (; index + 2 < data.size(); index += 3)
    {
        const unsigned value = (static_cast<unsigned char>(data[index]) << 16) |
                               (static_cast<unsigned char>(data[index + 1]) << 8) |
                               static_cast<unsigned char>(data[index + 2]);
        text.push_back(Alphabet[(value >> 18) & 63]);
        text.push_back(Alphabet[(value >> 12) & 63]);
        text.push_back(Alphabet[(value >> 6) & 63]);
        text.push_back(Alphabet[value & 63]);
    }
    const size_t rest = data.size() - index;
    if (rest > 0)
    {
        unsigned value = static_cast<unsigned char>(data[index]) << 16;
        if (rest == 2)
        {
            value |= static_cast<unsigned char>(data[index + 1]) << 8;
        }
        text.push_back(Alphabet[(value >> 18) & 63]);
        text.push_back(Alphabet[(value >> 12) & 63]);
        text.push_back(rest == 2 ? Alphabet[(value >> 6) & 63] : '=');
        text.push_back('=');
    }
    return text;
}

std::string BasicAuthorization(const std::string& user, const std::string& password)
{
    return "Basic " + Base64Encode(user + ":" + password);
}

bool LookupStoredCredential(const std::string& file_text, bool secure, const char* host,
                            const char* port, UserInfo* info)
{
    size_t start = 0;
    while (start < file_text.size())
    {
        size_t end = file_text.find('\n', start);
        if (end == std::string::npos)
        {
            end = file_text.size();
        }
        std::string line = file_text.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        {
            line.pop_back();
        }
        std::string stripped;
        UserInfo candidate;
        Http::Url url;
        if (line.empty() || line[0] == '#' || !SplitUserInfo(line, &stripped, &candidate) ||
            !candidate.has_user || !candidate.has_password ||
            Http::ParseUrl(stripped.c_str(), &url) != Http::UrlStatus::Ok)
        {
            continue;
        }
        if (url.secure != secure || strcasecmp(url.host, host) != 0 || strcmp(url.port, port) != 0)
        {
            continue;
        }
        if (info->has_user && info->user != candidate.user)
        {
            continue;
        }
        *info = std::move(candidate);
        return true;
    }
    return false;
}

void ParseHttpConfig(const std::string& text, HttpConfig* config)
{
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string line = text.substr(start, end - start);
        start = end + 1;
        const size_t space = line.find(' ');
        const std::string key = line.substr(0, space);
        const std::string value = space == std::string::npos ? "" : line.substr(space + 1);
        if (key == "http.sslcainfo")
        {
            config->ca_info = value;
        }
        else if (key == "http.sslverify")
        {
            config->verify = !(value == "false" || value == "no" || value == "off" || value == "0");
        }
        else if (key == "http.extraheader")
        {
            if (value.empty())
            {
                config->extra_headers.clear();
            }
            else
            {
                config->extra_headers.push_back(value);
            }
        }
    }
}

AdvertisementStatus ParseAdvertisement(const std::string& body, const char* service,
                                       Advertisement* advertisement)
{
    const Packet first = ParsePacket(body.data(), body.size());
    if (first.kind != PacketKind::Data)
    {
        return first.kind == PacketKind::Invalid || first.kind == PacketKind::Flush
                   ? AdvertisementStatus::NotSmart
                   : AdvertisementStatus::Malformed;
    }
    const std::string line = Chomp(first.payload, first.payload_length);
    if (line == "version 2")
    {
        *advertisement = {2, 0};
        return AdvertisementStatus::Ok;
    }
    if (line != std::string("# service=") + service)
    {
        return AdvertisementStatus::NotSmart;
    }
    size_t offset = first.size;
    for (;;)
    {
        const Packet packet = ParsePacket(body.data() + offset, body.size() - offset);
        if (packet.kind != PacketKind::Data && packet.kind != PacketKind::Flush)
        {
            return AdvertisementStatus::Malformed;
        }
        offset += packet.size;
        if (packet.kind == PacketKind::Flush)
        {
            break;
        }
    }
    *advertisement = {0, offset};
    const Packet next = ParsePacket(body.data() + offset, body.size() - offset);
    if (next.kind == PacketKind::Data && Chomp(next.payload, next.payload_length) == "version 1")
    {
        *advertisement = {1, offset + next.size};
    }
    return AdvertisementStatus::Ok;
}

bool ParseRefs(const std::string& body, size_t offset, RefList* list)
{
    bool first = true;
    while (offset < body.size())
    {
        const Packet packet = ParsePacket(body.data() + offset, body.size() - offset);
        if (packet.kind == PacketKind::Flush || packet.kind == PacketKind::ResponseEnd)
        {
            return true;
        }
        if (packet.kind != PacketKind::Data)
        {
            return false;
        }
        offset += packet.size;
        const std::string text = Chomp(packet.payload, packet.payload_length);
        if (text.compare(0, 4, "ERR ") == 0)
        {
            list->error = text.substr(4);
            return false;
        }
        if (text.compare(0, 8, "shallow ") == 0 || text.compare(0, 10, "unshallow ") == 0)
        {
            continue;
        }
        const size_t nul = text.find('\0');
        const std::string ref_text = text.substr(0, nul);
        const size_t space = ref_text.find(' ');
        if (space == std::string::npos || !IsObjectId(ref_text.substr(0, space)))
        {
            return false;
        }
        Ref ref = {ref_text.substr(0, space), ref_text.substr(space + 1)};
        if (first && nul != std::string::npos)
        {
            const std::string capabilities = text.substr(nul + 1);
            size_t start = 0;
            while (start <= capabilities.size())
            {
                size_t end = capabilities.find(' ', start);
                if (end == std::string::npos)
                {
                    end = capabilities.size();
                }
                const std::string capability = capabilities.substr(start, end - start);
                if (capability.compare(0, 7, "symref=") == 0)
                {
                    const size_t colon = capability.find(':', 7);
                    if (colon != std::string::npos)
                    {
                        list->symrefs.push_back(
                            {capability.substr(7, colon - 7), capability.substr(colon + 1)});
                    }
                }
                else if (capability.compare(0, 14, "object-format=") == 0)
                {
                    list->object_format = capability.substr(14);
                }
                start = end + 1;
            }
        }
        first = false;
        if (ref.name != "capabilities^{}")
        {
            list->refs.push_back(ref);
        }
    }
    return true;
}

std::string FormatRefList(const RefList& list)
{
    std::string text;
    for (const Ref& ref : list.refs)
    {
        const SymbolicRef* symref = nullptr;
        for (const SymbolicRef& candidate : list.symrefs)
        {
            if (candidate.name == ref.name)
            {
                symref = &candidate;
            }
        }
        text += symref != nullptr ? "@" + symref->target + " " + ref.name + "\n"
                                  : ref.oid + " " + ref.name + "\n";
    }
    text += '\n';
    return text;
}

std::string DiscoveryPath(const std::string& base_path, const char* service)
{
    return base_path + "info/refs?service=" + service;
}

bool BaseFromDiscoveryPath(const std::string& path, const char* service, std::string* base_path)
{
    const std::string suffix = std::string("info/refs?service=") + service;
    if (path.size() < suffix.size() ||
        path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0)
    {
        return false;
    }
    *base_path = path.substr(0, path.size() - suffix.size());
    return !base_path->empty() && base_path->back() == '/';
}

} // namespace FeatherOS::User::Git
