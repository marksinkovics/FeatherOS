#ifndef FEATHEROS_USER_APPS_FILES_FOLDER_WATCH_H
#define FEATHEROS_USER_APPS_FILES_FOLDER_WATCH_H

#include <stdint.h>

#include <functional>

namespace FeatherOS::FilesApp
{

// The kernel sends no change events (D22), so the shown folder's change time is looked at every
// two seconds and the folder is listed again when it moved.
constexpr uint64_t WatchIntervalMs = 2000;

class FolderWatch
{
public:
    // `changed` is the folder's change time as it was when its listing began.
    void Arm(uint64_t now_ms, int64_t changed);
    void Disarm();
    bool Armed() const;
    // At most one call of `stat` (false: the folder cannot be read now) and none before the
    // interval has passed since the last look. True: the change time moved.
    bool Poll(uint64_t now_ms, const std::function<bool(int64_t*)>& stat);

private:
    bool m_armed = false;
    uint64_t m_looked_ms = 0;
    int64_t m_seen = 0;
};

} // namespace FeatherOS::FilesApp

#endif
