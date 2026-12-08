#ifndef FEATHEROS_SECURITY_RIGHTS_H
#define FEATHEROS_SECURITY_RIGHTS_H

#include "kernel/security/credentials.h"

#include <stdint.h>

// The table that says, for every syscall number, what the dispatcher checks before the handler runs
// (docs/design/security.md 5.1).
namespace FeatherOS::Security
{

enum class Decision : uint8_t
{
    // Not decided: the table does not compile with one.
    Undecided,
    // Nothing to check beyond the descriptor or the plain arguments: no caller-dependent check
    // happens in the handler either.
    Free,
    // The caller needs the entry's right, whatever the arguments.
    Gated,
    // A check that depends on the caller or on what the call names happens inside the handler: a
    // path, a process, an address, an option, a terminal's session. The table does not make it.
    Handler,
};

// One line of the table: the number and what is decided for it.
struct Declaration
{
    User::SyscallNumber number;
    Decision decision;
    uint64_t right;
};

// What is wrong with a list of declarations against a table of `size` numbers.
struct DeclarationCheck
{
    bool complete;
    bool unique;
    bool in_range;
};

// The table's own declarations, and the check its static_assert makes, for the tests to run on
// altered copies.
const Declaration* Declarations(uint64_t* count);
DeclarationCheck CheckDeclarations(const Declaration* items, uint64_t count, uint64_t size);

Decision DecisionOf(uint64_t number);
// The right a Gated call needs; 0 for the others.
uint64_t RightOf(uint64_t number);
// False for a Gated call without its right, and for a number past the table.
bool MayCall(const Credentials& credentials, uint64_t number);
// The same by the rights a caller's credentials gave at entry, for the dispatcher.
bool MayCallWith(uint64_t rights, uint64_t number);

// What a call does with an address on an IP socket.
enum class AddressUse : uint8_t
{
    Connect,
    SendTo,
    Bind,
    Listen,
};

// 5.1, 5.9: Connect and SendTo need NetClient; Bind to a chosen port and Listen need NetServer;
// Bind to port 0 needs either. No rule on the port number: the right decides who serves (I12).
bool MayUseAddress(uint64_t rights, AddressUse use, uint16_t port);

} // namespace FeatherOS::Security

#endif
