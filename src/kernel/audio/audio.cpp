#include "audio.h"

#include "kernel/arch/pci.h"
#include "kernel/audio/engine.h"
#include "kernel/audio/streams.h"
#include "kernel/audio/virtio_sound.h"
#include "kernel/klogger.h"
#include "kernel/scheduler.h"
#include "kernel/sync/mutex.h"
#include "kernel/time/timer.h"

#include <new>

namespace FeatherOS::Audio
{
namespace
{

constexpr uint64_t IdleTicks = 100;

constinit KLogger logger;
Sync::Mutex engine_lock;
alignas(Engine) uint8_t engine_storage[sizeof(Engine)];
Engine* engine GUARDED_BY(engine_lock) = nullptr;
Scheduler::TaskId player_task = 0;
VirtioSound* found = nullptr;
Pci::ConfigSpace* config_space = nullptr;

bool Visit(const Pci::Function& function, void* context)
{
    (void)context;
    found = VirtioSound::Probe(*config_space, function);
    return found == nullptr;
}

void WakePlayer()
{
    Scheduler::WakeTask(player_task);
}

uint64_t Player(void* context)
{
    (void)context;
    for (;;)
    {
        bool running = false;
        {
            Sync::MutexGuard guard(engine_lock);
            if (engine != nullptr)
            {
                engine->Pump();
                running = engine->Running();
            }
        }
        Streams::Played();
        Scheduler::SleepUntil(Time::TickCount() + (running ? 1 : IdleTicks));
    }
}

} // namespace

bool Initialize(const void* platform_data)
{
    config_space = Arch::Pci::Initialize(platform_data);
    if (config_space == nullptr)
    {
        return false;
    }
    Pci::Enumerate(*config_space, Visit, nullptr);
    if (found == nullptr)
    {
        return false;
    }
    {
        Sync::MutexGuard guard(engine_lock);
        engine = new (engine_storage) Engine(Streams::SharedMixer(), *found);
    }
    if (!Scheduler::CreateTask(Player, nullptr, &player_task) ||
        !Scheduler::SetPriority(player_task, Scheduler::TaskPriority::High))
    {
        Shutdown();
        return false;
    }
    Streams::SetPlayer(WakePlayer);
    logger.Info("Audio: virtio-sound output ready, 48 kHz stereo");
    return true;
}

void Shutdown()
{
    Sync::MutexGuard guard(engine_lock);
    if (engine != nullptr)
    {
        engine->Shutdown();
    }
}

} // namespace FeatherOS::Audio
