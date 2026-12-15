#include <catch2/catch_test_macros.hpp>

#include "user/auth/sha256.h"
#include "user/probe_protocol.h"

#include <cstring>
#include <string>
#include <vector>

using namespace FeatherOS::User::Probe;
using FeatherOS::User::Auth::HmacSha256;
using FeatherOS::User::Auth::Sha256DigestSize;

namespace
{

struct Keys
{
    uint8_t secret[SecretSize];
    uint8_t nonce[NonceSize];
};

Keys MakeKeys()
{
    Keys keys{};
    for (size_t index = 0; index < SecretSize; ++index)
    {
        keys.secret[index] = static_cast<uint8_t>(index * 7 + 1);
        keys.nonce[index] = static_cast<uint8_t>(0xA0 + index);
    }
    return keys;
}

// What tools/probe_server.py sends: HMAC over the nonce and the frame up to the mac.
std::vector<uint8_t> CommandFrame(const Keys& keys, uint64_t sequence, uint32_t timeout,
                                  const std::string& text, const uint8_t* nonce = nullptr)
{
    std::vector<uint8_t> frame = {'C'};
    for (int shift = 56; shift >= 0; shift -= 8)
    {
        frame.push_back(static_cast<uint8_t>(sequence >> shift));
    }
    uint8_t timeout_bytes[4];
    WriteBig32(timeout_bytes, timeout);
    frame.insert(frame.end(), timeout_bytes, timeout_bytes + 4);
    frame.insert(frame.end(), text.begin(), text.end());
    std::vector<uint8_t> message(nonce == nullptr ? keys.nonce : nonce,
                                 (nonce == nullptr ? keys.nonce : nonce) + NonceSize);
    message.insert(message.end(), frame.begin(), frame.end());
    uint8_t mac[Sha256DigestSize];
    HmacSha256(keys.secret, SecretSize, message.data(), message.size(), mac);
    frame.insert(frame.end(), mac, mac + MacSize);
    frame.push_back(0xEE);
    return frame;
}

Verdict Accept(Session& session, std::vector<uint8_t> frame, Command* command)
{
    return session.AcceptCommand(frame.data(), frame.size() - 1, command);
}

} // namespace

TEST_CASE("probe accepts signed commands once each, in order", "[probe]")
{
    const Keys keys = MakeKeys();
    Session session(keys.secret, keys.nonce);
    std::vector<uint8_t> frame = CommandFrame(keys, 1, 20, "net");
    Command command{};
    REQUIRE(session.AcceptCommand(frame.data(), frame.size() - 1, &command) == Verdict::Accepted);
    CHECK(command.sequence == 1);
    CHECK(command.timeout_seconds == 20);
    CHECK(std::string(command.text) == "net");
    CHECK(command.length == 3);

    CHECK(Accept(session, CommandFrame(keys, 1, 20, "net"), &command) == Verdict::Replayed);
    CHECK(Accept(session, CommandFrame(keys, 5, 0, "x"), &command) == Verdict::Accepted);
    CHECK(command.timeout_seconds == MaximumTimeoutSeconds);
    CHECK(Accept(session, CommandFrame(keys, 3, 1, "y"), &command) == Verdict::Replayed);
    CHECK(Accept(session, CommandFrame(keys, 6, 1, ""), &command) == Verdict::Accepted);
}

