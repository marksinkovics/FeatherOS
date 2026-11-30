#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/descriptor_slot.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/pointer_ids.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Wire;

namespace
{

// The requests come first, then the events.
constexpr size_t RequestCount = 15;
constexpr std::array<Opcode, 33> AllOpcodes = {
    Opcode::Hello,         Opcode::CreateSurface, Opcode::DestroySurface, Opcode::SetTitle,
    Opcode::SetSizeLimits, Opcode::CreateBuffer,  Opcode::DestroyBuffer,  Opcode::Attach,
    Opcode::Damage,        Opcode::SetOpaque,     Opcode::RequestFrame,   Opcode::Commit,
    Opcode::SetPointer,    Opcode::Pong,          Opcode::PlacePopup,     Opcode::Welcome,
    Opcode::Output,        Opcode::Theme,         Opcode::Configure,      Opcode::Close,
    Opcode::Release,       Opcode::Frame,         Opcode::PointerEnter,   Opcode::PointerLeave,
    Opcode::PointerMotion, Opcode::PointerButton, Opcode::PointerScroll,  Opcode::KeyEnter,
    Opcode::KeyLeave,      Opcode::Key,           Opcode::Ping,           Opcode::Error,
    Opcode::PopupDone,
};

using Bytes = std::vector<uint8_t>;

Direction DirectionOf(Opcode opcode)
{
    return FindLayout(static_cast<uint16_t>(opcode))->direction;
}

std::string RandomText(std::mt19937& random, size_t limit)
{
    static const char* const Pieces[] = {"a", "Z", " ", "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80",
                                         "\xED\x9F\xBF", "\xF4\x8F\xBF\xBF"};
    std::string text;
    const size_t count = random() % (limit + 1);
    for (size_t index = 0; index < count; ++index)
    {
        text += Pieces[random() % 8];
    }
    return text;
}

Message RandomMessage(std::mt19937& random, Opcode opcode)
{
    const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
    Message message;
    std::memset(&message, 0, sizeof(message));
    message.opcode = opcode;
    message.object = layout->object == ObjectRule::None ? 0 : 1 + random() % 0xFFFFFFFE;
    auto* body = reinterpret_cast<uint8_t*>(&message.body);
    for (size_t index = 0; index < layout->body_size; ++index)
    {
        body[index] = static_cast<uint8_t>(random());
    }
    if (layout->string_length != 0)
    {
        const std::string text = RandomText(random, layout->string_length);
        CopyString(reinterpret_cast<char*>(body) + layout->string_offset, layout->string_length,
                   text.c_str());
    }
    return message;
}

Bytes EncodeToBytes(const Message& message)
{
    Bytes bytes(MaxMessageSize);
    const size_t size = Encode(message, bytes.data(), bytes.size());
    REQUIRE(size != 0);
    bytes.resize(size);
    return bytes;
}

bool SameMessage(const Message& a, const Message& b)
{
    return a.opcode == b.opcode && a.object == b.object &&
           std::memcmp(&a.body, &b.body, sizeof(Body)) == 0;
}

// Feeds the stream in the given pieces and drains after each, returning the status it stopped at.
DecodeStatus Run(Decoder& decoder, const Bytes& stream, const std::vector<size_t>& pieces,
                 std::vector<Message>* out)
{
    size_t offset = 0;
    for (size_t piece : pieces)
    {
        size_t given = 0;
        while (given < piece)
        {
            const size_t taken = decoder.Feed(stream.data() + offset + given, piece - given);
            given += taken;
            for (;;)
            {
                Message message;
                const DecodeStatus status = decoder.Next(&message);
                if (status == DecodeStatus::Bad)
                {
                    return status;
                }
                if (status == DecodeStatus::Need)
                {
                    break;
                }
                out->push_back(message);
            }
            if (taken == 0)
            {
                break;
            }
        }
        offset += piece;
    }
    return DecodeStatus::Need;
}

Bytes HeaderBytes(uint16_t opcode, uint16_t size, uint32_t object)
{
    Bytes bytes(HeaderSize);
    std::memcpy(bytes.data(), &opcode, 2);
    std::memcpy(bytes.data() + 2, &size, 2);
    std::memcpy(bytes.data() + 4, &object, 4);
    return bytes;
}

DecodeStatus DecodeOne(Direction direction, const Bytes& bytes)
{
    Decoder decoder(direction);
    decoder.Feed(bytes.data(), bytes.size());
    Message message;
    return decoder.Next(&message);
}

std::vector<char> Field(size_t length, const Bytes& content)
{
    std::vector<char> field(length, 0);
    std::memcpy(field.data(), content.data(), content.size());
    return field;
}

} // namespace

