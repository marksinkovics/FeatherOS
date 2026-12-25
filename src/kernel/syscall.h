#ifndef FEATHEROS_SYSCALL_H
#define FEATHEROS_SYSCALL_H

#include "user/syscall_abi.h"

#include <stdint.h>

namespace FeatherOS::Syscall
{

using Number = User::SyscallNumber;

enum class Action : uint8_t
{
    Return,
    // Exit ends the process; ExitThread only the calling thread.
    Exit,
    ExitThread,
    // The architecture code puts back the registers a signal handler's frame saved.
    SignalReturn,
    Invalid,
};

struct Result
{
    Action action;
    uint64_t value;
};

struct Request
{
    uint64_t number;
    uint64_t arguments[3];
};

// Returns 0 once the character is written, else the error the caller receives.
using WriteCharacter = uint64_t (*)(void* context, char character);

// Services behind each syscall. A null handler makes that syscall invalid for the caller.
// Every handler returns the value the user program receives.
struct Handlers
{
    WriteCharacter write_character = nullptr;
    // The rights the caller's credentials give, from one snapshot taken for this call. Gated
    // syscalls (kernel/security/rights.h) are refused with SyscallErrorNotPermitted before their
    // handler runs unless these include the entry's right; without this function every one is,
    // also when it has no handler. The snapshot is dropped before the handler runs, so a handler
    // that consults the credentials itself takes one snapshot for its whole decision (I4).
    uint64_t (*rights)(void* context) = nullptr;
    uint64_t (*read_line)(void* context, uint64_t buffer, uint64_t capacity,
                          uint64_t prompt) = nullptr;
    uint64_t (*spawn)(void* context, uint64_t command_line, uint64_t flags,
                      uint64_t environment) = nullptr;
    uint64_t (*wait)(void* context, uint64_t process_id, uint64_t status_pointer,
                     uint64_t flags) = nullptr;
    uint64_t (*read_clock)(void* context) = nullptr;
    uint64_t (*extend_heap)(void* context, uint64_t increment) = nullptr;
    uint64_t (*sleep)(void* context, uint64_t milliseconds) = nullptr;
    uint64_t (*read_uptime)(void* context) = nullptr;
    uint64_t (*get_random)(void* context, uint64_t buffer, uint64_t length,
                           uint64_t flags) = nullptr;
    uint64_t (*current_cpu)(void* context) = nullptr;
    uint64_t (*open)(void* context, uint64_t path, uint64_t flags, uint64_t mode) = nullptr;
    uint64_t (*read)(void* context, uint64_t descriptor, uint64_t buffer,
                     uint64_t length) = nullptr;
    uint64_t (*write)(void* context, uint64_t descriptor, uint64_t buffer,
                      uint64_t length) = nullptr;
    uint64_t (*close)(void* context, uint64_t descriptor) = nullptr;
    uint64_t (*seek)(void* context, uint64_t descriptor, uint64_t offset,
                     uint64_t whence) = nullptr;
    uint64_t (*remove)(void* context, uint64_t path) = nullptr;
    uint64_t (*read_directory)(void* context, uint64_t path, uint64_t index,
                               uint64_t entry) = nullptr;
    uint64_t (*read_directory_entries)(void* context, uint64_t path, uint64_t read) = nullptr;
    uint64_t (*make_directory)(void* context, uint64_t path, uint64_t mode) = nullptr;
    uint64_t (*remove_directory)(void* context, uint64_t path) = nullptr;
    uint64_t (*change_directory)(void* context, uint64_t path) = nullptr;
    uint64_t (*current_directory)(void* context, uint64_t buffer, uint64_t capacity) = nullptr;
    uint64_t (*shutdown)(void* context, uint64_t action) = nullptr;
    uint64_t (*stat)(void* context, uint64_t path, uint64_t status) = nullptr;
    uint64_t (*stat_descriptor)(void* context, uint64_t descriptor, uint64_t status) = nullptr;
    uint64_t (*process_id)(void* context) = nullptr;
    uint64_t (*parent_process_id)(void* context) = nullptr;
    uint64_t (*duplicate)(void* context, uint64_t descriptor, uint64_t target,
                          uint64_t flags) = nullptr;
    uint64_t (*descriptor_flags)(void* context, uint64_t descriptor, uint64_t set,
                                 uint64_t flags) = nullptr;
    uint64_t (*pipe)(void* context, uint64_t descriptors, uint64_t flags) = nullptr;
    uint64_t (*process_group)(void* context, uint64_t process_id) = nullptr;
    uint64_t (*foreground_group)(void* context, uint64_t descriptor, uint64_t set,
                                 uint64_t group) = nullptr;
    uint64_t (*kill)(void* context, uint64_t target, uint64_t signal) = nullptr;
    uint64_t (*signal_action)(void* context, uint64_t signal, uint64_t new_action,
                              uint64_t old_action) = nullptr;
    uint64_t (*signal_mask)(void* context, uint64_t how, uint64_t set) = nullptr;
    uint64_t (*pause)(void* context) = nullptr;
    uint64_t (*terminal_size)(void* context, uint64_t descriptor) = nullptr;
    uint64_t (*terminal_mode)(void* context, uint64_t descriptor, uint64_t new_settings,
                              uint64_t old_settings) = nullptr;
    uint64_t (*thread_create)(void* context, uint64_t entry, uint64_t first,
                              uint64_t second) = nullptr;
    uint64_t (*thread_join)(void* context, uint64_t thread, uint64_t value) = nullptr;
    uint64_t (*thread_id)(void* context) = nullptr;
    uint64_t (*futex_wait)(void* context, uint64_t address, uint64_t expected,
                           uint64_t milliseconds) = nullptr;
    uint64_t (*futex_wake)(void* context, uint64_t address, uint64_t count) = nullptr;
    uint64_t (*thread_detach)(void* context, uint64_t thread) = nullptr;
    uint64_t (*rename)(void* context, uint64_t from, uint64_t to, uint64_t flags) = nullptr;
    uint64_t (*socket)(void* context, uint64_t family, uint64_t type, uint64_t protocol) = nullptr;
    uint64_t (*bind)(void* context, uint64_t descriptor, uint64_t address) = nullptr;
    uint64_t (*send_to)(void* context, uint64_t descriptor, uint64_t message,
                        uint64_t flags) = nullptr;
    uint64_t (*receive_from)(void* context, uint64_t descriptor, uint64_t message,
                             uint64_t flags) = nullptr;
    uint64_t (*set_socket_option)(void* context, uint64_t descriptor, uint64_t option,
                                  uint64_t value) = nullptr;
    uint64_t (*network_settings)(void* context, uint64_t new_settings, uint64_t old_settings,
                                 uint64_t changes) = nullptr;
    uint64_t (*connect)(void* context, uint64_t descriptor, uint64_t address) = nullptr;
    uint64_t (*listen)(void* context, uint64_t descriptor, uint64_t backlog) = nullptr;
    uint64_t (*accept)(void* context, uint64_t descriptor, uint64_t address,
                       uint64_t flags) = nullptr;
    uint64_t (*shutdown_socket)(void* context, uint64_t descriptor, uint64_t how) = nullptr;
    uint64_t (*socket_name)(void* context, uint64_t descriptor, uint64_t address,
                            uint64_t peer) = nullptr;
    uint64_t (*poll)(void* context, uint64_t descriptors, uint64_t count,
                     uint64_t milliseconds) = nullptr;
    uint64_t (*set_clock)(void* context, uint64_t nanoseconds) = nullptr;
    uint64_t (*file_status_flags)(void* context, uint64_t descriptor, uint64_t set,
                                  uint64_t flags) = nullptr;
    uint64_t (*get_socket_option)(void* context, uint64_t descriptor, uint64_t option,
                                  uint64_t value) = nullptr;
    uint64_t (*create_session)(void* context) = nullptr;
    uint64_t (*session_id)(void* context, uint64_t process_id) = nullptr;
    uint64_t (*terminal_control)(void* context, uint64_t descriptor, uint64_t request,
                                 uint64_t argument) = nullptr;
    uint64_t (*mount)(void* context, uint64_t source, uint64_t target, uint64_t type) = nullptr;
    uint64_t (*unmount)(void* context, uint64_t target) = nullptr;
    uint64_t (*link_stat)(void* context, uint64_t path, uint64_t status) = nullptr;
    uint64_t (*read_link)(void* context, uint64_t path, uint64_t buffer,
                          uint64_t capacity) = nullptr;
    uint64_t (*symbolic_link)(void* context, uint64_t target, uint64_t path) = nullptr;
    uint64_t (*link)(void* context, uint64_t from, uint64_t to) = nullptr;
    uint64_t (*resolve_path)(void* context, uint64_t path, uint64_t buffer,
                             uint64_t capacity) = nullptr;
    uint64_t (*sync)(void* context) = nullptr;
    uint64_t (*resource_limit)(void* context, uint64_t resource, uint64_t requested,
                               uint64_t previous) = nullptr;
    uint64_t (*device_control)(void* context, uint64_t descriptor, uint64_t request,
                               uint64_t argument) = nullptr;
    uint64_t (*eject)(void* context, uint64_t disk) = nullptr;
    uint64_t (*read_monotonic)(void* context) = nullptr;
    uint64_t (*memory_map)(void* context, uint64_t request) = nullptr;
    uint64_t (*memory_unmap)(void* context, uint64_t address, uint64_t length) = nullptr;
    uint64_t (*memory_object_create)(void* context, uint64_t flags) = nullptr;
    uint64_t (*truncate)(void* context, uint64_t descriptor, uint64_t length) = nullptr;
    uint64_t (*socket_pair)(void* context, uint64_t family, uint64_t type,
                            uint64_t descriptors) = nullptr;
    uint64_t (*send_message)(void* context, uint64_t descriptor, uint64_t header,
                             uint64_t flags) = nullptr;
    uint64_t (*receive_message)(void* context, uint64_t descriptor, uint64_t header,
                                uint64_t flags) = nullptr;
    uint64_t (*credentials)(void* context, uint64_t buffer) = nullptr;
    uint64_t (*restrict_rights)(void* context, uint64_t rights) = nullptr;
    uint64_t (*set_user_ids)(void* context, uint64_t real, uint64_t effective,
                             uint64_t saved) = nullptr;
    uint64_t (*set_group_ids)(void* context, uint64_t real, uint64_t effective,
                              uint64_t saved) = nullptr;
    uint64_t (*spawn_with)(void* context, uint64_t command_line, uint64_t request,
                           uint64_t environment) = nullptr;
    uint64_t (*change_mode)(void* context, uint64_t path, uint64_t mode, uint64_t flags) = nullptr;
    uint64_t (*change_owner)(void* context, uint64_t path, uint64_t ids, uint64_t flags) = nullptr;
    uint64_t (*file_change_mode)(void* context, uint64_t descriptor, uint64_t mode) = nullptr;
    uint64_t (*file_change_owner)(void* context, uint64_t descriptor, uint64_t ids) = nullptr;
    uint64_t (*set_file_times)(void* context, uint64_t path, uint64_t times,
                               uint64_t flags) = nullptr;
    uint64_t (*file_set_file_times)(void* context, uint64_t descriptor, uint64_t times) = nullptr;
    uint64_t (*set_file_mask)(void* context, uint64_t mask) = nullptr;
    uint64_t (*access)(void* context, uint64_t path, uint64_t wanted) = nullptr;
    uint64_t (*trace)(void* context, uint64_t request, uint64_t process_id,
                      uint64_t block) = nullptr;
};

Result Dispatch(const Request& request, const Handlers& handlers, void* context);

} // namespace FeatherOS::Syscall

#endif
