#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/embedded_controller.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace
{

namespace Ec = FeatherOS::Arch::X86_64::EmbeddedController;

class FakeEc final : public Ec::Bus
{
public:
    std::array<uint8_t, 256> memory = {};
    std::map<uint8_t, std::array<uint8_t, 16>> banks;
    std::vector<uint8_t> writes;
    std::vector<uint8_t> commands;
    bool stuck_busy = false;
    bool dead_output = false;
    bool stale_output = false;
    uint64_t now = 0;

    uint8_t ReadStatus() override
    {
        return static_cast<uint8_t>((stuck_busy ? 2 : 0) | (output_full ? 1 : 0));
    }

    uint8_t ReadData() override
    {
        output_full = false;
        stale_output = false;
        return output;
    }

    void WriteCommand(uint8_t value) override
    {
        commands.push_back(value);
        phase = value == 0x80 ? Phase::ReadAddress : value == 0x81 ? Phase::WriteAddress : Phase::Idle;
    }

    void WriteData(uint8_t value) override
    {
        switch (phase)
        {
        case Phase::ReadAddress:
            output = Read(value);
            output_full = !dead_output;
            phase = Phase::Idle;
            break;
        case Phase::WriteAddress:
            address = value;
            phase = Phase::WriteValue;
            break;
        case Phase::WriteValue:
            writes.push_back(address);
            memory[address] = value;
            phase = Phase::Idle;
            break;
        case Phase::Idle:
            break;
        }
    }

    uint64_t NowMicroseconds() override
    {
        now += 100;
        return now;
    }

    void Stale()
    {
        output = 0xEE;
        output_full = true;
    }

private:
    enum class Phase
    {
        Idle,
        ReadAddress,
        WriteAddress,
        WriteValue,
    };

    uint8_t Read(uint8_t where)
    {
        if (where >= 0xA0 && where < 0xB0)
        {
            const auto bank = banks.find(memory[0x81]);
            return bank == banks.end() ? 0 : bank->second[where - 0xA0];
        }
        return memory[where];
    }

    Phase phase = Phase::Idle;
    uint8_t address = 0;
    uint8_t output = 0;
    bool output_full = false;
};

void SetWord(FakeEc& ec, uint8_t bank, uint8_t offset, uint16_t value)
{
    ec.banks[bank][offset] = static_cast<uint8_t>(value & 0xFF);
    ec.banks[bank][offset + 1] = static_cast<uint8_t>(value >> 8);
}

void FillBattery(FakeEc& ec, uint8_t base, uint8_t status, uint16_t mode, uint16_t current)
{
    ec.memory[0x38 + (base == 0 ? 0 : 1)] = status;
    SetWord(ec, base | 1, 0, mode);
    SetWord(ec, base, 0, 4000);
    SetWord(ec, base, 2, 5000);
    SetWord(ec, base, 8, current);
    SetWord(ec, base, 10, 11400);
    SetWord(ec, base | 2, 0, 5700);
    SetWord(ec, base | 2, 2, 11580);
}

} // namespace

TEST_CASE("ecdt ports are read from the generic addresses", "[ec]")
{
    std::array<uint8_t, 80> table = {};
    table[36] = 1;
    table[40] = 0x66;
    table[48] = 1;
    table[52] = 0x62;
    Ec::Ports ports = {};
    REQUIRE(Ec::ParseEcdt(table.data(), 80, &ports));
    CHECK(ports.command == 0x66);
    CHECK(ports.data == 0x62);
    table[36] = 0;
    CHECK_FALSE(Ec::ParseEcdt(table.data(), 80, &ports));
    table[36] = 1;
    CHECK_FALSE(Ec::ParseEcdt(table.data(), 40, &ports));
    CHECK_FALSE(Ec::ParseEcdt(nullptr, 80, &ports));
}

TEST_CASE("a discharging battery in 10 mWh units", "[ec]")
{
    FakeEc ec;
    ec.memory[0x46] = 0;
    FillBattery(ec, 0, 0x80 | 0x40 | 1, 0x8000, 0xFC18);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    REQUIRE(snapshot.batteries[0].valid);
    CHECK(snapshot.batteries[0].present);
    CHECK_FALSE(snapshot.batteries[1].present);
    CHECK_FALSE(snapshot.ac_online);
    const Ec::Derived derived = Ec::Derive(snapshot.batteries[0]);
    CHECK(derived.state == Ec::State::Discharging);
    CHECK(derived.remaining_mwh == 40000);
    CHECK(derived.full_mwh == 50000);
    CHECK(derived.design_mwh == 57000);
    CHECK(derived.percent == 80);
    CHECK(derived.rate_mw == 11400);
    CHECK(derived.voltage_mv == 11400);
    CHECK(ec.memory[0x81] == 0);
}

