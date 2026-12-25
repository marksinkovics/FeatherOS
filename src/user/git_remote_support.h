#ifndef FEATHEROS_USER_GIT_REMOTE_SUPPORT_H
#define FEATHEROS_USER_GIT_REMOTE_SUPPORT_H

#include <stddef.h>
#include <string>
#include <vector>

// The parts of git-remote-https that need no network: URL credentials, the smart HTTP
// advertisement and the stored credential file (docs/development/shell.md, "git over https").
namespace FeatherOS::User::Git
{

struct UserInfo
{
    std::string user;
    std::string password;
    bool has_user = false;
    bool has_password = false;
};

// Removes "user[:password]@" from url's authority and percent-decodes it into info.
bool SplitUserInfo(const std::string& url, std::string* stripped, UserInfo* info);
std::string PercentDecode(const std::string& text);
std::string Base64Encode(const std::string& data);
std::string BasicAuthorization(const std::string& user, const std::string& password);

// The first line of a ~/.git-credentials style file (one URL with user and password per line)
// that names this scheme, host and port, and the user when info already has one.
bool LookupStoredCredential(const std::string& file_text, bool secure, const char* host,
                            const char* port, UserInfo* info);

// The http.* settings the helper honours, from `git config --get-regexp '^http\.'` output.
struct HttpConfig
{
    std::string ca_info;
    bool verify = true;
    std::vector<std::string> extra_headers;
};

void ParseHttpConfig(const std::string& text, HttpConfig* config);

struct Advertisement
{
    // 0, 1 or 2.
    int version;
    // Where the refs (v0, v1) or the capability list (v2) start in the body, after the
    // "# service=" header of v0 and v1.
    size_t body_offset;
};

enum class AdvertisementStatus
{
    Ok,
    // The server answered without the smart HTTP framing: a dumb server or a web page.
    NotSmart,
    Malformed,
};

AdvertisementStatus ParseAdvertisement(const std::string& body, const char* service,
                                       Advertisement* advertisement);

struct Ref
{
    std::string oid;
    std::string name;
};

struct SymbolicRef
{
    std::string name;
    std::string target;
};

struct RefList
{
    std::vector<Ref> refs;
    std::vector<SymbolicRef> symrefs;
    std::string object_format;
    // The text of an ERR packet.
    std::string error;
};

bool ParseRefs(const std::string& body, size_t offset, RefList* list);
// The reply to the helper command "list": "<oid> <name>" lines, "@<target> <name>" for a symbolic
// ref and a blank line.
std::string FormatRefList(const RefList& list);

// "info/refs?service=<service>" under base_path, which ends in '/'.
std::string DiscoveryPath(const std::string& base_path, const char* service);
// The repository path a redirected discovery request reveals; false when it is not one.
bool BaseFromDiscoveryPath(const std::string& path, const char* service, std::string* base_path);

} // namespace FeatherOS::User::Git

#endif