TEST_CASE("wire.layouts: sizes, offsets and the limits", "[wire]")
{
    CHECK(Magic == 0x4B534446);
    CHECK(sizeof(Header) == 8);
    CHECK(sizeof(Body) == 128);
    for (Opcode opcode : AllOpcodes)
    {
        const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
        REQUIRE(layout != nullptr);
        CHECK(layout->opcode == opcode);
        CHECK(layout->body_size % 4 == 0);
        CHECK(ValidFrameSize(HeaderSize + layout->body_size));
        CHECK((static_cast<uint16_t>(opcode) < 100) == (layout->direction == Direction::Requests));
    }
    CHECK(FindLayout(0) == nullptr);
    CHECK(FindLayout(16) == nullptr);
    CHECK(FindLayout(100) == nullptr);
    CHECK(FindLayout(119) == nullptr);
    CHECK(FindLayout(0xFFFF) == nullptr);
    CHECK(MaxPendingDamage == 32);
    CHECK(MaxBuffersInAll == 160);
}

TEST_CASE("wire.pointer shapes: a stable list of their own", "[wire]")
{
    namespace UI = FeatherOS::UI;
    static_assert(PointerShapeCount == UI::PointerCount);
    CHECK_FALSE(ValidPointerShape(0));
    for (uint32_t shape = 1; shape <= PointerShapeCount; ++shape)
    {
        CHECK(ValidPointerShape(shape));
    }
    CHECK_FALSE(ValidPointerShape(PointerShapeCount + 1));
    CHECK_FALSE(ValidPointerShape(0xFFFFFFFF));
    CHECK(static_cast<uint32_t>(PointerShape::Arrow) == 1);
    CHECK(static_cast<uint32_t>(PointerShape::Precise) == 13);
}

TEST_CASE("wire.frame size: 8 to 1024 and a multiple of 4", "[wire]")
{
    CHECK_FALSE(ValidFrameSize(0));
    CHECK_FALSE(ValidFrameSize(4));
    CHECK_FALSE(ValidFrameSize(7));
    CHECK(ValidFrameSize(8));
    CHECK_FALSE(ValidFrameSize(9));
    CHECK(ValidFrameSize(12));
    CHECK(ValidFrameSize(1020));
    CHECK(ValidFrameSize(1024));
    CHECK_FALSE(ValidFrameSize(1025));
    CHECK_FALSE(ValidFrameSize(1028));
    CHECK_FALSE(ValidFrameSize(65532));
    CHECK_FALSE(ValidFrameSize(0xFFFFFFFC));
}

TEST_CASE("wire.read charge: a read with a descriptor counts for at least a chunk", "[wire]")
{
    CHECK(ReadCharge(0, 0) == 0);
    CHECK(ReadCharge(12, 0) == 12);
    CHECK(ReadCharge(12, 1) == MinReadChargeWithDescriptor);
    CHECK(ReadCharge(12, 8) == MinReadChargeWithDescriptor);
    CHECK(ReadCharge(MinReadChargeWithDescriptor, 1) == MinReadChargeWithDescriptor);
    CHECK(ReadCharge(MinReadChargeWithDescriptor + 1, 1) == MinReadChargeWithDescriptor + 1);
    CHECK(ReadCharge(SIZE_MAX, 1) == SIZE_MAX);
    // At most MaxReadPerWake / MinReadChargeWithDescriptor mappings in a wake.
    CHECK(MaxReadPerWake / MinReadChargeWithDescriptor == 8);
}

TEST_CASE("wire.buffer size: the limits of 1.5 in 64 bits", "[wire]")
{
    uint64_t bytes = 0;
    CHECK(BufferBytes(1, 1, &bytes));
    CHECK(bytes == 4);
    CHECK(BufferBytes(4096, 4096, &bytes));
    CHECK(bytes == 64ULL * 1024 * 1024);
    CHECK(bytes <= MaxMappedBytesPerClient);
    CHECK_FALSE(BufferBytes(0, 10, &bytes));
    CHECK_FALSE(BufferBytes(10, 0, &bytes));
    CHECK_FALSE(BufferBytes(4097, 1, &bytes));
    CHECK_FALSE(BufferBytes(1, 4097, &bytes));
    CHECK_FALSE(BufferBytes(0xFFFFFFFF, 0xFFFFFFFF, &bytes));
    CHECK_FALSE(BufferBytes(65536, 65536, &bytes));
    CHECK(ValidBufferFormat(FormatXrgb));
    CHECK(ValidBufferFormat(FormatPremultipliedArgb));
    CHECK_FALSE(ValidBufferFormat(0));
    CHECK_FALSE(ValidBufferFormat(3));
    CHECK(ValidRole(RoleWindow));
    CHECK(ValidRole(RolePopup));
    CHECK(ValidRole(RoleTooltip));
    CHECK_FALSE(ValidRole(0));
    CHECK_FALSE(ValidRole(4));
    CHECK_FALSE(ValidRole(0xFFFFFFFF));
    CHECK(Version == 2);
    for (uint32_t side = SideBelow; side <= SideAbove; ++side)
    {
        CHECK(ValidSide(side));
    }
    CHECK_FALSE(ValidSide(0));
    CHECK_FALSE(ValidSide(5));
    CHECK_FALSE(ValidSide(0xFFFFFFFF));
}

