#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/descriptor_slot.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"
#include "user/ui/glyph_ids.h"
#include "user/ui/pointer_ids.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Wire;

namespace
{

// The requests come first, then the events. M42's and Y2's follow the window protocol's own.
constexpr size_t RequestCount = 15 + 16 + 11 + 2 + 2 + 1 + 2 + 2 + 3 + 1 + 1 + 1 + 3 + 1;
constexpr std::array<Opcode, 126> AllOpcodes = {
    Opcode::Hello,
    Opcode::CreateSurface,
    Opcode::DestroySurface,
    Opcode::SetTitle,
    Opcode::SetSizeLimits,
    Opcode::CreateBuffer,
    Opcode::DestroyBuffer,
    Opcode::Attach,
    Opcode::Damage,
    Opcode::SetOpaque,
    Opcode::RequestFrame,
    Opcode::Commit,
    Opcode::SetPointer,
    Opcode::Pong,
    Opcode::PlacePopup,
    Opcode::MenuBegin,
    Opcode::MenuItem,
    Opcode::MenuEnd,
    Opcode::MenuState,
    Opcode::Notify,
    Opcode::SetLayer,
    Opcode::ShellFocus,
    Opcode::RegisterShortcut,
    Opcode::ShellAttach,
    Opcode::ShellAction,
    Opcode::SetIconRect,
    Opcode::SetLook,
    Opcode::SetAppFlags,
    Opcode::QuitRefuse,
    Opcode::AppMenuChoose,
    Opcode::SettingSet,
    Opcode::SettingValue,
    Opcode::AccessAttach,
    Opcode::AccessQuery,
    Opcode::AccessAction,
    Opcode::AccessHighlight,
    Opcode::AccessNode,
    Opcode::AccessChildren,
    Opcode::AccessString,
    Opcode::AccessRange,
    Opcode::AccessDone,
    Opcode::AccessEvent,
    Opcode::AccessAnnounce,
    Opcode::ClipboardSet,
    Opcode::ClipboardGet,
    Opcode::Wait,
    Opcode::Advance,
    Opcode::Capture,
    Opcode::InjectKey,
    Opcode::InjectPointer,
    Opcode::SetFullscreen,
    Opcode::TasksAttach,
    Opcode::DocumentDropped,
    Opcode::DragStart,
    Opcode::DragAccept,
    Opcode::DragCancel,
    Opcode::DragTypes,
    Opcode::SetGuarded,
    Opcode::ModesGet,
    Opcode::ModeSet,
    Opcode::ModeAnswer,
    Opcode::RaiseWindow,
    Opcode::Welcome,
    Opcode::Output,
    Opcode::Theme,
    Opcode::Configure,
    Opcode::Close,
    Opcode::Release,
    Opcode::Frame,
    Opcode::PointerEnter,
    Opcode::PointerLeave,
    Opcode::PointerMotion,
    Opcode::PointerButton,
    Opcode::PointerScroll,
    Opcode::KeyEnter,
    Opcode::KeyLeave,
    Opcode::Key,
    Opcode::Ping,
    Opcode::Error,
    Opcode::PopupDone,
    Opcode::MenuChosen,
    Opcode::LayerDone,
    Opcode::QuitRequested,
    Opcode::NotifyActivated,
    Opcode::SettingChanged,
    Opcode::OpenWindow,
    Opcode::Shortcut,
    Opcode::BackgroundPress,
    Opcode::ShellState,
    Opcode::ShellWindow,
    Opcode::AppMenuBegin,
    Opcode::AppMenuItem,
    Opcode::AppMenuEnd,
    Opcode::AppMenuState,
    Opcode::ShellApp,
    Opcode::Notification,
    Opcode::ShellWindowGone,
    Opcode::ShellAppGone,
    Opcode::ShellHint,
    Opcode::AppSetting,
    Opcode::OpenDocument,
    Opcode::ClipboardData,
    Opcode::Time,
    Opcode::Advanced,
    Opcode::Captured,
    Opcode::Injected,
    Opcode::TaskApp,
    Opcode::TaskAppGone,
    Opcode::AccessState,
    Opcode::AccessKey,
    Opcode::RelayAccessQuery,
    Opcode::RelayAccessAction,
    Opcode::RelayAccessNode,
    Opcode::RelayAccessChildren,
    Opcode::RelayAccessString,
    Opcode::RelayAccessRange,
    Opcode::RelayAccessDone,
    Opcode::RelayAccessEvent,
    Opcode::RelayAccessAnnounce,
    Opcode::DragEnter,
    Opcode::DragMotion,
    Opcode::DragLeave,
    Opcode::DragDrop,
    Opcode::DragEnd,
    Opcode::Modes,
    Opcode::ModeResult,
};

using Bytes = std::vector<uint8_t>;

Direction DirectionOf(Opcode opcode)
{
    return FindLayout(static_cast<uint16_t>(opcode))->direction;
}

std::string RandomText(std::mt19937& random, size_t limit)
{
    static const char* const Pieces[] = {"a",
                                         "Z",
                                         " ",
                                         "\xC3\xA9",
                                         "\xE2\x82\xAC",
                                         "\xF0\x9F\x98\x80",
                                         "\xED\x9F\xBF",
                                         "\xF4\x8F\xBF\xBF"};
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
    size_t largest = 0;
    for (Opcode opcode : AllOpcodes)
    {
        largest = std::max<size_t>(largest, FindLayout(static_cast<uint16_t>(opcode))->body_size);
    }
    CHECK(sizeof(Body) == largest);
    CHECK(largest == sizeof(AccessChildren));
    static_assert(HeaderSize + sizeof(AccessChildren) <= MaxMessageSize);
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
    // What M42 and typing leave free, and the numbers between the requests and the events.
    for (uint16_t opcode : {48, 55, 71, 100, 140, 148, 155, 174})
    {
        CHECK(FindLayout(opcode) == nullptr);
    }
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
    // None has no drawing: it comes after the last one that has.
    CHECK(static_cast<uint32_t>(PointerShape::None) == PointerShapeCount + 1);
    CHECK(ValidPointerShape(static_cast<uint32_t>(PointerShape::None)));
    CHECK_FALSE(ValidPointerShape(PointerShapeCount + 2));
    CHECK_FALSE(ValidPointerShape(0xFFFFFFFF));
    CHECK(static_cast<uint32_t>(PointerShape::Arrow) == 1);
    CHECK(static_cast<uint32_t>(PointerShape::Precise) == 13);
    CHECK(static_cast<uint32_t>(PointerShape::None) == 14);
}

TEST_CASE("wire.full screen: request 33, state bit 8, a body of one word", "[wire]")
{
    CHECK(static_cast<uint16_t>(Opcode::SetFullscreen) == 33);
    CHECK(StateFullscreen == 8);
    CHECK((StateFullscreen & (StateFocused | StateMaximized | StateSnapped)) == 0);
    const Layout* layout = FindLayout(33);
    REQUIRE(layout != nullptr);
    CHECK(layout->direction == Direction::Requests);
    CHECK(layout->object == ObjectRule::Numbered);
    CHECK(layout->body_size == sizeof(SetFullscreen));
    Message message;
    std::memset(&message, 0, sizeof(message));
    message.opcode = Opcode::SetFullscreen;
    message.object = 3;
    message.body.set_fullscreen = SetFullscreen{1};
    const Bytes bytes = EncodeToBytes(message);
    CHECK(bytes.size() == HeaderSize + 4);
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
    CHECK(ValidRole(RoleLayer));
    CHECK(RoleLayer == 4);
    CHECK_FALSE(ValidRole(0));
    CHECK_FALSE(ValidRole(5));
    CHECK_FALSE(ValidRole(16));
    CHECK_FALSE(ValidRole(0xFFFFFFFF));
    CHECK(Version == 16);
    CHECK(static_cast<uint32_t>(ErrorCode::NotPermitted) == 8);
    CHECK(static_cast<uint32_t>(ErrorCode::TooManyClients) == 7);
    for (uint32_t side = SideBelow; side <= SideLeft; ++side)
    {
        CHECK(ValidSide(side));
    }
    CHECK(SideRight == 5);
    CHECK(SideLeft == 6);
    CHECK_FALSE(ValidSide(0));
    CHECK_FALSE(ValidSide(7));
    CHECK_FALSE(ValidSide(0xFFFFFFFF));
}

TEST_CASE("wire.strings: zero-terminated, zeroed after, valid UTF-8", "[wire]")
{
    const auto valid = [](const Bytes& content)
    {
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
            CHECK(DecodeOne(DirectionOf(opcode), HeaderBytes(static_cast<uint16_t>(opcode), wrong,
                                                             object)) == DecodeStatus::Bad);
        }
    }
}

