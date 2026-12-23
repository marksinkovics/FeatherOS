#ifndef FEATHEROS_LIBC_RWLOCK_STATE_H
#define FEATHEROS_LIBC_RWLOCK_STATE_H

namespace FeatherOS::LibC
{

// Readers share the lock unless a writer holds it; a waiting writer does not stop new readers, so
// a thread may take a read lock it already holds, and writers can starve under steady readers.
bool TryAcquireRead(int& readers, int writer);
bool TryAcquireWrite(int readers, int& writer);

// False when nothing is held. Sets wake when a sleeper may now proceed.
bool Release(int& readers, int& writer, bool& wake);

} // namespace FeatherOS::LibC

#endif
