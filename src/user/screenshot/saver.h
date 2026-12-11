#ifndef FEATHEROS_USER_SCREENSHOT_SAVER_H
#define FEATHEROS_USER_SCREENSHOT_SAVER_H

#include "user/graphics/png.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <sys/types.h>
#include <time.h>
#include <vector>

namespace FeatherOS::Screenshot
{

// The system calls the saver makes. Each returns 0 or an errno value.
class Files
{
public:
    virtual ~Files() = default;
    virtual int MakeDirectory(const char* path, mode_t mode) = 0;
    virtual int List(const char* path, std::vector<std::string>* names) = 0;
    // kill(pid, 0)
    virtual int Probe(pid_t pid) = 0;
    virtual int Open(const char* path, int flags, mode_t mode, int* descriptor) = 0;
    virtual int Write(int descriptor, const uint8_t* bytes, size_t count, size_t* written) = 0;
    virtual int Close(int descriptor) = 0;
    virtual int Unlink(const char* path) = 0;
    virtual int Rename(const char* from, const char* to) = 0;
};

class PosixFiles final : public Files
{
public:
    int MakeDirectory(const char* path, mode_t mode) override;
    int List(const char* path, std::vector<std::string>* names) override;
    int Probe(pid_t pid) override;
    int Open(const char* path, int flags, mode_t mode, int* descriptor) override;
    int Write(int descriptor, const uint8_t* bytes, size_t count, size_t* written) override;
    int Close(int descriptor) override;
    int Unlink(const char* path) override;
    int Rename(const char* from, const char* to) override;
};

// The last " (n)" tried for a name that is taken.
constexpr int MaxNameNumber = 99;

struct Saved
{
    int error = 0;    // 0, or why nothing was saved; EEXIST: every name of that second is taken
    std::string name; // the file's name in the folder, when saved
};

struct SaveRequest
{
    std::string folder;
    pid_t pid = 0;
    struct tm time = {};
    Graphics::PngImage image = {};
    // Called between the bands of rows, so that the caller can keep its connection answered.
    void (*between)(void* context) = nullptr;
    void* context = nullptr;
};

// The write order of docs/design/screenshot.md 5.1: the final name never holds a partial PNG and no
// existing file is replaced.
Saved Save(Files& files, const SaveRequest& request);

} // namespace FeatherOS::Screenshot

#endif
