#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_INJECTOR_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_INJECTOR_H

#include "user/desktop/wire/messages.h"

#include <stdint.h>

#include <deque>
#include <vector>

namespace FeatherOS::Desktop
{

class Seat;

// The tablet value that Seat maps back to `pixel`, clamped into a side of at most 16384.
int32_t PixelToAbsolute(int32_t pixel, int32_t side);

// A keyboard and a tablet that exist only as queued messages (docs/design/screenshot.md 7.2). It
// reaches the seat the way the devices do, one whole report at a time, and takes only messages
// that ValidInjectKey and ValidInjectPointer accept.
class Injector
{
public:
    static constexpr uint32_t PerWake = 16;

    // False when MaxInjectQueue messages wait already.
    bool Queue(const Wire::InjectKey& key);
    bool Queue(const Wire::InjectPointer& pointer);
    bool Pending() const;
    // Counts that only grow: messages taken in, and of those the ones applied or dropped.
    uint64_t Queued() const;
    uint64_t Done() const;
    // Any key or button down.
    bool Holding() const;
    // The oldest message, which there must be: true and `key` for a key, else `pointer`.
    bool Next(Wire::InjectKey* key, Wire::InjectPointer* pointer) const;
    // Drops the oldest message, which there must be, unapplied, and returns its serial.
    uint32_t Skip();
    bool HoldsKey(uint16_t code) const;
    uint32_t Buttons() const;
    // Applies the oldest message, which there must be, and returns its serial.
    uint32_t Apply(Seat& seat, uint32_t time, int32_t width, int32_t height);
    void DropQueue();
    // Releases every key and button held; what waits stays.
    void Release(Seat& seat, uint32_t time);

private:
    struct Entry
    {
        bool is_key;
        Wire::InjectKey key;
        Wire::InjectPointer pointer;
    };

    void Key(Seat& seat, uint16_t code, bool pressed, uint32_t time);
    void Buttons(Seat& seat, uint32_t buttons, uint32_t time);
    uint32_t Modifiers() const;

    std::deque<Entry> m_queue;
    std::vector<uint16_t> m_keys; // held, in the order pressed
    uint32_t m_buttons = 0;
    uint64_t m_queued = 0;
    uint64_t m_done = 0;
};

} // namespace FeatherOS::Desktop

#endif