TEST_CASE("wire.decoder: sizes above 1024 are bad whatever the opcode", "[wire]")
{
    for (uint32_t size : {1025U, 1028U, 1032U, 4096U, 65532U})
    {
        for (Opcode opcode : AllOpcodes)
        {
            Bytes bytes =
                HeaderBytes(static_cast<uint16_t>(opcode), static_cast<uint16_t>(size), 1);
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
    for (uint16_t opcode :
         {uint16_t(0), uint16_t(29), uint16_t(30), uint16_t(45), uint16_t(100), uint16_t(139),
          uint16_t(148), uint16_t(167), uint16_t(200), uint16_t(0xFFFF)})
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
    const auto title = [](const Bytes& content)
    {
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
                const Bytes bytes =
                    EncodeToBytes(RandomMessage(random, AllOpcodes[random() % AllOpcodes.size()]));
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

// M42 A1a, T1.

namespace
{

struct NumberedRow
{
    Opcode opcode;
    uint16_t number;
    Direction direction;
    ObjectRule object;
    uint16_t body_size;
};

constexpr NumberedRow NewRows[] = {
    {Opcode::MenuBegin, 16, Direction::Requests, ObjectRule::None, 8},
    {Opcode::MenuItem, 17, Direction::Requests, ObjectRule::None, 124},
    {Opcode::MenuEnd, 18, Direction::Requests, ObjectRule::None, 4},
    {Opcode::MenuState, 19, Direction::Requests, ObjectRule::None, 12},
    {Opcode::Notify, 20, Direction::Requests, ObjectRule::None, 396},
    {Opcode::SetLayer, 21, Direction::Requests, ObjectRule::Numbered, 56},
    {Opcode::ShellFocus, 22, Direction::Requests, ObjectRule::Numbered, 4},
    {Opcode::RegisterShortcut, 23, Direction::Requests, ObjectRule::None, 16},
    {Opcode::ShellAttach, 24, Direction::Requests, ObjectRule::None, 4},
    {Opcode::ShellAction, 25, Direction::Requests, ObjectRule::None, 16},
    {Opcode::SetIconRect, 26, Direction::Requests, ObjectRule::None, 20},
    {Opcode::SetLook, 27, Direction::Requests, ObjectRule::None, 28},
    {Opcode::SetAppFlags, 28, Direction::Requests, ObjectRule::None, 4},
    {Opcode::QuitRefuse, 29, Direction::Requests, ObjectRule::None, 0},
    {Opcode::ClipboardSet, 30, Direction::Requests, ObjectRule::None, 492},
    {Opcode::AppMenuChoose, 31, Direction::Requests, ObjectRule::None, 12},
    {Opcode::ClipboardGet, 32, Direction::Requests, ObjectRule::None, 4},
    {Opcode::TasksAttach, 34, Direction::Requests, ObjectRule::None, 0},
    {Opcode::Wait, 37, Direction::Requests, ObjectRule::None, 12},
    {Opcode::Advance, 38, Direction::Requests, ObjectRule::None, 8},
    {Opcode::Capture, 39, Direction::Requests, ObjectRule::None, 36},
    {Opcode::InjectKey, 40, Direction::Requests, ObjectRule::None, 12},
    {Opcode::InjectPointer, 41, Direction::Requests, ObjectRule::None, 24},
    {Opcode::SettingSet, 43, Direction::Requests, ObjectRule::None, 516},
    {Opcode::SettingValue, 44, Direction::Requests, ObjectRule::None, 516},
    {Opcode::AccessAttach, 56, Direction::Requests, ObjectRule::None, 4},
    {Opcode::AccessQuery, 57, Direction::Requests, ObjectRule::None, 32},
    {Opcode::AccessAction, 58, Direction::Requests, ObjectRule::None, 280},
    {Opcode::AccessHighlight, 59, Direction::Requests, ObjectRule::None, 20},
    {Opcode::AccessNode, 60, Direction::Requests, ObjectRule::Numbered, 360},
    {Opcode::AccessChildren, 61, Direction::Requests, ObjectRule::Numbered, 532},
    {Opcode::AccessString, 62, Direction::Requests, ObjectRule::Numbered, 276},
    {Opcode::AccessRange, 63, Direction::Requests, ObjectRule::Numbered, 148},
    {Opcode::AccessDone, 64, Direction::Requests, ObjectRule::Numbered, 8},
    {Opcode::AccessEvent, 65, Direction::Requests, ObjectRule::Numbered, 44},
    {Opcode::AccessAnnounce, 66, Direction::Requests, ObjectRule::Numbered, 264},
    {Opcode::MenuChosen, 119, Direction::Events, ObjectRule::None, 8},
    {Opcode::LayerDone, 120, Direction::Events, ObjectRule::Numbered, 0},
    {Opcode::QuitRequested, 121, Direction::Events, ObjectRule::None, 0},
    {Opcode::NotifyActivated, 122, Direction::Events, ObjectRule::None, 4},
    {Opcode::SettingChanged, 123, Direction::Events, ObjectRule::None, 516},
    {Opcode::OpenWindow, 124, Direction::Events, ObjectRule::None, 0},
    {Opcode::Shortcut, 125, Direction::Events, ObjectRule::None, 8},
    {Opcode::BackgroundPress, 126, Direction::Events, ObjectRule::None, 16},
    {Opcode::ShellState, 127, Direction::Events, ObjectRule::None, 44},
    {Opcode::ShellWindow, 128, Direction::Events, ObjectRule::Numbered, 164},
    {Opcode::AppMenuBegin, 129, Direction::Events, ObjectRule::Numbered, 8},
    {Opcode::AppMenuItem, 130, Direction::Events, ObjectRule::Numbered, 124},
    {Opcode::AppMenuEnd, 131, Direction::Events, ObjectRule::Numbered, 4},
    {Opcode::AppMenuState, 132, Direction::Events, ObjectRule::Numbered, 12},
    {Opcode::ShellApp, 133, Direction::Events, ObjectRule::Numbered, 80},
    {Opcode::Notification, 134, Direction::Events, ObjectRule::Numbered, 396},
    {Opcode::ShellWindowGone, 135, Direction::Events, ObjectRule::Numbered, 0},
    {Opcode::ShellAppGone, 136, Direction::Events, ObjectRule::Numbered, 0},
    {Opcode::ShellHint, 137, Direction::Events, ObjectRule::None, 8},
    {Opcode::AppSetting, 138, Direction::Events, ObjectRule::Numbered, 516},
    {Opcode::OpenDocument, 139, Direction::Events, ObjectRule::None, 256},
    {Opcode::ClipboardData, 141, Direction::Events, ObjectRule::None, 492},
    {Opcode::TaskApp, 142, Direction::Events, ObjectRule::Numbered, 80},
    {Opcode::TaskAppGone, 143, Direction::Events, ObjectRule::Numbered, 0},
    {Opcode::Time, 144, Direction::Events, ObjectRule::None, 8},
    {Opcode::Advanced, 145, Direction::Events, ObjectRule::None, 84},
    {Opcode::Captured, 146, Direction::Events, ObjectRule::None, 28},
    {Opcode::Injected, 147, Direction::Events, ObjectRule::None, 8},
    {Opcode::AccessState, 156, Direction::Events, ObjectRule::None, 4},
    {Opcode::AccessKey, 157, Direction::Events, ObjectRule::None, 12},
    {Opcode::RelayAccessQuery, 158, Direction::Events, ObjectRule::Numbered, 32},
    {Opcode::RelayAccessAction, 159, Direction::Events, ObjectRule::Numbered, 280},
    {Opcode::RelayAccessNode, 160, Direction::Events, ObjectRule::None, 360},
    {Opcode::RelayAccessChildren, 161, Direction::Events, ObjectRule::None, 532},
    {Opcode::RelayAccessString, 162, Direction::Events, ObjectRule::None, 276},
    {Opcode::RelayAccessRange, 163, Direction::Events, ObjectRule::None, 148},
    {Opcode::RelayAccessDone, 164, Direction::Events, ObjectRule::None, 8},
    {Opcode::RelayAccessEvent, 165, Direction::Events, ObjectRule::None, 44},
    {Opcode::RelayAccessAnnounce, 166, Direction::Events, ObjectRule::None, 264},
    {Opcode::DragStart, 45, Direction::Requests, ObjectRule::None, 16},
    {Opcode::DragAccept, 46, Direction::Requests, ObjectRule::Numbered, 8},
    {Opcode::DragCancel, 47, Direction::Requests, ObjectRule::None, 4},
    {Opcode::DragTypes, 35, Direction::Requests, ObjectRule::Numbered, 128},
    {Opcode::SetGuarded, 36, Direction::Requests, ObjectRule::Numbered, 0},
    {Opcode::DragEnter, 167, Direction::Events, ObjectRule::Numbered, 24},
    {Opcode::DragMotion, 168, Direction::Events, ObjectRule::Numbered, 16},
    {Opcode::DragLeave, 169, Direction::Events, ObjectRule::Numbered, 4},
    {Opcode::DragDrop, 170, Direction::Events, ObjectRule::Numbered, 28},
    {Opcode::DragEnd, 171, Direction::Events, ObjectRule::None, 8},
    {Opcode::ModesGet, 67, Direction::Requests, ObjectRule::None, 0},
    {Opcode::ModeSet, 68, Direction::Requests, ObjectRule::None, 8},
    {Opcode::ModeAnswer, 69, Direction::Requests, ObjectRule::None, 4},
    {Opcode::RaiseWindow, 70, Direction::Requests, ObjectRule::None, 8},
    {Opcode::Modes, 172, Direction::Events, ObjectRule::None, 144},
    {Opcode::ModeResult, 173, Direction::Events, ObjectRule::None, 16},
};

Bytes Zeroed(size_t size)
{
    return Bytes(size, 0);
}

template <typename Body> Body Random(std::mt19937& random)
{
    Body body;
    auto* bytes = reinterpret_cast<uint8_t*>(&body);
    for (size_t index = 0; index < sizeof(Body); ++index)
    {
        bytes[index] = static_cast<uint8_t>(random());
    }
    return body;
}

} // namespace

TEST_CASE("wire.numbers: every message of M42 and Y2 at its number, direction, object and size",
          "[wire]")
{
    CHECK(std::size(NewRows) == 91);
    for (const NumberedRow& row : NewRows)
    {
        INFO(row.number);
        CHECK(static_cast<uint16_t>(row.opcode) == row.number);
        const Layout* layout = FindLayout(row.number);
        REQUIRE(layout != nullptr);
        CHECK(layout->opcode == row.opcode);
        CHECK(layout->direction == row.direction);
        CHECK(layout->object == row.object);
        CHECK(layout->body_size == row.body_size);
        CHECK(std::find(AllOpcodes.begin(), AllOpcodes.end(), row.opcode) != AllOpcodes.end());
    }
    // Requests 16 to 47 and events 119 to 147 are M42's, access takes 56 to 66 and 156 to 166,
    // and drag and drop's events are 167 to 171.
    for (const NumberedRow& row : NewRows)
    {
        const bool menus = row.number <= 47 || (row.number >= 119 && row.number <= 147);
        const bool access =
            (row.number >= 56 && row.number <= 66) || (row.number >= 156 && row.number <= 166);
        const bool drag = row.number >= 167 && row.number <= 171;
        const bool display = (row.number >= 67 && row.number <= 70) || row.number >= 172;
        CHECK((menus || access || drag || display));
    }
    // Typing's numbers are untouched.
    for (uint16_t number = 48; number <= 55; ++number)
    {
        CHECK(FindLayout(number) == nullptr);
        CHECK(FindLayout(number + 100) == nullptr);
    }
    // Every layout is in the list of the tests, once.
    size_t layouts = 0;
    for (uint32_t number = 0; number < 0x10000; ++number)
    {
        layouts += FindLayout(static_cast<uint16_t>(number)) != nullptr ? 1 : 0;
    }
    CHECK(layouts == AllOpcodes.size());
    // 33 of M39, M44's SetFullscreen, DocumentDropped and the rows above.
    CHECK(AllOpcodes.size() == 33 + 2 + std::size(NewRows));
}

TEST_CASE("wire.relayed bodies: two opcodes, one layout, each in its own direction", "[wire]")
{
    const std::vector<std::pair<Opcode, Opcode>> pairs = {
        {Opcode::MenuBegin, Opcode::AppMenuBegin},
        {Opcode::MenuItem, Opcode::AppMenuItem},
        {Opcode::MenuEnd, Opcode::AppMenuEnd},
        {Opcode::MenuState, Opcode::AppMenuState},
        {Opcode::Notify, Opcode::Notification},
        {Opcode::SettingSet, Opcode::AppSetting},
        {Opcode::ClipboardSet, Opcode::ClipboardData},
        {Opcode::SettingValue, Opcode::SettingChanged},
        {Opcode::AccessQuery, Opcode::RelayAccessQuery},
        {Opcode::AccessAction, Opcode::RelayAccessAction},
        {Opcode::AccessNode, Opcode::RelayAccessNode},
        {Opcode::AccessChildren, Opcode::RelayAccessChildren},
        {Opcode::AccessString, Opcode::RelayAccessString},
        {Opcode::AccessRange, Opcode::RelayAccessRange},
        {Opcode::AccessDone, Opcode::RelayAccessDone},
        {Opcode::AccessEvent, Opcode::RelayAccessEvent},
        {Opcode::AccessAnnounce, Opcode::RelayAccessAnnounce},
    };
    for (const auto& [request, event] : pairs)
    {
        INFO(static_cast<uint16_t>(request));
        const Layout* in = FindLayout(static_cast<uint16_t>(request));
        const Layout* out = FindLayout(static_cast<uint16_t>(event));
        REQUIRE(in != nullptr);
        REQUIRE(out != nullptr);
        CHECK(in->direction == Direction::Requests);
        CHECK(out->direction == Direction::Events);
        CHECK(in->body_size == out->body_size);
        CHECK(in->string_offset == out->string_offset);
        CHECK(in->string_length == out->string_length);
    }
    // The helper sends a body under its event's opcode.
    Bytes out(MaxMessageSize);
    const MenuEnd end{9};
    REQUIRE(EncodeRelayed(4, end, out.data(), out.size()) == 12);
    CHECK(out[0] == 131);
    CHECK(out[4] == 4);
    CHECK(out[8] == 9);
    REQUIRE(Encode(0, end, out.data(), out.size()) == 12);
    CHECK(out[0] == 18);
    CHECK(Decoder(Direction::Events).Feed(out.data(), 12) == 12);
    // A request is refused by the events' decoder and an event by the requests'.
    for (Opcode opcode : AllOpcodes)
    {
        const Layout* layout = FindLayout(static_cast<uint16_t>(opcode));
        const uint32_t object = layout->object == ObjectRule::None ? 0 : 3;
        const Bytes header =
            HeaderBytes(static_cast<uint16_t>(opcode),
                        static_cast<uint16_t>(HeaderSize + layout->body_size), object);
        const Direction other =
            layout->direction == Direction::Requests ? Direction::Events : Direction::Requests;
        CHECK(DecodeOne(other, header) == DecodeStatus::Bad);
        CHECK(DecodeOne(layout->direction, header) != DecodeStatus::Bad);
    }
}

TEST_CASE("wire.objects: the object rule of every new message", "[wire]")
{
    for (const NumberedRow& row : NewRows)
    {
        INFO(row.number);
        const uint16_t size = static_cast<uint16_t>(HeaderSize + row.body_size);
        const Bytes zero = HeaderBytes(row.number, size, 0);
        const Bytes some = HeaderBytes(row.number, size, 5);
        if (row.object == ObjectRule::None)
        {
            CHECK(DecodeOne(row.direction, zero) != DecodeStatus::Bad);
            CHECK(DecodeOne(row.direction, some) == DecodeStatus::Bad);
        }
        else
        {
            CHECK(DecodeOne(row.direction, zero) == DecodeStatus::Bad);
            CHECK(DecodeOne(row.direction, some) != DecodeStatus::Bad);
        }
    }
}

TEST_CASE("wire.strings of the new messages: one fixed string, terminated and zeroed after",
          "[wire]")
{
    struct StringRow
    {
        Opcode opcode;
        uint16_t offset;
        uint16_t length;
    };
    const StringRow rows[] = {
        {Opcode::MenuItem, 28, 96},
        {Opcode::AppMenuItem, 28, 96},
        {Opcode::Notify, 12, 384},
        {Opcode::Notification, 12, 384},
        {Opcode::SettingSet, 4, 512},
        {Opcode::SettingValue, 4, 512},
        {Opcode::AppSetting, 4, 512},
        {Opcode::SettingChanged, 4, 512},
        {Opcode::ShellWindow, 36, 128},
        {Opcode::ShellApp, 16, 64},
        {Opcode::TaskApp, 16, 64},
        {Opcode::AccessAction, 24, 256},
        {Opcode::RelayAccessAction, 24, 256},
        {Opcode::AccessString, 20, 256},
        {Opcode::RelayAccessString, 20, 256},
        {Opcode::AccessAnnounce, 8, 256},
        {Opcode::RelayAccessAnnounce, 8, 256},
    };
    for (const StringRow& row : rows)
    {
        INFO(static_cast<uint16_t>(row.opcode));
        const Layout* layout = FindLayout(static_cast<uint16_t>(row.opcode));
        REQUIRE(layout != nullptr);
        CHECK(layout->string_offset == row.offset);
        CHECK(layout->string_length == row.length);
        CHECK(row.offset + row.length == layout->body_size);
        const uint32_t object = layout->object == ObjectRule::None ? 0 : 1;
        const uint16_t size = static_cast<uint16_t>(HeaderSize + layout->body_size);
        Bytes good = HeaderBytes(static_cast<uint16_t>(row.opcode), size, object);
        good.resize(size, 0);
        CHECK(DecodeOne(layout->direction, good) == DecodeStatus::Ready);
        Bytes unterminated = good;
        std::memset(unterminated.data() + HeaderSize + row.offset, 'a', row.length);
        CHECK(DecodeOne(layout->direction, unterminated) == DecodeStatus::Bad);
        Bytes trailing = good;
        trailing[HeaderSize + row.offset] = 'a';
        trailing[HeaderSize + row.offset + row.length - 1] = 'b';
        CHECK(DecodeOne(layout->direction, trailing) == DecodeStatus::Bad);
        Bytes bad_utf8 = good;
        bad_utf8[HeaderSize + row.offset] = 0xC0;
        bad_utf8[HeaderSize + row.offset + 1] = 0x80;
        CHECK(DecodeOne(layout->direction, bad_utf8) == DecodeStatus::Bad);
    }
}

TEST_CASE("wire.encoders: the shell's bodies in little-endian bytes at their offsets", "[wire]")
{
    Bytes out(MaxMessageSize);
    SetLayer layer = {};
    layer.layer = LayerBar;
    layer.edges = EdgeLeft | EdgeTop | EdgeRight;
    layer.margin[0] = -1;
    layer.margin[3] = 7;
    layer.inset[1] = 4;
    layer.exclusive = 28;
    layer.keyboard = KeyboardWhileMapped;
    layer.flags = LayerDismissable | LayerScrim;
    layer.scrim = 0x80010203;
    REQUIRE(Encode(3, layer, out.data(), out.size()) == 64);
    CHECK(out[0] == 21);
    CHECK(out[2] == 64);
    CHECK(out[4] == 3);
    CHECK(out[8] == 3);       // layer
    CHECK(out[12] == 7);      // edges
    CHECK(out[16] == 0xFF);   // margin[0] = -1
    CHECK(out[16 + 12] == 7); // margin[3]
    CHECK(out[8 + 28] == 4);  // inset[1]
    CHECK(out[8 + 40] == 28);
    CHECK(out[8 + 44] == 2);
    CHECK(out[8 + 48] == 5);
    CHECK(out[8 + 52] == 0x03);
    CHECK(out[8 + 55] == 0x80);
    Decoder decoder(Direction::Requests);
    decoder.Feed(out.data(), 64);
    Message message;
    REQUIRE(decoder.Next(&message) == DecodeStatus::Ready);
    CHECK(message.body.set_layer.margin[0] == -1);
    CHECK(message.body.set_layer.inset[1] == 4);
    CHECK(message.body.set_layer.scrim == 0x80010203);

    MenuItem item = {};
    item.serial = 1;
    item.index = 2;
    item.menu = 3;
    item.kind = MenuKindItem;
    item.flags = MenuEnabled | MenuCheck;
    item.id = 9;
    item.glyph = 5;
    CopyString(item.text, MenuTextLength, "Save\tSuper+S");
    REQUIRE(Encode(0, item, out.data(), out.size()) == 132);
    CHECK(out[0] == 17);
    CHECK(out[8 + 8] == 3);
    CHECK(out[8 + 28] == 'S');
    CHECK(out[8 + 28 + 4] == '\t');
    REQUIRE(EncodeRelayed(77, item, out.data(), out.size()) == 132);
    CHECK(out[0] == 130);
    CHECK(out[4] == 77);

    ShellWindow window = {};
    window.app = 4;
    window.flags = ShellWindowFocused | ShellWindowVisible;
    window.workspace = 2;
    window.zone = 1;
    window.x = -5;
    window.order = 6;
    CopyString(window.title, TitleLength, "Notes \xE2\x80\x94 draft");
    REQUIRE(Encode(12, window, out.data(), out.size()) == 172);
    CHECK(out[0] == 128);
    CHECK(out[8 + 16] == 0xFB);
    CHECK(out[8 + 32] == 6);
    CHECK(out[8 + 36] == 'N');

    AccessChildren children = {};
    children.count = 64;
    children.children[63] = {7, 8};
    REQUIRE(Encode(5, children, out.data(), out.size()) == 540);
    CHECK(out[8 + 20 + 63 * 8] == 7);
    CHECK(out[8 + 20 + 63 * 8 + 4] == 8);
    CHECK(Encode(5, children, out.data(), 539) == 0);
    // An object where there is none, and none where it is needed.
    CHECK(Encode(0, children, out.data(), out.size()) == 0);
    CHECK(EncodeRelayed(0, item, out.data(), out.size()) == 0);
    CHECK(Encode(0, layer, out.data(), out.size()) == 0);
    // A string that is not valid is refused whole.
    item.text[MenuTextLength - 1] = 'x';
    CHECK(Encode(0, item, out.data(), out.size()) == 0);
}

TEST_CASE("wire.messages: every body of the shell's bounds round trips", "[wire]")
{
    std::mt19937 random(11);
    Bytes out(MaxMessageSize);
    for (int round = 0; round < 2000; ++round)
    {
        SettingSet setting = {};
        setting.serial = random();
        CopyString(setting.text, SettingTextLength, RandomText(random, 300).c_str());
        const size_t size = Encode(0, setting, out.data(), out.size());
        REQUIRE(size == 524);
        Decoder decoder(Direction::Requests);
        decoder.Feed(out.data(), size);
        Message message;
        REQUIRE(decoder.Next(&message) == DecodeStatus::Ready);
        CHECK(std::memcmp(&message.body.setting_set, &setting, sizeof(setting)) == 0);
    }
}

TEST_CASE("wire.glyphs: a stable list of their own", "[wire]")
{
    namespace UI = FeatherOS::UI;
    static_assert(GlyphCount == UI::GlyphCount);
    CHECK(ValidGlyph(0));
    CHECK(GlyphName(0) == nullptr);
    CHECK_FALSE(ValidGlyph(GlyphCount + 1));
    CHECK(GlyphName(GlyphCount + 1) == nullptr);
    CHECK_FALSE(ValidGlyph(0xFFFFFFFF));
    // Today the order is the toolkit's; when it changes, the wire numbers stay and the toolkit
    // maps them by name, so this is the one test to change.
    for (uint32_t glyph = 1; glyph <= GlyphCount; ++glyph)
    {
        INFO(glyph);
        REQUIRE(ValidGlyph(glyph));
        const char* name = GlyphName(glyph);
        REQUIRE(name != nullptr);
        CHECK(std::string("glyph.") + name == UI::GlyphDrawingNames[glyph - 1]);
        CHECK(GlyphByName(name, std::strlen(name)) == glyph);
        CHECK(GlyphByName(name, std::strlen(name) - 1) == 0);
    }
    CHECK(GlyphByName("", 0) == 0);
    CHECK(GlyphByName("folderx", 7) == 0);
    CHECK(GlyphByName("Folder", 6) == 0);
    CHECK(GlyphByName("folder", 6) == 1);
    CHECK(GlyphByName("arrow", 5) == 45);
    CHECK(GlyphByName("error", 5) == 47);
    CHECK(GlyphByName("picture", 7) == 48);
    CHECK(GlyphByName("fol\0er", 6) == 0);
}

TEST_CASE("wire.look: the counts SetLook is checked against are the toolkit's", "[wire]")
{
    namespace UI = FeatherOS::UI;
    static_assert(ThemeCount == UI::ThemeCount);
    static_assert(AccentCount == UI::AccentCount);
    SetLook look = {};
    look.workspace_count = 4;
    look.pointer_size = 24;
    CHECK(ValidSetLook(look));
    look.theme = ThemeCount - 1;
    look.accent = AccentCount - 1;
    look.flags = LookReduceMotion | LookButtonsRight | LookPlainWallpaper | LookScrollTraditional;
    look.pointer_speed = MaxPointerSpeed;
    look.flags |=
        (2 << LookLayoutShift) | (50 << LookRepeatDelayShift) | (30 << LookRepeatRateShift);
    look.flags |= LookSwapButtons;
    CHECK(ValidSetLook(look));
    for (const auto change :
         std::vector<void (*)(SetLook&)>{
             [](SetLook& l) { l.theme = ThemeCount; },
             [](SetLook& l) { l.accent = AccentCount; },
             [](SetLook& l) { l.flags = 1U << 29; },
             [](SetLook& l) { l.workspace_count = 0; },
             [](SetLook& l) { l.workspace_count = 10; },
             [](SetLook& l) { l.pointer_size = 0; },
             [](SetLook& l) { l.pointer_size = 129; },
             [](SetLook& l) { l.pointer_speed = MinPointerSpeed - 1; },
             [](SetLook& l) { l.pointer_speed = MaxPointerSpeed + 1; },
             [](SetLook& l) { l.flags = 3 << LookLayoutShift; },
             [](SetLook& l) { l.flags = 9 << LookRepeatDelayShift; },
             [](SetLook& l) { l.flags = 201 << LookRepeatDelayShift; },
             [](SetLook& l) { l.flags = 61 << LookRepeatRateShift; },
             [](SetLook& l) { l.flags = 1U << 30; },
             [](SetLook& l) { l.idle_seconds = MinIdleSeconds - 1; },
             [](SetLook& l) { l.idle_seconds = MaxIdleSeconds + 1; },
         })
    {
        SetLook bad = look;
        change(bad);
        CHECK_FALSE(ValidSetLook(bad));
    }
}

TEST_CASE("wire.layer: the lock's layer", "[wire]")
{
    SetLayer card = {};
    card.layer = LayerLock;
    CHECK(ValidLayer(card));
    card.keyboard = KeyboardWhileMapped;
    card.edges = EdgeBottom;
    card.flags = LayerScrim | LayerNoInput;
    card.scrim = 0x80000000U;
    CHECK(ValidLayer(card));
    const auto breaks = [&](auto change)
    {
        SetLayer bad = card;
        change(bad);
        return !ValidLayer(bad);
    };
    CHECK(breaks([](SetLayer& l) { l.exclusive = 28; }));
    CHECK(breaks([](SetLayer& l) { l.keyboard = KeyboardOnDemand; }));
    CHECK(breaks([](SetLayer& l) { l.keyboard = 3; }));
    CHECK(breaks([](SetLayer& l) { l.flags = LayerDismissable; }));
    CHECK(breaks([](SetLayer& l) { l.flags = LayerHidesInViews; }));
    CHECK(breaks([](SetLayer& l) { l.layer = LayerLock + 1; }));
}

TEST_CASE("wire.layer: each rule of SetLayer", "[wire]")
{
    SetLayer bar = {};
    bar.layer = LayerBar;
    bar.edges = EdgeLeft | EdgeTop | EdgeRight;
    bar.exclusive = 28;
    bar.keyboard = KeyboardOnDemand;
    CHECK(ValidLayer(bar));
    for (uint32_t layer = LayerDesktop; layer <= LayerModal; ++layer)
    {
        SetLayer other = bar;
        other.layer = layer;
        CHECK(ValidLayer(other));
    }
    const auto breaks = [&](auto change)
    {
        SetLayer bad = bar;
        change(bad);
        return !ValidLayer(bad);
    };
    CHECK(breaks([](SetLayer& l) { l.layer = 0; }));
    CHECK(breaks([](SetLayer& l) { l.layer = 8; }));
    CHECK(breaks([](SetLayer& l) { l.layer = 0xFFFFFFFF; }));
    CHECK(breaks([](SetLayer& l) { l.edges = 16; }));
    CHECK(breaks([](SetLayer& l) { l.keyboard = 3; }));
    CHECK(breaks([](SetLayer& l) { l.flags = 16; }));
    CHECK(breaks([](SetLayer& l) { l.margin[2] = 4097; }));
    CHECK(breaks([](SetLayer& l) { l.margin[1] = -4097; }));
    CHECK(breaks([](SetLayer& l) { l.margin[0] = INT32_MIN; }));
    CHECK(breaks([](SetLayer& l) { l.inset[3] = -1; }));
    CHECK(breaks([](SetLayer& l) { l.inset[0] = 4097; }));
    CHECK_FALSE(breaks(
        [](SetLayer& l)
        {
            l.margin[2] = 4096;
            l.inset[0] = 4096;
        }));
    CHECK(breaks([](SetLayer& l) { l.scrim = 1; }));
    // A scrim is a modal layer's: on any other layer it is refused.
    CHECK(breaks(
        [](SetLayer& l)
        {
            l.flags = LayerScrim;
            l.scrim = 0xFF000000;
        }));
    for (uint32_t layer = LayerDesktop; layer <= LayerModal; ++layer)
    {
        CHECK(breaks(
                  [layer](SetLayer& l)
                  {
                      l.layer = layer;
                      l.flags = LayerScrim;
                      l.scrim = 1;
                  }) == (layer != LayerModal));
    }
    // The reserved zone: at most 256 pixels, on one edge or on the odd one of three.
    CHECK(breaks([](SetLayer& l) { l.exclusive = 257; }));
    CHECK_FALSE(breaks([](SetLayer& l) { l.exclusive = 256; }));
    CHECK_FALSE(breaks(
        [](SetLayer& l)
        {
            l.exclusive = 0;
            l.edges = 0;
        }));
    CHECK_FALSE(breaks([](SetLayer& l) { l.edges = EdgeBottom; }));
    CHECK_FALSE(breaks([](SetLayer& l) { l.edges = EdgeLeft | EdgeTop | EdgeBottom; }));
    CHECK(breaks([](SetLayer& l) { l.edges = 0; }));
    CHECK(breaks([](SetLayer& l) { l.edges = EdgeLeft | EdgeRight; }));
    CHECK(breaks([](SetLayer& l) { l.edges = EdgeLeft | EdgeTop; }));
    CHECK(breaks([](SetLayer& l) { l.edges = 15; }));
    CHECK(breaks([](SetLayer& l) { l.edges = EdgeLeft | EdgeRight | EdgeTop | EdgeBottom; }));
}

TEST_CASE("wire.menu: each rule of a MenuItem and its list", "[wire]")
{
    const auto make = [](uint32_t menu, uint32_t kind, const char* text)
    {
        MenuItem item = {};
        item.menu = menu;
        item.kind = kind;
        item.flags = MenuEnabled;
        CopyString(item.text, MenuTextLength, text);
        return item;
    };
    CHECK(ValidMenuItem(make(0, MenuKindItem, "File")));
    CHECK(ValidMenuItem(make(12, MenuKindItem, "Open\tSuper+O")));
    CHECK(ValidMenuItem(make(1, MenuKindItem, "Open")));
    CHECK(ValidMenuItem(make(1, MenuKindSeparator, "")));
    CHECK(ValidMenuItem(make(1, MenuKindHeader, "Recent")));
    CHECK(ValidMenuItem(make(1, MenuKindItem, "Caf\xC3\xA9")));
    // A title is an item with a text and nothing else.
    CHECK_FALSE(ValidMenuItem(make(0, MenuKindSeparator, "")));
    CHECK_FALSE(ValidMenuItem(make(0, MenuKindHeader, "File")));
    CHECK_FALSE(ValidMenuItem(make(0, MenuKindItem, "")));
    CHECK_FALSE(ValidMenuItem(make(0, MenuKindItem, "File\tF")));
    {
        MenuItem title = make(0, MenuKindItem, "File");
        title.glyph = 1;
        CHECK_FALSE(ValidMenuItem(title));
    }
    CHECK_FALSE(ValidMenuItem(make(13, MenuKindItem, "x")));
    CHECK_FALSE(ValidMenuItem(make(1, 3, "x")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "\tSuper+O")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "a\tb\tc")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindHeader, "a\tb")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindSeparator, "x")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "a\nb")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "a\x1B[0m")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "a\x7F")));
    CHECK_FALSE(ValidMenuItem(make(1, MenuKindItem, "a\xC2\x85")));
    CHECK(ValidMenuItem(make(1, MenuKindItem, "a\xC2\xA0")));
    {
        MenuItem item = make(1, MenuKindItem, "x");
        item.index = MaxMenuItems - 1;
        CHECK(ValidMenuItem(item));
        item.index = MaxMenuItems;
        CHECK_FALSE(ValidMenuItem(item));
        item.index = 0;
        item.flags = 8;
        CHECK_FALSE(ValidMenuItem(item));
        item.flags = MenuChecked;
        CHECK_FALSE(ValidMenuItem(item));
        item.flags = MenuChecked | MenuCheck;
        CHECK(ValidMenuItem(item));
        item.flags = 0;
        item.glyph = GlyphCount;
        CHECK(ValidMenuItem(item));
        item.glyph = GlyphCount + 1;
        CHECK_FALSE(ValidMenuItem(item));
    }
    CHECK(ValidMenuBegin({1, 0}));
    CHECK(ValidMenuBegin({1, MaxMenuItems}));
    CHECK_FALSE(ValidMenuBegin({1, MaxMenuItems + 1}));
    CHECK_FALSE(ValidMenuBegin({1, 0xFFFFFFFF}));
    CHECK(ValidMenuState({1, 2, MenuEnabled | MenuCheck | MenuChecked}));
    CHECK_FALSE(ValidMenuState({1, 2, MenuChecked}));
    CHECK_FALSE(ValidMenuState({1, 2, 8}));
    CHECK(MaxMenus == 12);
    CHECK(MaxMenuItems == 256);
}

