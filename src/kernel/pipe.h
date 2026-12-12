#ifndef FEATHEROS_PIPE_H
#define FEATHEROS_PIPE_H

#include "kernel/accounts.h"

#include <stdint.h>

// A one-way channel between descriptors: bytes written to the write end are read, in order, from
// the read end. Functions return the value a syscall hands back. Buffers are kernel memory.
namespace FeatherOS::Pipes
{

struct Pipe;

constexpr uint64_t Capacity = 4096;
// Writes up to this size never interleave with other writers' bytes, as POSIX's PIPE_BUF.
constexpr uint64_t AtomicSize = 512;

// True once the caller should stop waiting, such as after Ctrl+C.
using InterruptCheck = bool (*)();

// Starts with one reader and one writer; nullptr without memory, or when payer cannot be charged
// the pipe's bytes, which go back to it when the pipe is freed.
Pipe* Create(const Accounts::Payer& payer = {});
// The pipe is freed once both ends are closed.
void CloseEnd(Pipe* pipe, bool write_end);
// Makes a call that would wait on that end fail with SyscallErrorBadDescriptor, and wakes the ones
// that do. Closes nothing: the other end sees nothing until CloseEnd.
void Revoke(Pipe* pipe, bool write_end);
// Lets calls wait on that end again, for a pipe whose end is shared by several open files.
void ClearRevoked(Pipe* pipe, bool write_end);
// One more writer, whose write end CloseEnd closes; readers wait for data again.
void AddWriter(Pipe* pipe);
// Waits until there is data, then returns what is there, up to length. Returns 0 once the
// buffer is empty and no writer is left, SyscallErrorInterrupted when interrupted says so and
// SyscallErrorBadDescriptor once the read end is revoked. Non-blocking, it fails with
// SyscallErrorWouldBlock instead of waiting.
uint64_t Read(Pipe* pipe, void* buffer, uint64_t length, InterruptCheck interrupted,
              bool nonblocking = false);
// Waits until all of buffer fits, writing at most AtomicSize bytes in one piece. Fails with
// SyscallErrorBrokenPipe when no reader is left. Non-blocking, it writes the pieces that fit and
// fails with SyscallErrorWouldBlock when not even the first does. A revoked write end ends a wait
// with the bytes written so far, or SyscallErrorBadDescriptor.
uint64_t Write(Pipe* pipe, const void* buffer, uint64_t length, InterruptCheck interrupted,
               bool nonblocking = false);
uint64_t Buffered(Pipe* pipe);
// User::Poll* events for one end: data or end of file to read, space to write, or no reader.
int16_t PollEvents(Pipe* pipe, bool write_end);

} // namespace FeatherOS::Pipes

#endif
