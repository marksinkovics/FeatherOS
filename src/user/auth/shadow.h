#ifndef FEATHEROS_USER_AUTH_SHADOW_H
#define FEATHEROS_USER_AUTH_SHADOW_H

#include "user/auth/accounts.h"

#include <stddef.h>
#include <stdint.h>

// /etc/shadow, "name:hash" (docs/design/security.md 4.7). The hash is
// $fp1$<iterations>$<salt, 32 hex digits>$<64 hex digits>: PBKDF2-HMAC-SHA256 over the password's
// bytes and the 16 bytes the salt's digits spell. Empty means no password, "*" no login.
namespace FeatherOS::User::Auth
{

constexpr size_t SaltSize = 16;
constexpr size_t HashSize = 32;
constexpr uint32_t DefaultIterations = 10000;
// A larger count in a file is malformed, so a bad line cannot keep a login busy for minutes.
constexpr uint32_t MaximumIterations = 1000000;
// "$fp1$" + 7 digits + "$" + 32 + "$" + 64, and the terminator.
constexpr size_t MaximumHashTextLength = 5 + 7 + 1 + 32 + 1 + 64;
// The longest password: a line of the file is not involved, but a terminal's line is.
constexpr size_t MaximumPasswordLength = 255;

struct ShadowEntry
{
    char name[MaximumNameLength + 1];
    char hash[MaximumHashTextLength + 1];
};

// Same contract as NextPasswd.
Next NextShadow(const char** cursor, const char* end, size_t* line_count, ShadowEntry* entry);
bool FindShadowByName(const char* text, size_t length, const char* name, ShadowEntry* entry);

struct HashParts
{
    uint32_t iterations;
    uint8_t salt[SaltSize];
    uint8_t hash[HashSize];
};

// A "$fp1$" hash, with 1 to MaximumIterations and nothing before or after. False for anything
// else, "" and "*" included; *parts is then left alone.
bool ParseHash(const char* text, HashParts* parts);

enum class Check
{
    // Empty hash: no password is set.
    NoPassword,
    // "*": nobody logs in with a password.
    NoLogin,
    Match,
    Mismatch,
    // The hash is neither empty, "*" nor of the format above.
    Malformed,
};

// Compares the password with the stored hash, in time that does not depend on where they differ.
Check CheckPassword(const char* stored, const char* password, size_t password_length);

// Writes the stored form for password and salt into out, which holds MaximumHashTextLength + 1
// bytes. False for iterations outside 1 to MaximumIterations or a password past
// MaximumPasswordLength.
bool MakeHash(const char* password, size_t password_length, const uint8_t salt[SaltSize],
              uint32_t iterations, char* out);

// The longest file that can pass NextShadow, with a newline on every line, and the room for the
// replaced line to be longer than the one it replaces.
constexpr size_t MaximumShadowSize = MaximumLines * (MaximumLineLength + 2);

enum class Replace
{
    Done,
    // No valid line is for the name.
    NoUser,
    // A line is malformed or the file has more than MaximumLines lines: nothing is rewritten.
    Malformed,
    // out is too small.
    TooSmall,
};

// Copies the file into out (capacity bytes, each line ending in a newline) with the first line of
// name replaced by name:hash; other lines and blank lines stay as they were. *out_length is set
// only for Done.
Replace ReplaceShadowHash(const char* text, size_t length, const char* name, const char* hash,
                          char* out, size_t capacity, size_t* out_length);

} // namespace FeatherOS::User::Auth

#endif
