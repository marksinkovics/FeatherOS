#ifndef FEATHEROS_DISPLAY_RAMFB_H
#define FEATHEROS_DISPLAY_RAMFB_H

#include "kernel/display/backend.h"
#include "kernel/firmware/fw_cfg.h"

#include <stdint.h>

namespace FeatherOS::Display
{

// QEMU's RAM framebuffer: the "etc/ramfb" file names a linear XRGB8888 screen in guest memory.
class Ramfb final : public Backend
{
public:
    // The file's size in bytes: QEMU's RAMFBCfg.
    static constexpr uint32_t ConfigSize = 28;
    // QEMU ignores a mode outside these without saying so.
    static constexpr uint32_t MinWidth = 16;
    static constexpr uint32_t MaxWidth = 16000;
    static constexpr uint32_t MinHeight = 16;
    static constexpr uint32_t MaxHeight = 12000;

    Ramfb(Firmware::FwCfg& fw_cfg, const Firmware::FwCfgFile& file, FrameSource& frames);

    const char* Name() const override;
    uint64_t BackBufferBytes(Size size) const override;
    // The mode is set once: after a success or a transfer that timed out, every call is refused.
    // After a timeout the staging page and the screen's frames are never returned, since the
    // device may still read them; after a success only the screen's frames are kept.
    Refusal SetMode(Size size, Screen* screen) override;

private:
    Firmware::FwCfg& fw_cfg_;
    Firmware::FwCfgFile file_;
    FrameSource& frames_;
    bool locked_ = false;
};

} // namespace FeatherOS::Display

#endif