TEST_CASE("wire.notify: the title is a first line, the rest is the body", "[wire]")
{
    Notify notify = {};
    notify.id = 1;
    CopyString(notify.text, NoticeTextLength, "Done\nThe file was saved.\nTwo lines.");
    CHECK(ValidNotify(notify));
    notify.flags = NoticeReplaces;
    notify.glyph = 3;
    CHECK(ValidNotify(notify));
    notify.flags = NoticeShowFolder;
    CHECK(ValidNotify(notify));
    notify.flags = NoticeShowFolder | NoticeShowFile;
    CHECK(ValidNotify(notify));
    notify.flags = NoticeReplaces | NoticeShowFolder | NoticeShowFile;
    CHECK(ValidNotify(notify));
    notify.flags = 8;
    CHECK_FALSE(ValidNotify(notify));
    notify.flags = NoticeShowFile | 8;
    CHECK_FALSE(ValidNotify(notify));
    notify.flags = 0;
    notify.glyph = GlyphCount + 1;
    CHECK_FALSE(ValidNotify(notify));
    notify.glyph = 0;
    CopyString(notify.text, NoticeTextLength, "");
    CHECK_FALSE(ValidNotify(notify));
    CopyString(notify.text, NoticeTextLength, "\nbody only");
    CHECK_FALSE(ValidNotify(notify));
    CopyString(notify.text, NoticeTextLength, "title\ttab");
    CHECK_FALSE(ValidNotify(notify));
    CopyString(notify.text, NoticeTextLength, "title\x1B");
    CHECK_FALSE(ValidNotify(notify));
    CopyString(notify.text, NoticeTextLength, "a\xC2\x9B");
    CHECK_FALSE(ValidNotify(notify));
    std::memset(notify.text, 'a', NoticeTextLength - 1);
    notify.text[NoticeTextLength - 1] = 0;
    CHECK(ValidNotify(notify));
}