TEST_CASE("wire.strings: zero-terminated, zeroed after, valid UTF-8", "[wire]")
{
    const auto valid = [](const Bytes& content) {
        const auto field = Field(16, content);
        return ValidString(field.data(), field.size());
    };
    CHECK(valid({}));
    CHECK(valid({'h', 'i'}));
    CHECK(valid({0xC3, 0xA9}));
    CHECK(valid({0xE2, 0x82, 0xAC}));
    CHECK(valid({0xF0, 0x9F, 0x98, 0x80}));
    CHECK(valid({0xC2, 0x80}));
    CHECK(valid({0xDF, 0xBF}));
    CHECK(valid({0xE0, 0xA0, 0x80}));
    CHECK(valid({0xED, 0x9F, 0xBF}));
    CHECK(valid({0xEE, 0x80, 0x80}));
    CHECK(valid({0xF0, 0x90, 0x80, 0x80}));
    CHECK(valid({0xF4, 0x8F, 0xBF, 0xBF}));

    CHECK_FALSE(valid({0x80}));
    CHECK_FALSE(valid({0xBF}));
    CHECK_FALSE(valid({0xC0, 0x80}));
    CHECK_FALSE(valid({0xC1, 0xBF}));
    CHECK_FALSE(valid({0xE0, 0x80, 0x80}));
    CHECK_FALSE(valid({0xE0, 0x9F, 0xBF}));
    CHECK_FALSE(valid({0xF0, 0x80, 0x80, 0x80}));
    CHECK_FALSE(valid({0xF0, 0x8F, 0xBF, 0xBF}));
    CHECK_FALSE(valid({0xED, 0xA0, 0x80}));
    CHECK_FALSE(valid({0xED, 0xBF, 0xBF}));
    CHECK_FALSE(valid({0xF4, 0x90, 0x80, 0x80}));
    CHECK_FALSE(valid({0xF5, 0x80, 0x80, 0x80}));
    CHECK_FALSE(valid({0xFF}));
    CHECK_FALSE(valid({0xC3}));
    CHECK_FALSE(valid({0xE2, 0x82}));
    CHECK_FALSE(valid({0xF0, 0x9F, 0x98}));
    CHECK_FALSE(valid({0xC3, 'a'}));
    CHECK_FALSE(valid({0xE2, 0x82, 'a'}));

    auto field = Field(16, {'a'});
    field[5] = 'x';
    CHECK_FALSE(ValidString(field.data(), field.size()));
    std::vector<char> full(16, 'a');
    CHECK_FALSE(ValidString(full.data(), full.size()));
    full[15] = 0;
    CHECK(ValidString(full.data(), full.size()));
    CHECK_FALSE(ValidString(full.data(), 0));
}

TEST_CASE("wire.strings: CopyString cuts at a character boundary", "[wire]")
{
    char field[10];
    std::memset(field, 'x', sizeof(field));
    CopyString(field, sizeof(field), "abc");
    CHECK(ValidString(field, sizeof(field)));
    CHECK(std::string(field) == "abc");
    CHECK(field[9] == 0);

    CopyString(field, sizeof(field), "0123456789ABC");
    CHECK(std::string(field) == "012345678");
    CHECK(ValidString(field, sizeof(field)));

    // Three euro signs are 9 bytes and fit; four do not and stop at 9.
    CopyString(field, sizeof(field), "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC");
    CHECK(std::strlen(field) == 9);
    CopyString(field, sizeof(field), "ab\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC");
    CHECK(std::strlen(field) == 8);
    CHECK(ValidString(field, sizeof(field)));

    CopyString(field, sizeof(field), "ab\xC0\x80zz");
    CHECK(std::string(field) == "ab");
    CopyString(field, sizeof(field), "ab\xE2\x82");
    CHECK(std::string(field) == "ab");
    CopyString(field, sizeof(field), "");
    CHECK(std::string(field).empty());
    for (char c : field)
    {
        CHECK(c == 0);
    }
}

