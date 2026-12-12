#ifndef FEATHEROS_SECURITY_VIEW_H
#define FEATHEROS_SECURITY_VIEW_H

#include "user/syscall_abi.h"

#include <atomic>
#include <stdint.h>

// The path prefixes a process may name (docs/design/security-S4.md, section 1). Pure: nothing here
// takes a lock. A View is immutable and counted like Credentials, which holds one reference to it;
// MakeView allocates and the last Release frees, so neither is called with a spinlock held (I19).
namespace FeatherOS::Security
{

struct ViewPath
{
    // Physical (no links), absolute, no trailing '/' but "/" itself.
    const char* path;
    uint32_t length;
    // User::ViewRead | ViewWrite | ViewExecute, not 0.
    uint32_t access;
};

// One heap block: this header, the entries, then their path bytes.
struct View
{
    mutable std::atomic<uint32_t> references;
    uint32_t count;
    ViewPath entries[];
};

// Allowed: the call may go on. Outside: the path is neither inside an entry nor above one
// (ENOENT). Denied: it is in the view but the bits asked are not given (EACCES).
enum class ViewResult : uint8_t
{
    Allowed,
    Outside,
    Denied,
};

// One allocation with one reference, copying the entries and their paths (trailing '/' removed).
// Null for count 0 or above User::MaximumViewEntries, an access of 0 or with bits other than
// read, write and execute, a path of length 0, not absolute or holding a NUL, or no memory.
const View* MakeView(const ViewPath* entries, uint32_t count);
// A null view is ignored.
const View* Acquire(const View* view);
// The last one frees the block. A null view is ignored.
void Release(const View* view);
// Views made and not yet freed.
uint64_t LiveViewCount();

// `physical` is absolute and has no links. No view allows everything. Entries add up: bits asked
// are given when every one is given by some entry holding the path, the longest does not win.
// With view_bits 0 a path above an entry is allowed too (cd, stat and the walk need no more).
ViewResult CheckView(const View* view, const char* physical, uint32_t view_bits);
bool ViewAllows(const View* view, const char* physical, uint32_t view_bits);

// Whether a child may have `inner` under a spawner with `outer`: each entry of inner with its
// access passes ViewAllows(outer, ...). A null outer holds everything; a null inner is inside
// only a null outer.
bool ViewWithin(const View* inner, const View* outer);

// "<rwx> <path>\n" per entry, '-' for a bit not given. Returns the bytes written, no terminator;
// 0 and nothing written when they do not fit (and for a null view).
uint64_t FormatView(const View* view, char* buffer, uint64_t capacity);

} // namespace FeatherOS::Security

#endif