TEST_CASE("wire.requests: the small checks", "[wire]")
{
    CHECK(ValidShellFocus({0}));
    CHECK(ValidShellFocus({1}));
    CHECK_FALSE(ValidShellFocus({2}));
    CHECK(ValidShortcut({1, 57, ModShift | ModControl | ModAlt, ShortcutInDialog}));
    CHECK(ValidShortcut({0, 1, 0, 0}));
    CHECK(ValidShortcut({0, MaxKeyCode, 0, 0}));
    CHECK_FALSE(ValidShortcut({1, 0, 0, 0}));
    CHECK_FALSE(ValidShortcut({1, MaxKeyCode + 1, 0, 0}));
    CHECK_FALSE(ValidShortcut({1, 57, 8, 0}));
    CHECK_FALSE(ValidShortcut({1, 57, 0, 2}));
    for (uint32_t action = 0; action < 40; ++action)
    {
        const bool known =
            (action >= 1 && action <= 12) || (action >= 20 && action <= 23) || action == ActionLock ||
            action == ActionRemoveWorkspace;
        if (action == ActionNotifyActivated)
        {
            // The value is the notification's id, whatever it is.
            for (const uint32_t id : {0U, 1U, 1000U, 0xFFFFFFFFU})
            {
                CHECK(ValidShellAction({action, 0, 1, id}));
            }
            continue;
        }
        const bool workspace = (action >= ActionMoveToWorkspace && action <= ActionSetWorkspaceCount) ||
                               action == ActionRemoveWorkspace;
        // The value an action takes: a workspace from 1, a zone for Snap, else 0.
        const uint32_t value = workspace ? 3 : 0;
        CHECK(ValidShellAction({action, 1, 1, value}) == known);
        if (!known)
        {
            continue;
        }
        CHECK(ValidShellAction({action, 1, 1, 1000}) == false);
        CHECK(ValidShellAction({action, 1, 1, 0xFFFFFFFF}) == false);
        CHECK(ValidShellAction({action, 1, 1, value + 1}) ==
              (action == ActionSnap ? true : (workspace && value + 1 <= MaxWorkspaces)));
    }
    for (uint32_t zone = 0; zone <= 8; ++zone)
    {
        CHECK(ValidShellAction({ActionSnap, 1, 0, zone}) == (zone <= MaxSnapZone));
    }
    for (const uint32_t action :
         {ActionMoveToWorkspace, ActionSetWorkspace, ActionSetWorkspaceCount,
          ActionRemoveWorkspace})
    {
        CHECK_FALSE(ValidShellAction({action, 1, 0, 0}));
        CHECK(ValidShellAction({action, 1, 0, 1}));
        CHECK(ValidShellAction({action, 1, 0, MaxWorkspaces}));
        CHECK_FALSE(ValidShellAction({action, 1, 0, MaxWorkspaces + 1}));
    }
    CHECK_FALSE(ValidShellAction({0xFFFFFFFF, 0, 0, 0}));
    CHECK(ValidSetIconRect({1, -65536, 65536, 16384, 0}));
    CHECK_FALSE(ValidSetIconRect({1, -65537, 0, 1, 1}));
    CHECK_FALSE(ValidSetIconRect({1, 0, 65537, 1, 1}));
    CHECK_FALSE(ValidSetIconRect({1, 0, 0, -1, 1}));
    CHECK_FALSE(ValidSetIconRect({1, 0, 0, 1, 16385}));
    CHECK_FALSE(ValidSetIconRect({1, INT32_MIN, INT32_MAX, INT32_MAX, INT32_MIN}));
    CHECK(ValidSetAppFlags({3}));
    CHECK_FALSE(ValidSetAppFlags({8}));
    CHECK(MaxShortcuts == 32);
    CHECK(MaxIconRects == 32);
}