TEST_CASE("wire.round trip: every message", "[wire]")
{
    std::mt19937 random(7);
    for (Opcode opcode : AllOpcodes)
    {
        for (int round = 0; round < 50; ++round)
        {
            const Message sent = RandomMessage(random, opcode);
            const Bytes bytes = EncodeToBytes(sent);
            const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
            CHECK(bytes.size() == HeaderSize + layout->body_size);

            Decoder decoder(DirectionOf(opcode));
            CHECK(decoder.Empty());
            REQUIRE(decoder.Feed(bytes.data(), bytes.size()) == bytes.size());
            CHECK_FALSE(decoder.Empty());
            Message got;
            REQUIRE(decoder.Next(&got) == DecodeStatus::Ready);
            CHECK(SameMessage(sent, got));
            CHECK(decoder.Empty());
            CHECK(decoder.Next(&got) == DecodeStatus::Need);
        }
    }
}

TEST_CASE("wire.round trip: typed encoders and little-endian bytes", "[wire]")
{
    Bytes out(MaxMessageSize);
    Hello hello{};
    hello.magic = Magic;
    hello.version = Version;
    CopyString(hello.app_id, sizeof(hello.app_id), "org.example.demo");
    const size_t size = Encode(0, hello, out.data(), out.size());
    REQUIRE(size == 80);
    CHECK(out[0] == 1);
    CHECK(out[1] == 0);
    CHECK(out[2] == 80);
    CHECK(out[3] == 0);
    CHECK(out[8] == 'F');
    CHECK(out[9] == 'D');
    CHECK(out[10] == 'S');
    CHECK(out[11] == 'K');

    Decoder decoder(Direction::Requests);
    decoder.Feed(out.data(), size);
    Message message;
    REQUIRE(decoder.Next(&message) == DecodeStatus::Ready);
    CHECK(message.opcode == Opcode::Hello);
    CHECK(message.body.hello.magic == Magic);
    CHECK(std::string(message.body.hello.app_id) == "org.example.demo");

    CHECK(Encode(0, hello, out.data(), 79) == 0);
    CHECK(Encode(5, hello, out.data(), out.size()) == 0);
    Damage damage{-3, 4, 100, 200};
    REQUIRE(Encode(9, damage, out.data(), out.size()) == 24);
    CHECK(out[4] == 9);
    CHECK(out[8] == 0xFD);
    CHECK(out[9] == 0xFF);
    CHECK(EncodeBare(Opcode::RequestFrame, 9, out.data(), out.size()) == 8);
    CHECK(EncodeBare(Opcode::RequestFrame, 0, out.data(), out.size()) == 0);
    CHECK(EncodeBare(Opcode::Hello, 0, out.data(), out.size()) == 0);
    CHECK(EncodeBare(static_cast<Opcode>(99), 1, out.data(), out.size()) == 0);
    hello.app_id[AppIdLength - 1] = 'x';
    CHECK(Encode(0, hello, out.data(), out.size()) == 0);
}

TEST_CASE("wire.decoder: one byte at a time and in random pieces", "[wire]")
{
    std::mt19937 random(11);
    for (int round = 0; round < 300; ++round)
    {
        std::vector<Message> sent;
        Bytes stream;
        const size_t count = 1 + random() % 12;
        for (size_t index = 0; index < count; ++index)
        {
            const Message message = RandomMessage(random, AllOpcodes[random() % RequestCount]);
            const Bytes bytes = EncodeToBytes(message);
            stream.insert(stream.end(), bytes.begin(), bytes.end());
            sent.push_back(message);
        }

        std::vector<Message> whole;
        Decoder all(Direction::Requests);
        CHECK(Run(all, stream, {stream.size()}, &whole) == DecodeStatus::Need);
        REQUIRE(whole.size() == sent.size());

        std::vector<Message> single;
        Decoder one(Direction::Requests);
        CHECK(Run(one, stream, std::vector<size_t>(stream.size(), 1), &single) ==
              DecodeStatus::Need);
        REQUIRE(single.size() == sent.size());

        std::vector<size_t> pieces;
        for (size_t left = stream.size(); left > 0;)
        {
            const size_t piece = std::min<size_t>(left, 1 + random() % 40);
            pieces.push_back(piece);
            left -= piece;
        }
        std::vector<Message> mixed;
        Decoder some(Direction::Requests);
        CHECK(Run(some, stream, pieces, &mixed) == DecodeStatus::Need);
        REQUIRE(mixed.size() == sent.size());

        for (size_t index = 0; index < sent.size(); ++index)
        {
            CHECK(SameMessage(sent[index], whole[index]));
            CHECK(SameMessage(sent[index], single[index]));
            CHECK(SameMessage(sent[index], mixed[index]));
        }
        CHECK(all.Empty());
        CHECK(one.Empty());
        CHECK(some.Empty());
    }
}

