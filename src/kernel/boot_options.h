#ifndef FEATHEROS_BOOT_OPTIONS_H
#define FEATHEROS_BOOT_OPTIONS_H

#include <stddef.h>
#include <stdint.h>

// Options on the Limine kernel command line, separated by spaces.
namespace FeatherOS::BootOptions
{

// Moves *cursor past the next word, which starts at *word; false at the end.
bool NextWord(const char** cursor, const char** word, size_t* length);
bool MatchesWord(const char* text, size_t length, const char* word);

enum class RootRequest : uint8_t
{
    Absent,
    Partition,
    // A root= that is not a disk name and a partition number from 1: vd<letter>, sd<letter> or
    // nvme<controller>n<namespace>p, then the number.
    Malformed,
};

constexpr size_t MaxRootDisk = 16;

struct Root
{
    RootRequest request;
    // The disk's name, "vda" or "nvme0n1", for the name of its partitions without the "p"
    // between them; empty unless request is Partition.
    char disk[MaxRootDisk];
    // The partition's number on that disk, from 1; 0 unless request is Partition.
    size_t partition;
};

// The last root= option wins.
Root ParseRoot(const char* command_line);
// Set once on the boot CPU before any other CPU starts.
void SelectRoot(Root root);
Root SelectedRoot();

enum class UsbMode : uint8_t
{
    Default,
    Off,
    Poll,
};

// usb=off leaves USB alone, usb=poll takes controller events from the timer instead of an
// interrupt. The last usb= wins and a value that is neither counts as absent.
UsbMode ParseUsb(const char* command_line);
void SelectUsb(UsbMode mode);
UsbMode SelectedUsb();

enum class UsbHidMode : uint8_t
{
    Default,
    Report,
};

// usbhid=report drives boot keyboards and mice through their report descriptors instead of the
// fixed boot layouts. The last usbhid= wins and a value that is not report counts as absent.
UsbHidMode ParseUsbHid(const char* command_line);
void SelectUsbHid(UsbHidMode mode);
UsbHidMode SelectedUsbHid();

enum class Ps2Mode : uint8_t
{
    Default,
    Off,
    Relative,
};

// ps2=off leaves the keyboard that is not on USB (PS/2 on x86-64, virtio-input on AArch64)
// uninitialized; ps2=relative keeps a PS/2 touchpad a relative mouse. The last ps2= wins and any
// other value counts as absent.
Ps2Mode ParsePs2(const char* command_line);
void SelectPs2(Ps2Mode mode);
Ps2Mode SelectedPs2();

enum class StorageMode : uint8_t
{
    Auto,
    ReadOnly,
    ReadWrite,
};

// storage=ro makes every NVMe and AHCI disk read-only, storage=rw writable; without either only
// QEMU's controllers are writable. The last storage= wins and any other value counts as absent.
StorageMode ParseStorage(const char* command_line);
void SelectStorage(StorageMode mode);
StorageMode SelectedStorage();

constexpr uint32_t MinScreenSide = 320;
constexpr uint32_t MaxScreenSide = 16384;

struct ScreenSize
{
    uint32_t width;
    uint32_t height;
};

// screen=WxH asks for that screen size: both sides decimal numbers without a leading zero, from
// MinScreenSide to MaxScreenSide. The last screen= wins; one that is malformed, or has anything
// after the height, counts as absent, which is 0x0.
ScreenSize ParseScreen(const char* command_line);
void SelectScreen(ScreenSize size);
ScreenSize SelectedScreen();

enum class BootMode : uint8_t
{
    Default,
    Splash,
    Verbose,
};

// boot=splash plays the boot animation on the screen until the text console or a program takes it,
// boot=verbose shows the text console from the start; without either the default is verbose. The
// last boot= wins and a value that is neither counts as absent.
BootMode ParseBoot(const char* command_line);
void SelectBoot(BootMode mode);
BootMode SelectedBoot();

enum class ApicMode : uint8_t
{
    Default,
    X2Apic,
};

// apic=x2apic switches the local APIC to x2APIC mode where the CPU has it; without it the
// firmware's mode is kept. The last apic= wins and a value that is not x2apic counts as absent.
ApicMode ParseApic(const char* command_line);
void SelectApic(ApicMode mode);
ApicMode SelectedApic();

enum class CalibrateSource : uint8_t
{
    Auto,
    Cpuid,
    Hpet,
    PmTimer,
    Pit,
};

// calibrate=cpuid|hpet|pmtimer|pit forces the timer calibration onto that one source (x86-64);
// without it the kernel tries them in that order. The last calibrate= wins and a value that is not
// one of the four counts as absent.
CalibrateSource ParseCalibrate(const char* command_line);
void SelectCalibrate(CalibrateSource source);
CalibrateSource SelectedCalibrate();

// The bare word `recovery` anywhere on the command line, nothing longer, shorter or with a value:
// the kernel then starts /system/init recovery, a uid 0 shell on tty1 and no service (5.12 of
// docs/design/security.md).
bool ParseRecovery(const char* command_line);
void SelectRecovery(bool recovery);
bool SelectedRecovery();

enum class SessionMode : uint8_t
{
    Text,
    Desktop,
};

// keymap=us|gb|hu is the layout of the consoles (Keymap::Layout*). The last keymap= wins and any
// other value is US.
uint8_t ParseKeymap(const char* command_line);

// session=desktop makes the kernel start `init desktop`, which runs the desktop on tty1 and
// login on the other consoles; session=text and the word's absence start plain init. The last
// session= wins and a value that is neither counts as absent (D15 of docs/design/M43.md).
SessionMode ParseSession(const char* command_line);
void SelectSession(SessionMode mode);
SessionMode SelectedSession();

// Whether the kernel starts `init desktop`: never with recovery selected, which wins (5.12 of
// docs/design/security.md).
bool StartsDesktopSession();

} // namespace FeatherOS::BootOptions

#endif