TEST_CASE("wire.settings: key=value to set, a key to ask", "[wire]")
{
    SettingSet set = {};
    const auto with = [&](const char* text)
    {
        CopyString(set.text, SettingTextLength, text);
        return ValidSetting(set);
    };
    CHECK(with("theme.mode=dark"));
    CHECK(with("a="));
    CHECK(with("a=b=c"));
    CHECK(with("dock.items=files,notes"));
    CHECK(with("motion"));
    CHECK(with("workspaces.count"));
    CHECK(with("a-b_c.d9"));
    CHECK(with("a=caf\xC3\xA9"));
    CHECK_FALSE(with(""));
    CHECK_FALSE(with("=dark"));
    CHECK_FALSE(with("*="));
    CHECK_FALSE(with("Motion"));
    CHECK_FALSE(with("a b=c"));
    CHECK_FALSE(with("a=b\nc=d"));
    CHECK_FALSE(with("a=\x1B"));
    CHECK_FALSE(with("a\t=b"));
    CHECK(with(std::string(MaxSettingKey, 'k').c_str()));
    CHECK(with((std::string(MaxSettingKey, 'k') + "=v").c_str()));
    CHECK_FALSE(with(std::string(MaxSettingKey + 1, 'k').c_str()));
    CHECK_FALSE(with((std::string(MaxSettingKey + 1, 'k') + "=v").c_str()));
    CHECK(with((std::string(MaxSettingKey, 'k') + "=" + std::string(400, 'v')).c_str()));
    std::memset(set.text, 'k', SettingTextLength - 1);
    set.text[SettingTextLength - 1] = 0;
    CHECK_FALSE(ValidSetting(set));
    std::memset(set.text, 'k', SettingTextLength);
    CHECK_FALSE(ValidSetting(set));
    SettingValue value = {};
    const auto answer = [&](const char* text)
    {
        CopyString(value.text, SettingTextLength, text);
        return ValidSettingValue(value);
    };
    CHECK(answer("theme.mode="));
    CHECK(answer("theme.mode=light"));
    CHECK_FALSE(answer("theme.mode"));
    CHECK_FALSE(answer("=light"));
    CHECK_FALSE(answer("Theme=light"));
    CHECK_FALSE(answer("a=\x1B"));
    CHECK(MaxPendingSettings == 8);
    CHECK(SettingsPerSecond == 16);
    CHECK(SettingAnswerMs == 2000);
}

TEST_CASE("wire.access: the checks the server makes of a body", "[wire]")
{
    CHECK(ValidAccessStatus(0));
    CHECK(ValidAccessStatus(5));
    CHECK_FALSE(ValidAccessStatus(6));
    CHECK(ValidAccessAttach({0}));
    CHECK(ValidAccessAttach({AccessAttachTree | AccessAttachHighlight}));
    // The reader's keys are Y6's.
    CHECK_FALSE(ValidAccessAttach({AccessAttachKeys}));
    CHECK_FALSE(ValidAccessAttach({7}));
    CHECK_FALSE(ValidAccessAttach({8}));
    CHECK(ValidAccessState({3}));
    CHECK_FALSE(ValidAccessState({4}));
    const auto query = [](uint32_t kind, uint32_t a, uint32_t b, uint32_t c)
    {
        AccessQuery body = {};
        body.kind = kind;
        body.a = a;
        body.b = b;
        body.c = c;
        return ValidAccessQuery(body);
    };
    for (uint32_t kind : {0U, 7U, 8U, 0xFFFFFFFFU})
    {
        CHECK_FALSE(query(kind, 0, 0, 0));
    }
    CHECK(query(QueryNode, 0, 0, 0));
    CHECK_FALSE(query(QueryNode, 1, 0, 0));
    CHECK_FALSE(query(QueryNode, 0, 1, 0));
    CHECK_FALSE(query(QueryNode, 0, 0, 1));
    CHECK(query(QueryChildren, 0, 0, 0));
    CHECK(query(QueryChildren, 0xFFFFFFFF, 0, 0));
    CHECK_FALSE(query(QueryChildren, 0, 1, 0));
    CHECK(query(QueryString, StringName, 0, 0));
    CHECK(query(QueryString, StringShortcut, MaxAccessTextBytes, 0));
    CHECK_FALSE(query(QueryString, 0, 0, 0));
    CHECK_FALSE(query(QueryString, 5, 0, 0));
    CHECK_FALSE(query(QueryString, StringName, MaxAccessTextBytes + 1, 0));
    CHECK_FALSE(query(QueryString, StringName, 0, 1));
    CHECK(query(QueryRectangles, 0, 0, 0));
    CHECK(query(QueryRectangles, 3, 7, 0));
    CHECK_FALSE(query(QueryRectangles, 8, 7, 0));
    CHECK_FALSE(query(QueryRectangles, 0, MaxAccessTextBytes + 1, 0));
    CHECK_FALSE(query(QueryRectangles, 0, 0, 1));
    CHECK(query(QueryNodeAtPoint, 0, 0, 0));
    CHECK(query(QueryNodeAtPoint, MaxAccessPoint, MaxAccessPoint, 0));
    CHECK_FALSE(query(QueryNodeAtPoint, MaxAccessPoint + 1, 0, 0));
    CHECK_FALSE(query(QueryNodeAtPoint, 0, 0xFFFFFFFF, 0));
    CHECK(query(QueryUnitRange, 0, 0, 0));
    CHECK(query(QueryUnitRange, AccessUnitCount - 1, MaxAccessTextBytes, 0));
    CHECK_FALSE(query(QueryUnitRange, AccessUnitCount, 0, 0));
    CHECK_FALSE(query(QueryUnitRange, 0, MaxAccessTextBytes + 1, 0));

    AccessNode node = {};
    node.caret = AccessNone;
    node.anchor = AccessNone;
    CHECK(ValidAccessNode(node));
    node.text_length = 10;
    node.caret = 10;
    node.anchor = 0;
    CHECK(ValidAccessNode(node));
    node.caret = 11;
    CHECK_FALSE(ValidAccessNode(node));
    node.caret = 3;
    node.anchor = 11;
    CHECK_FALSE(ValidAccessNode(node));
    node.anchor = AccessNone;
    node.set_size = 3;
    node.set_index = 2;
    CHECK(ValidAccessNode(node));
    node.set_index = 3;
    CHECK_FALSE(ValidAccessNode(node));
    node.set_size = 0;
    CHECK_FALSE(ValidAccessNode(node));
    node.set_index = 0;
    node.width = -1;
    CHECK_FALSE(ValidAccessNode(node));
    node.width = 0;
    node.text_length = 256 * 1024 + 1;
    node.caret = AccessNone;
    CHECK_FALSE(ValidAccessNode(node));
    // What the toolkit does not number is no node: the last of each is valid, the next is not.
    {
        const auto with = [](auto change)
        {
            AccessNode one = {};
            one.caret = AccessNone;
            one.anchor = AccessNone;
            change(one);
            return ValidAccessNode(one);
        };
        CHECK(with([](AccessNode& one) { one.role = MaxAccessRole; }));
        CHECK_FALSE(with([](AccessNode& one) { one.role = MaxAccessRole + 1; }));
        CHECK(with([](AccessNode& one) { one.states = AccessStateBits; }));
        CHECK_FALSE(with([](AccessNode& one) { one.states = AccessStateBits + 1; }));
        CHECK(with([](AccessNode& one) { one.actions = AccessActionBits; }));
        CHECK_FALSE(with([](AccessNode& one) { one.actions = AccessActionBits + 1; }));
        CHECK(with([](AccessNode& one) { one.relation = MaxAccessRelation; }));
        CHECK_FALSE(with([](AccessNode& one) { one.relation = MaxAccessRelation + 1; }));
        CHECK(with(
            [](AccessNode& one)
            {
                one.minimum = 5;
                one.maximum = 5;
            }));
        CHECK_FALSE(with(
            [](AccessNode& one)
            {
                one.minimum = 6;
                one.maximum = 5;
            }));
    }
    node = {};
    node.caret = AccessNone;
    node.anchor = AccessNone;
    std::memset(node.identifier, 'i', AccessTextLength - 1);
    CHECK(ValidAccessNode(node));
    node.identifier[AccessTextLength - 1] = 'i';
    CHECK_FALSE(ValidAccessNode(node));
    std::memcpy(node.identifier, "ok\x01", 4);
    CHECK_FALSE(ValidAccessNode(node));
    node = {};
    node.status = 6;
    CHECK_FALSE(ValidAccessNode(node));
    // A reply that is not Ok holds nothing but its serial and status.
    for (const uint32_t status :
         {AccessNoSuchNode, AccessRefused, AccessTimeout, AccessGone, AccessBusy})
    {
        AccessNode empty = {};
        empty.serial = 77;
        empty.status = status;
        CHECK(ValidAccessNode(empty));
        for (size_t field = 2; field < sizeof(AccessNode) / 4; ++field)
        {
            AccessNode dirty = empty;
            reinterpret_cast<uint32_t*>(&dirty)[field] = 1;
            CHECK_FALSE(ValidAccessNode(dirty));
        }
    }

    AccessChildren children = {};
    children.count = 64;
    children.total = 100;
    children.first = 36;
    for (uint32_t index = 0; index < 64; ++index)
    {
        children.children[index] = {index + 1, 0};
    }
    CHECK(ValidAccessChildren(children));
    children.first = 37;
    CHECK_FALSE(ValidAccessChildren(children));
    children.first = 0xFFFFFFFF;
    CHECK_FALSE(ValidAccessChildren(children));
    children.first = 0;
    children.count = 65;
    CHECK_FALSE(ValidAccessChildren(children));
    children.count = 3;
    CHECK_FALSE(ValidAccessChildren(children));
    for (uint32_t index = 3; index < 64; ++index)
    {
        children.children[index] = {};
    }
    CHECK(ValidAccessChildren(children));
    children.status = AccessTimeout;
    CHECK_FALSE(ValidAccessChildren(children));
    children.count = 0;
    for (auto& child : children.children)
    {
        child = {};
    }
    CHECK_FALSE(ValidAccessChildren(children));
    children.first = 0;
    children.total = 0;
    CHECK(ValidAccessChildren(children));

    AccessString text = {};
    text.kind = StringName;
    text.total = 5;
    CopyString(text.text, AccessTextLength, "hello");
    CHECK(ValidAccessString(text));
    text.offset = 1;
    CHECK_FALSE(ValidAccessString(text));
    text.total = 6;
    CHECK(ValidAccessString(text));
    text.offset = 7;
    CHECK_FALSE(ValidAccessString(text));
    text.offset = 0;
    text.kind = 0;
    CHECK_FALSE(ValidAccessString(text));
    text.kind = 5;
    CHECK_FALSE(ValidAccessString(text));
    text.kind = StringShortcut;
    text.status = AccessRefused;
    CHECK_FALSE(ValidAccessString(text));
    CopyString(text.text, AccessTextLength, "");
    CHECK_FALSE(ValidAccessString(text));
    text.kind = 0;
    text.total = 0;
    text.offset = 0;
    CHECK(ValidAccessString(text));
    text.kind = StringShortcut;
    text.total = 5;
    text.status = AccessOk;
    text.total = 256 * 1024 + 1;
    CHECK_FALSE(ValidAccessString(text));

    AccessRange range = {};
    range.begin = 2;
    range.end = 5;
    range.count = 8;
    for (auto& rectangle : range.rectangles)
    {
        rectangle = {1, 2, 3, 4};
    }
    CHECK(ValidAccessRange(range));
    range.count = 9;
    CHECK_FALSE(ValidAccessRange(range));
    range.count = 7;
    CHECK_FALSE(ValidAccessRange(range));
    range.rectangles[7] = {};
    CHECK(ValidAccessRange(range));
    range.begin = 6;
    CHECK_FALSE(ValidAccessRange(range));
    CHECK(ValidAccessDone({1, 0}));
    CHECK_FALSE(ValidAccessDone({1, 6}));
}

