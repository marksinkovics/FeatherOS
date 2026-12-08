#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/i8042.h"

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace
{

namespace I8042 = FeatherOS::Arch::X86_64::I8042;

class FakeController final : public I8042::Ports
{
public:
    uint8_t Read8(uint16_t port) override
    {
        if (port == I8042::CommandPort)
        {
            ++status_reads;
            if (absent)
            {
                return 0xFF;
            }
            uint8_t status = 0;
            if (stuck_output || !output.empty())
            {
                status |= I8042::StatusOutputFull;
            }
            if (mouse && !output.empty())
            {
                status |= I8042::StatusAuxiliaryData;
            }
            if (input_never_empties || input_busy_reads > 0)
            {
                status |= I8042::StatusInputFull;
                if (input_busy_reads > 0)
                {
                    --input_busy_reads;
                }
            }
            return status;
        }
        ++data_reads;
        if (stuck_output)
        {
            return 0xAA;
        }
        if (output.empty())
        {
            return 0;
        }
        const uint8_t value = output.front();
        output.pop_front();
        return value;
    }

    void Write8(uint16_t port, uint8_t value) override
    {
        writes.emplace_back(port, value);
        if (mouse && port == I8042::DataPort && next_data_is_mouse)
        {
            next_data_is_mouse = false;
            OnMouseCommand(value);
            return;
        }
        next_data_is_mouse = port == I8042::CommandPort && value == 0xD4;
        if (port == I8042::CommandPort && value == 0x20 && answers)
        {
            output.push_back(config);
        }
        else if (port == I8042::CommandPort && value == 0x60)
        {
            next_data_is_config = true;
        }
        else if (port == I8042::DataPort && next_data_is_config)
        {
            config = value;
            next_data_is_config = false;
        }
    }

    bool absent = false;
    bool stuck_output = false;
    bool input_never_empties = false;
    bool answers = true;
    uint32_t input_busy_reads = 0;
    uint8_t config = 0;
    std::deque<uint8_t> output;
    std::vector<std::pair<uint16_t, uint8_t>> writes;
    uint32_t status_reads = 0;
    uint32_t data_reads = 0;
    bool next_data_is_config = false;
    // A mouse answers on the second port. Synaptics touchpads also answer sliced queries.
    bool mouse = false;
    bool synaptics = false;
    uint8_t capabilities = 0;
    // The first capability byte and the identity's major version.
    uint8_t capabilities_high = 0x10;
    uint8_t identity_last = 0x18;
    // This command goes unacknowledged.
    int refused = -1;
    // The mode byte the pad last took.
    uint8_t mode = 0;
    // Packet bytes still on their way when reporting is disabled.
    std::vector<uint8_t> stale;
    std::vector<uint8_t> mouse_commands;

private:
    void OnMouseCommand(uint8_t value)
    {
        const bool argument = !mouse_commands.empty() && mouse_commands.back() == 0xE8;
        const bool rate = !mouse_commands.empty() && mouse_commands.back() == 0xF3;
        mouse_commands.push_back(value);
        if (!argument && refused == value)
        {
            output.push_back(0xFE);
            return;
        }
        if (value == 0xF5)
        {
            output.insert(output.end(), stale.begin(), stale.end());
        }
        output.push_back(0xFA);
        if (!argument && value == 0xFF)
        {
            output.insert(output.end(), {0xAA, 0x00});
            mode = 0;
        }
        if (rate && value == 0x14)
        {
            mode = sliced;
        }
        if (argument)
        {
            sliced = static_cast<uint8_t>(sliced << 2 | value);
        }
        else if (value == 0xE9)
        {
            const uint8_t middle = synaptics ? 0x47 : 0x00;
            if (sliced == 0x02)
            {
                output.insert(output.end(), {capabilities_high, middle, capabilities});
            }
            else
            {
                output.insert(output.end(), {0x10, middle, identity_last});
            }
        }
    }

    uint8_t sliced = 0;
    bool next_data_is_mouse = false;
};

} // namespace

TEST_CASE("i8042 setup turns on IRQ 1 and translation and the keyboard clock", "[i8042]")
{
    FakeController controller;
    controller.config = 0x00;
    const auto setup = I8042::Configure(controller);
    REQUIRE(setup.status == I8042::Status::Ready);
    CHECK(setup.original == 0x00);
    CHECK(setup.config == 0x41);
    CHECK(controller.config == 0x41);
}

TEST_CASE("i8042 setup clears the keyboard clock disable bit and keeps the other bits", "[i8042]")
{
    FakeController controller;
    controller.config = 0x10 | 0x20 | 0x04 | 0x02;
    const auto setup = I8042::Configure(controller);
    REQUIRE(setup.status == I8042::Status::Ready);
    CHECK(controller.config == (0x20 | 0x04 | 0x02 | 0x40 | 0x01));
    CHECK((controller.config & I8042::ConfigFirstPortClockDisabled) == 0);
    CHECK((controller.config & I8042::ConfigTranslation) != 0);
    CHECK((controller.config & I8042::ConfigFirstPortInterrupt) != 0);
}

