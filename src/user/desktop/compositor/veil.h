#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_VEIL_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_VEIL_H

#include "user/desktop/scene/scene.h"
#include "user/graphics/surface.h"

#include <memory>
#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace FeatherOS::Desktop
{

// The handover from the boot splash (M43 1.8, D16): the splash's last picture as one node of the
// scene layer Veil, which goes in 12 steps of 20 ms once the screen under it is whole.
class Veil
{
public:
    static constexpr int64_t TimeoutMs = 3000;
    static constexpr int32_t Steps = 12;
    static constexpr int64_t StepMs = 20;
    static constexpr int32_t NoHold = -1;

    // The boot splash's frame file; false when it cannot be read.
    using Loader = bool (*)(std::vector<uint8_t>* bytes);

    explicit Veil(Scene* scene);
    ~Veil();
    Veil(const Veil&) = delete;
    Veil& operator=(const Veil&) = delete;

    // `hold` of 0 to 255 keeps the veil at that opacity for ever (tests).
    void Arm(Loader load, int32_t hold);
    // Only the first screen event of all decides: Hidden means the splash is up (M38 1.7), so the
    // picture is made; Shown, or a bad file, means there is no veil.
    void ScreenHidden(int32_t width, int32_t height);
    void ScreenShown(int64_t now);
    // A frame with the veil reached the screen. It does not lift before one has, so that the
    // first present is the splash's last picture and changes no pixel (I20).
    void Presented();
    // `ready`: what the veil covers is whole.
    void Advance(bool ready, int64_t now);

    // There is a picture, with its node in the scene.
    bool Up() const;
    bool Lifting() const;
    // The absolute time Advance must run at although nothing is ready, -1 for none.
    int64_t Deadline() const;
    uint8_t Opacity() const;
    // The pixels of `screen` that are not the splash's last picture; 0 with no veil.
    size_t Differences(const Graphics::Surface& screen) const;

private:
    enum class State : uint8_t
    {
        Off,
        Armed,
        Raised,
        Covering,
        Lifting,
    };

    bool Raise(int32_t width, int32_t height);
    void Drop();
    void SetOpacity(uint8_t opacity);

    Scene* m_scene;
    Loader m_load = nullptr;
    std::unique_ptr<Graphics::Surface> m_picture;
    NodeId m_node = 0;
    State m_state = State::Off;
    int32_t m_hold = NoHold;
    int64_t m_since = 0;
    uint8_t m_opacity = 0;
    bool m_presented = false;
};

} // namespace FeatherOS::Desktop

#endif
