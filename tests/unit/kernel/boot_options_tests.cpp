#include <catch2/catch_test_macros.hpp>

#include "kernel/boot_options.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/kernel_test_mode.h"

#include <string>

using FeatherOS::BootOptions::ParseRoot;
using FeatherOS::BootOptions::RootRequest;

TEST_CASE("root= names the root partition")
{
    REQUIRE(ParseRoot(nullptr).request == RootRequest::Absent);
    REQUIRE(ParseRoot("").request == RootRequest::Absent);
    REQUIRE(ParseRoot("quiet test=storage").request == RootRequest::Absent);

    const auto root = ParseRoot("root=vda4");
    REQUIRE(root.request == RootRequest::Partition);
    REQUIRE(root.partition == 4);
    REQUIRE(std::string(root.disk) == "vda");
    REQUIRE(ParseRoot("root=vda16").partition == 16);
    REQUIRE(ParseRoot("root=vda9999").request == RootRequest::Partition);
}

TEST_CASE("root= can sit among other options")
{
    REQUIRE(ParseRoot("  quiet   root=vda3  test=shell ").partition == 3);
    REQUIRE(ParseRoot("test=storage root=vda2").partition == 2);
    // The last one wins.
    REQUIRE(ParseRoot("root=vda1 root=vda5").partition == 5);
    REQUIRE(ParseRoot("root=vda1 root=sda1").request == RootRequest::Partition);
    REQUIRE(std::string(ParseRoot("root=vda1 root=sda1").disk) == "sda");
    REQUIRE(ParseRoot("root=vda1 root=vda").request == RootRequest::Malformed);
    // Words that only end or start like it are other options.
    REQUIRE(ParseRoot("chroot=vda4 xroot=vda4 rootfs=vda4").request == RootRequest::Absent);

    FeatherOS::KernelTest::Mode mode = FeatherOS::KernelTest::Mode::None;
    REQUIRE(FeatherOS::KernelTest::ParseCommandLine("root=vda4 test=storage", &mode));
    REQUIRE(mode == FeatherOS::KernelTest::Mode::Storage);
}

TEST_CASE("T31: root= accepts vd, sd and nvme names with a partition number")
{
    struct Accepted
    {
        const char* text;
        const char* disk;
        size_t partition;
    };
    for (const Accepted& expected :
         {Accepted{"root=vda3", "vda", 3}, Accepted{"root=vdb1", "vdb", 1},
          Accepted{"root=sda2", "sda", 2}, Accepted{"root=sdz16", "sdz", 16},
          Accepted{"root=nvme0n1p2", "nvme0n1", 2}, Accepted{"root=nvme12n3p16", "nvme12n3", 16},
          Accepted{"root=nvme0n10p9999", "nvme0n10", 9999}})
    {
        INFO(expected.text);
        const auto root = ParseRoot(expected.text);
        REQUIRE(root.request == RootRequest::Partition);
        REQUIRE(std::string(root.disk) == expected.disk);
        REQUIRE(root.partition == expected.partition);
    }
}

TEST_CASE("T31: a root= that is not a disk name and a partition number is malformed")
{
    for (const char* text :
         {"root=", "root=vda", "root=vda0", "root=vda01", "root=vda4x", "root=vda-1",
          "root=vda10000", "root=vda99999999999999999999", "root=/dev/vda1", "root=VDA1",
          "root=vd", "root=vd1", "root=sd", "root=sda", "root=sda02", "root=sda2x", "root=sdaa1",
          "root=xyz1", "root=nvme", "root=nvme0", "root=nvme0n1", "root=nvme0n1p", "root=nvme0n1p0",
          "root=nvme0n1p01", "root=nvme0n1-2", "root=nvme0n1p2x", "root=nvme01n1p1",
          "root=nvme0n0p1", "root=nvme0n01p1", "root=nvme-1n1p1", "root=nvmen1p1",
          "root=nvme123456789012345n1p1", "root=nvme0n123456789012345p1", "root=nvme0p1",
          "root=hda1", "root=mmcblk0p1"})
    {
        INFO(text);
        const auto root = ParseRoot(text);
        REQUIRE(root.request == RootRequest::Malformed);
        REQUIRE(root.disk[0] == '\0');
        REQUIRE(root.partition == 0);
    }
}