TEST_CASE("wire.display strings: no control characters but the allowed ones", "[wire]")
{
    const auto check = [](const char* text, bool tab, bool newline)
    {
        std::vector<char> field(32, 0);
        std::strncpy(field.data(), text, 31);
        return ValidDisplayString(field.data(), field.size(), tab, newline);
    };
    CHECK(check("plain", false, false));
    CHECK(check("", false, false));
    CHECK(check("caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80", false, false));
    CHECK_FALSE(check("a\tb", false, false));
    CHECK(check("a\tb", true, false));
    CHECK_FALSE(check("a\nb", true, false));
    CHECK(check("a\nb", false, true));
    CHECK_FALSE(check("a\nb", true, false));
    CHECK_FALSE(check("a\rb", true, true));
    CHECK_FALSE(check("a\x01", true, true));
    CHECK_FALSE(check("a\x1F", true, true));
    CHECK_FALSE(check("a\x7F", true, true));
    CHECK_FALSE(check("a\xC2\x80", true, true));
    CHECK_FALSE(check("a\xC2\x9F", true, true));
    CHECK(check("a\xC2\xA0", true, true));
    CHECK(check("a\xC3\x80", true, true));
    CHECK_FALSE(check("a\xC0\x80", true, true));
    std::vector<char> unterminated(8, 'a');
    CHECK_FALSE(ValidDisplayString(unterminated.data(), unterminated.size(), true, true));
    CHECK(ValidUtf8("a\xC3\xA9", 3));
    CHECK_FALSE(ValidUtf8("a\xC3", 2));
    CHECK_FALSE(ValidUtf8("\xED\xA0\x80", 3));
    CHECK(ValidUtf8("", 0));
    // A zero byte is valid UTF-8 here: the caller decides what a terminator means.
    CHECK(ValidUtf8("a\0b", 3));
}

TEST_CASE("wire.fields: random bodies never break a check", "[wire]")
{
    std::mt19937 random(2027);
    size_t accepted = 0;
    for (int round = 0; round < 200000; ++round)
    {
        const MenuItem item = Random<MenuItem>(random);
        accepted += ValidMenuItem(item) ? 1 : 0;
        const SetLayer layer = Random<SetLayer>(random);
        accepted += ValidLayer(layer) ? 1 : 0;
        SetLayer near = {};
        near.layer = 1 + random() % 7;
        near.edges = random() % 16;
        near.exclusive = random() % 300;
        near.keyboard = random() % 3;
        near.flags = random() % 16;
        near.scrim = (near.flags & LayerScrim) != 0 ? random() : 0;
        for (size_t side = 0; side < 4; ++side)
        {
            near.margin[side] = static_cast<int32_t>(random() % 9000) - 4500;
            near.inset[side] = static_cast<int32_t>(random() % 4500);
        }
        accepted += ValidLayer(near) ? 1 : 0;
        accepted += ValidNotify(Random<Notify>(random)) ? 1 : 0;
        accepted += ValidSetting(Random<SettingSet>(random)) ? 1 : 0;
        accepted += ValidSetLook(Random<SetLook>(random)) ? 1 : 0;
        accepted += ValidSetIconRect(Random<SetIconRect>(random)) ? 1 : 0;
        accepted += ValidShortcut(Random<RegisterShortcut>(random)) ? 1 : 0;
        accepted += ValidShellAction(Random<ShellAction>(random)) ? 1 : 0;
        accepted += ValidAccessNode(Random<AccessNode>(random)) ? 1 : 0;
        accepted += ValidAccessChildren(Random<AccessChildren>(random)) ? 1 : 0;
        accepted += ValidAccessString(Random<AccessString>(random)) ? 1 : 0;
        accepted += ValidAccessRange(Random<AccessRange>(random)) ? 1 : 0;
        accepted += ValidAccessQuery(Random<AccessQuery>(random)) ? 1 : 0;
    }
    CHECK(accepted > 5000);
}

TEST_CASE("wire.clean: a name with a control character is cleaned, not refused", "[wire]")
{
    const auto cleaned = [](const char* text, bool tab, bool newline)
    {
        std::vector<char> field(32, 0);
        std::strncpy(field.data(), text, 31);
        CleanDisplayString(field.data(), field.size(), tab, newline);
        return std::string(field.data());
    };
    CHECK(cleaned("plain", false, false) == "plain");
    CHECK(cleaned("a\x01"
                  "b\x1F"
                  "c\x7F"
                  "d",
                  true, true) == "a b c d");
    CHECK(cleaned("a\tb\nc", false, false) == "a b c");
    CHECK(cleaned("a\tb\nc", true, false) == "a\tb c");
    CHECK(cleaned("a\tb\nc", false, true) == "a b\nc");
    CHECK(cleaned("a\xC2\x85"
                  "b",
                  true, true) == "a  b");
    CHECK(cleaned("a\xC2\x9F"
                  "b",
                  true, true) == "a  b");
    CHECK(cleaned("a\xC2\xA0"
                  "b",
                  true, true) == "a\xC2\xA0"
                                 "b");
    CHECK(cleaned("caf\xC3\xA9 \xE2\x82\xAC", true, true) == "caf\xC3\xA9 \xE2\x82\xAC");
    // The cleaned text is what ValidDisplayString takes, and the same length.
    std::vector<char> field(16, 0);
    std::memcpy(field.data(), "x\x01\xC2\x80y\n", 7);
    CleanDisplayString(field.data(), field.size(), false, false);
    CHECK(ValidDisplayString(field.data(), field.size(), false, false));
    CHECK(std::string(field.data()) == "x   y ");

    MenuItem item = {};
    item.menu = 2;
    item.kind = MenuKindItem;
    item.flags = MenuEnabled;
    CopyString(item.text, MenuTextLength,
               "Recent\x01 \tfile\t\xC2\x85"
               "name\n\tx");
    CHECK_FALSE(ValidMenuItem(item));
    CleanMenuItem(&item);
    CHECK(std::string(item.text) == "Recent  \tfile   name  x");
    CHECK(ValidMenuItem(item));
    // A title, a header and a separator take no tab at all.
    MenuItem title = {};
    title.kind = MenuKindItem;
    CopyString(title.text, MenuTextLength, "Fi\tle\n");
    CleanMenuItem(&title);
    CHECK(std::string(title.text) == "Fi le ");
    CHECK(ValidMenuItem(title));
    MenuItem header = {};
    header.menu = 1;
    header.kind = MenuKindHeader;
    CopyString(header.text, MenuTextLength, "Re\tcent");
    CleanMenuItem(&header);
    CHECK(ValidMenuItem(header));

    Notify notify = {};
    CopyString(notify.text, NoticeTextLength,
               "Saved \x01report\tdone\nIn \x7F"
               "full\xC2\x9B.");
    CHECK_FALSE(ValidNotify(notify));
    CleanNotify(&notify);
    CHECK(std::string(notify.text) == "Saved  report done\nIn  full  .");
    CHECK(ValidNotify(notify));

    // Whatever a hostile app puts in the strings, the cleaned item or notice passes the checks
    // that are about text.
    std::mt19937 random(14);
    for (int round = 0; round < 50000; ++round)
    {
        static const char* const Pieces[] = {
            "a",        "\t",       "\n",       "\x01",     "\x1B",         "\x7F",
            "\xC2\x80", "\xC2\x9F", "\xC2\xA0", "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80",
            " "};
        std::string text = "x";
        const size_t count = random() % 40;
        for (size_t index = 0; index < count; ++index)
        {
            text += Pieces[random() % 13];
        }
        MenuItem hostile = {};
        hostile.menu = random() % 3;
        hostile.kind = hostile.menu == 0 ? MenuKindItem : random() % 3;
        hostile.flags = MenuEnabled;
        if (hostile.kind != MenuKindSeparator)
        {
            CopyString(hostile.text, MenuTextLength, text.c_str());
            CleanMenuItem(&hostile);
            REQUIRE(ValidMenuItem(hostile));
        }
        Notify notice = {};
        CopyString(notice.text, NoticeTextLength, text.c_str());
        CleanNotify(&notice);
        REQUIRE(ValidNotify(notice));
    }
}

TEST_CASE("wire.tables: every value of the design's tables is what it says", "[wire]")
{
    // 1.3: layers, edges, keyboard, flags.
    CHECK(LayerDesktop == 1);
    CHECK(LayerDock == 2);
    CHECK(LayerBar == 3);
    CHECK(LayerPopover == 4);
    CHECK(LayerNotice == 5);
    CHECK(LayerModal == 6);
    CHECK((EdgeLeft | EdgeTop | EdgeRight | EdgeBottom) == 15);
    CHECK(EdgeLeft == 1);
    CHECK(EdgeTop == 2);
    CHECK(EdgeRight == 4);
    CHECK(EdgeBottom == 8);
    CHECK(KeyboardNever == 0);
    CHECK(KeyboardOnDemand == 1);
    CHECK(KeyboardWhileMapped == 2);
    CHECK(LayerDismissable == 1);
    CHECK(LayerNoInput == 2);
    CHECK(LayerScrim == 4);
    CHECK(LayerHidesInViews == 8);
    // 1.4: shortcut modifiers beside Super.
    CHECK(ModShift == 1);
    CHECK(ModControl == 2);
    CHECK(ModAlt == 4);
    CHECK(ShortcutInDialog == 1);
    // 1.5: actions, state flags and hints.
    const uint32_t actions[] = {
        ActionActivate,    ActionMinimize,        ActionRestore,      ActionClose,
        ActionSnap,        ActionMoveToWorkspace, ActionSetWorkspace, ActionSetWorkspaceCount,
        ActionShowDesktop, ActionSwitcher,        ActionOverview,     ActionWindowMenu};
    for (uint32_t index = 0; index < 12; ++index)
    {
        CHECK(actions[index] == index + 1);
    }
    CHECK(ActionOpenWindow == 20);
    CHECK(ActionQuit == 21);
    CHECK(ActionForceQuit == 22);
    CHECK(ActionHideApp == 23);
    CHECK(ActionNotifyActivated == 24);
    CHECK(ActionLock == 25);
    CHECK(ActionRemoveWorkspace == 26);
    CHECK(LayerLock == 7);
    CHECK(ShellViewOpen == 1);
    CHECK(ShellLocked == 2);
    CHECK(ShellWindowFocused == 1);
    CHECK(ShellWindowMinimized == 2);
    CHECK(ShellWindowVisible == 4);
    CHECK(ShellAppUnresponsive == 1);
    CHECK(ShellAppOpensWindows == 2);
    CHECK(ShellAppLaunched == 4);
    CHECK(ShellAppQuitsWithLastWindow == 8);
    CHECK(ShellAppHasMenus == 16);
    CHECK(ShellAppAttention == 32);
    CHECK(HintNoWindows == 1);
    CHECK(HintMovedToWorkspace == 2);
    CHECK(HintAppEndedBadly == 3);
    CHECK(HintQuitRefused == 4);
    CHECK(AppOpensWindows == 1);
    CHECK(AppQuitsWithLastWindow == 2);
    // 1.6: menus.
    CHECK(MenuKindItem == 0);
    CHECK(MenuKindSeparator == 1);
    CHECK(MenuKindHeader == 2);
    CHECK(MenuEnabled == 1);
    CHECK(MenuCheck == 2);
    CHECK(MenuChecked == 4);
    // 1.9 and 1.12.
    CHECK(NoticeReplaces == 1);
    CHECK(LookReduceMotion == 1);
    CHECK(LookButtonsRight == 2);
    CHECK(LookPlainWallpaper == 4);
    // 1.15: access.
    CHECK(AccessOk == 0);
    CHECK(AccessNoSuchNode == 1);
    CHECK(AccessRefused == 2);
    CHECK(AccessTimeout == 3);
    CHECK(AccessGone == 4);
    CHECK(AccessBusy == 5);
    CHECK(QueryNode == 1);
    CHECK(QueryChildren == 2);
    CHECK(QueryString == 3);
    CHECK(QueryRectangles == 4);
    CHECK(QueryNodeAtPoint == 5);
    CHECK(QueryUnitRange == 6);
    CHECK(StringName == 1);
    CHECK(StringValue == 2);
    CHECK(StringDescription == 3);
    CHECK(StringShortcut == 4);
    CHECK(AccessNone == 0xFFFFFFFF);
    CHECK(MaxAccessChildren == 64);
    CHECK(MaxAccessRectangles == 8);
    CHECK(MaxAccessReaders == 1);
    // 1.3 and 1.16: the Shell role's limits and the other bounds.
    CHECK(MaxShellSurfaces == 16);
    CHECK(MaxShellBuffers == 32);
    CHECK(MaxShellMappedBytes == 64U * 1024 * 1024);
    CHECK(MaxLayerExclusive == 256);
    CHECK(MaxPendingSettings == 8);
    CHECK(MenuTextLength == 96);
    CHECK(NoticeTextLength == 384);
    CHECK(SettingTextLength == 512);
    CHECK(ValidSide(SideRight));
    CHECK(ValidSide(SideLeft));
    CHECK_FALSE(ValidSide(7));
    CHECK(ShellReaderAttached == 4);
}