TEST_CASE("probe refuses forged, foreign and malformed commands", "[probe]")
{
    const Keys keys = MakeKeys();
    Session session(keys.secret, keys.nonce);
    Command command{};
    std::vector<uint8_t> frame = CommandFrame(keys, 1, 20, "net");
    frame[14] ^= 1;
    CHECK(Accept(session, frame, &command) == Verdict::BadMac);

    uint8_t other_nonce[NonceSize] = {};
    CHECK(Accept(session, CommandFrame(keys, 1, 20, "net", other_nonce), &command) ==
          Verdict::BadMac);

    Keys wrong = keys;
    wrong.secret[0] ^= 0x80;
    CHECK(Accept(session, CommandFrame(wrong, 1, 20, "net"), &command) == Verdict::BadMac);

    std::vector<uint8_t> result_kind = CommandFrame(keys, 1, 20, "net");
    result_kind[0] = 'R';
    CHECK(Accept(session, result_kind, &command) == Verdict::Malformed);
    std::vector<uint8_t> short_frame(CommandHeader + MacSize, 'C');
    CHECK(session.AcceptCommand(short_frame.data(), short_frame.size() - 1, &command) ==
          Verdict::Malformed);
    CHECK(Accept(session, CommandFrame(keys, 1, 20, std::string("a\0b", 3)), &command) ==
          Verdict::Malformed);
    CHECK(Accept(session, CommandFrame(keys, 1, 20, std::string(MaximumCommand + 1, 'a')),
                 &command) == Verdict::Malformed);
    uint8_t ping[] = {'P', 0};
    CHECK(session.AcceptCommand(ping, 1, &command) == Verdict::Ping);
    // Nothing above was taken, so sequence 1 is still new.
    CHECK(Accept(session, CommandFrame(keys, 1, 20, "net"), &command) == Verdict::Accepted);
}

TEST_CASE("probe results carry the hello's nonce in their mac", "[probe]")
{
    const Keys keys = MakeKeys();
    Session session(keys.secret, keys.nonce);
    uint8_t hello[1 + NonceSize];
    REQUIRE(session.Hello(hello, sizeof(hello)) == sizeof(hello));
    CHECK(hello[0] == 'H');
    CHECK(std::memcmp(hello + 1, keys.nonce, NonceSize) == 0);

    std::vector<uint8_t> payload(ResultHeader + 2 + MacSize);
    std::memcpy(payload.data() + ResultHeader, "ok", 2);
    const size_t length = session.SealResult(payload.data(), payload.size(), 9, -2, 2);
    REQUIRE(length == payload.size());
    CHECK(payload[0] == 'R');
    CHECK(payload[8] == 9);
    CHECK(ReadBig32(payload.data() + 9) == 0xFFFFFFFEU);
    std::vector<uint8_t> message(keys.nonce, keys.nonce + NonceSize);
    message.insert(message.end(), payload.begin(), payload.end() - MacSize);
    uint8_t mac[Sha256DigestSize];
    HmacSha256(keys.secret, SecretSize, message.data(), message.size(), mac);
    CHECK(std::memcmp(mac, payload.data() + ResultHeader + 2, MacSize) == 0);
    CHECK(session.SealResult(payload.data(), payload.size() - 1, 9, 0, 2) == 0);
}

TEST_CASE("probe settings need an address and a 64-digit secret", "[probe]")
{
    const std::string hex(64, 'a');
    Settings settings{};
    const std::string good = "# probe\naddress=192.168.18.11:8765\r\nsecret=" + hex + "\n";
    REQUIRE(ParseSettings(good.data(), good.size(), &settings));
    CHECK(std::string(settings.host) == "192.168.18.11");
    CHECK(std::string(settings.port) == "8765");
    CHECK(settings.secret[0] == 0xAA);
    for (const std::string& bad :
         {std::string("address=1.2.3.4:80\n"), "secret=" + hex + "\n",
          "address=1.2.3.4:0\nsecret=" + hex, "address=1.2.3.4\nsecret=" + hex,
          "address=1.2.3.4:80\nsecret=" + hex.substr(1), "address=1.2.3.4:80\nsecret=" + hex + "0",
          "address=1.2.3.4:80\nsecret=" + std::string(63, 'a') + "g",
          "address=1.2.3.4:99999\nsecret=" + hex, "address=1.2.3.4:80\nbogus\nsecret=" + hex})
    {
        INFO(bad);
        Settings parsed{};
        CHECK_FALSE(ParseSettings(bad.data(), bad.size(), &parsed));
    }
}
