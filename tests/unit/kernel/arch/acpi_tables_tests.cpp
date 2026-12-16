#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/acpi_tables.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{

namespace Acpi = FeatherOS::Arch::X86_64::Acpi;

class FakeMemory final : public Acpi::TableMemory
{
public:
    const uint8_t* Map(uint64_t physical, uint32_t length) override
    {
        for (const auto& [base, bytes] : regions)
        {
            if (physical >= base && physical - base + length <= bytes.size())
            {
                return bytes.data() + (physical - base);
            }
        }
        return nullptr;
    }

    std::map<uint64_t, std::vector<uint8_t>> regions;
};

void Put(std::vector<uint8_t>& bytes, size_t offset, uint64_t value, size_t width)
{
    for (size_t index = 0; index < width; ++index)
    {
        bytes[offset + index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

void FixChecksum(std::vector<uint8_t>& bytes, size_t checksum_offset, size_t length)
{
    bytes[checksum_offset] = 0;
    uint8_t sum = 0;
    for (size_t index = 0; index < length; ++index)
    {
        sum = static_cast<uint8_t>(sum + bytes[index]);
    }
    bytes[checksum_offset] = static_cast<uint8_t>(-sum);
}

std::vector<uint8_t> MakeTable(const char* signature, size_t length)
{
    std::vector<uint8_t> bytes(length, 0);
    std::memcpy(bytes.data(), signature, 4);
    Put(bytes, 4, length, 4);
    FixChecksum(bytes, 9, length);
    return bytes;
}

std::vector<uint8_t> MakeRoot(const char* signature, const std::vector<uint64_t>& entries)
{
    const size_t width = signature[0] == 'X' ? 8 : 4;
    std::vector<uint8_t> bytes = MakeTable(signature, Acpi::TableHeaderSize + entries.size() * width);
    for (size_t index = 0; index < entries.size(); ++index)
    {
        Put(bytes, Acpi::TableHeaderSize + index * width, entries[index], width);
    }
    FixChecksum(bytes, 9, bytes.size());
    return bytes;
}

std::vector<uint8_t> MakeRsdp(uint8_t revision, uint32_t rsdt, uint64_t xsdt)
{
    std::vector<uint8_t> bytes(36, 0);
    std::memcpy(bytes.data(), "RSD PTR ", 8);
    bytes[15] = revision;
    Put(bytes, 16, rsdt, 4);
    Put(bytes, 20, 36, 4);
    Put(bytes, 24, xsdt, 8);
    FixChecksum(bytes, 8, 20);
    FixChecksum(bytes, 32, 36);
    return bytes;
}

std::vector<uint8_t> MakeFadt(uint64_t dsdt)
{
    std::vector<uint8_t> bytes = MakeTable("FACP", 148);
    Put(bytes, 40, dsdt, 4);
    FixChecksum(bytes, 9, bytes.size());
    return bytes;
}

std::string Signature(const Acpi::Table& table)
{
    return {reinterpret_cast<const char*>(table.bytes), 4};
}

constexpr uint64_t Rsdp = 0xE0000;
constexpr uint64_t Rsdt = 0x1000;
constexpr uint64_t Xsdt = 0x2000;
constexpr uint64_t Fadt = 0x3000;
constexpr uint64_t Dsdt = 0x4000;
constexpr uint64_t Ssdt = 0x5000;

FakeMemory Firmware()
{
    FakeMemory memory;
    memory.regions[Rsdp] = MakeRsdp(2, Rsdt, Xsdt);
    memory.regions[Rsdt] = MakeRoot("RSDT", {Fadt});
    memory.regions[Xsdt] = MakeRoot("XSDT", {Fadt, Ssdt, Ssdt, 0});
    memory.regions[Fadt] = MakeFadt(Dsdt);
    memory.regions[Dsdt] = MakeTable("DSDT", 64);
    memory.regions[Ssdt] = MakeTable("SSDT", 48);
    return memory;
}

TEST_CASE("acpi tables: a revision 2 RSDP leads to the XSDT", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    REQUIRE(Signature(Acpi::RootTable(memory, Rsdp)) == "XSDT");
}

TEST_CASE("acpi tables: a broken XSDT or revision 0 falls back to the RSDT", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    memory.regions[Xsdt][20] ^= 1;
    REQUIRE(Signature(Acpi::RootTable(memory, Rsdp)) == "RSDT");

    memory = Firmware();
    memory.regions[Rsdp] = MakeRsdp(0, Rsdt, Xsdt);
    REQUIRE(Signature(Acpi::RootTable(memory, Rsdp)) == "RSDT");
}

TEST_CASE("acpi tables: a bad RSDP gives no root", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    memory.regions[Rsdp][3] = 'X';
    REQUIRE(Acpi::RootTable(memory, Rsdp).bytes == nullptr);

    memory = Firmware();
    memory.regions[Rsdp][16] ^= 1;
    REQUIRE(Acpi::RootTable(memory, Rsdp).bytes == nullptr);
    REQUIRE(Acpi::RootTable(memory, 0).bytes == nullptr);
    REQUIRE(Acpi::RootTable(memory, 0x9000).bytes == nullptr);
}

TEST_CASE("acpi tables: a table is checked before it is used", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "SSDT").length == 48);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, nullptr).length == 48);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "DSDT").bytes == nullptr);
    REQUIRE(Acpi::CheckedTable(memory, 0, nullptr).bytes == nullptr);

    memory.regions[Ssdt][40] ^= 1;
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "SSDT").bytes == nullptr);

    memory.regions[Ssdt] = MakeTable("SSDT", 48);
    Put(memory.regions[Ssdt], 4, 4096, 4);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "SSDT").bytes == nullptr);

    memory.regions[Ssdt] = MakeTable("SSDT", 48);
    Put(memory.regions[Ssdt], 4, 20, 4);
    FixChecksum(memory.regions[Ssdt], 9, 20);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "SSDT").bytes == nullptr);

    memory.regions[Ssdt] = MakeTable("SSDT", 48);
    Put(memory.regions[Ssdt], 4, Acpi::MaximumTableLength + 1, 4);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, "SSDT").bytes == nullptr);

    memory.regions[Ssdt] = MakeTable("S\x01" "DT", 48);
    REQUIRE(Acpi::CheckedTable(memory, Ssdt, nullptr).bytes == nullptr);
}

