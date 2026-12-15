#ifndef FEATHEROS_USER_PROBE_PROTOCOL_H
#define FEATHEROS_USER_PROBE_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

// The remote probe's wire format (tools/probe_server.py is the other end). Every frame is a 4-byte
// big-endian length and that many bytes:
//   hello    'H' nonce(32)                                       probe to server, once
//   command  'C' sequence(8) timeout_s(4) command mac(32)        server to probe
//   result   'R' sequence(8) status(4) output mac(32)            probe to server
//   ping     'P'                                                 server to probe, unsigned
// mac is HMAC-SHA256 under the shared secret over the connection's nonce followed by the frame up
// to the mac. The probe picks the nonce per connection and takes each sequence number only once,
// in increasing order, so a recorded command cannot be played again.
namespace FeatherOS::User::Probe
{

constexpr size_t SecretSize = 32;
constexpr size_t NonceSize = 32;
constexpr size_t MacSize = 32;
constexpr size_t MaximumCommand = 4096;
constexpr size_t MaximumOutput = 64 * 1024;
constexpr size_t CommandHeader = 1 + 8 + 4;
constexpr size_t ResultHeader = 1 + 8 + 4;
constexpr size_t MaximumFrame = ResultHeader + MaximumOutput + MacSize;
constexpr uint32_t MaximumTimeoutSeconds = 600;

struct Command
{
    uint64_t sequence;
    uint32_t timeout_seconds;
    // Points into the frame; NUL-terminated by AcceptCommand.
    const char* text;
    size_t length;
};

enum class Verdict : uint8_t
{
    Accepted,
    Ping,
    Malformed,
    BadMac,
    Replayed,
};

class Session
{
public:
    Session(const uint8_t (&secret)[SecretSize], const uint8_t (&nonce)[NonceSize]);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // The hello frame's payload; returns its length (1 + NonceSize).
    size_t Hello(uint8_t* payload, size_t capacity) const;
    // Checks a command payload; the byte after the command is overwritten with a NUL, so the
    // payload must have one byte of room past length.
    Verdict AcceptCommand(uint8_t* payload, size_t length, Command* command);
    // Builds a result payload in place: the caller wrote output_length bytes of output at
    // payload + ResultHeader. Returns the payload's length, 0 when it does not fit.
    size_t SealResult(uint8_t* payload, size_t capacity, uint64_t sequence, int32_t status,
                      size_t output_length) const;

private:
    void Mac(const uint8_t* data, size_t length, uint8_t (&mac)[MacSize]) const;

    uint8_t secret_[SecretSize];
    uint8_t nonce_[NonceSize];
    uint64_t last_sequence_ = 0;
};

// 64 hex digits; false for anything else.
bool ParseSecret(const char* text, uint8_t (&secret)[SecretSize]);

struct Settings
{
    char host[64];
    char port[8];
    uint8_t secret[SecretSize];
};

// The text of /system/probe.conf: lines "address=<ipv4>:<port>" and "secret=<64 hex digits>", '#'
// comments. false unless both are present and valid.
bool ParseSettings(const char* text, size_t length, Settings* settings);
// "<host>:<port>" into settings.
bool ParseAddress(const char* text, size_t length, Settings* settings);

void WriteBig32(uint8_t* data, uint32_t value);
uint32_t ReadBig32(const uint8_t* data);

} // namespace FeatherOS::User::Probe

#endif