TEST_CASE("wire.clean: what is cleaned is valid, for any bytes at all", "[wire]")
{
    std::mt19937 random(31);
    const auto bytes = [&random](size_t size)
    {
        // No "x" in front: all control, leading tabs and newlines, empty, bad UTF-8, no zero.
        std::string out(size, 0);
        static const uint8_t Pieces[] = {0x00, 0x01, '\t', '\n', 0x1B, 0x7F, 0x80, 0xC0, 0xC2,
                                         0xE2, 0xED, 0xF0, 0xFF, ' ',  'a',  0xA0, 0x85, 0x9F};
        for (char& byte : out)
        {
            byte = random() % 3 == 0 ? static_cast<char>(random())
                                     : static_cast<char>(Pieces[random() % sizeof(Pieces)]);
        }
        return out;
    };
    const auto zero_after = [](const char* field, size_t length)
    {
        size_t end = 0;
        while (end < length && field[end] != 0)
        {
            ++end;
        }
        for (size_t index = end; index < length; ++index)
        {
            if (field[index] != 0)
            {
                return false;
            }
        }
        return end < length;
    };
    for (int round = 0; round < 200000; ++round)
    {
        MenuItem item = {};
        item.menu = random() % 3;
        item.kind = item.menu == 0 ? MenuKindItem : random() % 3;
        item.flags = random() % 2 != 0 ? MenuEnabled : 0;
        item.glyph =
            item.menu == 0 || item.kind == MenuKindSeparator ? 0 : random() % (GlyphCount + 1);
        const std::string text = bytes(random() % (MenuTextLength + 8));
        std::memcpy(item.text, text.data(), std::min<size_t>(text.size(), MenuTextLength));
        CleanMenuItem(&item);
        REQUIRE(zero_after(item.text, MenuTextLength));
        REQUIRE(ValidMenuItem(item));

        Notify notice = {};
        notice.glyph = random() % (GlyphCount + 1);
        const std::string body = bytes(random() % (NoticeTextLength + 8));
        std::memcpy(notice.text, body.data(), std::min<size_t>(body.size(), NoticeTextLength));
        CleanNotify(&notice);
        REQUIRE(zero_after(notice.text, NoticeTextLength));
        REQUIRE(ValidNotify(notice));
    }
    // Cleaning what is clean changes nothing.
    MenuItem item = {};
    item.menu = 1;
    item.kind = MenuKindItem;
    CopyString(item.text, MenuTextLength, "Open\tSuper+O");
    MenuItem again = item;
    CleanMenuItem(&again);
    CHECK(std::memcmp(&item, &again, sizeof(item)) == 0);
}

TEST_CASE("wire.clean: the cases that would not be valid", "[wire]")
{
    const auto item_of = [](uint32_t menu, uint32_t kind, const char* text, size_t length)
    {
        MenuItem item = {};
        item.menu = menu;
        item.kind = kind;
        std::memcpy(item.text, text, std::min<size_t>(length, MenuTextLength));
        CleanMenuItem(&item);
        return item;
    };
    // A leading tab or newline, nothing at all, nothing but controls: one space is the label.
    CHECK(std::string(item_of(1, MenuKindItem, "\tSuper+O", 8).text) == " Super+O");
    CHECK(ValidMenuItem(item_of(1, MenuKindItem, "\tSuper+O", 8)));
    CHECK(std::string(item_of(1, MenuKindItem, "\n", 1).text) == " ");
    CHECK(std::string(item_of(1, MenuKindItem, "", 0).text) == " ");
    CHECK(std::string(item_of(1, MenuKindItem, "\x01\x02", 2).text) == "  ");
    CHECK(ValidMenuItem(item_of(0, MenuKindItem, "\x01", 1)));
    CHECK(ValidMenuItem(item_of(1, MenuKindHeader, "", 0)));
    CHECK(std::string(item_of(1, MenuKindItem, "\t\t\t", 3).text) == " \t ");
    // A separator has no text, whatever it was given.
    CHECK(std::string(item_of(1, MenuKindSeparator, "junk", 4).text).empty());
    CHECK(ValidMenuItem(item_of(1, MenuKindSeparator, "junk", 4)));
    // Bad UTF-8 becomes a question mark, a missing zero is made.
    CHECK(std::string(item_of(1, MenuKindItem,
                              "a\xFF"
                              "b\xC0\x80"
                              "c",
                              6)
                          .text) == "a?b??c");
    const std::string full(MenuTextLength, 'z');
    const MenuItem cut = item_of(1, MenuKindItem, full.data(), full.size());
    CHECK(std::string(cut.text) == std::string(MenuTextLength - 1, 'z'));
    // A multi-byte character cut by the field is not left half.
    std::string euros(MenuTextLength, 0);
    for (size_t index = 0; index + 3 <= euros.size(); index += 3)
    {
        std::memcpy(&euros[index], "\xE2\x82\xAC", 3);
    }
    const MenuItem partial = item_of(1, MenuKindItem, euros.data(), euros.size());
    CHECK(ValidMenuItem(partial));
    CHECK(std::string(partial.text).size() <= MenuTextLength - 1);

    Notify notice = {};
    std::memcpy(notice.text, "\nbody", 5);
    CleanNotify(&notice);
    CHECK(std::string(notice.text) == " body");
    CHECK(ValidNotify(notice));
    Notify empty = {};
    CleanNotify(&empty);
    CHECK(std::string(empty.text) == " ");
    CHECK(ValidNotify(empty));
}

TEST_CASE("wire.clean: bidi and invisible characters are dropped, the joiners stay", "[wire]")
{
    const std::vector<std::pair<uint32_t, std::string>> characters = {
        {0x202A, "\xE2\x80\xAA"}, {0x202B, "\xE2\x80\xAB"}, {0x202C, "\xE2\x80\xAC"},
        {0x202D, "\xE2\x80\xAD"}, {0x202E, "\xE2\x80\xAE"}, {0x2066, "\xE2\x81\xA6"},
        {0x2067, "\xE2\x81\xA7"}, {0x2068, "\xE2\x81\xA8"}, {0x2069, "\xE2\x81\xA9"},
        {0x200E, "\xE2\x80\x8E"}, {0x200F, "\xE2\x80\x8F"}, {0x061C, "\xD8\x9C"},
        {0x2028, "\xE2\x80\xA8"}, {0x2029, "\xE2\x80\xA9"}, {0x200B, "\xE2\x80\x8B"},
        {0xFEFF, "\xEF\xBB\xBF"},
    };
    for (const auto& [code, bytes] : characters)
    {
        INFO(code);
        CHECK(IsDirectionOrInvisible(code));
        CHECK(Utf8SequenceLength(bytes.data(), bytes.size()) == bytes.size());
        CHECK(Utf8CodePoint(bytes.data(), bytes.size()) == code);
        MenuItem item = {};
        item.menu = 1;
        std::string text = "gp" + bytes + "j.exe";
        std::memcpy(item.text, text.data(), text.size());
        CleanMenuItem(&item);
        CHECK(std::string(item.text) == "gpj.exe");
        Notify notice = {};
        std::memcpy(notice.text, text.data(), text.size());
        CleanNotify(&notice);
        CHECK(std::string(notice.text) == "gpj.exe");
        // Valid, still: a title from a right-to-left file does not end an app.
        MenuItem raw = {};
        raw.menu = 1;
        std::memcpy(raw.text, text.data(), text.size());
        CHECK(ValidMenuItem(raw));
        Notify raw_notice = {};
        std::memcpy(raw_notice.text, text.data(), text.size());
        CHECK(ValidNotify(raw_notice));
    }
    // The joiners, a variation selector and the next characters around each range stay.
    for (const uint32_t code : {0x200CU, 0x200DU, 0xFE0FU, 0x2030U, 0x202FU, 0x2065U, 0x206AU,
                                0x200AU, 0x2010U, 0x061BU, 0x061DU, 0xFEFEU, 0xFF00U})
    {
        INFO(code);
        CHECK(IsDirectionOrInvisible(code) == false);
    }
    for (const uint32_t code : {0x20U, 0xA0U, 0x1680U, 0x2000U, 0x200AU, 0x202FU, 0x205FU, 0x3000U})
    {
        CHECK(IsBlank(code));
    }
    for (const uint32_t code : {0x21U, 0x1FU, 0xA1U, 0x167FU, 0x200BU, 0x2030U, 0x3001U})
    {
        CHECK_FALSE(IsBlank(code));
    }
}

TEST_CASE("wire.access: highlight, event, action, announce and the empty reply", "[wire]")
{
    AccessHighlight highlight = {};
    CHECK(ValidAccessHighlight(highlight));
    highlight.x = -5;
    highlight.y = 7;
    CHECK(ValidAccessHighlight(highlight));
    highlight = {1, 10, 20, 30, 40};
    CHECK(ValidAccessHighlight(highlight));
    for (const auto change :
         std::vector<void (*)(AccessHighlight&)>{
             [](AccessHighlight& h) { h.width = -1; },
             [](AccessHighlight& h) { h.height = -1; },
             [](AccessHighlight& h) { h.width = 0; },
             [](AccessHighlight& h) { h.height = 0; },
             [](AccessHighlight& h) { h.x = INT32_MAX; },
             [](AccessHighlight& h) { h.y = INT32_MAX; },
             [](AccessHighlight& h) { h.width = INT32_MAX; },
             [](AccessHighlight& h) { h.height = INT32_MAX; },
             [](AccessHighlight& h) { h.x = INT32_MAX - 29; },
         })
    {
        AccessHighlight bad = highlight;
        change(bad);
        CHECK_FALSE(ValidAccessHighlight(bad));
    }
    highlight.x = INT32_MAX - 30;
    CHECK(ValidAccessHighlight(highlight));

    AccessEvent event = {};
    CHECK(ValidAccessEvent(event));
    event = {1, 2, 3, 4, 5, 6, 7, -10, -20, 30, 40};
    CHECK(ValidAccessEvent(event));
    event.width = -1;
    CHECK_FALSE(ValidAccessEvent(event));
    event.width = INT32_MAX;
    CHECK(ValidAccessEvent(event));
    event.x = 1;
    CHECK_FALSE(ValidAccessEvent(event));
    event.x = -10;
    event.width = 30;
    event.y = INT32_MAX;
    CHECK_FALSE(ValidAccessEvent(event));

    AccessAnnounce announce = {};
    CopyString(announce.text, AccessTextLength, "Saved\nthe file\tnow");
    CHECK(ValidAccessAnnounce(announce));
    announce.urgency = AnnounceUrgent;
    CHECK(ValidAccessAnnounce(announce));
    announce.urgency = 2;
    CHECK_FALSE(ValidAccessAnnounce(announce));
    announce.urgency = 0;
    for (const char* text : {"a\x01", "a\x1B[0m", "a\x7F", "a\xC2\x85", "a\r"})
    {
        CopyString(announce.text, AccessTextLength, text);
        CHECK_FALSE(ValidAccessAnnounce(announce));
    }
    AccessAction action = {};
    CopyString(action.text, AccessTextLength, "line one\nline\ttwo");
    CHECK(ValidAccessAction(action));
    CopyString(action.text, AccessTextLength, "a\x01");
    CHECK_FALSE(ValidAccessAction(action));
    CopyString(action.text, AccessTextLength, "a\xC2\x9F");
    CHECK_FALSE(ValidAccessAction(action));
    AccessString string = {};
    string.kind = StringValue;
    string.total = 20;
    CopyString(string.text, AccessTextLength, "a\nb\tc");
    CHECK(ValidAccessString(string));
    CopyString(string.text, AccessTextLength, "a\x7F");
    CHECK_FALSE(ValidAccessString(string));
    CopyString(string.text, AccessTextLength, "a\x1F");
    CHECK_FALSE(ValidAccessString(string));
    // Text may hold the bidi characters of a document: the reader draws it through Foreign.
    CopyString(string.text, AccessTextLength,
               "a\xE2\x80\xAE"
               "b");
    CHECK(ValidAccessString(string));

    AccessRange range = {};
    range.count = 1;
    range.rectangles[0] = {0, 0, -1, 5};
    CHECK_FALSE(ValidAccessRange(range));
    range.rectangles[0] = {0, 0, 5, -1};
    CHECK_FALSE(ValidAccessRange(range));
    range.rectangles[0] = {-3, -3, 5, 5};
    CHECK(ValidAccessRange(range));
    AccessRange refused = {};
    refused.status = AccessRefused;
    CHECK(ValidAccessRange(refused));
    for (const size_t field : {2U, 3U, 4U, 5U, 9U, 24U})
    {
        AccessRange dirty = refused;
        reinterpret_cast<uint32_t*>(&dirty)[field] = 1;
        CHECK_FALSE(ValidAccessRange(dirty));
    }
    AccessDone done = {7, AccessGone};
    CHECK(ValidAccessDone(done));
}