TEST_CASE("wire.popups: PlacePopup and PopupDone round trip with their field order", "[wire]")
{
    static_assert(sizeof(PlacePopup) == 40);
    Bytes out(MaxMessageSize);
    const PlacePopup place{7, -3, INT32_MAX, 0, INT32_MIN, SideAbove, 1, 2, 3, 4};
    REQUIRE(Encode(5, place, out.data(), out.size()) == 48);
    CHECK(out[0] == 15);
    CHECK(out[2] == 48);
    CHECK(out[4] == 5);
    CHECK(out[8] == 7);
    CHECK(out[12] == 0xFD);
    CHECK(out[16] == 0xFF);
    CHECK(out[19] == 0x7F);
    CHECK(out[28] == 4);
    Decoder decoder(Direction::Requests);
    decoder.Feed(out.data(), 48);
    Message message;
    REQUIRE(decoder.Next(&message) == DecodeStatus::Ready);
    CHECK(message.opcode == Opcode::PlacePopup);
    CHECK(message.object == 5);
    CHECK(message.body.place_popup.parent == 7);
    CHECK(message.body.place_popup.anchor_x == -3);
    CHECK(message.body.place_popup.anchor_y == INT32_MAX);
    CHECK(message.body.place_popup.anchor_width == 0);
    CHECK(message.body.place_popup.anchor_height == INT32_MIN);
    CHECK(message.body.place_popup.side == SideAbove);
    CHECK(message.body.place_popup.margin_left == 1);
    CHECK(message.body.place_popup.margin_bottom == 4);
    // The decoder checks the layout, never the values.
    const PlacePopup wild{0xFFFFFFFF, 0, 0, 0, 0, 99, -1, -1, -1, -1};
    REQUIRE(Encode(5, wild, out.data(), out.size()) == 48);
    decoder.Feed(out.data(), 48);
    CHECK(decoder.Next(&message) == DecodeStatus::Ready);
    // Object 0, another size and a bare body are refused; the event has no body.
    CHECK(Encode(0, place, out.data(), out.size()) == 0);
    CHECK(Encode(5, place, out.data(), 47) == 0);
    CHECK(EncodeBare(Opcode::PopupDone, 5, out.data(), out.size()) == 8);
    CHECK(EncodeBare(Opcode::PopupDone, 0, out.data(), out.size()) == 0);
    Decoder events(Direction::Events);
    REQUIRE(EncodeBare(Opcode::PopupDone, 5, out.data(), out.size()) == 8);
    events.Feed(out.data(), 8);
    REQUIRE(events.Next(&message) == DecodeStatus::Ready);
    CHECK(message.opcode == Opcode::PopupDone);
    CHECK(message.object == 5);
}

TEST_CASE("wire.decoder: a stream larger than its buffer", "[wire]")
{
    Bytes stream;
    Pong pong{0};
    Bytes one(16);
    for (uint32_t serial = 0; serial < 5000; ++serial)
    {
        pong.serial = serial;
        REQUIRE(Encode(0, pong, one.data(), one.size()) == 12);
        stream.insert(stream.end(), one.begin(), one.begin() + 12);
    }
    std::vector<Message> got;
    Decoder decoder(Direction::Requests);
    CHECK(Run(decoder, stream, {stream.size()}, &got) == DecodeStatus::Need);
    REQUIRE(got.size() == 5000);
    for (uint32_t serial = 0; serial < 5000; ++serial)
    {
        CHECK(got[serial].body.pong.serial == serial);
    }
    CHECK(decoder.Empty());
}