TEST_CASE("T31: the last root= wins, and a vda one parses as before")
{
    REQUIRE(ParseRoot("root=nvme0n1p2 root=vda3").partition == 3);
    REQUIRE(std::string(ParseRoot("root=nvme0n1p2 root=vda3").disk) == "vda");
    REQUIRE(std::string(ParseRoot("root=vda3 root=nvme0n1p2").disk) == "nvme0n1");
    REQUIRE(ParseRoot("root=vda3 root=bad").request == RootRequest::Malformed);
    REQUIRE(ParseRoot("root=bad root=sda1").request == RootRequest::Partition);
    const auto root = ParseRoot("quiet root=vda3 test=storage");
    REQUIRE(root.request == RootRequest::Partition);
    REQUIRE(root.partition == 3);
    REQUIRE(std::string(root.disk) == "vda");
}

TEST_CASE("the root is the requested partition, else the lowest-numbered volume")
{
    using FeatherOS::VFS::ChooseRoot;
    using FeatherOS::VFS::NoRoot;
    const size_t volumes[] = {0, 3, 2, 4};
    REQUIRE(ChooseRoot(volumes, 4, 0) == 2);
    REQUIRE(ChooseRoot(volumes, 4, 4) == 3);
    REQUIRE(ChooseRoot(volumes, 4, 3) == 1);
    // A request for a partition that holds no volume chooses nothing; the caller then asks again.
    REQUIRE(ChooseRoot(volumes, 4, 1) == NoRoot);
    REQUIRE(ChooseRoot(volumes, 4, 9) == NoRoot);
    const size_t none[] = {0, 0, 0, 0};
    REQUIRE(ChooseRoot(none, 4, 0) == NoRoot);
}

TEST_CASE("usb= switches USB off or to polling")
{
    using FeatherOS::BootOptions::ParseUsb;
    using FeatherOS::BootOptions::UsbMode;
    REQUIRE(ParseUsb(nullptr) == UsbMode::Default);
    REQUIRE(ParseUsb("quiet test=usb") == UsbMode::Default);
    REQUIRE(ParseUsb("usb=off") == UsbMode::Off);
    REQUIRE(ParseUsb("root=vda3 usb=poll test=pci") == UsbMode::Poll);
    // The last one wins, and anything else counts as absent.
    REQUIRE(ParseUsb("usb=off usb=poll") == UsbMode::Poll);
    REQUIRE(ParseUsb("usb=poll usb=on") == UsbMode::Default);
    REQUIRE(ParseUsb("usb= usb=offx xusb=off usbhid=off") == UsbMode::Default);

    FeatherOS::BootOptions::SelectUsb(UsbMode::Poll);
    REQUIRE(FeatherOS::BootOptions::SelectedUsb() == UsbMode::Poll);
    FeatherOS::BootOptions::SelectUsb(UsbMode::Default);
    REQUIRE(FeatherOS::BootOptions::SelectedUsb() == UsbMode::Default);
}

