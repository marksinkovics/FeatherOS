#ifndef FEATHEROS_USER_INIT_CONTROL_H
#define FEATHEROS_USER_INIT_CONTROL_H

#include "init_config.h"

#include <stdint.h>

// `init`'s control socket (docs/design/M44.md 1.6, D28, I18). Pure: no descriptor, no clock, no
// file; init.cpp supplies them through Transport and Host. One request per connection, in the
// window protocol's 8-byte header: opcode, the whole frame's size and an object (0 here).
namespace FeatherOS::User::Init
{

// The abstract name; reserved for uid 0 by the kernel (D11).
constexpr char ControlName[] = "feather-init";

constexpr uint16_t OpList = 1;
constexpr uint16_t OpStart = 2;
constexpr uint16_t OpStop = 3;
constexpr uint16_t OpRestart = 4;
constexpr uint16_t OpEnable = 5;
constexpr uint16_t OpDisable = 6;

constexpr uint64_t HeaderSize = 8;
constexpr uint64_t NameSize = 32;
constexpr uint64_t RequestSize = HeaderSize + NameSize;
// The live services and the ones /etc/init.disabled removed at boot.
constexpr uint32_t MaximumEntries = 2 * MaximumServices;
constexpr uint64_t EntrySize = 48;
constexpr uint64_t ReplyCapacity = HeaderSize + MaximumEntries * EntrySize;

// A change's answer is the request's header with the status in the object; a list's object is the
// number of entries that follow.
enum class Status : uint32_t
{
    Done = 0,
    Unknown = 1,
    Core = 2,
    NotPermitted = 3,
    Already = 4,
    // Nothing started, or /etc/init.disabled could not be rewritten (and is as it was).
    Failed = 5,
};

enum class State : uint8_t
{
    Running = 1,
    Stopped = 2,
    Finished = 3,
    Failed = 4,
    Disabled = 5,
};

constexpr uint8_t FlagEnabledAtBoot = 1;
constexpr uint8_t FlagCore = 2;

// An entry on the wire: name[32], state, flags, 6 zero bytes, the process (0 if none).
struct Entry
{
    char name[NameSize + 1] = {};
    State state = State::Stopped;
    uint8_t flags = 0;
    uint64_t process = 0;
};

constexpr uint64_t StopGraceMilliseconds = 2000;
constexpr uint64_t RequestWaitMilliseconds = 2000;
constexpr uint32_t AcceptsPerRound = 4;
constexpr uint32_t MaximumPending = 32;
// How long `service` waits for init, from connecting to the last byte of the answer.
constexpr uint64_t ClientTimeoutSeconds = 5;
constexpr uint64_t ClientTimeoutMilliseconds = ClientTimeoutSeconds * 1000;

// A login or console service, or one that is kept: what the session stands on.
bool IsCore(const Service& service);

State StateOf(const Service& service);

// The live configuration and the built-in services /etc/init.disabled took out of it, so that
// they can be listed and enabled again.
struct Table
{
    Configuration* configuration;
    Service dormant[MaximumServices];
    uint32_t dormant_count;
};

// Keeps a copy of a service that DisableBuiltIns removed. False when it does not fit.
bool KeepDormant(Table* table, const Service& service);

// What init.cpp provides. start runs the service and sets running and process_id.
struct Host
{
    void* context;
    bool (*start)(void* context, Service* service);
    void (*signal)(void* context, uint64_t process, bool force);
    // The text of /etc/init.disabled; true with length 0 when it does not exist.
    bool (*read_disabled)(void* context, char* text, uint64_t capacity, uint64_t* length);
    // The three steps of replacing it: a temporary file, a rename over it, or removing the
    // temporary one after a failure.
    bool (*write_temporary)(void* context, const char* text, uint64_t length);
    bool (*replace)(void* context);
    void (*discard)(void* context);
};

enum class Edit : uint8_t
{
    Done,
    // The result would not fit.
    NoRoom,
};

// Adds or removes the line `name`, keeping every other line as it is.
Edit EditDisabled(const char* text, uint64_t length, const char* name, bool add, char* result,
                  uint64_t capacity, uint64_t* result_length);

// A change or a list as a request is answered; frames are checked by the caller.
Status Apply(Table* table, uint16_t opcode, const char* name, bool root, uint64_t now,
             const Host& host);

// What a service's exit means for init's loop.
enum class Exit : uint8_t
{
    // As Restart in init_config.h.
    Now,
    Later,
    Never,
    // Asked to stop, or a one-shot that ended: nothing to start and nothing to report.
    Stopped,
};

Exit AfterExitOrStop(Service* service, uint64_t now);

// Once a round: SIGKILL for a service that outlived its grace.
void SweepStops(Table* table, uint64_t now, const Host& host);

uint64_t BuildList(const Table& table, uint8_t* reply, uint64_t capacity);
uint64_t BuildRequest(uint16_t opcode, const char* name, uint8_t* request);
// The size a reply says it has once its header is in, or 0 if it is short of a header or its size
// is not one a reply has.
uint64_t ReplyTotal(const uint8_t* reply, uint64_t length);
uint32_t ReplyObject(const uint8_t* reply);
bool DecodeEntry(const uint8_t* reply, uint64_t length, uint32_t index, Entry* entry);

// What a round of the control socket needs from the descriptors. A call never waits: accept gives
// -1 for no connection, read -1 for no data yet, 0 for a closed peer, -2 for an error.
struct Transport
{
    void* context;
    int (*accept)(void* context, bool* root);
    int64_t (*read)(void* context, int connection, uint8_t* buffer, uint64_t capacity);
    void (*write)(void* context, int connection, const uint8_t* reply, uint64_t length);
    void (*close)(void* context, int connection);
};

struct Connection
{
    int handle;
    bool root;
    uint64_t deadline;
    uint64_t used;
    uint8_t buffer[RequestSize + 1];
};

struct Control
{
    Connection pending[MaximumPending];
    uint32_t count;
};

// Accepts at most AcceptsPerRound connections (as long as MaximumPending are not open), reads each
// open connection once, answers the complete requests and closes them, and closes the ones that
// are wrong, closed or older than RequestWaitMilliseconds.
void Pump(Control* control, Table* table, const Host& host, const Transport& transport,
          uint64_t now);

// What `service` needs to read an answer within a deadline. read never waits: bytes, 0 for a closed
// peer, -1 for no data yet, -2 for an error. wait returns once the descriptor may be readable or
// after at most `milliseconds`, whichever comes first (and may return early).
struct ClientIo
{
    void* context;
    int64_t (*read)(void* context, uint8_t* buffer, uint64_t capacity);
    void (*wait)(void* context, uint64_t milliseconds);
    uint64_t (*now)(void* context);
};

enum class Receive : uint8_t
{
    Answered,
    // The deadline passed with the answer missing or short.
    TimedOut,
    // The peer closed or failed before the answer was whole.
    Closed,
    // A header that no reply has.
    Malformed,
};

// Reads one reply into `reply` (ReplyCapacity bytes), giving up `timeout` milliseconds after the
// call began, however many bytes of it have come.
Receive ReceiveReply(const ClientIo& io, uint8_t* reply, uint64_t* reply_size, uint64_t timeout);

} // namespace FeatherOS::User::Init

#endif