TEST_CASE("wire.time: Wait, Advance, Time and Advanced", "[wire]")
{
    Wait wait{7, 100, 0};
    CHECK(ValidWait(wait));
    wait = {7, NoWake, NoWake};
    CHECK(ValidWait(wait));
    wait = {7, 5, NoWake};
    CHECK_FALSE(ValidWait(wait));

    Advance advance{1, MaxAdvanceMs};
    CHECK(ValidAdvance(advance));
    advance.milliseconds = 0;
    CHECK(ValidAdvance(advance));
    advance.milliseconds = MaxAdvanceMs + 1;
    CHECK_FALSE(ValidAdvance(advance));

    CHECK_FALSE(ValidAdvanceStatus(0));
    for (uint32_t status = AdvanceDone; status <= AdvanceSteps; ++status)
    {
        CHECK(ValidAdvanceStatus(status));
    }
    CHECK_FALSE(ValidAdvanceStatus(AdvanceSteps + 1));

    Advanced advanced{};
    advanced.status = AdvanceDone;
    advanced.flags = AdvancedWorked | AdvancedFrameOwed | AdvancedTransition;
    CHECK(ValidAdvanced(advanced));
    advanced.flags = 8;
    CHECK_FALSE(ValidAdvanced(advanced));
    advanced.flags = 0;
    advanced.status = 0;
    CHECK_FALSE(ValidAdvanced(advanced));

    Message message;
    std::memset(&message, 0, sizeof(message));
    message.opcode = Opcode::Advanced;
    message.body.advanced.serial = 3;
    message.body.advanced.status = AdvanceStalled;
    CopyString(message.body.advanced.app_id, AppIdLength, "org.feather.slow");
    const Bytes bytes = EncodeToBytes(message);
    CHECK(bytes.size() == HeaderSize + 84);
    CHECK(DecodeOne(Direction::Events, bytes) == DecodeStatus::Ready);
    CHECK(DecodeOne(Direction::Requests, bytes) == DecodeStatus::Bad);
}

TEST_CASE("wire.display: the environment's name never reaches a set-id program", "[wire]")
{
    using FeatherOS::Desktop::Wire::DefaultDisplayName;
    using FeatherOS::Desktop::Wire::DisplayName;
    CHECK(std::string(DisplayName(nullptr, nullptr, false)) == DefaultDisplayName);
    CHECK(std::string(DisplayName("", "", false)) == DefaultDisplayName);
    CHECK(std::string(DisplayName(nullptr, "other", false)) == "other");
    CHECK(std::string(DisplayName("given", "other", false)) == "given");
    CHECK(std::string(DisplayName(nullptr, "other", true)) == DefaultDisplayName);
    CHECK(std::string(DisplayName("given", "other", true)) == "given");
}

TEST_CASE("wire.inject: the limits of InjectKey, InjectPointer and Injected", "[wire]")
{
    CHECK(ValidInjectKey({1, 1, 0}));
    CHECK(ValidInjectKey({1, MaxKeyCode, 1}));
    CHECK_FALSE(ValidInjectKey({1, 0, 1}));
    CHECK_FALSE(ValidInjectKey({1, MaxKeyCode + 1, 1}));
    CHECK_FALSE(ValidInjectKey({1, 30, 2}));
    constexpr int32_t Far = 16384;
    CHECK(ValidInjectPointer({1, -Far, Far, 255, -32, 32}));
    CHECK_FALSE(ValidInjectPointer({1, -Far - 1, 0, 0, 0, 0}));
    CHECK_FALSE(ValidInjectPointer({1, 0, Far + 1, 0, 0, 0}));
    CHECK_FALSE(ValidInjectPointer({1, 0, 0, 256, 0, 0}));
    CHECK_FALSE(ValidInjectPointer({1, 0, 0, 0, 33, 0}));
    CHECK_FALSE(ValidInjectPointer({1, 0, 0, 0, 0, -33}));
    CHECK(ValidInjected({1, InjectDone}));
    CHECK(ValidInjected({1, InjectBusy}));
    CHECK(ValidInjected({1, InjectRefused}));
    CHECK_FALSE(ValidInjected({1, 0}));
    CHECK_FALSE(ValidInjected({1, InjectRefused + 1}));
}

TEST_CASE("wire.capture: Capture and Captured", "[wire]")
{
    const Capture screen{7, 3, CaptureScreen, 0, 0, 0, 0, 0, 0};
    CHECK(ValidCapture(screen));
    Capture capture = screen;
    capture.kind = 0;
    CHECK_FALSE(ValidCapture(capture));
    capture.kind = CaptureRectangle + 1;
    CHECK_FALSE(ValidCapture(capture));
    capture = screen;
    capture.window = 1;
    CHECK_FALSE(ValidCapture(capture));
    capture = screen;
    capture.flags = CaptureNoShadow;
    CHECK_FALSE(ValidCapture(capture));
    for (int32_t Capture::* field : {&Capture::x, &Capture::y, &Capture::width, &Capture::height})
    {
        capture = screen;
        capture.*field = 1;
        CHECK_FALSE(ValidCapture(capture));
    }

    capture = screen;
    capture.kind = CaptureWindow;
    capture.window = 9;
    CHECK(ValidCapture(capture));
    capture.flags = CaptureNoShadow;
    CHECK(ValidCapture(capture));
    capture.flags = 2;
    CHECK_FALSE(ValidCapture(capture));

    const int32_t limit = FeatherOS::Graphics::Region::Limit;
    const int32_t side = static_cast<int32_t>(MaxBufferSide);
    const Capture rectangle{7, 3, CaptureRectangle, 0, -limit, limit, side, 1, 0};
    CHECK(ValidCapture(rectangle));
    for (int32_t bad : {0, -1, side + 1, INT32_MIN, INT32_MAX})
    {
        capture = rectangle;
        capture.width = bad;
        CHECK_FALSE(ValidCapture(capture));
        capture = rectangle;
        capture.height = bad;
        CHECK_FALSE(ValidCapture(capture));
    }
    for (int32_t bad : {-limit - 1, limit + 1, INT32_MIN, INT32_MAX})
    {
        capture = rectangle;
        capture.x = bad;
        CHECK_FALSE(ValidCapture(capture));
        capture = rectangle;
        capture.y = bad;
        CHECK_FALSE(ValidCapture(capture));
    }
    capture = rectangle;
    capture.window = 1;
    CHECK_FALSE(ValidCapture(capture));

    const Captured done{7, CaptureDone, -3, 4, 640, 480, CapturedOpaque};
    CHECK(ValidCaptured(done));
    Captured captured = done;
    captured.width = 0;
    CHECK_FALSE(ValidCaptured(captured));
    captured.width = MaxBufferSide + 1;
    CHECK_FALSE(ValidCaptured(captured));
    captured = done;
    captured.flags = 2;
    CHECK_FALSE(ValidCaptured(captured));
    captured = done;
    captured.status = 0;
    CHECK_FALSE(ValidCaptured(captured));
    captured.status = CaptureRate + 1;
    CHECK_FALSE(ValidCaptured(captured));
    const Captured small{7, CaptureTooSmall, 0, 0, MaxCaptureNeeded, 1, 0};
    CHECK(ValidCaptured(small));
    captured = small;
    captured.x = 1;
    CHECK_FALSE(ValidCaptured(captured));
    captured = small;
    captured.height = 0;
    CHECK_FALSE(ValidCaptured(captured));
    const Captured busy{7, CaptureBusy, 0, 0, 0, 0, 0};
    CHECK(ValidCaptured(busy));
    captured = busy;
    captured.width = 1;
    CHECK_FALSE(ValidCaptured(captured));
    captured = busy;
    captured.flags = CapturedOpaque;
    CHECK_FALSE(ValidCaptured(captured));
}

TEST_CASE("wire.drag: the fields of a start, an accept and a content chunk", "[wire]")
{
    CHECK(Version == 16);
    const DragStart good{1, 0, DragCopy, 0x110};
    CHECK(ValidDragStart(good));
    CHECK(ValidDragStart(DragStart{1, 2, DragActions, 0x110}));
    CHECK_FALSE(ValidDragStart(DragStart{0, 0, DragCopy, 0x110}));
    CHECK_FALSE(ValidDragStart(DragStart{1, 1, DragCopy, 0x110}));
    CHECK_FALSE(ValidDragStart(DragStart{1, 0x102, DragCopy, 0x110}));
    CHECK_FALSE(ValidDragStart(DragStart{1, 0, 0, 0x110}));
    CHECK_FALSE(ValidDragStart(DragStart{1, 0, 4 | DragCopy, 0x110}));
    for (const uint32_t action : {0U, DragCopy, DragMove})
    {
        CHECK(ValidDragAccept(DragAccept{1, action}));
    }
    CHECK_FALSE(ValidDragAccept(DragAccept{1, DragActions}));
    CHECK_FALSE(ValidDragAccept(DragAccept{1, 4}));

    ClipboardSet chunk = {};
    chunk.flags = ClipboardFirst | ClipboardLast;
    CHECK(ValidClipboardChunk(chunk));
    CHECK_FALSE(ValidDragChunk(chunk));
    chunk.flags |= ClipboardDrag;
    CHECK(ValidDragChunk(chunk));
    CHECK_FALSE(ValidClipboardChunk(chunk));
    chunk.flags |= 0x20;
    CHECK_FALSE(ValidDragChunk(chunk));
    chunk.flags = ClipboardDrag | (1U << ClipboardKindShift);
    CHECK_FALSE(ValidDragChunk(chunk));
    chunk.flags = ClipboardDrag;
    chunk.length = ClipboardChunkLength + 1;
    CHECK_FALSE(ValidDragChunk(chunk));
}

TEST_CASE("wire.display: the limits of the mode messages", "[wire]")
{
    CHECK(ValidModeSet({1280, 720}));
    CHECK(ValidModeSet({1, MaxModeSide}));
    CHECK_FALSE(ValidModeSet({0, 720}));
    CHECK_FALSE(ValidModeSet({1280, 0}));
    CHECK_FALSE(ValidModeSet({MaxModeSide + 1, 720}));
    CHECK(ValidModeAnswer({0}));
    CHECK(ValidModeAnswer({1}));
    CHECK_FALSE(ValidModeAnswer({2}));
    Modes modes = {};
    modes.width = 1280;
    modes.height = 720;
    modes.count = 2;
    modes.modes[0] = {1920, 1080};
    modes.modes[1] = {1280, 720};
    CHECK(ValidModes(modes));
    modes.flags = ModesChangeable | ModesTrial;
    CHECK(ValidModes(modes));
    modes.flags = 4;
    CHECK_FALSE(ValidModes(modes));
    modes.flags = 0;
    modes.count = MaxModes + 1;
    CHECK_FALSE(ValidModes(modes));
    modes.count = 2;
    modes.modes[1].height = 0;
    CHECK_FALSE(ValidModes(modes));
    modes.modes[1].height = 720;
    modes.width = 0;
    CHECK(ValidModes(modes));
    modes.width = MaxModeSide + 1;
    CHECK_FALSE(ValidModes(modes));
    CHECK(ValidModeResult({ModeTrial, 1280, 720, 15000}));
    CHECK(ValidModeResult({ModeBusy, 1280, 720, 0}));
    CHECK_FALSE(ValidModeResult({0, 1280, 720, 0}));
    CHECK_FALSE(ValidModeResult({ModeBusy + 1, 1280, 720, 0}));
    CHECK_FALSE(ValidModeResult({ModeTrial, 1280, 720, 15001}));
}
