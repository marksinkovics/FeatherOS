#include "user/desktop/session/session_config.h"

#include "user/keymap/keymap.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::Desktop::Session
{

int32_t SessionScale(std::string_view text)
{
    constexpr std::string_view Key = "scale=";
    int32_t scale = 1000;
    if (text.size() > MaxSessionConfigBytes)
    {
        return scale;
    }
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.substr(0, Key.size()) == Key)
        {
            const std::string_view value = line.substr(Key.size());
            scale = value == "125" ? 1250 : value == "150" ? 1500 : value == "200" ? 2000 : 1000;
        }
    }
    return scale;
}

namespace
{

size_t ReadConfig(const char* path, char (&data)[MaxSessionConfigBytes + 1])
{
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (descriptor < 0)
    {
        return 0;
    }
    struct stat status = {};
    size_t size = 0;
    if (fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && status.st_uid == 0)
    {
        while (size < sizeof(data))
        {
            const ssize_t got = read(descriptor, data + size, sizeof(data) - size);
            if (got < 0 && errno == EINTR)
            {
                continue;
            }
            if (got <= 0)
            {
                break;
            }
            size += static_cast<size_t>(got);
        }
    }
    close(descriptor);
    return size;
}

} // namespace

uint8_t SessionKeymap(std::string_view text)
{
    constexpr std::string_view Key = "keymap=";
    uint8_t layout = Keymap::LayoutUs;
    if (text.size() > MaxSessionConfigBytes)
    {
        return layout;
    }
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.substr(0, Key.size()) == Key)
        {
            const std::string_view name = line.substr(Key.size());
            if (!Keymap::FindLayout(name.data(), name.size(), &layout))
            {
                layout = Keymap::LayoutUs;
            }
        }
    }
    return layout;
}

uint8_t ReadSessionKeymap(const char* path)
{
    char data[MaxSessionConfigBytes + 1];
    const size_t size = ReadConfig(path, data);
    return SessionKeymap({data, size});
}

int32_t ReadSessionScale(const char* path)
{
    char data[MaxSessionConfigBytes + 1];
    const size_t size = ReadConfig(path, data);
    return SessionScale({data, size});
}

AutologinSetting ReadSessionAutologin(const char* path)
{
    char data[MaxSessionConfigBytes + 1];
    const size_t size = ReadConfig(path, data);
    return ParseAutologin({data, size});
}

} // namespace FeatherOS::Desktop::Session