TEST_CASE("wire.decoder: wrong sizes are bad, at the header", "[wire]")
{
    for (Opcode opcode : AllOpcodes)
    {
        const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
        const uint16_t right = static_cast<uint16_t>(HeaderSize + layout->body_size);
        const uint32_t object = layout->object == ObjectRule::None ? 0 : 1;
        CHECK(DecodeOne(DirectionOf(opcode),
                        HeaderBytes(static_cast<uint16_t>(opcode), right, object)) ==
              (layout->body_size == 0 ? DecodeStatus::Ready : DecodeStatus::Need));
        for (uint16_t wrong : {uint16_t(0), uint16_t(4), uint16_t(right - 4), uint16_t(right + 4),
                               uint16_t(right + 1), uint16_t(right - 1), uint16_t(1024),
                               uint16_t(1028), uint16_t(2048), uint16_t(0xFFFC), uint16_t(0xFFFF)})
        {
            if (wrong == right)
            {
                continue;
            }
            // Only the header is fed: the size alone is enough to refuse it.
            CHECK(DecodeOne(DirectionOf(opcode),
                            HeaderBytes(static_cast<uint16_t>(opcode), wrong, object)) ==
                  DecodeStatus::Bad);
        }
    }
}

TEST_CASE("wire.decoder: sizes above 1024 are bad whatever the opcode", "[wire]")
{
    for (uint32_t size : {1025U, 1028U, 1032U, 4096U, 65532U})
    {
        for (Opcode opcode : AllOpcodes)
        {
            Bytes bytes = HeaderBytes(static_cast<uint16_t>(opcode), static_cast<uint16_t>(size),
                                      1);
            bytes.resize(HeaderSize + 4, 0);
            Decoder decoder(DirectionOf(opcode));
            decoder.Feed(bytes.data(), bytes.size());
            Message message;
            CHECK(decoder.Next(&message) == DecodeStatus::Bad);
        }
    }
}

TEST_CASE("wire.decoder: unknown opcodes and the wrong direction are bad", "[wire]")
{
    for (uint16_t opcode : {uint16_t(0), uint16_t(16), uint16_t(17), uint16_t(100), uint16_t(119),
                            uint16_t(200), uint16_t(0xFFFF)})
    {
        CHECK(DecodeOne(Direction::Requests, HeaderBytes(opcode, 8, 1)) == DecodeStatus::Bad);
        CHECK(DecodeOne(Direction::Events, HeaderBytes(opcode, 8, 1)) == DecodeStatus::Bad);
    }
    CHECK(DecodeOne(Direction::Events, HeaderBytes(11, 8, 1)) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(114, 8, 1)) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(11, 8, 1)) == DecodeStatus::Ready);
    CHECK(DecodeOne(Direction::Events, HeaderBytes(114, 8, 1)) == DecodeStatus::Ready);
    // PopupDone is an event only and PlacePopup a request only.
    CHECK(DecodeOne(Direction::Events, HeaderBytes(118, 8, 1)) == DecodeStatus::Ready);
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(118, 8, 1)) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Events, HeaderBytes(15, 48, 1)) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(15, 48, 1)) == DecodeStatus::Need);
}

TEST_CASE("wire.decoder: the object rule", "[wire]")
{
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(11, 8, 0)) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, HeaderBytes(11, 8, 0xFFFFFFFF)) == DecodeStatus::Ready);
    Hello hello{Magic, Version, {}};
    Bytes out(MaxMessageSize);
    REQUIRE(Encode(0, hello, out.data(), out.size()) == 80);
    out[4] = 1;
    CHECK(DecodeOne(Direction::Requests, Bytes(out.begin(), out.begin() + 80)) ==
          DecodeStatus::Bad);
    Pong pong{1};
    REQUIRE(Encode(0, pong, out.data(), out.size()) == 12);
    out[7] = 0x80;
    CHECK(DecodeOne(Direction::Requests, Bytes(out.begin(), out.begin() + 12)) ==
          DecodeStatus::Bad);
}

