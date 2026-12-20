#include "init_control.h"

#include <string.h>

namespace FeatherOS::User::Init
{

namespace
{

// init reads /etc/init.disabled up to this size and ignores a larger file.
constexpr uint64_t DisabledCapacity = 2048;

bool Equal(const char* left, const char* right)
{
    return strcmp(left, right) == 0;
}

uint64_t Count(const Table& table)
{
    return table.configuration->service_count + table.dormant_count;
}

const Service& ServiceAt(const Table& table, uint64_t index)
{
    const uint64_t live = table.configuration->service_count;
    return index < live ? table.configuration->services[index] : table.dormant[index - live];
}

Service* Find(Table* table, const char* name, bool* dormant)
{
    for (uint64_t index = 0; index < Count(*table); ++index)
    {
        const uint64_t live = table->configuration->service_count;
        *dormant = index >= live;
        Service* service =
            *dormant ? &table->dormant[index - live] : &table->configuration->services[index];
        char own[NameSize];
        ServiceName(*service, own, sizeof(own));
        if (Equal(own, name))
        {
            return service;
        }
    }
    return nullptr;
}

Service* Promote(Table* table, Service* dormant)
{
    Configuration* configuration = table->configuration;
    if (configuration->service_count >= MaximumServices)
    {
        return nullptr;
    }
    Service* live = &configuration->services[configuration->service_count++];
    *live = *dormant;
    const auto index = static_cast<uint32_t>(dormant - table->dormant);
    for (uint32_t next = index + 1; next < table->dormant_count; ++next)
    {
        table->dormant[next - 1] = table->dormant[next];
    }
    --table->dormant_count;
    return live;
}

Status StartNow(Service* service, uint64_t now, const Host& host)
{
    service->stopped = false;
    service->stopping = false;
    service->restart_after_stop = false;
    service->restart_at = 0;
    service->throttled = false;
    service->restarts = 0;
    service->disabled = false;
    service->window_start = now;
    host.start(host.context, service);
    return service->running ? Status::Done : Status::Failed;
}

void BeginStop(Service* service, uint64_t now, const Host& host, bool restart)
{
    service->stopping = true;
    service->restart_after_stop = restart;
    service->kill_at = now + StopGraceMilliseconds;
    host.signal(host.context, service->process_id, false);
}

bool Blank(char character)
{
    return character == ' ' || character == '\t' || character == '\r';
}

bool LineIs(const char* text, uint64_t start, uint64_t end, const char* name)
{
    while (start < end && Blank(text[start]))
    {
        ++start;
    }
    while (end > start && Blank(text[end - 1]))
    {
        --end;
    }
    const uint64_t length = strlen(name);
    return end - start == length && memcmp(text + start, name, length) == 0;
}

bool Rewrite(const char* name, bool add, const Host& host)
{
    char text[DisabledCapacity];
    char result[DisabledCapacity];
    uint64_t length = 0;
    uint64_t result_length = 0;
    if (!host.read_disabled(host.context, text, sizeof(text) - 1, &length) ||
        EditDisabled(text, length, name, add, result, sizeof(result) - 1, &result_length) !=
            Edit::Done)
    {
        return false;
    }
    if (!host.write_temporary(host.context, result, result_length))
    {
        host.discard(host.context);
        return false;
    }
    if (!host.replace(host.context))
    {
        host.discard(host.context);
        return false;
    }
    return true;
}

void PutHeader(uint8_t* frame, uint16_t opcode, uint64_t size, uint32_t object)
{
    const auto short_size = static_cast<uint16_t>(size);
    memcpy(frame, &opcode, sizeof(opcode));
    memcpy(frame + 2, &short_size, sizeof(short_size));
    memcpy(frame + 4, &object, sizeof(object));
}

uint16_t Opcode(const uint8_t* frame)
{
    uint16_t value = 0;
    memcpy(&value, frame, sizeof(value));
    return value;
}

uint16_t FrameSize(const uint8_t* frame)
{
    uint16_t value = 0;
    memcpy(&value, frame + 2, sizeof(value));
    return value;
}

uint64_t ExpectedRequestSize(uint16_t opcode)
{
    if (opcode == OpList)
    {
        return HeaderSize;
    }
    return opcode >= OpStart && opcode <= OpDisable ? RequestSize : 0;
}

void Answer(Connection* connection, Table* table, const Host& host, const Transport& transport,
            uint64_t now)
{
    const uint16_t opcode = Opcode(connection->buffer);
    uint8_t reply[ReplyCapacity];
    uint64_t size = 0;
    if (opcode == OpList)
    {
        size = BuildList(*table, reply, sizeof(reply));
    }
    else
    {
        char name[NameSize + 1];
        memcpy(name, connection->buffer + HeaderSize, NameSize);
        name[NameSize] = '\0';
        const Status status = Apply(table, opcode, name, connection->root, now, host);
        PutHeader(reply, opcode, HeaderSize, static_cast<uint32_t>(status));
        size = HeaderSize;
    }
    transport.write(transport.context, connection->handle, reply, size);
}

// True when the connection is over.
bool Serve(Connection* connection, Table* table, const Host& host, const Transport& transport,
           uint64_t now)
{
    const int64_t count =
        transport.read(transport.context, connection->handle, connection->buffer + connection->used,
                       sizeof(connection->buffer) - connection->used);
    if (count == 0 || count < -1)
    {
        return true;
    }
    if (count > 0)
    {
        connection->used += static_cast<uint64_t>(count);
    }
    if (connection->used >= HeaderSize)
    {
        const uint64_t expected = ExpectedRequestSize(Opcode(connection->buffer));
        if (expected == 0 || FrameSize(connection->buffer) != expected ||
            connection->used > expected)
        {
            return true;
        }
        if (connection->used == expected)
        {
            Answer(connection, table, host, transport, now);
            return true;
        }
    }
    return now >= connection->deadline;
}

} // namespace

bool IsCore(const Service& service)
{
    return service.policy == Policy::Console || service.policy == Policy::Login || service.keep;
}

State StateOf(const Service& service)
{
    if (service.running)
    {
        return State::Running;
    }
    if (service.boot_disabled)
    {
        return State::Disabled;
    }
    if (service.stopped)
    {
        return State::Stopped;
    }
    if (service.disabled || service.restart_at != 0)
    {
        return State::Failed;
    }
    return service.policy == Policy::Once || service.policy == Policy::Later ? State::Finished
                                                                             : State::Stopped;
}

bool KeepDormant(Table* table, const Service& service)
{
    if (table->dormant_count >= MaximumServices)
    {
        return false;
    }
    Service& kept = table->dormant[table->dormant_count++];
    kept = service;
    kept.boot_disabled = true;
    kept.running = false;
    kept.stopped = true;
    return true;
}

Edit EditDisabled(const char* text, uint64_t length, const char* name, bool add, char* result,
                  uint64_t capacity, uint64_t* result_length)
{
    uint64_t used = 0;
    bool found = false;
    for (uint64_t start = 0; start < length;)
    {
        uint64_t end = start;
        while (end < length && text[end] != '\n')
        {
            ++end;
        }
        const bool matches = LineIs(text, start, end, name);
        found = found || matches;
        if (!(matches && !add))
        {
            const uint64_t content = end - start;
            if (used + content + 1 > capacity)
            {
                return Edit::NoRoom;
            }
            memcpy(result + used, text + start, content);
            used += content;
            result[used++] = '\n';
        }
        start = end + 1;
    }
    if (add && !found)
    {
        const uint64_t line = strlen(name) + 1;
        if (used + line > capacity)
        {
            return Edit::NoRoom;
        }
        memcpy(result + used, name, line - 1);
        result[used + line - 1] = '\n';
        used += line;
    }
    *result_length = used;
    return Edit::Done;
}

Status Apply(Table* table, uint16_t opcode, const char* name, bool root, uint64_t now,
             const Host& host)
{
    if (!root)
    {
        return Status::NotPermitted;
    }
    bool dormant = false;
    Service* service = Find(table, name, &dormant);
    if (service == nullptr)
    {
        return Status::Unknown;
    }
    const bool core = IsCore(*service);
    switch (opcode)
    {
    case OpStart:
        if (service->running)
        {
            return Status::Already;
        }
        if (dormant)
        {
            if (core)
            {
                return Status::Core;
            }
            service = Promote(table, service);
            if (service == nullptr)
            {
                return Status::Failed;
            }
        }
        return StartNow(service, now, host);
    case OpStop:
        if (core)
        {
            return Status::Core;
        }
        if (service->running && !service->stopping)
        {
            BeginStop(service, now, host, false);
            return Status::Done;
        }
        if (!service->running && service->restart_at != 0)
        {
            service->restart_at = 0;
            service->stopped = true;
            return Status::Done;
        }
        return Status::Already;
    case OpRestart:
        if (core)
        {
            return Status::Core;
        }
        if (service->running)
        {
            if (service->stopping)
            {
                service->restart_after_stop = true;
            }
            else
            {
                BeginStop(service, now, host, true);
            }
            return Status::Done;
        }
        if (dormant)
        {
            service = Promote(table, service);
            if (service == nullptr)
            {
                return Status::Failed;
            }
        }
        return StartNow(service, now, host);
    case OpEnable:
    case OpDisable:
    {
        const bool enable = opcode == OpEnable;
        if (core)
        {
            return Status::Core;
        }
        if (!service->built_in)
        {
            return Status::NotPermitted;
        }
        if (service->boot_disabled != enable)
        {
            return Status::Already;
        }
        if (enable && dormant && table->configuration->service_count >= MaximumServices)
        {
            return Status::Failed;
        }
        if (!Rewrite(name, !enable, host))
        {
            return Status::Failed;
        }
        service->boot_disabled = !enable;
        if (enable && dormant)
        {
            Promote(table, service);
        }
        return Status::Done;
    }
    default:
        break;
    }
    return Status::Failed;
}

Exit AfterExitOrStop(Service* service, uint64_t now)
{
    if (service->stopping)
    {
        service->stopping = false;
        service->kill_at = 0;
        if (service->restart_after_stop)
        {
            service->restart_after_stop = false;
            return Exit::Now;
        }
        service->stopped = true;
        return Exit::Stopped;
    }
    if (service->policy == Policy::Once || service->policy == Policy::Later)
    {
        return Exit::Stopped;
    }
    switch (AfterExit(service, now))
    {
    case Restart::Now:
        return Exit::Now;
    case Restart::Later:
        return Exit::Later;
    case Restart::Never:
        break;
    }
    return Exit::Never;
}

void SweepStops(Table* table, uint64_t now, const Host& host)
{
    Configuration* configuration = table->configuration;
    for (uint32_t index = 0; index < configuration->service_count; ++index)
    {
        Service& service = configuration->services[index];
        if (service.running && service.stopping && service.kill_at != 0 && now >= service.kill_at)
        {
            service.kill_at = 0;
            host.signal(host.context, service.process_id, true);
        }
    }
}

uint64_t BuildList(const Table& table, uint8_t* reply, uint64_t capacity)
{
    const uint64_t count = Count(table);
    const uint64_t size = HeaderSize + count * EntrySize;
    if (size > capacity)
    {
        return 0;
    }
    PutHeader(reply, OpList, size, static_cast<uint32_t>(count));
    for (uint64_t index = 0; index < count; ++index)
    {
        const Service& service = ServiceAt(table, index);
        uint8_t* entry = reply + HeaderSize + index * EntrySize;
        memset(entry, 0, EntrySize);
        char name[NameSize];
        ServiceName(service, name, sizeof(name));
        for (uint64_t at = 0; name[at] != '\0'; ++at)
        {
            entry[at] = static_cast<uint8_t>(name[at]);
        }
        entry[32] = static_cast<uint8_t>(StateOf(service));
        entry[33] = static_cast<uint8_t>((service.boot_disabled ? 0 : FlagEnabledAtBoot) |
                                         (IsCore(service) ? FlagCore : 0));
        const uint64_t process = service.running ? service.process_id : 0;
        memcpy(entry + 40, &process, sizeof(process));
    }
    return size;
}

uint64_t BuildRequest(uint16_t opcode, const char* name, uint8_t* request)
{
    const uint64_t size = ExpectedRequestSize(opcode);
    if (size == 0)
    {
        return 0;
    }
    PutHeader(request, opcode, size, 0);
    if (size == RequestSize)
    {
        memset(request + HeaderSize, 0, NameSize);
        const uint64_t length = strlen(name);
        memcpy(request + HeaderSize, name, length < NameSize ? length : NameSize - 1);
    }
    return size;
}

uint64_t ReplyTotal(const uint8_t* reply, uint64_t length)
{
    if (length < HeaderSize)
    {
        return 0;
    }
    const uint64_t size = FrameSize(reply);
    if (size == HeaderSize)
    {
        return size;
    }
    const uint32_t count = ReplyObject(reply);
    return Opcode(reply) == OpList && count <= MaximumEntries &&
                   size == HeaderSize + count * EntrySize
               ? size
               : 0;
}

uint32_t ReplyObject(const uint8_t* reply)
{
    uint32_t value = 0;
    memcpy(&value, reply + 4, sizeof(value));
    return value;
}

bool DecodeEntry(const uint8_t* reply, uint64_t length, uint32_t index, Entry* entry)
{
    if (ReplyTotal(reply, length) == 0 || Opcode(reply) != OpList || index >= ReplyObject(reply) ||
        HeaderSize + (index + 1ULL) * EntrySize > length)
    {
        return false;
    }
    const uint8_t* source = reply + HeaderSize + index * EntrySize;
    memcpy(entry->name, source, NameSize);
    entry->name[NameSize] = '\0';
    entry->state = static_cast<State>(source[32]);
    entry->flags = source[33];
    memcpy(&entry->process, source + 40, sizeof(entry->process));
    return true;
}

Receive ReceiveReply(const ClientIo& io, uint8_t* reply, uint64_t* reply_size, uint64_t timeout)
{
    const uint64_t deadline = io.now(io.context) + timeout;
    uint64_t used = 0;
    uint64_t total = 0;
    while (total == 0 || used < total)
    {
        const int64_t count = io.read(io.context, reply + used, ReplyCapacity - used);
        if (count == 0 || count < -1)
        {
            return Receive::Closed;
        }
        if (count < 0)
        {
            const uint64_t now = io.now(io.context);
            if (now >= deadline)
            {
                return Receive::TimedOut;
            }
            io.wait(io.context, deadline - now);
            continue;
        }
        used += static_cast<uint64_t>(count);
        if (total == 0 && used >= HeaderSize)
        {
            total = ReplyTotal(reply, used);
            if (total == 0)
            {
                return Receive::Malformed;
            }
        }
    }
    *reply_size = used;
    return Receive::Answered;
}

void Pump(Control* control, Table* table, const Host& host, const Transport& transport,
          uint64_t now)
{
    for (uint32_t accepted = 0; accepted < AcceptsPerRound && control->count < MaximumPending;
         ++accepted)
    {
        bool root = false;
        const int handle = transport.accept(transport.context, &root);
        if (handle < 0)
        {
            break;
        }
        Connection& connection = control->pending[control->count++];
        connection.handle = handle;
        connection.root = root;
        connection.deadline = now + RequestWaitMilliseconds;
        connection.used = 0;
    }
    for (uint32_t index = 0; index < control->count;)
    {
        Connection& connection = control->pending[index];
        if (!Serve(&connection, table, host, transport, now))
        {
            ++index;
            continue;
        }
        transport.close(transport.context, connection.handle);
        --control->count;
        if (index != control->count)
        {
            connection = control->pending[control->count];
        }
    }
}

} // namespace FeatherOS::User::Init
