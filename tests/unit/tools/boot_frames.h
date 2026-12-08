#ifndef FEATHEROS_TESTS_TOOLS_BOOT_FRAMES_H
#define FEATHEROS_TESTS_TOOLS_BOOT_FRAMES_H

#include <cstdint>
#include <string>
#include <vector>

namespace FeatherOS::BootFrames
{

struct Options
{
    // The temporary FVOL file boot.py --outlines writes, and boot_samples.txt.
    std::string outlines;
    std::string samples;
    // A folder laid out like /system: fonts/sans-32.ffnt and fonts/sans-16.ffnt inside.
    std::string system;
    // The wordmark, then the four stage lines.
    std::vector<std::string> lines;
};

// Renders every frame, shadow and text line and encodes the frame file (src/user/boot_picture/
// frame_file.h). Returns an empty string and fills `file`, or says what is wrong.
std::string Build(const Options& options, std::vector<uint8_t>* file);

} // namespace FeatherOS::BootFrames

#endif
