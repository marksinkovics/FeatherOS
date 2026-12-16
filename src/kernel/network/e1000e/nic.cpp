#include "nic.h"

#include "kernel/arch/msi.h"
#include "kernel/arch/pci.h"
#include "kernel/klogger.h"
#include "kernel/memory/dma.h"
#include "kernel/network/e1000e/controller.h"
#ifdef FEATHEROS_PROBE
#include "kernel/network/e1000e/debug_request.h"
#endif
#include "kernel/network/e1000e/registers.h"
#include "kernel/network/e1000e/rings.h"
#include "kernel/pci/msi.h"
#include "kernel/pci/pci.h"
#include "kernel/scheduler.h"
#include "kernel/storage/kernel_environment.h"
#include "kernel/storage/pci_hardware.h"
#include "kernel/string/format.h"
#include "kernel/sync/mutex.h"
#include "kernel/sync/spinlock.h"
#include "kernel/time/timer.h"

#include <atomic>
#include <new>

namespace FeatherOS::Network::E1000eNic
{
namespace
{

using E1000e::Controller;
using E1000e::Model;

constexpr uint32_t RingSize = 64;
constexpr uint64_t DescriptorBytes = 2ULL * RingSize * sizeof(E1000e::ReceiveDescriptor);
constexpr uint64_t BufferBytes = static_cast<uint64_t>(RingSize) * E1000e::BufferSize;
constexpr uint32_t PollMs = 10;
// With interrupts a lost one still costs at most this long.
constexpr uint32_t InterruptSafetyMs = 100;
constexpr uint64_t TransmitStallMs = 2000;

enum class Interrupts : uint8_t
{
    Polling,
    Msi,
    Intx,
};

struct Found
{
    Pci::Function function;
    Model model;
    bool found;
};

constinit KLogger logger;
// Serializes the sleeping resets of Stop, Restart and recovery, which run without the spinlocks.
constinit Sync::Mutex reset_mutex;
constinit Sync::SpinLock receive_lock;
constinit Sync::SpinLock transmit_lock;
constinit Scheduler::WaitQueue receive_waiters;
E1000e::ReceiveRing receive_ring GUARDED_BY(receive_lock);
E1000e::TransmitRing transmit_ring GUARDED_BY(transmit_lock);
uint64_t stalled_since_ms GUARDED_BY(transmit_lock) = 0;
alignas(Controller) unsigned char controller_storage[sizeof(Controller)];
Controller* controller = nullptr;
Memory::Dma::Buffer descriptors = {};
Memory::Dma::Buffer receive_buffers = {};
Memory::Dma::Buffer transmit_buffers = {};
MacAddress mac_address = {};
Interrupts interrupts = Interrupts::Polling;
std::atomic<bool> ready = false;
std::atomic<bool> recover = false;
// Serializes the reads of the statistics registers, which clear when read.
constinit Sync::SpinLock stats_lock;
std::atomic<uint64_t> frames_sent = 0;
std::atomic<uint64_t> frames_refused = 0;
std::atomic<uint64_t> frames_received = 0;
std::atomic<bool> restart_count_reset = false;
// What /proc/nicdbg shows of interrupt delivery: calls of the handler, those that found no cause,
// each ICR bit seen, and how the receive task's waits ended.
std::atomic<uint64_t> interrupt_calls = 0;
std::atomic<uint64_t> interrupt_empty = 0;
std::atomic<uint64_t> cause_counts[32] = {};
std::atomic<bool> interrupt_pending = false;
std::atomic<uint64_t> wakes_by_interrupt = 0;
std::atomic<uint64_t> wakes_by_timeout = 0;
std::atomic<uint64_t> frames_after_interrupt = 0;
std::atomic<uint64_t> frames_after_timeout = 0;
// The receive task's own: whether its last wait ended by an interrupt.
bool woken_by_interrupt = false;
constexpr uint32_t LinkUnknown = UINT32_MAX;
constexpr uint32_t LinkBits =
    E1000e::StatusLinkUp | E1000e::StatusFullDuplex | E1000e::StatusSpeedMask;
std::atomic<uint32_t> link_state = LinkUnknown;
// The receive task's own: when the link was last seen go down or autonegotiation restarted.
uint64_t link_down_since_ms = 0;
uint32_t autonegotiation_restarts = 0;
// Fixed times after Initialize at which the link and PHY are logged; the receive task owns these.
std::atomic<uint64_t> started_ms = 0;
uint32_t next_checkpoint = 0;
bool first_link_seen = false;
// Set by a reinit so the next link up starts the checkpoints again.
std::atomic<bool> checkpoints_rearmed = false;
// I219 (unverified): a link still down this long gets autonegotiation restarted, a few times.
constexpr uint64_t LinkRetryMs = 10000;
constexpr uint32_t MaximumAutonegotiationRestarts = 6;

bool Visit(const Pci::Function& function, void* context)
{
    auto* found = static_cast<Found*>(context);
    Model model;
    if (!E1000e::ModelFor(function.vendor, function.device, &model))
    {
        return true;
    }
    found->function = function;
    found->model = model;
    found->found = true;
    return false;
}

void OnInterrupt(void*)
{
    interrupt_calls.fetch_add(1, std::memory_order_relaxed);
    const uint32_t causes = controller == nullptr ? 0 : controller->TakeCauses();
    if (causes == 0)
    {
        interrupt_empty.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    for (uint32_t bit = 0; bit < 32; ++bit)
    {
        if ((causes & (1U << bit)) != 0)
        {
            cause_counts[bit].fetch_add(1, std::memory_order_relaxed);
        }
    }
    interrupt_pending.store(true, std::memory_order_relaxed);
    Sync::SpinLockGuard guard(receive_lock);
    Scheduler::WakeAll(receive_waiters);
}

E1000e::RingAddresses Rings(uint32_t receive_tail)
{
    return {descriptors.physical, RingSize, receive_tail,
            descriptors.physical + (RingSize * sizeof(E1000e::ReceiveDescriptor)), RingSize};
}

// The device was reset by the caller or never started.
bool StartLocked() REQUIRES(receive_lock, transmit_lock)
{
    transmit_ring.Reset();
    stalled_since_ms = 0;
    const uint32_t receive_tail = receive_ring.Fill();
    uint8_t address[6];
    for (uint32_t index = 0; index < 6; ++index)
    {
        address[index] = mac_address.bytes[index];
    }
    controller->Start(address, Rings(receive_tail));
    link_state.store(LinkUnknown, std::memory_order_relaxed);
    restart_count_reset.store(true, std::memory_order_relaxed);
    if (interrupts != Interrupts::Polling)
    {
        controller->EnableInterrupts();
    }
    ready.store(true, std::memory_order_release);
    return true;
}

void QuiesceLocked() REQUIRES(receive_lock, transmit_lock)
{
    ready.store(false, std::memory_order_release);
    controller->Quiesce();
}

// With reset_mutex held and the device quiesced.
bool ResetAndStart()
{
    if (!controller->Reset())
    {
        return false;
    }
    Sync::SpinLockGuard receive_guard(receive_lock);
    Sync::SpinLockGuard transmit_guard(transmit_lock);
    return StartLocked();
}

void Recover()
{
    Sync::MutexGuard reset_guard(reset_mutex);
    {
        Sync::SpinLockGuard receive_guard(receive_lock);
        Sync::SpinLockGuard transmit_guard(transmit_lock);
        // A Stop in the meantime wins.
        if (!ready.load(std::memory_order_acquire))
        {
            return;
        }
        QuiesceLocked();
    }
    if (ResetAndStart())
    {
        logger.Warning("Network: e1000e transmit stalled; the device was reset");
    }
    else
    {
        logger.Error("Network: e1000e transmit stalled and the reset failed");
    }
}

Interrupts SetUpInterrupts(Pci::ConfigSpace& config, const Pci::Function& function)
{
    Pci::MsiMessage message;
    if (Arch::Msi::Allocate(OnInterrupt, nullptr, &message) &&
        Pci::EnableMsi(config, function, message))
    {
        return Interrupts::Msi;
    }
    uint32_t irq;
    if (Arch::Pci::RouteIntx(function, &irq) && Arch::Msi::RegisterIntx(irq, OnInterrupt, nullptr))
    {
        Pci::UpdateCommand(config, function, 0, Pci::CommandInterruptDisable);
        return Interrupts::Intx;
    }
    Pci::UpdateCommand(config, function, Pci::CommandInterruptDisable, 0);
    return Interrupts::Polling;
}

const char* InterruptName()
{
    switch (interrupts)
    {
    case Interrupts::Msi:
        return "MSI";
    case Interrupts::Intx:
        return "INTx";
    case Interrupts::Polling:
        break;
    }
    return "polling";
}

void FormatHex(uint32_t value, char (&text)[9])
{
    constexpr char Digits[] = "0123456789abcdef";
    for (uint32_t index = 0; index < 8; ++index)
    {
        text[index] = Digits[(value >> (28 - (4 * index))) & 0xFU];
    }
    text[8] = '\0';
}

struct HexText
{
    char text[9];
};

HexText Hex(uint32_t value)
{
    HexText hex;
    FormatHex(value, hex.text);
    return hex;
}

const char* StepName(const E1000e::ResetReport& report)
{
    switch (report.step)
    {
    case E1000e::ResetStep::ResetTimeout:
        return "MAC reset did not finish";
    case E1000e::ResetStep::PhySilent:
        return "PHY did not answer on MDIO";
    case E1000e::ResetStep::Done:
        break;
    }
    return "reset done";
}

// From the receive task and Initialize, which never overlap.
uint32_t logged_mdio_failures = 0;

void Emit(bool warn, const char* line)
{
    if (warn)
    {
        logger.Warning(line);
    }
    else
    {
        logger.Info(line);
    }
}

// A failure inside the deliberate SMBus-forced window is expected, unless no PHY was found.
void LogMdioFailures(const E1000e::ResetReport& report)
{
    if (report.mdio_failure_count < logged_mdio_failures)
    {
        logged_mdio_failures = 0;
    }
    for (; logged_mdio_failures < report.mdio_failure_count; ++logged_mdio_failures)
    {
        const E1000e::MdioFailure& failure = report.mdio_failures[logged_mdio_failures];
        const E1000e::MdiFields fields = E1000e::DecodeMdi(failure.mdi_control);
        char line[160];
        if (String::FormatTo(line, sizeof(line),
                             "Network: e1000e MDIO {} addr {} reg {} failed: MDIC={} ({}){}",
                             fields.read    ? "read"
                             : fields.write ? "write"
                                            : "cycle",
                             fields.phy, fields.phy_register,
                             static_cast<const char*>(Hex(failure.mdi_control).text),
                             !fields.ready ? "ready never set" : "error bit",
                             failure.recovered ? "; retry worked" : "; retry failed"))
        {
            Emit(!failure.expected || !report.phy_found, line);
        }
    }
}

void LogSnapshot(bool warn, const char* stage, const E1000e::PhySnapshot& snapshot)
{
    char line[128];
    if (String::FormatTo(line, sizeof(line),
                         "Network: e1000e PHY {}: ID={} {} BMCR={} BMSR={} MDIC={}", stage,
                         static_cast<const char*>(Hex(snapshot.identifier1).text),
                         static_cast<const char*>(Hex(snapshot.identifier2).text),
                         static_cast<const char*>(Hex(snapshot.control).text),
                         static_cast<const char*>(Hex(snapshot.status).text),
                         static_cast<const char*>(Hex(snapshot.mdi_control).text)))
    {
        Emit(warn, line);
    }
}

// The address itself stays out of the log; only whether the filter holds a valid one.
void LogReset(const char* outcome, bool warn)
{
    const E1000e::ResetReport& report = controller->LastReset();
    char control[9];
    char status[9];
    char firmware[9];
    char extended[9];
    char mdi[9];
    FormatHex(report.control, control);
    FormatHex(report.status, status);
    FormatHex(report.firmware_semaphore, firmware);
    FormatHex(report.extended_configuration, extended);
    FormatHex(report.mdi_control, mdi);
    char line[200];
    if (String::FormatTo(line, sizeof(line), "Network: e1000e {}: {}", outcome, StepName(report)))
    {
        Emit(warn, line);
    }
    if (String::FormatTo(
            line, sizeof(line),
            "Network: e1000e CTRL={} STATUS={} FWSM={} EXTCNF_CTRL={} MDIC={} swflag={} "
            "lan_init={} ulp_exit={} phy_cycle={} RAH.AV {}->{}{}",
            static_cast<const char*>(control), static_cast<const char*>(status),
            static_cast<const char*>(firmware), static_cast<const char*>(extended),
            static_cast<const char*>(mdi), report.software_flag ? 1 : 0,
            report.lan_init_done ? 1 : 0, report.ulp_exit_requested ? 1 : 0,
            report.phy_power_cycled ? 1 : 0, report.address_valid_before ? 1 : 0,
            report.address_valid_after ? 1 : 0, report.address_restored ? " (restored)" : ""))
    {
        Emit(warn, line);
    }
    char phy[400];
    if (String::FormatTo(
            phy, sizeof(phy),
            "Network: e1000e PHY_CTRL={} CTRL_EXT={} host_ulp={} K1CTL={} ULP_CONFIG1={} "
            "PORT_GEN_CFG={} phy_resets={} PHY before start: BMCR={} BMSR={} "
            "ANAR={} GBCR={} LPA={} GBSR={} SMBCTRL={}->{} via addr {}",
            static_cast<const char*>(Hex(report.phy_power_control).text),
            static_cast<const char*>(Hex(report.control_extended).text),
            report.host_ulp_exit ? 1 : 0, static_cast<const char*>(Hex(report.phy_k1_control).text),
            static_cast<const char*>(Hex(report.phy_ulp_configuration).text),
            static_cast<const char*>(Hex(report.phy_port_config).text), report.phy_resets,
            static_cast<const char*>(Hex(report.phy_control).text),
            static_cast<const char*>(Hex(report.phy_status).text),
            static_cast<const char*>(Hex(report.phy_advertisement).text),
            static_cast<const char*>(Hex(report.phy_gigabit_control).text),
            static_cast<const char*>(Hex(report.phy_link_partner).text),
            static_cast<const char*>(Hex(report.phy_gigabit_status).text),
            static_cast<const char*>(Hex(report.phy_smbus_control).text),
            static_cast<const char*>(Hex(report.phy_smbus_after).text), report.phy_smbus_address))
    {
        Emit(warn, phy);
    }
    const auto scan = [&report](uint32_t address, uint32_t phy_register)
    { return Hex(report.phy_scan[address][phy_register]); };
    if (String::FormatTo(line, sizeof(line), "Network: e1000e PHY_CTRL {}->{}, PHY OEM bits {}->{}",
                         static_cast<const char*>(Hex(report.phy_power_control).text),
                         static_cast<const char*>(Hex(report.phy_power_control_after).text),
                         static_cast<const char*>(Hex(report.phy_oem_bits).text),
                         static_cast<const char*>(Hex(report.phy_oem_bits_after).text)))
    {
        Emit(warn, line);
    }
    for (uint32_t index = 0; index < report.stage_count; ++index)
    {
        LogSnapshot(warn, E1000e::PhyStageName(report.stages[index].stage),
                    report.stages[index].snapshot);
    }
    if (report.phy_scanned &&
        String::FormatTo(
            line, sizeof(line),
            "Network: e1000e PHY scan addr 1: {} {} {} {}, addr 2: {} {} {} {}; page "
            "0 at addr {}",
            static_cast<const char*>(scan(0, 0).text), static_cast<const char*>(scan(0, 1).text),
            static_cast<const char*>(scan(0, 2).text), static_cast<const char*>(scan(0, 3).text),
            static_cast<const char*>(scan(1, 0).text), static_cast<const char*>(scan(1, 1).text),
            static_cast<const char*>(scan(1, 2).text), static_cast<const char*>(scan(1, 3).text),
            report.phy_address))
    {
        Emit(warn, line);
    }
    LogMdioFailures(report);
}

void LogStart(const Pci::Function& function, Model model)
{
    char location[Storage::MaxDiskLocation];
    Storage::FormatPciLocation(function.address, location);
    char phy[9];
    FormatHex(controller->PhyId(), phy);
    char line[128];
    if (String::FormatTo(line, sizeof(line), "Network: e1000e {} at {}, PHY {}, {}{}",
                         E1000e::ModelName(model), static_cast<const char*>(location),
                         static_cast<const char*>(phy), InterruptName(),
                         model == Model::I219 ? " (I219 support is unverified)" : ""))
    {
        logger.Info(line);
    }
}

uint32_t SpeedMbps(uint32_t status)
{
    const uint32_t speed = (status & E1000e::StatusSpeedMask) >> E1000e::StatusSpeedShift;
    return speed == 0 ? 10 : speed == 1 ? 100 : 1000;
}

// Unverified I219 only: what decided the negotiated speed.
void LogLinkDetails(const char* when, uint32_t status)
{
    E1000e::LinkDetails details;
    {
        Sync::MutexGuard reset_guard(reset_mutex);
        details = controller->ReadLinkDetails();
        LogMdioFailures(controller->LastReset());
    }
    const E1000e::ResetReport& report = controller->LastReset();
    char line[240];
    if (String::FormatTo(
            line, sizeof(line),
            "Network: e1000e link {}: STATUS={} BMCR={} BMSR={} ANAR={} LPA={} GBCR={} GBSR={} "
            "R26={} PHY_CTRL={} OEM={} (start {}->{})",
            when, static_cast<const char*>(Hex(status).text),
            static_cast<const char*>(Hex(details.control).text),
            static_cast<const char*>(Hex(details.status).text),
            static_cast<const char*>(Hex(details.advertisement).text),
            static_cast<const char*>(Hex(details.link_partner).text),
            static_cast<const char*>(Hex(details.gigabit_control).text),
            static_cast<const char*>(Hex(details.gigabit_status).text),
            static_cast<const char*>(Hex(details.speed_status).text),
            static_cast<const char*>(Hex(details.phy_power_control).text),
            static_cast<const char*>(Hex(details.oem_bits).text),
            static_cast<const char*>(Hex(report.phy_oem_bits).text),
            static_cast<const char*>(Hex(report.phy_oem_bits_after).text)))
    {
        logger.Info(line);
    }
}

// Runs in the receive task: 5, 15 and 30 s after Initialize, and again after the first link up.
void LogLinkCheckpoints(uint32_t status, uint64_t now)
{
    static constexpr uint64_t CheckpointsMs[] = {5000, 15000, 30000};
    const uint64_t started = started_ms.load(std::memory_order_relaxed);
    if (started == 0 || next_checkpoint >= sizeof(CheckpointsMs) / sizeof(CheckpointsMs[0]) ||
        now - started < CheckpointsMs[next_checkpoint])
    {
        return;
    }
    const uint64_t seconds = CheckpointsMs[next_checkpoint] / 1000;
    ++next_checkpoint;
    char when[48];
    if (String::FormatTo(when, sizeof(when), "{} s after {}", seconds,
                         first_link_seen ? "link up" : "start"))
    {
        LogLinkDetails(when, status);
    }
}

// Runs in the receive task, so it may sleep on the reset mutex.
void WatchLink()
{
    const uint32_t status = controller->ReadRegister(E1000e::Status);
    LogLinkCheckpoints(status, Storage::KernelEnvironment().NowMilliseconds());
    const uint32_t state = status & LinkBits;
    const uint64_t now = Storage::KernelEnvironment().NowMilliseconds();
    if (restart_count_reset.exchange(false, std::memory_order_relaxed))
    {
        autonegotiation_restarts = 0;
        link_down_since_ms = now;
    }
    if (link_state.exchange(state, std::memory_order_relaxed) == state)
    {
        if ((state & E1000e::StatusLinkUp) == 0 && now - link_down_since_ms >= LinkRetryMs &&
            autonegotiation_restarts < MaximumAutonegotiationRestarts)
        {
            link_down_since_ms = now;
            ++autonegotiation_restarts;
            uint16_t phy_status;
            bool restarted;
            {
                Sync::MutexGuard reset_guard(reset_mutex);
                phy_status = controller->RestartAutonegotiation(&restarted);
                LogMdioFailures(controller->LastReset());
            }
            char line[128];
            if (String::FormatTo(line, sizeof(line),
                                 "Network: e1000e hardware link still down, STATUS={} BMSR={}{}",
                                 static_cast<const char*>(Hex(status).text),
                                 static_cast<const char*>(Hex(phy_status).text),
                                 restarted              ? "; autonegotiation restarted"
                                 : phy_status != 0xFFFF ? "; autonegotiation still running"
                                                        : ""))
            {
                logger.Info(line);
            }
        }
        return;
    }
    const bool up = (state & E1000e::StatusLinkUp) != 0;
    if (!up)
    {
        link_down_since_ms = now;
    }
    bool forced = false;
    if (up)
    {
        Sync::MutexGuard reset_guard(reset_mutex);
        forced = ready.load(std::memory_order_acquire) && controller->ForceResolvedSpeed();
    }
    char status_text[9];
    char control_text[9];
    FormatHex(status, status_text);
    FormatHex(controller->ReadRegister(E1000e::Control), control_text);
    char line[160];
    if (up ? String::FormatTo(
                 line, sizeof(line),
                 "Network: e1000e hardware link up, {} Mb/s {} duplex, STATUS={} "
                 "CTRL={}{}",
                 SpeedMbps(status), (status & E1000e::StatusFullDuplex) != 0 ? "full" : "half",
                 static_cast<const char*>(status_text), static_cast<const char*>(control_text),
                 forced ? " (MAC speed forced to match)" : "")
           : String::FormatTo(
                 line, sizeof(line), "Network: e1000e hardware link down, STATUS={} CTRL={}",
                 static_cast<const char*>(status_text), static_cast<const char*>(control_text)))
    {
        logger.Info(line);
    }
    if (up && started_ms.load(std::memory_order_relaxed) != 0)
    {
        LogLinkDetails("up", status);
        if (!first_link_seen || checkpoints_rearmed.exchange(false, std::memory_order_relaxed))
        {
            first_link_seen = true;
            started_ms.store(now, std::memory_order_relaxed);
            next_checkpoint = 0;
        }
    }
}

void HexField(String::FormatBuffer& output, const char* name, uint32_t value)
{
    char text[9];
    FormatHex(value, text);
    output.Append(" ");
    output.Append(name);
    output.Append("=");
    output.Append(static_cast<const char*>(text));
}

void CountField(String::FormatBuffer& output, const char* name, uint64_t value)
{
    output.Append(" ");
    output.Append(name);
    output.Append("=");
    output.Append(static_cast<unsigned long long>(value));
}

bool AllocateMemory(Storage::ControllerHardware& hardware)
{
    return hardware.AllocateDma(DescriptorBytes, UINT64_MAX, &descriptors) &&
           hardware.AllocateDma(BufferBytes, UINT64_MAX, &receive_buffers) &&
           hardware.AllocateDma(BufferBytes, UINT64_MAX, &transmit_buffers);
}

} // namespace

bool Initialize(const void* platform_data, uint64_t)
{
    if (controller != nullptr)
    {
        return false;
    }
    Pci::ConfigSpace* config = Arch::Pci::Initialize(platform_data);
    if (config == nullptr)
    {
        return false;
    }
    Found found = {};
    Pci::Enumerate(*config, Visit, &found);
    if (!found.found)
    {
        return false;
    }
    Storage::PciHardware* hardware =
        Storage::PciHardware::Create(*config, found.function, E1000e::RegisterBar);
    if (hardware == nullptr || !AllocateMemory(*hardware))
    {
        logger.Warning("Network: e1000e found but could not be mapped");
        return false;
    }
    controller =
        new (controller_storage) Controller(*hardware, Storage::KernelEnvironment(), found.model);
    uint8_t address[6];
    if (!controller->Reset())
    {
        LogReset("reset failed", true);
        controller->Reset();
        controller = nullptr;
        return false;
    }
    if (!controller->ReadMacAddress(address))
    {
        LogReset("no valid MAC address after reset", true);
        controller->Reset();
        controller = nullptr;
        return false;
    }
    if (!controller->LastReset().phy_found)
    {
        LogReset("continuing without PHY access", true);
    }
    else if (controller->LastReset().address_restored || found.model == Model::I219)
    {
        // Unverified hardware: the registers stay in the log even when everything worked.
        LogReset("registers after the reset", false);
    }
    for (uint32_t index = 0; index < 6; ++index)
    {
        mac_address.bytes[index] = address[index];
    }
    interrupts = SetUpInterrupts(*config, found.function);
    {
        Sync::SpinLockGuard receive_guard(receive_lock);
        Sync::SpinLockGuard transmit_guard(transmit_lock);
        if (!receive_ring.Attach(
                reinterpret_cast<volatile E1000e::ReceiveDescriptor*>(descriptors.address),
                RingSize, receive_buffers.physical) ||
            !transmit_ring.Attach(
                reinterpret_cast<volatile E1000e::TransmitDescriptor*>(
                    descriptors.address + (RingSize * sizeof(E1000e::ReceiveDescriptor))),
                RingSize, transmit_buffers.physical))
        {
            controller = nullptr;
            return false;
        }
        StartLocked();
    }
    LogStart(found.function, found.model);
    // Unverified hardware only: the lines would land in the middle of shell output under QEMU.
    if (found.model == Model::I219)
    {
        started_ms.store(Storage::KernelEnvironment().NowMilliseconds(), std::memory_order_relaxed);
    }
    return true;
}

void Stop()
{
    Sync::MutexGuard reset_guard(reset_mutex);
    {
        Sync::SpinLockGuard receive_guard(receive_lock);
        Sync::SpinLockGuard transmit_guard(transmit_lock);
        if (!ready.load(std::memory_order_acquire))
        {
            return;
        }
        QuiesceLocked();
    }
    controller->Reset();
}

bool Restart()
{
    Sync::MutexGuard reset_guard(reset_mutex);
    if (ready.load(std::memory_order_acquire))
    {
        return true;
    }
    recover.store(false, std::memory_order_relaxed);
    return ResetAndStart();
}

MacAddress Address()
{
    return mac_address;
}

bool Transmit(const uint8_t* frame, size_t length)
{
    if (frame == nullptr || length == 0 || length > MaximumFrameSize)
    {
        return false;
    }
    Sync::SpinLockGuard guard(transmit_lock);
    if (!ready.load(std::memory_order_acquire))
    {
        return false;
    }
    transmit_ring.Reclaim();
    uint32_t index;
    if (!transmit_ring.Next(&index))
    {
        frames_refused.fetch_add(1, std::memory_order_relaxed);
        // The receive task resets the device: it takes both locks in their order.
        const uint64_t now = Storage::KernelEnvironment().NowMilliseconds();
        if (stalled_since_ms == 0)
        {
            stalled_since_ms = now;
        }
        else if (now - stalled_since_ms >= TransmitStallMs)
        {
            recover.store(true, std::memory_order_release);
        }
        return false;
    }
    stalled_since_ms = 0;
    volatile uint8_t* buffer =
        transmit_buffers.address + (static_cast<uint64_t>(index) * E1000e::BufferSize);
    for (size_t offset = 0; offset < length; ++offset)
    {
        buffer[offset] = frame[offset];
    }
    uint32_t tail;
    if (!transmit_ring.Post(static_cast<uint32_t>(length), &tail))
    {
        return false;
    }
    controller->SetTransmitTail(tail);
    frames_sent.fetch_add(1, std::memory_order_relaxed);
    return true;
}

size_t Receive(uint8_t (&frame)[MaximumFrameSize])
{
    for (;;)
    {
        // The reset sleeps, so it runs here, between iterations, without the receive lock.
        if (recover.exchange(false, std::memory_order_acq_rel))
        {
            Recover();
        }
        if (ready.load(std::memory_order_acquire))
        {
            WatchLink();
        }
        Sync::SpinLockGuard guard(receive_lock);
        uint32_t index;
        uint32_t length;
        if (!ready.load(std::memory_order_acquire) || !receive_ring.Take(&index, &length))
        {
            const uint32_t wait_ms = interrupts == Interrupts::Polling ? PollMs : InterruptSafetyMs;
            const uint64_t ticks =
                (static_cast<uint64_t>(Time::TicksPerSecond()) * wait_ms + 999) / 1000;
            Scheduler::WaitOn(receive_waiters, receive_lock,
                              Time::TickCount() + (ticks == 0 ? 1 : ticks));
            woken_by_interrupt = interrupt_pending.exchange(false, std::memory_order_relaxed);
            (woken_by_interrupt ? wakes_by_interrupt : wakes_by_timeout)
                .fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        size_t frame_length = 0;
        if (index < RingSize && length > 0 && length <= MaximumFrameSize)
        {
            frame_length = length;
            const volatile uint8_t* buffer =
                receive_buffers.address + (static_cast<uint64_t>(index) * E1000e::BufferSize);
            for (size_t offset = 0; offset < frame_length; ++offset)
            {
                frame[offset] = buffer[offset];
            }
        }
        controller->SetReceiveTail(receive_ring.Give());
        if (frame_length > 0)
        {
            frames_received.fetch_add(1, std::memory_order_relaxed);
            (woken_by_interrupt ? frames_after_interrupt : frames_after_timeout)
                .fetch_add(1, std::memory_order_relaxed);
            return frame_length;
        }
    }
}

size_t FormatStats(char* buffer, size_t capacity)
{
    if (controller == nullptr || capacity == 0)
    {
        return 0;
    }
    String::FormatBuffer output(buffer, capacity);
    output.Append("e1000e:");
    const uint32_t status = controller->ReadRegister(E1000e::Status);
    CountField(output, "carrier", (status & E1000e::StatusLinkUp) != 0 ? 1 : 0);
    HexField(output, "STATUS", status);
    HexField(output, "CTRL", controller->ReadRegister(E1000e::Control));
    HexField(output, "CTRL_EXT", controller->ReadRegister(E1000e::ControlExtended));
    HexField(output, "RCTL", controller->ReadRegister(E1000e::ReceiveControl));
    HexField(output, "RFCTL", controller->ReadRegister(E1000e::ReceiveFilterControl));
    HexField(output, "RXDCTL", controller->ReadRegister(E1000e::ReceiveDescriptorControl));
    HexField(output, "TCTL", controller->ReadRegister(E1000e::TransmitControl));
    HexField(output, "TXDCTL", controller->ReadRegister(E1000e::TransmitDescriptorControl));
    HexField(output, "TARC0", controller->ReadRegister(E1000e::TransmitArbitration0));
    // Only the valid bit: the address stays out of reports.
    CountField(
        output, "RAH.AV",
        (controller->ReadRegister(E1000e::ReceiveAddressHigh) & E1000e::ReceiveAddressValid) != 0
            ? 1
            : 0);
    CountField(output, "TDH", controller->ReadRegister(E1000e::TransmitHead));
    CountField(output, "TDT", controller->ReadRegister(E1000e::TransmitTail));
    CountField(output, "RDH", controller->ReadRegister(E1000e::ReceiveHead));
    CountField(output, "RDT", controller->ReadRegister(E1000e::ReceiveTail));
    output.Append("\ne1000e:");
    {
        Sync::SpinLockGuard guard(stats_lock);
        const E1000e::Counters& counters = controller->AccumulateCounters();
        CountField(output, "GPTC", counters.good_transmitted);
        CountField(output, "TPT", counters.total_transmitted);
        CountField(output, "GPRC", counters.good_received);
        CountField(output, "TPR", counters.total_received);
        CountField(output, "MPC", counters.missed);
        CountField(output, "RNBC", counters.no_buffers);
        CountField(output, "CRCERRS", counters.crc_errors);
        CountField(output, "RXERRC", counters.receive_errors);
    }
    CountField(output, "sw_tx", frames_sent.load(std::memory_order_relaxed));
    CountField(output, "sw_tx_full", frames_refused.load(std::memory_order_relaxed));
    CountField(output, "sw_rx", frames_received.load(std::memory_order_relaxed));
    HexField(output, "PHY", controller->PhyId());
    output.Append("\n");
    if (!output.Good())
    {
        buffer[0] = '\0';
        return 0;
    }
    size_t length = 0;
    while (buffer[length] != '\0')
    {
        ++length;
    }
    return length;
}

#ifdef FEATHEROS_PROBE
namespace
{

// The whole bring-up again at run time; the rings start even after a failed step, so the MAC
// still sets the link up and the PHY autonegotiates with what it has.
void Reinit(String::FormatBuffer& output)
{
    Sync::MutexGuard reset_guard(reset_mutex);
    {
        Sync::SpinLockGuard receive_guard(receive_lock);
        Sync::SpinLockGuard transmit_guard(transmit_lock);
        QuiesceLocked();
    }
    const bool reset = controller->Reset();
    LogReset(reset ? "reinit" : "reinit failed", !reset);
    {
        Sync::SpinLockGuard receive_guard(receive_lock);
        Sync::SpinLockGuard transmit_guard(transmit_lock);
        StartLocked();
    }
    recover.store(false, std::memory_order_relaxed);
    checkpoints_rearmed.store(true, std::memory_order_relaxed);
    const E1000e::ResetReport& report = controller->LastReset();
    output.Append(reset ? "ok" : "failed");
    CountField(output, "phy_found", report.phy_found ? 1 : 0);
    CountField(output, "host_ulp", report.host_ulp_exit ? 1 : 0);
    CountField(output, "phy_resets", report.phy_resets);
    HexField(output, "PHY_ID", controller->PhyId());
    HexField(output, "OEM", report.phy_oem_bits);
    HexField(output, "OEM_after", report.phy_oem_bits_after);
    HexField(output, "ANAR", report.phy_advertisement);
    HexField(output, "GBCR", report.phy_gigabit_control);
    output.Append("\nstages:");
    for (uint32_t index = 0; index < report.stage_count; ++index)
    {
        output.Append(" ");
        output.Append(E1000e::PhyStageName(report.stages[index].stage));
        output.Append("=");
        HexField(output, "ID", report.stages[index].snapshot.identifier1);
    }
    output.Append("\n");
}

} // namespace

size_t Debug(const char* request_text, size_t request_length, char* reply, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    reply[0] = '\0';
    String::FormatBuffer output(reply, capacity);
    E1000e::DebugRequest request;
    if (controller == nullptr)
    {
        output.Append("error: no e1000e\n");
    }
    else if (!E1000e::ParseDebugRequest(request_text, request_length, &request))
    {
        output.Append("error: usage: stats | mac <offset> [value] | phy <page> <reg> [value] | "
                      "phyat <addr> <page> <reg> [value] | cfg <offset> | reinit\n");
    }
    else if (request.operation == E1000e::DebugOperation::Stats)
    {
        output.Append("interrupts=");
        output.Append(InterruptName());
        CountField(output, "irq_calls", interrupt_calls.load(std::memory_order_relaxed));
        CountField(output, "irq_empty", interrupt_empty.load(std::memory_order_relaxed));
        CountField(output, "wake_irq", wakes_by_interrupt.load(std::memory_order_relaxed));
        CountField(output, "wake_timeout", wakes_by_timeout.load(std::memory_order_relaxed));
        CountField(output, "rx_after_irq", frames_after_interrupt.load(std::memory_order_relaxed));
        CountField(output, "rx_after_timeout",
                   frames_after_timeout.load(std::memory_order_relaxed));
        output.Append("\nicr_bits:");
        for (uint32_t bit = 0; bit < 32; ++bit)
        {
            const uint64_t count = cause_counts[bit].load(std::memory_order_relaxed);
            if (count != 0)
            {
                output.Append(" ");
                output.Append(static_cast<unsigned long long>(bit));
                output.Append("=");
                output.Append(static_cast<unsigned long long>(count));
            }
        }
        const DropReasons drops = ReadDropReasons();
        output.Append("\nrx_drop:");
        CountField(output, "link_down", drops.link_down);
        CountField(output, "malformed", drops.malformed);
        CountField(output, "multicast", drops.multicast);
        CountField(output, "other_unicast", drops.other_unicast);
        HexField(output, "IMS", controller->ReadRegister(E1000e::InterruptMaskSet));
        output.Append("\n");
        size_t used = 0;
        while (output.Good() && used < capacity && reply[used] != '\0')
        {
            ++used;
        }
        if (output.Good() && used < capacity)
        {
            FormatStats(reply + used, capacity - used);
        }
    }
    else if (request.operation == E1000e::DebugOperation::Reinit)
    {
        Reinit(output);
    }
    else if (request.operation == E1000e::DebugOperation::ReadConfig)
    {
        HexField(output, "cfg", controller->ReadConfig(static_cast<uint16_t>(request.offset)));
        output.Append("\n");
    }
    else
    {
        Sync::MutexGuard reset_guard(reset_mutex);
        if (request.operation == E1000e::DebugOperation::WriteMac)
        {
            controller->WriteRegister(request.offset, request.value);
        }
        if (request.operation == E1000e::DebugOperation::ReadMac ||
            request.operation == E1000e::DebugOperation::WriteMac)
        {
            HexField(output, "mac", controller->ReadRegister(request.offset));
            output.Append("\n");
        }
        else
        {
            const bool write = request.operation == E1000e::DebugOperation::WritePhy;
            auto value = static_cast<uint16_t>(request.value);
            uint32_t mdi_control = 0;
            const bool done = controller->DebugPhy(write, request.phy_address, request.page,
                                                   request.phy_register, &value, &mdi_control);
            output.Append(done ? "ok" : "failed");
            if (!write)
            {
                HexField(output, "phy", value);
            }
            HexField(output, "MDIC", mdi_control);
            output.Append("\n");
        }
    }
    size_t length = 0;
    while (length < capacity && reply[length] != '\0')
    {
        ++length;
    }
    return length;
}

#endif

} // namespace FeatherOS::Network::E1000eNic
