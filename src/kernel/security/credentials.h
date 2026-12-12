#ifndef FEATHEROS_SECURITY_CREDENTIALS_H
#define FEATHEROS_SECURITY_CREDENTIALS_H

#include "kernel/security/view.h"
#include "user/syscall_abi.h"

#include <atomic>
#include <stdint.h>

// Who a process is and what it may ask the kernel for (docs/design/security.md 5.2). Pure data and
// pure functions: nothing here takes a lock, and nothing is architecture-specific.
//
// A Credentials object is immutable once Create returned it and is shared by reference count, so a
// syscall that holds a Snapshot sees one object from entry to return (I4). Changing a process's
// credentials builds a new object and swaps the pointer in its Slot; calls already running finish
// with the old one.
//
// Create allocates and the last Release frees, so neither is called with a spinlock held (I19).
// Create takes a reference to fields.view and the last Release gives it back, so a view lives as
// long as any object that points at it.
// The Slot's lock is taken for Take, ReplaceIf and Detach only; a Snapshot is [[nodiscard]] and
// must be destroyed after unlocking, since its destructor may free. Slot itself gives back no
// owned object but Detach's raw pointer, so a release inside the locked scope shows in the code.
namespace FeatherOS::Security
{

// What a Credentials holds besides its count and the rights checks see.
struct Fields
{
    uint32_t user;
    uint32_t group;
    uint32_t real_user;
    uint32_t real_group;
    uint32_t saved_user;
    uint32_t saved_group;
    uint32_t group_count;
    uint32_t groups[User::MaximumGroups];
    // User::CredentialSetId only; Confined is a view's presence.
    uint32_t flags;
    // What the process may hold; never grows but through a setuid program (D1).
    uint64_t permitted;
    // What it keeps while its effective uid is not 0 (5.9).
    uint64_t base;
    const View* view;
};

struct Credentials : Fields
{
    mutable std::atomic<uint32_t> references;
    // What checks see: Effective(permitted, base, user), stored at Create.
    uint64_t rights;
};

// The rights checks see: all of `permitted` while the effective uid is 0, else those that `base`
// also has.
constexpr uint64_t Effective(uint64_t permitted, uint64_t base, uint32_t effective_user)
{
    return effective_user == 0 ? permitted : (permitted & base);
}

// The kernel's own file calls and init use this: uid 0, every right, no view. It is static:
// Acquire and Release ignore it, so no count can free it.
extern Credentials Kernel;

// A new object with one reference and the rights derived from the fields; null without memory. The
// caller keeps its own reference to fields.view, if it has one.
Credentials* Create(const Fields& fields);
const Credentials* Acquire(const Credentials* credentials);
// Frees the object with its last reference. Null and Kernel are ignored.
void Release(const Credentials* credentials);

// One counted reference, given back when it goes out of scope.
class [[nodiscard]] Snapshot
{
public:
    Snapshot() = default;
    // Adopts a reference the caller already holds.
    explicit Snapshot(const Credentials* adopted);
    ~Snapshot();
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;
    Snapshot(Snapshot&& other);
    Snapshot& operator=(Snapshot&& other);

    const Credentials* Get() const;
    const Credentials& operator*() const;
    const Credentials* operator->() const;
    explicit operator bool() const;
    // The reference, which the caller now owns.
    const Credentials* Detach();

private:
    const Credentials* credentials = nullptr;
};

// The pointer a process's lock guards. The lock is the caller's: declare the member
// GUARDED_BY(process_lock) and the analysis requires it for every call here.
//
// A change is a loop: Take, derive a new object from it with no lock held, lock, ReplaceIf, and on
// false release the new object and start again. Without the comparison, a change derived from an
// older object would overwrite another thread's and lose it.
class Slot
{
public:
    explicit Slot(const Credentials* adopted);
    Slot(const Slot&) = delete;
    Slot& operator=(const Slot&) = delete;

    // Adds a reference.
    Snapshot Take() const;
    // The object the slot holds now, with no reference: valid only while the caller's lock is held
    // (a replacement releases the old object after that lock is dropped), and never to be released.
    const Credentials* Peek() const;
    // Whether the slot still holds the very object `snapshot` refers to. The snapshot's reference
    // keeps that address from being reused, so equal pointers mean no change in between.
    bool Holds(const Snapshot& snapshot) const;
    // If the slot still holds the object `expected` refers to, takes over the caller's reference to
    // `adopted` and returns true. Else returns false and the caller keeps `adopted`. The slot's own
    // reference to the old object is dropped here, which cannot free it: `expected` is a counted
    // reference of the caller's, so ReplaceIf is safe under the lock.
    [[nodiscard]] bool ReplaceIf(const Snapshot& expected, const Credentials* adopted);
    // At process exit: the slot's own reference, which the caller releases after unlocking. The
    // slot holds nothing afterwards, and Take gives an empty Snapshot.
    [[nodiscard]] const Credentials* Detach();

private:
    const Credentials* current;
};

// The fields of an object, to change some and Create again.
Fields FieldsOf(const Credentials& credentials);
// What the Credentials syscall stores; the file mask is the process's.
User::ProcessCredentials ToProcessCredentials(const Credentials& credentials, uint32_t file_mask);

// What a local socket keeps of the process that made one of its ends: a copy, so a later change of
// the process's credentials does not reach it.
User::PeerCredentials ToPeerCredentials(const Credentials& credentials, uint64_t process);
// What an end made by SocketPair reports: the process only.
User::PeerCredentials PairPeerCredentials(uint64_t process);

bool Has(const Credentials& credentials, uint64_t rights);
// The real uid is 0. Terminals judge a process by it, not by the effective uid, so a set-ID
// program run by a user is not handed another session's terminal (5.5, I24).
bool RealRoot(const Credentials& credentials);
// The effective group or one of the supplementary groups.
bool InGroup(const Credentials& credentials, uint32_t group);

// Objects created and not yet freed, the kernel's own excluded: a leak shows as a count that does
// not return after the processes holding objects have been reaped.
uint64_t LiveCount();

} // namespace FeatherOS::Security

#endif