TEST_CASE("wire.decoder: bad strings are bad, and bad stays bad", "[wire]")
{
    const auto title = [](const Bytes& content) {
        Bytes message = HeaderBytes(4, 136, 3);
        message.resize(136, 0);
        std::memcpy(message.data() + 8, content.data(), content.size());
        return message;
    };
    CHECK(DecodeOne(Direction::Requests, title({'o', 'k'})) == DecodeStatus::Ready);
    CHECK(DecodeOne(Direction::Requests, title({0xC0, 0x80})) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, title({0xED, 0xA0, 0x80})) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, title({0xE2, 0x82})) == DecodeStatus::Bad);
    CHECK(DecodeOne(Direction::Requests, title({0xF5, 0x80, 0x80, 0x80})) == DecodeStatus::Bad);

    Bytes unterminated = title({});
    std::memset(unterminated.data() + 8, 'a', 128);
    CHECK(DecodeOne(Direction::Requests, unterminated) == DecodeStatus::Bad);
    Bytes trailing = title({'a'});
    trailing[8 + 100] = 'b';
    CHECK(DecodeOne(Direction::Requests, trailing) == DecodeStatus::Bad);

    Bytes errorMessage = HeaderBytes(117, 76, 0);
    errorMessage.resize(76, 0);
    CHECK(DecodeOne(Direction::Events, errorMessage) == DecodeStatus::Ready);
    errorMessage[8 + 4 + 63] = 'x';
    CHECK(DecodeOne(Direction::Events, errorMessage) == DecodeStatus::Bad);

    Decoder decoder(Direction::Requests);
    const Bytes bad = title({0xFF});
    decoder.Feed(bad.data(), bad.size());
    Message message;
    CHECK(decoder.Next(&message) == DecodeStatus::Bad);
    CHECK(decoder.Failed());
    const Bytes good = title({'o', 'k'});
    CHECK(decoder.Feed(good.data(), good.size()) == 0);
    CHECK(decoder.Next(&message) == DecodeStatus::Bad);
    CHECK(decoder.Next(&message) == DecodeStatus::Bad);

    Decoder first(Direction::Requests);
    Bytes both = good;
    both.insert(both.end(), bad.begin(), bad.end());
    both.insert(both.end(), good.begin(), good.end());
    first.Feed(both.data(), both.size());
    CHECK(first.Next(&message) == DecodeStatus::Ready);
    CHECK(first.Next(&message) == DecodeStatus::Bad);
    CHECK(first.Next(&message) == DecodeStatus::Bad);
}

TEST_CASE("wire.decoder: random buffers never break it", "[wire]")
{
    std::mt19937 random(2026);
    size_t accepted = 0;
    for (int round = 0; round < 200000; ++round)
    {
        Bytes stream;
        const unsigned kind = random() % 4;
        if (kind == 0)
        {
            stream.resize(random() % 80);
            for (uint8_t& byte : stream)
            {
                byte = static_cast<uint8_t>(random());
            }
        }
        else
        {
            const size_t count = 1 + random() % 3;
            for (size_t index = 0; index < count; ++index)
            {
                const Bytes bytes = EncodeToBytes(RandomMessage(random, AllOpcodes[random() % AllOpcodes.size()]));
                stream.insert(stream.end(), bytes.begin(), bytes.end());
            }
            if (kind >= 2)
            {
                const size_t flips = 1 + random() % 3;
                for (size_t flip = 0; flip < flips; ++flip)
                {
                    stream[random() % stream.size()] ^= static_cast<uint8_t>(1U << (random() % 8));
                }
            }
            if (kind == 3)
            {
                stream.resize(random() % (stream.size() + 1));
            }
        }

        const Direction direction = random() % 2 ? Direction::Requests : Direction::Events;
        Decoder decoder(direction);
        size_t offset = 0;
        size_t consumed = 0;
        bool bad = false;
        while (offset < stream.size() && !bad)
        {
            const size_t piece = std::min<size_t>(stream.size() - offset, 1 + random() % 50);
            const size_t taken = decoder.Feed(stream.data() + offset, piece);
            REQUIRE(taken == piece);
            offset += taken;
            for (;;)
            {
                Message message;
                const DecodeStatus status = decoder.Next(&message);
                if (status == DecodeStatus::Bad)
                {
                    bad = true;
                    break;
                }
                if (status == DecodeStatus::Need)
                {
                    break;
                }
                // What the decoder accepts is canonical: encoding it gives the bytes back.
                Bytes again(MaxMessageSize);
                const size_t size = Encode(message, again.data(), again.size());
                REQUIRE(size != 0);
                REQUIRE(consumed + size <= stream.size());
                REQUIRE(std::memcmp(again.data(), stream.data() + consumed, size) == 0);
                consumed += size;
                ++accepted;
            }
        }
        if (bad)
        {
            Message message;
            CHECK(decoder.Next(&message) == DecodeStatus::Bad);
            CHECK(decoder.Failed());
        }
    }
    CHECK(accepted > 50000);
}

namespace
{

struct CloseLog
{
    std::map<int, int> closes;
    std::vector<int> order;

    static void Close(void* context, int descriptor)
    {
        auto* log = static_cast<CloseLog*>(context);
        ++log->closes[descriptor];
        log->order.push_back(descriptor);
    }
};

} // namespace

