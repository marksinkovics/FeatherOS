#ifndef FEATHEROS_USER_SYSCONF_FILES_H
#define FEATHEROS_USER_SYSCONF_FILES_H

#include <stddef.h>

#include <string>
#include <string_view>

// What `sysconf` changes in /etc (design M44 1.6, D27), apart from the system calls: each edit
// keeps the lines it does not own, and a file is replaced by a temporary and a rename, never
// written in place.
namespace FeatherOS::User::Sysconf
{

constexpr size_t SessionLimit = 1024;
constexpr size_t ResolverLimit = 4096;
constexpr size_t DisabledLimit = 4096;
constexpr size_t SessionKeyLimit = 8;

constexpr char SessionPath[] = "/etc/session";
constexpr char ResolverPath[] = "/etc/resolv.conf";
constexpr char DisabledPath[] = "/etc/init.disabled";

enum class Edit : unsigned char
{
    Done,
    // The value is not one the command takes.
    Refused,
    // The file, as it would be, is past its bound.
    TooLarge,
};

// `scale=100`, `125`, `150` or `200`, the one line of that key.
Edit SetScale(std::string_view text, std::string_view value, std::string* out);
// `autologin=NAME` or `autologin=off`, the one line of that key.
Edit SetAutologin(std::string_view text, std::string_view value, std::string* out);
// One `nameserver ADDRESS` line first; every other nameserver line is dropped. An empty address
// leaves none, so DHCP's answer is used.
Edit SetNameserver(std::string_view text, std::string_view address, std::string* out);
// Off names `dhcp` in /etc/init.disabled, on takes it out.
Edit SetDhcp(std::string_view text, bool on, std::string* out);

enum class ReadResult : unsigned char
{
    Done,
    Missing,
    TooLarge,
    Failed,
};

class Files
{
public:
    virtual ~Files() = default;
    virtual ReadResult Read(const char* path, size_t limit, std::string* text) = 0;
    // Makes the file exclusively, mode 0644, writes all of text and closes it.
    virtual bool WriteNew(const char* path, std::string_view text) = 0;
    virtual bool Rename(const char* from, const char* to) = 0;
    virtual void Remove(const char* path) = 0;

protected:
    Files() = default;
    Files(const Files&) = default;
    Files& operator=(const Files&) = default;
};

// The temporary beside the file; it is removed when a step fails.
std::string TemporaryPath(std::string_view path);
bool ReplaceFile(Files& files, const char* path, std::string_view text);

enum class Command : unsigned char
{
    Autologin,
    Dns,
    Dhcp,
    Scale,
};

enum class Outcome : unsigned char
{
    Done,
    BadValue,
    TooLarge,
    Unreadable,
    NotWritten,
};

// Reads the command's file (a missing one is empty), edits it and replaces it.
Outcome Apply(Files& files, Command command, std::string_view value);

} // namespace FeatherOS::User::Sysconf

#endif
