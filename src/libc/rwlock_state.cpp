#include "rwlock_state.h"

namespace FeatherOS::LibC
{

bool TryAcquireRead(int& readers, int writer)
{
    if (writer != 0)
    {
        return false;
    }
    ++readers;
    return true;
}

bool TryAcquireWrite(int readers, int& writer)
{
    if (writer != 0 || readers != 0)
    {
        return false;
    }
    writer = 1;
    return true;
}

bool Release(int& readers, int& writer, bool& wake)
{
    if (writer != 0)
    {
        writer = 0;
        wake = true;
        return true;
    }
    if (readers == 0)
    {
        return false;
    }
    --readers;
    wake = readers == 0;
    return true;
}

} // namespace FeatherOS::LibC
