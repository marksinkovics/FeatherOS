#include "kernel/arch/power.h"

#include "acpi.h"
#include "acpi_wake.h"
#include "interrupts.h"
#include "keyboard.h"
#include "timer.h"

#include "kernel/klogger.h"
#include "kernel/string/format.h"

#include <stddef.h>

namespace FeatherOS::Arch::Power
{
namespace
{

using X86_64::Acpi::MapTable;
using X86_64::Acpi::Read32;
using X86_64::Acpi::Read64;
using X86_64::Acpi::SdtHeaderSize;

constexpr uint16_t SciEnabled = 1U << 0;
constexpr uint16_t SleepTypeMask = 0x7U << 10;
constexpr uint16_t SleepEnable = 1U << 13;
constexpr uint32_t ResetRegisterSupported = 1U << 10;
constexpr uint8_t GasSystemIo = 1;
constexpr uint16_t KeyboardControllerPort = 0x64;
constexpr uint8_t KeyboardControllerBusy = 1U << 1;
constexpr uint8_t KeyboardControllerReset = 0xFE;
constexpr uint16_t ResetControlPort = 0xCF9;
// System reset and full reset: the chipset power-cycles the platform, so no device keeps state.
constexpr uint8_t ResetControlFull = 0x0A;
constexpr uint8_t ResetControlStart = 1U << 2;
constexpr uint8_t AmlNameOp = 0x08;
constexpr uint8_t AmlPackageOp = 0x12;
constexpr uint8_t AmlBytePrefix = 0x0A;
constexpr uint32_t FadtSciInterruptOffset = 46;
// The 8259's edge/level control registers; the SCI is level-triggered, active low.
constexpr uint16_t EdgeLevelControl = 0x4D0;
constexpr uint32_t AcpiEnableAttempts = 1000000;
// SCIs that name no event; past this the fixed events are turned off so a stuck line cannot
// storm the CPU.
constexpr uint32_t MaximumStraySci = 1000;

uint32_t pm1a_control = 0;
uint32_t pm1b_control = 0;
uint32_t smi_command = 0;
uint8_t acpi_enable_value = 0;
uint16_t sleep_type_a = 0;
uint16_t sleep_type_b = 0;
bool can_power_off = false;
bool reset_register = false;
uint64_t reset_port = 0;
uint8_t reset_value = 0;
X86_64::Acpi::WakeBlocks wake_blocks = {};
uint64_t power_button_presses = 0;
uint32_t stray_sci = 0;
constinit KLogger logger;

void WritePort8(uint16_t port, uint8_t value)
{
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

void WritePort16(uint16_t port, uint16_t value)
{
    asm volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

uint8_t ReadPort8(uint16_t port)
{
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

uint16_t ReadPort16(uint16_t port)
{
    uint16_t value;
    asm volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void Pause(uint32_t count)
{
    for (uint32_t attempt = 0; attempt < count; ++attempt)
    {
        asm volatile("pause");
    }
}

bool ReadPackageInteger(const uint8_t* aml, uint32_t length, uint32_t* position, uint16_t* value)
{
    if (*position >= length)
    {
        return false;
    }
    if (aml[*position] == AmlBytePrefix)
    {
        if (*position + 1 >= length)
        {
            return false;
        }
        *value = aml[*position + 1];
        *position += 2;
        return true;
    }
    // ZeroOp and OneOp encode 0 and 1 directly.
    *value = aml[*position];
    ++*position;
    return *value <= 1;
}

// Finds Name(_S5_, Package() {SLP_TYPa, SLP_TYPb, ...}) by scanning the DSDT's AML bytecode,
// which avoids an AML interpreter and works for the simple encodings firmware uses.
bool FindSoftOffSleepTypes(const uint8_t* dsdt, uint32_t length)
{
    for (uint32_t index = SdtHeaderSize + 1; index + 5 < length; ++index)
    {
        if (dsdt[index] != '_' || dsdt[index + 1] != 'S' || dsdt[index + 2] != '5' ||
            dsdt[index + 3] != '_' ||
            (dsdt[index - 1] != AmlNameOp &&
             (dsdt[index - 1] != '\\' || index < 2 || dsdt[index - 2] != AmlNameOp)) ||
            dsdt[index + 4] != AmlPackageOp)
        {
            continue;
        }
        // PkgLength's lead byte gives the count of extra length bytes in its top two bits; the
        // element count follows.
        uint32_t position = index + 5;
        position += 1 + (dsdt[position] >> 6) + 1;
        return ReadPackageInteger(dsdt, length, &position, &sleep_type_a) &&
               ReadPackageInteger(dsdt, length, &position, &sleep_type_b);
    }
    return false;
}

class HardwarePorts final : public X86_64::Acpi::WakePorts
{
public:
    void Write8(uint16_t port, uint8_t value) override
    {
        WritePort8(port, value);
    }

    void Write16(uint16_t port, uint16_t value) override
    {
        WritePort16(port, value);
    }

    uint16_t Read16(uint16_t port) override
    {
        return ReadPort16(port);
    }
};

bool AcpiModeEnabled()
{
    return (ReadPort16(static_cast<uint16_t>(pm1a_control)) & SciEnabled) != 0;
}

// Firmware that starts in legacy mode hands the fixed events over once ACPI_ENABLE is written to
// SMI_CMD; SCI_EN then reads back as set.
bool EnableAcpiMode()
{
    if (pm1a_control == 0 || pm1a_control > UINT16_MAX)
    {
        return false;
    }
    if (AcpiModeEnabled())
    {
        return true;
    }
    if (smi_command == 0 || smi_command > UINT16_MAX || acpi_enable_value == 0)
    {
        return false;
    }
    WritePort8(static_cast<uint16_t>(smi_command), acpi_enable_value);
    for (uint32_t attempt = 0; attempt < AcpiEnableAttempts && !AcpiModeEnabled(); ++attempt)
    {
        asm volatile("pause");
    }
    return AcpiModeEnabled();
}

void OnSystemControlInterrupt()
{
    HardwarePorts ports;
    if (X86_64::Acpi::TakePowerButton(wake_blocks, ports))
    {
        __atomic_add_fetch(&power_button_presses, 1, __ATOMIC_RELAXED);
        // The log's locks disable interrupts while held, so logging here cannot deadlock.
        logger.Info("ACPI: power button pressed");
        stray_sci = 0;
        return;
    }
    if (++stray_sci == MaximumStraySci)
    {
        X86_64::Acpi::QuietWakeEvents(wake_blocks, ports);
    }
}

// Logged after the framebuffer console starts, so the boot log keeps its first lines.
const char* button_state = nullptr;
uint32_t button_irq = 0;

void LogPowerButton(const char* state, uint32_t irq)
{
    button_state = state;
    button_irq = irq;
}

void StartPowerButton(const uint8_t* fadt, uint32_t fadt_length)
{
    const uint32_t irq = fadt_length >= FadtSciInterruptOffset + 2
                             ? static_cast<uint32_t>(fadt[FadtSciInterruptOffset] |
                                                     (fadt[FadtSciInterruptOffset + 1] << 8))
                             : UINT32_MAX;
    if (X86_64::Acpi::PowerButtonIsControlMethod(fadt, fadt_length))
    {
        LogPowerButton("needs AML, not used", irq);
        return;
    }
    // The 8259 has 16 lines; IRQs 0, 1, 2, 8 and 13 cannot be level-triggered.
    if (irq >= 16 || irq <= 2 || irq == 8 || irq == 13 || wake_blocks.pm1a.bytes < 2)
    {
        LogPowerButton("not routable", irq);
        return;
    }
    if (!EnableAcpiMode())
    {
        LogPowerButton("off: ACPI mode not enabled", irq);
        return;
    }
    const auto elcr = static_cast<uint16_t>(EdgeLevelControl + irq / 8);
    WritePort8(elcr, static_cast<uint8_t>(ReadPort8(elcr) | (1U << (irq % 8))));
    HardwarePorts ports;
    X86_64::Acpi::EnablePowerButtonOnly(wake_blocks, ports);
    X86_64::RegisterInterruptHandler(static_cast<uint8_t>(irq), OnSystemControlInterrupt);
    X86_64::KeepIrqUnmasked(static_cast<uint8_t>(irq));
    LogPowerButton("on", irq);
}

void WriteSleepControl(uint32_t port, uint16_t sleep_type)
{
    const auto control_port = static_cast<uint16_t>(port);
    const uint16_t control = ReadPort16(control_port);
    WritePort16(control_port, static_cast<uint16_t>((control & ~SleepTypeMask) |
                                                    (sleep_type << 10) | SleepEnable));
}

} // namespace

void LogPowerButtonState()
{
    char message[96];
    if (button_state != nullptr &&
        String::FormatTo(message, sizeof(message), "ACPI: power button {} (SCI IRQ {})",
                         button_state, button_irq))
    {
        logger.Info(message);
    }
}

void Initialize(uint64_t acpi_rsdp_physical, const void*)
{
    const uint8_t* fadt =
        acpi_rsdp_physical == 0 ? nullptr : X86_64::Acpi::FindTable(acpi_rsdp_physical, "FACP");
    if (fadt == nullptr)
    {
        return;
    }
    X86_64::Acpi::RecordFadt(fadt);
    const uint32_t fadt_length = Read32(fadt + 4);
    smi_command = Read32(fadt + 48);
    acpi_enable_value = fadt[52];
    pm1a_control = Read32(fadt + 64);
    pm1b_control = Read32(fadt + 68);
    wake_blocks = X86_64::Acpi::ReadWakeBlocks(fadt, fadt_length);
    // ACPI 2.0 FADTs add the reset register and a 64-bit DSDT address.
    if (fadt[8] >= 2 && fadt_length >= 129 && (Read32(fadt + 112) & ResetRegisterSupported) != 0 &&
        fadt[116] == GasSystemIo)
    {
        reset_register = true;
        reset_port = Read64(fadt + 120);
        reset_value = fadt[128];
    }
    const uint64_t dsdt_physical =
        fadt_length >= 148 && Read64(fadt + 140) != 0 ? Read64(fadt + 140) : Read32(fadt + 40);
    const uint8_t* dsdt = MapTable(dsdt_physical, "DSDT");
    can_power_off =
        pm1a_control != 0 && dsdt != nullptr && FindSoftOffSleepTypes(dsdt, Read32(dsdt + 4));
    X86_64::Acpi::RecordTables(acpi_rsdp_physical);
    StartPowerButton(fadt, fadt_length);
}

uint64_t FirmwareTables(uint8_t* buffer, uint64_t capacity)
{
    return X86_64::Acpi::CopyRecordedTables(buffer, capacity);
}

uint64_t PowerButtonPresses()
{
    return __atomic_load_n(&power_button_presses, __ATOMIC_RELAXED);
}

void PowerOff()
{
    if (!can_power_off)
    {
        return;
    }
    X86_64::QuiesceKeyboard();
    EnableAcpiMode();
    // A pending or enabled wake event would turn the machine on again at once.
    HardwarePorts ports;
    X86_64::Acpi::QuietWakeEvents(wake_blocks, ports);
    WriteSleepControl(pm1a_control, sleep_type_a);
    if (pm1b_control != 0)
    {
        WriteSleepControl(pm1b_control, sleep_type_b);
    }
    for (uint32_t attempt = 0; attempt < 10000000; ++attempt)
    {
        asm volatile("pause");
    }
}

void Reset()
{
    X86_64::QuiesceKeyboard();
    X86_64::QuiesceTimers();
    // First: the firmware's reset register or the keyboard controller may reset only a part. The
    // reset starts as bit 2 goes from 0 to 1.
    const auto control =
        static_cast<uint8_t>((ReadPort8(ResetControlPort) & ~0x0EU) | ResetControlFull);
    WritePort8(ResetControlPort, control);
    Pause(10000);
    WritePort8(ResetControlPort, static_cast<uint8_t>(control | ResetControlStart));
    Pause(10000000);
    if (reset_register && reset_port <= UINT16_MAX)
    {
        WritePort8(static_cast<uint16_t>(reset_port), reset_value);
        Pause(10000000);
    }
    for (uint32_t attempt = 0;
         attempt < 100000 && (ReadPort8(KeyboardControllerPort) & KeyboardControllerBusy) != 0;
         ++attempt)
    {
    }
    WritePort8(KeyboardControllerPort, KeyboardControllerReset);
    for (uint32_t attempt = 0; attempt < 10000000; ++attempt)
    {
        asm volatile("pause");
    }
    // An exception with an empty IDT escalates to a triple fault, which resets the CPU.
    struct __attribute__((packed))
    {
        uint16_t limit;
        uint64_t base;
    } empty_idt = {0, 0};
    asm volatile("lidt %0\n\tint3" : : "m"(empty_idt) : "memory");
}

} // namespace FeatherOS::Arch::Power