TEST_CASE("wire.descriptor: the message at the read's first byte takes it", "[wire]")
{
    CloseLog log;
    {
        DescriptorSlot slot(CloseLog::Close, &log);
        CHECK_FALSE(slot.Holds());
        CHECK(slot.Take() == -1);
        CHECK(slot.Arrived(5, true));
        CHECK(slot.Holds());
        CHECK(slot.Take() == 5);
        CHECK_FALSE(slot.Holds());
        CHECK(slot.Take() == -1);
    }
    CHECK(log.order.empty());
}

TEST_CASE("wire.descriptor: none, then one for the next read", "[wire]")
{
    CloseLog log;
    {
        DescriptorSlot slot(CloseLog::Close, &log);
        CHECK(slot.Take() == -1);
        slot.Discard();
        CHECK(slot.Arrived(3, true));
        CHECK(slot.Take() == 3);
        CHECK(slot.Arrived(4, true));
        CHECK(slot.Take() == 4);
    }
    CHECK(log.order.empty());
}

TEST_CASE("wire.descriptor: a second one is refused and closed", "[wire]")
{
    CloseLog log;
    {
        DescriptorSlot slot(CloseLog::Close, &log);
        CHECK(slot.Arrived(5, true));
        CHECK_FALSE(slot.Arrived(6, true));
        CHECK(log.closes[6] == 1);
        CHECK(slot.Holds());
        CHECK_FALSE(slot.Arrived(7, true));
        CHECK(slot.Take() == 5);
        CHECK(log.closes.count(5) == 0);
    }
    CHECK(log.closes[6] == 1);
    CHECK(log.closes[7] == 1);
    CHECK(log.closes.size() == 2);
}

TEST_CASE("wire.descriptor: one arriving with a partial message pending is refused", "[wire]")
{
    CloseLog log;
    DescriptorSlot slot(CloseLog::Close, &log);
    Decoder decoder(Direction::Requests);
    CHECK(slot.Arrived(8, decoder.Empty()));
    CHECK(slot.Take() == 8);

    Bytes bytes(MaxMessageSize);
    CreateBuffer buffer{16, 16, FormatXrgb};
    const size_t size = Encode(2, buffer, bytes.data(), bytes.size());
    REQUIRE(size == 20);
    decoder.Feed(bytes.data(), 10);
    Message message;
    CHECK(decoder.Next(&message) == DecodeStatus::Need);
    CHECK_FALSE(decoder.Empty());
    CHECK_FALSE(slot.Arrived(9, decoder.Empty()));
    CHECK(log.closes[9] == 1);
    CHECK_FALSE(slot.Holds());

    decoder.Feed(bytes.data() + 10, size - 10);
    CHECK(decoder.Next(&message) == DecodeStatus::Ready);
    CHECK(decoder.Empty());
    CHECK(slot.Arrived(10, decoder.Empty()));
    CHECK(slot.Take() == 10);
}

TEST_CASE("wire.descriptor: the destructor and Discard close what is held, once", "[wire]")
{
    CloseLog log;
    {
        DescriptorSlot slot(CloseLog::Close, &log);
        CHECK(slot.Arrived(11, true));
        slot.Discard();
        slot.Discard();
        CHECK(log.closes[11] == 1);
        CHECK(slot.Arrived(12, true));
    }
    CHECK(log.closes[11] == 1);
    CHECK(log.closes[12] == 1);
    CHECK(log.closes.size() == 2);

    CloseLog invalid;
    {
        DescriptorSlot slot(CloseLog::Close, &invalid);
        CHECK_FALSE(slot.Arrived(-1, true));
        CHECK_FALSE(slot.Holds());
    }
    CHECK(invalid.order.empty());
}

TEST_CASE("wire.descriptor: every descriptor is taken or closed exactly once", "[wire]")
{
    std::mt19937 random(99);
    CloseLog log;
    std::map<int, int> taken;
    int next = 100;
    {
        DescriptorSlot slot(CloseLog::Close, &log);
        for (int step = 0; step < 100000; ++step)
        {
            switch (random() % 4)
            {
            case 0:
            case 1:
                slot.Arrived(next++, random() % 3 != 0);
                break;
            case 2:
            {
                const int descriptor = slot.Take();
                if (descriptor >= 0)
                {
                    ++taken[descriptor];
                }
                break;
            }
            default:
                slot.Discard();
                break;
            }
        }
    }
    for (int descriptor = 100; descriptor < next; ++descriptor)
    {
        const int closed = log.closes.count(descriptor) ? log.closes[descriptor] : 0;
        const int owned = taken.count(descriptor) ? taken[descriptor] : 0;
        REQUIRE(closed + owned == 1);
    }
}