TEST_CASE("usbhid=report and ps2=off")
{
    using FeatherOS::BootOptions::ParsePs2;
    using FeatherOS::BootOptions::ParseUsbHid;
    using FeatherOS::BootOptions::Ps2Mode;
    using FeatherOS::BootOptions::UsbHidMode;
    REQUIRE(ParseUsbHid(nullptr) == UsbHidMode::Default);
    REQUIRE(ParseUsbHid("quiet usb=off") == UsbHidMode::Default);
    REQUIRE(ParseUsbHid("usbhid=report") == UsbHidMode::Report);
    REQUIRE(ParseUsbHid("root=vda3 usbhid=report test=usb") == UsbHidMode::Report);
    REQUIRE(ParseUsbHid("usbhid=report usbhid=boot") == UsbHidMode::Default);
    REQUIRE(ParseUsbHid("usbhid= usbhid=reports xusbhid=report usb=report") == UsbHidMode::Default);
    REQUIRE(ParsePs2(nullptr) == Ps2Mode::Default);
    REQUIRE(ParsePs2("ps2=off") == Ps2Mode::Off);
    REQUIRE(ParsePs2("usb=off ps2=off test=input") == Ps2Mode::Off);
    REQUIRE(ParsePs2("ps2=off ps2=on") == Ps2Mode::Default);
    REQUIRE(ParsePs2("usb=off ps2=relative") == Ps2Mode::Relative);
    REQUIRE(ParsePs2("ps2=relative ps2=off") == Ps2Mode::Off);
    REQUIRE(ParsePs2("ps2= ps2=offx xps2=off") == Ps2Mode::Default);

    FeatherOS::BootOptions::SelectUsbHid(UsbHidMode::Report);
    REQUIRE(FeatherOS::BootOptions::SelectedUsbHid() == UsbHidMode::Report);
    FeatherOS::BootOptions::SelectUsbHid(UsbHidMode::Default);
    FeatherOS::BootOptions::SelectPs2(Ps2Mode::Off);
    REQUIRE(FeatherOS::BootOptions::SelectedPs2() == Ps2Mode::Off);
    FeatherOS::BootOptions::SelectPs2(Ps2Mode::Default);
}

TEST_CASE("storage= selects the NVMe and AHCI write mode")
{
    using FeatherOS::BootOptions::ParseStorage;
    using FeatherOS::BootOptions::StorageMode;
    REQUIRE(ParseStorage(nullptr) == StorageMode::Auto);
    REQUIRE(ParseStorage("") == StorageMode::Auto);
    REQUIRE(ParseStorage("quiet test=storage") == StorageMode::Auto);
    REQUIRE(ParseStorage("storage=ro") == StorageMode::ReadOnly);
    REQUIRE(ParseStorage("storage=rw") == StorageMode::ReadWrite);
    REQUIRE(ParseStorage("root=vda3 storage=rw test=pci") == StorageMode::ReadWrite);
    // The last one wins, and anything else counts as absent.
    REQUIRE(ParseStorage("storage=ro storage=rw") == StorageMode::ReadWrite);
    REQUIRE(ParseStorage("storage=rw storage=ro") == StorageMode::ReadOnly);
    REQUIRE(ParseStorage("storage=rw storage=bogus") == StorageMode::Auto);
    REQUIRE(ParseStorage("storage=ro storage=") == StorageMode::Auto);
    REQUIRE(ParseStorage("storage=bogus") == StorageMode::Auto);
    REQUIRE(ParseStorage("storage=ROx storage=rwx xstorage=ro test=storage") == StorageMode::Auto);

    FeatherOS::BootOptions::SelectStorage(StorageMode::ReadOnly);
    REQUIRE(FeatherOS::BootOptions::SelectedStorage() == StorageMode::ReadOnly);
    FeatherOS::BootOptions::SelectStorage(StorageMode::Auto);
    REQUIRE(FeatherOS::BootOptions::SelectedStorage() == StorageMode::Auto);
}

TEST_CASE("screen= asks for a size", "[boot_options]")
{
    using FeatherOS::BootOptions::ParseScreen;
    using FeatherOS::BootOptions::ScreenSize;
    auto size = [](const char* text)
    {
        const ScreenSize parsed = ParseScreen(text);
        return std::to_string(parsed.width) + "x" + std::to_string(parsed.height);
    };

    CHECK(size(nullptr) == "0x0");
    CHECK(size("") == "0x0");
    CHECK(size("quiet test=shell root=vda1") == "0x0");
    CHECK(size("screen=1920x1080") == "1920x1080");
    CHECK(size("screen=1366x768") == "1366x768");
    CHECK(size("screen=320x320") == "320x320");
    CHECK(size("screen=16384x16384") == "16384x16384");
    CHECK(size("  quiet   screen=800x600  root=vda1 ") == "800x600");
    CHECK(size("root=vda1 screen=1024x768") == "1024x768");
}

