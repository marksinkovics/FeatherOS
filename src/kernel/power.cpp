#include "power.h"

#include "kernel/arch/interrupts.h"
#include "kernel/arch/power.h"
#include "kernel/audio/audio.h"
#include "kernel/console.h"
#include "kernel/files.h"
#include "kernel/panic.h"
#include "kernel/process.h"
#include "kernel/smp.h"
#include "kernel/string/format.h"
#include "kernel/storage/controllers.h"
#include "kernel/storage/disk.h"
#include "kernel/usb/usb.h"

namespace FeatherOS::Power
{
size_t FormatEvents(char* buffer, size_t capacity)
{
    const uint64_t presses = Arch::Power::PowerButtonPresses();
    if (!String::FormatTo(buffer, capacity, "button {}\n", presses))
    {
        buffer[0] = '\0';
    }
    size_t length = 0;
    while (buffer[length] != '\0')
    {
        ++length;
    }
    return length;
}

void Shutdown(Action action, uint64_t caller_process)
{
    Console::WriteLine("KERN/I: Shutdown: stopping processes");
    if (!Process::StopOtherProcesses(caller_process))
    {
        Console::WriteLine("KERN/W: Shutdown: some processes did not stop");
    }
    // No filesystem call can start after this, and none is half done.
    if (!Files::Quiesce())
    {
        Console::WriteLine("KERN/W: Shutdown: a filesystem did not close cleanly");
    }
    if (Storage::DiskCount() == 0)
    {
        Console::WriteLine("KERN/I: Shutdown: no disk to flush");
    }
    else
    {
        Console::WriteLine(Storage::FlushAll() ? "KERN/I: Shutdown: disk flushed"
                                               : "KERN/W: Shutdown: disk flush failed");
    }
    Storage::ShutdownControllers(action);
    Audio::Shutdown();
    if (action == Action::PowerOff)
    {
        Usb::DisableWake();
    }
    Console::WriteLine(action == Action::PowerOff ? "KERN/I: Powering off" : "KERN/I: Restarting");
    // Nothing may print after this point: a stopped CPU could be holding the console's locks.
    const bool stopped = Smp::StopOtherCpus(Smp::HaltSpinLimit);
    Arch::Interrupts::SaveAndDisable();
    if (stopped)
    {
        if (action == Action::PowerOff)
        {
            Arch::Power::PowerOff();
        }
        else
        {
            Arch::Power::Reset();
        }
    }
    Panic(action == Action::PowerOff ? "The firmware did not power off"
                                     : "The firmware did not restart");
}

} // namespace FeatherOS::Power