TEST_CASE("acpi tables: the list holds the root, the DSDT after the FADT and each entry once", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    Acpi::TableList list{};
    Acpi::ListTables(memory, Rsdp, &list);
    REQUIRE(list.count == 4);
    REQUIRE(Signature(list.tables[0]) == "XSDT");
    REQUIRE(Signature(list.tables[1]) == "FACP");
    REQUIRE(Signature(list.tables[2]) == "DSDT");
    REQUIRE(Signature(list.tables[3]) == "SSDT");
}

TEST_CASE("acpi tables: a broken entry is left out of the list", "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    memory.regions[Ssdt][20] ^= 1;
    memory.regions[Dsdt][0] = 'X';
    Acpi::TableList list{};
    Acpi::ListTables(memory, Rsdp, &list);
    REQUIRE(list.count == 2);
    REQUIRE(Signature(list.tables[1]) == "FACP");

    Acpi::TableList none{};
    Acpi::ListTables(memory, 0, &none);
    REQUIRE(none.count == 0);
}

TEST_CASE("acpi tables: the DSDT address prefers X_DSDT", "[x86][acpi]")
{
    std::vector<uint8_t> fadt = MakeFadt(Dsdt);
    REQUIRE(Acpi::DsdtAddress({fadt.data(), static_cast<uint32_t>(fadt.size())}) == Dsdt);
    Put(fadt, 140, 0x123456789, 8);
    REQUIRE(Acpi::DsdtAddress({fadt.data(), static_cast<uint32_t>(fadt.size())}) == 0x123456789);
    REQUIRE(Acpi::DsdtAddress({fadt.data(), 140}) == Dsdt);
    REQUIRE(Acpi::DsdtAddress({fadt.data(), 40}) == 0);
    REQUIRE(Acpi::DsdtAddress({}) == 0);
}

TEST_CASE("acpi tables: copying reports the size needed and skips what does not fit",
          "[x86][acpi]")
{
    FakeMemory memory = Firmware();
    Acpi::TableList list{};
    Acpi::ListTables(memory, Rsdp, &list);
    const uint64_t total = Acpi::CopyTables(list, nullptr, 0);
    REQUIRE(total == list.tables[0].length + 148 + 48 + 64);

    std::vector<uint8_t> buffer(total);
    REQUIRE(Acpi::CopyTables(list, buffer.data(), buffer.size()) == total);
    REQUIRE(std::memcmp(buffer.data() + total - 48, memory.regions[Ssdt].data(), 48) == 0);

    REQUIRE(Acpi::CopyTables(list, buffer.data(), total - 1) == total - 48);
    REQUIRE(Acpi::CopyTables(list, buffer.data(), 0) == 0);
}

} // namespace