TEST_CASE("screen=: the last one wins, and a malformed one is absent", "[boot_options]")
{
    using FeatherOS::BootOptions::ParseScreen;
    auto size = [](const char* text)
    {
        const auto parsed = ParseScreen(text);
        return std::to_string(parsed.width) + "x" + std::to_string(parsed.height);
    };

    CHECK(size("screen=800x600 screen=1920x1080") == "1920x1080");
    CHECK(size("screen=1920x1080 screen=800x600") == "800x600");
    CHECK(size("screen=1920x1080 screen=") == "0x0");
    CHECK(size("screen=1920x1080 screen=1920") == "0x0");
    CHECK(size("screen=junk screen=1280x720") == "1280x720");

    for (const char* text :
         {"screen=0x0", "screen=0800x600", "screen=800x0600", "screen=1920x1080x32",
          "screen=99999x1080", "screen=1080x99999", "screen=1920x", "screen=x1080",
          "screen=1920", "screen=1920X1080", "screen=1920 x1080", "screen=1920x1080z",
          "screen=-1920x1080", "screen=+1920x1080", "screen=1920x-1080", "screen=1920,1080",
          "screen=319x600", "screen=800x319", "screen=16385x600", "screen=800x16385",
          "screen=4294967297x1080", "screen=1080x4294967297",
          "screen=99999999999999999999x1080", "screen=1080x99999999999999999999",
          "screen=18446744073709551617x1080", "screen=1920x1080x", "screen=0xAx600"})
    {
        INFO(text);
        CHECK(size(text) == "0x0");
    }

    // Words that only end or start like the option are others.
    CHECK(size("xscreen=1920x1080 screens=1920x1080 SCREEN=1920x1080") == "0x0");
}

TEST_CASE("screen= is kept by SelectScreen", "[boot_options]")
{
    using namespace FeatherOS::BootOptions;
    SelectScreen({1920, 1080});
    CHECK(SelectedScreen().width == 1920);
    CHECK(SelectedScreen().height == 1080);
    SelectScreen({0, 0});
    CHECK(SelectedScreen().width == 0);
    CHECK(SelectedScreen().height == 0);
}

TEST_CASE("boot= selects the splash or the text console", "[boot_options]")
{
    using FeatherOS::BootOptions::BootMode;
    using FeatherOS::BootOptions::ParseBoot;

    CHECK(ParseBoot(nullptr) == BootMode::Default);
    CHECK(ParseBoot("") == BootMode::Default);
    CHECK(ParseBoot("   ") == BootMode::Default);
    CHECK(ParseBoot("screen=1024x768 root=vda1 test=shell") == BootMode::Default);
    CHECK(ParseBoot("boot=splash") == BootMode::Splash);
    CHECK(ParseBoot("boot=verbose") == BootMode::Verbose);
    CHECK(ParseBoot("  screen=1024x768   boot=splash  test=shell ") == BootMode::Splash);
    CHECK(ParseBoot("root=vda1 boot=verbose") == BootMode::Verbose);
}

TEST_CASE("boot=: the last one wins, and any other value is absent", "[boot_options]")
{
    using FeatherOS::BootOptions::BootMode;
    using FeatherOS::BootOptions::ParseBoot;

    CHECK(ParseBoot("boot=splash boot=verbose") == BootMode::Verbose);
    CHECK(ParseBoot("boot=verbose boot=splash") == BootMode::Splash);
    CHECK(ParseBoot("boot=splash boot=") == BootMode::Default);
    CHECK(ParseBoot("boot=splash boot=quiet") == BootMode::Default);
    CHECK(ParseBoot("boot=verbose boot=junk boot=splash") == BootMode::Splash);

    for (const char* text : {"boot=", "boot=Splash", "boot=SPLASH", "boot=splash2", "boot=splas",
                             "boot=splash,verbose", "boot=verbose=1", "boot= splash", "boot=1",
                             "boot=on", "boot=splashx", "boot=\tsplash"})
    {
        INFO(text);
        CHECK(ParseBoot(text) == BootMode::Default);
    }

    // Words that only end or start like the option are others.
    CHECK(ParseBoot("reboot=splash xboot=splash boots=splash boot:splash BOOT=splash") ==
          BootMode::Default);
}