TEST_CASE("i8042 setup leaves a correct configuration byte as it is", "[i8042]")
{
    FakeController controller;
    controller.config = 0x47;
    const auto setup = I8042::Configure(controller);
    REQUIRE(setup.status == I8042::Status::Ready);
    CHECK(controller.config == 0x47);
}

TEST_CASE("i8042 setup flushes leftover bytes before reading the configuration", "[i8042]")
{
    FakeController controller;
    controller.config = 0x44;
    controller.output = {0xAA, 0xFA, 0x1E, 0x9E, 0x2A};
    const auto setup = I8042::Configure(controller);
    REQUIRE(setup.status == I8042::Status::Ready);
    CHECK(setup.flushed == 5);
    CHECK(setup.original == 0x44);
    CHECK(controller.output.empty());
}

TEST_CASE("i8042 setup sends read, write command and byte in order", "[i8042]")
{
    FakeController controller;
    controller.config = 0x04;
    REQUIRE(I8042::Configure(controller).status == I8042::Status::Ready);
    const std::vector<std::pair<uint16_t, uint8_t>> expected = {{I8042::CommandPort, 0xAD},
                                                                {I8042::CommandPort, 0xA7},
                                                                {I8042::CommandPort, 0x20},
                                                                {I8042::CommandPort, 0x60},
                                                                {I8042::DataPort, 0x45}};
    CHECK(controller.writes == expected);
}

TEST_CASE("i8042 setup waits out a busy input buffer", "[i8042]")
{
    FakeController controller;
    controller.config = 0x04;
    controller.input_busy_reads = 50;
    const auto setup = I8042::Configure(controller);
    REQUIRE(setup.status == I8042::Status::Ready);
    CHECK(controller.config == 0x45);
}

TEST_CASE("i8042 setup finds no controller when the status port reads 0xFF", "[i8042]")
{
    FakeController controller;
    controller.absent = true;
    const auto setup = I8042::Configure(controller);
    CHECK(setup.status == I8042::Status::NoController);
    CHECK(controller.writes.empty());
    CHECK(controller.data_reads == 0);
    CHECK(controller.status_reads == 1);
}

TEST_CASE("i8042 flush stops after a bounded number of reads", "[i8042]")
{
    FakeController controller;
    controller.stuck_output = true;
    uint32_t flushed = 0;
    CHECK_FALSE(I8042::Flush(controller, &flushed));
    CHECK(flushed == I8042::FlushLimit);
    CHECK(controller.data_reads == I8042::FlushLimit);
}

TEST_CASE("i8042 setup gives up when the output buffer never empties", "[i8042]")
{
    FakeController controller;
    controller.stuck_output = true;
    const auto setup = I8042::Configure(controller);
    CHECK(setup.status == I8042::Status::TimedOut);
    // Only the two port disables.
    CHECK(controller.writes.size() == 2);
}

TEST_CASE("i8042 setup times out when the input buffer never empties", "[i8042]")
{
    FakeController controller;
    controller.input_never_empties = true;
    const auto setup = I8042::Configure(controller);
    CHECK(setup.status == I8042::Status::TimedOut);
    CHECK(controller.writes.empty());
    CHECK(controller.status_reads <= I8042::PollLimit + 2);
}

TEST_CASE("i8042 setup times out when the controller never answers the read", "[i8042]")
{
    FakeController controller;
    controller.answers = false;
    const auto setup = I8042::Configure(controller);
    CHECK(setup.status == I8042::Status::TimedOut);
    REQUIRE(controller.writes.size() == 3);
    CHECK(controller.writes.back().second == 0x20);
    CHECK(controller.status_reads <= I8042::PollLimit + 10);
}

TEST_CASE("PS/2 mouse packets decode movement and buttons", "[i8042]")
{
    I8042::MouseDecoder decoder;
    I8042::MouseMotion motion{};
    CHECK_FALSE(decoder.Feed(0x09, &motion));
    CHECK_FALSE(decoder.Feed(0x05, &motion));
    REQUIRE(decoder.Feed(0x03, &motion));
    CHECK(motion.dx == 5);
    CHECK(motion.dy == -3);
    CHECK(motion.buttons == 1);

    CHECK_FALSE(decoder.Feed(0x3A, &motion));
    CHECK_FALSE(decoder.Feed(0xFB, &motion));
    REQUIRE(decoder.Feed(0xFE, &motion));
    CHECK(motion.dx == -5);
    CHECK(motion.dy == 2);
    CHECK(motion.buttons == 2);
}

TEST_CASE("PS/2 mouse decoder resynchronises and drops overflowed movement", "[i8042]")
{
    I8042::MouseDecoder decoder;
    I8042::MouseMotion motion{};
    CHECK_FALSE(decoder.Feed(0x00, &motion));
    CHECK_FALSE(decoder.Feed(0x48, &motion));
    CHECK_FALSE(decoder.Feed(0xFF, &motion));
    REQUIRE(decoder.Feed(0x01, &motion));
    CHECK(motion.dx == 0);
    CHECK(motion.dy == 0);
}