TEST_CASE("a charging battery in mAh units converts by voltage", "[ec]")
{
    FakeEc ec;
    ec.memory[0x46] = 0x10;
    FillBattery(ec, 0x10, 0x80 | 0x20 | 1, 0x0000, 1000);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    CHECK(snapshot.ac_online);
    const Ec::Derived derived = Ec::Derive(snapshot.batteries[1]);
    CHECK(derived.state == Ec::State::Charging);
    CHECK(derived.remaining_mwh == 45600);
    CHECK(derived.percent == 80);
    CHECK(derived.rate_mw == 11400);
}

TEST_CASE("a battery that is neither charging nor discharging is full and reports no rate", "[ec]")
{
    FakeEc ec;
    FillBattery(ec, 0, 0x80 | 2, 0x8000, 300);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    const Ec::Derived derived = Ec::Derive(snapshot.batteries[0]);
    CHECK(derived.state == Ec::State::Full);
    CHECK(derived.rate_mw == 0);
}

TEST_CASE("a battery that is not ready is unknown", "[ec]")
{
    FakeEc ec;
    FillBattery(ec, 0, 0x80 | 0x40 | 7, 0x8000, 0xFC18);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    const Ec::Derived derived = Ec::Derive(snapshot.batteries[0]);
    CHECK(derived.state == Ec::State::Unknown);
    CHECK(derived.percent == 0);
}

TEST_CASE("the only write is the bank select", "[ec]")
{
    FakeEc ec;
    FillBattery(ec, 0, 0x80 | 0x40 | 1, 0x8000, 0xFC18);
    FillBattery(ec, 0x10, 0x80 | 0x20 | 1, 0x8000, 100);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    for (const uint8_t address : ec.writes)
    {
        CHECK(address == 0x81);
    }
    for (const uint8_t command : ec.commands)
    {
        CHECK((command == 0x80 || command == 0x81));
    }
    CHECK_FALSE(Ec::WriteByte(ec, 0x38, 1));
}

TEST_CASE("a stale output byte is drained before a read", "[ec]")
{
    FakeEc ec;
    ec.memory[0x46] = 0x10;
    ec.Stale();
    uint8_t value = 0;
    REQUIRE(Ec::ReadByte(ec, 0x46, &value));
    CHECK(value == 0x10);
}

TEST_CASE("a dead controller fails the read within the limit", "[ec]")
{
    FakeEc ec;
    ec.dead_output = true;
    uint8_t value = 0;
    CHECK_FALSE(Ec::ReadByte(ec, 0x46, &value));
    CHECK(ec.now <= 3 * Ec::WaitLimitMicroseconds);
    FakeEc busy;
    busy.stuck_busy = true;
    CHECK_FALSE(Ec::ReadByte(busy, 0x46, &value));
    Ec::Snapshot snapshot;
    Ec::Read(busy, &snapshot);
    CHECK_FALSE(snapshot.ac_valid);
    CHECK_FALSE(snapshot.batteries[0].valid);
}

TEST_CASE("battery text", "[ec]")
{
    char buffer[512];
    CHECK(std::string(buffer, Ec::Format(nullptr, buffer, sizeof(buffer))) == "absent\n");
    FakeEc ec;
    ec.memory[0x46] = 0x10;
    FillBattery(ec, 0, 0x80 | 0x20 | 1, 0x8000, 1000);
    Ec::Snapshot snapshot;
    Ec::Read(ec, &snapshot);
    const std::string text(buffer, Ec::Format(&snapshot, buffer, sizeof(buffer)));
    CHECK(text ==
          "ac 1\nbattery 0 present 1 state charging percent 80 remaining_mwh 40000 full_mwh 50000 "
          "rate_mw 11400 voltage_mv 11400\n"
          "battery 1 present 0 state unknown percent 0 remaining_mwh 0 full_mwh 0 rate_mw 0 "
          "voltage_mv 0\n");
    const std::string line(buffer, Ec::FormatBootLine(snapshot, 0, buffer, sizeof(buffer)));
    CHECK(line ==
          "EC: BAT0 remaining 4000 full 5000 design 5700 mV 11400 mA 1000 status 0xa1 mode 0x8000 "
          "AC 1");
    CHECK(std::string(buffer, Ec::FormatBootLine(snapshot, 1, buffer, sizeof(buffer))) ==
          "EC: BAT1 absent");
}