TEST_CASE("boot= is kept by SelectBoot, and a test run never gets the splash", "[boot_options]")
{
    using namespace FeatherOS::BootOptions;
    CHECK(SelectedBoot() == BootMode::Default);
    SelectBoot(BootMode::Splash);
    CHECK(SelectedBoot() == BootMode::Splash);
    SelectBoot(ParseBoot("screen=1920x1080 test=shell"));
    CHECK(SelectedBoot() == BootMode::Default);
}

TEST_CASE("apic= asks for x2APIC mode", "[boot options][local apic]")
{
    using FeatherOS::BootOptions::ApicMode;
    using FeatherOS::BootOptions::ParseApic;
    CHECK(ParseApic(nullptr) == ApicMode::Default);
    CHECK(ParseApic("") == ApicMode::Default);
    CHECK(ParseApic("screen=1024x768 test=smp") == ApicMode::Default);
    CHECK(ParseApic("apic=x2apic") == ApicMode::X2Apic);
    CHECK(ParseApic("root=vda1 apic=x2apic test=smp") == ApicMode::X2Apic);
    CHECK(ParseApic("apic=x2apic apic=xapic") == ApicMode::Default);
    CHECK(ParseApic("apic=xapic apic=x2apic") == ApicMode::X2Apic);
    CHECK(ParseApic("apic=x2apicx xapic=x2apic apic=") == ApicMode::Default);

    FeatherOS::BootOptions::SelectApic(ApicMode::X2Apic);
    CHECK(FeatherOS::BootOptions::SelectedApic() == ApicMode::X2Apic);
    FeatherOS::BootOptions::SelectApic(ApicMode::Default);
}

TEST_CASE("calibrate= forces a timer calibration source", "[boot options][timer]")
{
    using FeatherOS::BootOptions::CalibrateSource;
    using FeatherOS::BootOptions::ParseCalibrate;
    CHECK(ParseCalibrate(nullptr) == CalibrateSource::Auto);
    CHECK(ParseCalibrate("") == CalibrateSource::Auto);
    CHECK(ParseCalibrate("calibrate=cpuid") == CalibrateSource::Cpuid);
    CHECK(ParseCalibrate("root=vda1 calibrate=hpet test=timer") == CalibrateSource::Hpet);
    CHECK(ParseCalibrate("calibrate=pmtimer") == CalibrateSource::PmTimer);
    CHECK(ParseCalibrate("calibrate=pit") == CalibrateSource::Pit);
    CHECK(ParseCalibrate("calibrate=pit calibrate=hpet") == CalibrateSource::Hpet);
    CHECK(ParseCalibrate("calibrate=pit calibrate=other") == CalibrateSource::Auto);
    CHECK(ParseCalibrate("calibrate=hpetx xcalibrate=pit calibrate=") == CalibrateSource::Auto);
}

TEST_CASE("T29a: recovery is one bare word, in no other spelling", "[boot_options]")
{
    using FeatherOS::BootOptions::ParseRecovery;

    for (const char* text : {"", "   ", "root=vda1", "recovery=1", "recovery=", "norecovery",
                             "recoveryx", "xrecovery", "Recovery", "RECOVERY", "recover",
                             "recovery,", "test=recovery", "root=vda1 test=recovery",
                             "boot=recovery", "recovery:1", "root=vda1\trecovery", "recovery\ttest=shell"})
    {
        INFO(text);
        CHECK_FALSE(ParseRecovery(text));
    }
    CHECK_FALSE(ParseRecovery(nullptr));
    for (const char* text :
         {"recovery", "  recovery ", "root=vda1 recovery test=input", "recovery recovery",
          "recovery=1 recovery"})
    {
        INFO(text);
        CHECK(ParseRecovery(text));
    }
}

