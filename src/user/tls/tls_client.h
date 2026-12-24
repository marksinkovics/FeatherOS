#ifndef FEATHEROS_USER_TLS_TLS_CLIENT_H
#define FEATHEROS_USER_TLS_TLS_CLIENT_H

#include <stddef.h>
#include <sys/types.h>
#include <time.h>

// A TLS 1.2 and 1.3 client over a connected socket (mbedTLS), checking the server's certificate
// against a bundle of PEM roots.
namespace FeatherOS::User::Tls
{

constexpr char DefaultBundlePath[] = "/system/etc/ssl/cert.pem";
// The least wall-clock time a certificate check trusts: 2026-01-01. A device whose clock was never
// set reads 1970 and would otherwise refuse every certificate as "not yet valid".
constexpr time_t EarliestPlausibleTime = 1767225600;

struct Settings
{
    // Null for DefaultBundlePath.
    const char* bundle_path = nullptr;
    // Accepts any certificate, and a clock that was never set.
    bool insecure = false;
};

bool ClockIsPlausible(time_t now);

class Session
{
public:
    struct Impl;

    // Handshakes over descriptor, which stays the caller's. On failure returns null and fills
    // error with a message.
    static Session* Open(int descriptor, const char* host, const Settings& settings, char* error,
                         size_t error_size);
    // Sends close_notify and frees the session.
    void Close();

    // Bytes read, 0 at the end of the stream, -1 on an error that Error describes.
    ssize_t Read(char* data, size_t length);
    bool Write(const char* data, size_t length);
    // Decrypted bytes already buffered, which a poll on the socket cannot see.
    bool HasPending() const;
    const char* Error() const;

private:
    Session() = default;
    ~Session() = default;
    Impl* m_impl = nullptr;
};

} // namespace FeatherOS::User::Tls

#endif
