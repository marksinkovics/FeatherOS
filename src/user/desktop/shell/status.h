#ifndef FEATHEROS_USER_DESKTOP_SHELL_STATUS_H
#define FEATHEROS_USER_DESKTOP_SHELL_STATUS_H

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::Desktop::Shell
{

// The wall time of the system's zone, as seconds read as if UTC; what the clock, the lock screen
// and the calendar's today take. Calls tzset at most once a minute, so a changed /etc/timezone
// shows within the minute.
int64_t ZoneSeconds(int64_t epoch_seconds);
// Reads the zone again now; true when its offset differs from the one the last call saw.
bool ReloadZone(int64_t epoch_seconds);
#ifdef FEATHEROS_HOST_TEST
// The host's libc does not read our zone files: a test supplies the zone, nullptr is UTC.
void SetHostZone(int64_t (*zone)(int64_t epoch_seconds));
#endif

// The bar's clock (M42 1.7), in the system's zone: the prototype's en-GB `Mon 30 Nov  09:41`.
// What the network item and its popover show of the first adapter. `address` and the others are
// empty when there is none.
struct NetworkState
{
    bool present = false;
    bool up = false;
    std::string address;
    std::string gateway;
    std::string dns;
    std::string ipv6;
    bool operator==(const NetworkState&) const = default;
};

// /proc/stat as far as the CPU item needs it: busy time summed over the CPUs.
struct CpuSample
{
    uint64_t uptime_ms = 0;
    uint64_t busy_ms = 0;
    uint64_t cpus = 0;
};

// The busy share of all CPUs between two samples, 0 to 100; -1 when they cannot be compared.
int CpuPercent(const CpuSample& before, const CpuSample& now);
// "18%", or "--%" for a negative percent.
std::string CpuText(int percent);

// /proc/battery as far as the battery item needs it, all batteries together.
struct BatteryState
{
    bool present = false;
    int percent = -1; // 0 to 100, -1 when not known
    bool ac = false;
    bool charging = false;
    bool discharging = false;
    bool operator==(const BatteryState&) const = default;
};

// "absent", an empty text or one with no present battery give `present` false.
BatteryState ParseBattery(std::string_view text);
// A fixed state for a picture: "87", "87:charging", "87:discharging", "87:full".
bool ParseBatteryFixed(std::string_view text, BatteryState* state);
// "87%", or "--%" when the percent is not known.
std::string BatteryText(const BatteryState& state);
// At most 15% and on the battery.
bool BatteryLow(const BatteryState& state);
enum class BatteryCue
{
    None,
    Charging,
    PluggedIn,
};
BatteryCue BatteryCueOf(const BatteryState& state);
// How the item reads for an assistive technology: "Battery 87%, charging".
std::string BatteryName(const BatteryState& state);

// `twelve_hour` shows 9:41 AM instead of 09:41 (`clock.24h=off`).
std::string ClockText(int64_t epoch_seconds, bool twelve_hour = false);
// The lock screen's two lines (M43 1.6): `09:41` and `Monday 30 November`.
std::string ClockTime(int64_t epoch_seconds, bool twelve_hour = false);
std::string ClockDate(int64_t epoch_seconds);

// Auto mode (M44 D31): light from 07:00 up to 19:00 by the clock the bar shows, dark otherwise.
bool AutoModeLight(int64_t epoch_seconds);

// "YYYY-MM-DD HH:MM" or "YYYY-MM-DDTHH:MM" (the form a test passes through a quoted command
// line), years 1970 to 9999. False, and nothing written, for anything else.
bool ParseClock(std::string_view text, int64_t* epoch_seconds);

// The milliseconds from `epoch_ms` to the next whole minute, 1 to 60000 (I18).
int64_t MillisecondsToNextMinute(int64_t epoch_ms);
// The clock's timer from `epoch_ms`: at least 50, so a timer that fires just before the minute
// does not re-arm in a burst.
int64_t ClockTimerMilliseconds(int64_t epoch_ms);

} // namespace FeatherOS::Desktop::Shell

#endif