TEST_CASE("i8042 mouse setup tells a plain mouse from none", "[i8042]")
{
    FakeController controller;
    controller.answers = true;
    CHECK(I8042::EnableMouse(controller) == I8042::Mouse::None);
    controller.output.clear();
    controller.mouse = true;
    // The configuration byte is not aux data.
    controller.config = 0x47;
    CHECK(I8042::EnableMouse(controller) == I8042::Mouse::Plain);
    CHECK(controller.mouse_commands.back() == 0xF4);
}

TEST_CASE("i8042 mouse setup wakes the device behind a Synaptics touchpad", "[i8042]")
{
    FakeController controller;
    controller.mouse = true;
    controller.synaptics = true;
    controller.capabilities = 0xA3;
    REQUIRE(I8042::EnableMouse(controller) == I8042::Mouse::PassThrough);
    const std::vector<uint8_t> guest = {0xE6, 0xE8, 3, 0xE8, 3, 0xE8, 1, 0xE8, 0, 0xF3, 0x28};
    REQUIRE(controller.mouse_commands.size() > guest.size());
    CHECK(std::vector<uint8_t>(controller.mouse_commands.end() - guest.size(),
                               controller.mouse_commands.end()) == guest);
}

TEST_CASE("i8042 mouse setup puts a Synaptics touchpad into absolute mode", "[i8042]")
{
    FakeController controller;
    controller.mouse = true;
    controller.synaptics = true;
    controller.capabilities_high = 0xF0;
    controller.capabilities = 0xA3;
    FeatherOS::Arch::X86_64::Synaptics::Queries queries;
    REQUIRE(I8042::EnableMouse(controller, &queries) == I8042::Mouse::PassThrough);
    CHECK(queries.absolute);
    CHECK(controller.mode == 0xC5);
    CHECK(controller.mouse_commands.back() == 0xF4);
    CHECK(queries.capabilities[0] == 0xF0);
}

TEST_CASE("i8042 mouse setup stays relative when the pad cannot or is not asked", "[i8042]")
{
    FakeController controller;
    controller.mouse = true;
    controller.synaptics = true;
    controller.capabilities_high = 0xF0;
    controller.capabilities = 0xA3;
    FeatherOS::Arch::X86_64::Synaptics::Queries queries;

    SECTION("not asked")
    {
        REQUIRE(I8042::EnableMouse(controller) == I8042::Mouse::PassThrough);
    }
    SECTION("no extended capabilities")
    {
        controller.capabilities_high = 0x10;
        REQUIRE(I8042::EnableMouse(controller, &queries) == I8042::Mouse::PassThrough);
    }
    SECTION("old firmware")
    {
        controller.identity_last = 0x13;
        REQUIRE(I8042::EnableMouse(controller, &queries) == I8042::Mouse::PassThrough);
    }
    SECTION("disable refused")
    {
        controller.refused = 0xF5;
        REQUIRE(I8042::EnableMouse(controller, &queries) == I8042::Mouse::PassThrough);
        CHECK(controller.mouse_commands.back() == 0xF4);
    }
    CHECK_FALSE(queries.absolute);
    CHECK(controller.mode == 0);
}

TEST_CASE("i8042 mouse setup resets a pad left streaming in absolute mode", "[i8042]")
{
    FakeController controller;
    controller.mouse = true;
    controller.synaptics = true;
    controller.mode = 0xC5;
    controller.stale = {0x80, 0x12, 0x34, 0xC0, 0x56, 0x78};
    REQUIRE(I8042::EnableMouse(controller) == I8042::Mouse::Plain);
    REQUIRE(controller.mouse_commands.size() > 2);
    CHECK(controller.mouse_commands[0] == 0xF5);
    CHECK(controller.mouse_commands[1] == 0xFF);
    CHECK(controller.mode == 0);
}

TEST_CASE("i8042 quiesce stops and resets the pad and leaves the keyboard enabled", "[i8042]")
{
    FakeController controller;
    controller.mouse = true;
    controller.mode = 0xC5;
    controller.stale = {0x80, 0x12, 0x34};
    I8042::Quiesce(controller, true);
    CHECK(controller.mouse_commands == std::vector<uint8_t>{0xF5, 0xFF});
    CHECK(controller.mode == 0);
    CHECK(controller.output.empty());
    CHECK(controller.writes.front() == std::pair<uint16_t, uint8_t>{I8042::CommandPort, 0xAD});
    CHECK(controller.writes.back() == std::pair<uint16_t, uint8_t>{I8042::CommandPort, 0xAE});
}

TEST_CASE("i8042 quiesce is bounded with no mouse or a stuck controller", "[i8042]")
{
    FakeController silent;
    I8042::Quiesce(silent, true);
    CHECK(silent.writes.back().second == 0xAE);

    FakeController keyboard_only;
    I8042::Quiesce(keyboard_only, false);
    CHECK(keyboard_only.writes.size() == 2);

    FakeController stuck;
    stuck.input_never_empties = true;
    I8042::Quiesce(stuck, true);
    CHECK(stuck.writes.empty());
}