TEST_CASE("T29a: SelectRecovery keeps the value, and a boot without the word clears it",
          "[boot_options]")
{
    using namespace FeatherOS::BootOptions;
    CHECK_FALSE(SelectedRecovery());
    SelectRecovery(ParseRecovery("root=vda3 recovery"));
    CHECK(SelectedRecovery());
    SelectRecovery(ParseRecovery("root=vda3"));
    CHECK_FALSE(SelectedRecovery());
}

TEST_CASE("T15: session= is desktop only for that value, the last one wins", "[boot_options]")
{
    using FeatherOS::BootOptions::ParseSession;
    using FeatherOS::BootOptions::SessionMode;

    CHECK(ParseSession(nullptr) == SessionMode::Text);
    CHECK(ParseSession("") == SessionMode::Text);
    CHECK(ParseSession("screen=1024x768 root=vda1 test=shell") == SessionMode::Text);
    CHECK(ParseSession("session=desktop") == SessionMode::Desktop);
    CHECK(ParseSession("  screen=1024x768   session=desktop  boot=splash ") == SessionMode::Desktop);
    CHECK(ParseSession("session=text") == SessionMode::Text);
    CHECK(ParseSession("session=desktop session=text") == SessionMode::Text);
    CHECK(ParseSession("session=text session=desktop") == SessionMode::Desktop);
    CHECK(ParseSession("session=desktop session=junk") == SessionMode::Text);
    CHECK(ParseSession("session=desktop session=") == SessionMode::Text);

    for (const char* text : {"session=", "session=Desktop", "session=DESKTOP", "session=desktop2",
                             "session=deskto", "session=desktop,text", "session=desktop=1",
                             "session= desktop", "session=1", "session=\tdesktop", "desktop",
                             "xsession=desktop", "sessions=desktop", "session:desktop",
                             "boot=desktop", "test=session=desktop"})
    {
        INFO(text);
        CHECK(ParseSession(text) == SessionMode::Text);
    }
}

TEST_CASE("T15: recovery wins over session=desktop", "[boot_options]")
{
    using namespace FeatherOS::BootOptions;

    SelectRecovery(false);
    SelectSession(SessionMode::Text);
    CHECK_FALSE(StartsDesktopSession());
    SelectSession(ParseSession("session=desktop"));
    CHECK(SelectedSession() == SessionMode::Desktop);
    CHECK(StartsDesktopSession());
    SelectRecovery(ParseRecovery("session=desktop recovery"));
    CHECK(SelectedSession() == SessionMode::Desktop);
    CHECK(SelectedRecovery());
    CHECK_FALSE(StartsDesktopSession());
    SelectRecovery(ParseRecovery("recovery session=desktop"));
    CHECK_FALSE(StartsDesktopSession());

    SelectRecovery(false);
    SelectSession(ParseSession("root=vda3"));
    CHECK_FALSE(StartsDesktopSession());
}

TEST_CASE("keymap= names the console layout, the last one wins and the rest is US", "[boot options]")
{
    using FeatherOS::BootOptions::ParseKeymap;
    CHECK(ParseKeymap(nullptr) == 0);
    CHECK(ParseKeymap("") == 0);
    CHECK(ParseKeymap("keymap=gb") == 1);
    CHECK(ParseKeymap("root=vda1 keymap=hu test=input") == 2);
    CHECK(ParseKeymap("keymap=hu keymap=us") == 0);
    CHECK(ParseKeymap("keymap=hu keymap=de") == 0);
    CHECK(ParseKeymap("keymap=hux xkeymap=gb keymap=") == 0);
}
