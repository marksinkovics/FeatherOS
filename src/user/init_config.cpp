#include "init_config.h"

#include "security_names.h"

#include <stdint.h>

namespace FeatherOS::User::Init
{

const char RecoveryConfig[] = "env PATH=/system:/bin:/sbin\n"
                              "console /dev/tty1 /system/shell\n";

const char FallbackConfig[] = "login /dev/tty1 restart=keep /system/login\n";
namespace
{

uint64_t SkipBlanks(const char* line, uint64_t start, uint64_t length)
{
    while (start < length && (line[start] == ' ' || line[start] == '\t'))
    {
        ++start;
    }
    return start;
}

uint64_t Length(const char* text)
{
    uint64_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

bool Equal(const char* left, const char* right)
{
    uint64_t index = 0;
    while (left[index] != '\0' && left[index] == right[index])
    {
        ++index;
    }
    return left[index] == right[index];
}

bool NextLine(const char* text, uint64_t length, uint64_t* start, uint64_t* end)
{
    if (*start >= length)
    {
        return false;
    }
    *end = *start;
    while (*end < length && text[*end] != '\n')
    {
        ++*end;
    }
    return true;
}

bool HoldsOwnTerminal(const Service& service)
{
    return service.policy == Policy::Console || service.policy == Policy::Login;
}

bool SameService(const Service& left, const Service& right)
{
    if (HoldsOwnTerminal(left) != HoldsOwnTerminal(right))
    {
        return false;
    }
    if (HoldsOwnTerminal(left))
    {
        return Equal(left.terminal, right.terminal);
    }
    char left_name[MaximumConsoleLineLength];
    char right_name[MaximumConsoleLineLength];
    ProgramName(left, left_name, sizeof(left_name));
    ProgramName(right, right_name, sizeof(right_name));
    return Equal(left_name, right_name);
}

bool HoldsTerminal(const Configuration& config, const char* terminal, bool built_in)
{
    for (uint32_t index = 0; index < config.service_count; ++index)
    {
        const Service& held = config.services[index];
        if (HoldsOwnTerminal(held) && held.built_in == built_in && Equal(held.terminal, terminal))
        {
            return true;
        }
    }
    return false;
}

void RemoveService(Configuration* config, uint32_t index)
{
    for (; index + 1 < config->service_count; ++index)
    {
        config->services[index] = config->services[index + 1];
    }
    --config->service_count;
}

bool Disables(const Service& service, const char* name)
{
    if (name[0] == '/')
    {
        return HoldsOwnTerminal(service) && Equal(service.terminal, name);
    }
    char program[MaximumConsoleLineLength];
    ProgramName(service, program, sizeof(program));
    return Equal(program, name);
}

bool ParseOption(const char* key, uint64_t key_length, const char* value, uint64_t value_length,
                 Service* service)
{
    if (value_length == 0)
    {
        return false;
    }
    if (Matches(key, key_length, "user"))
    {
        if (service->user[0] != '\0' || !Auth::ValidName(value, value_length))
        {
            return false;
        }
        for (uint64_t index = 0; index < value_length; ++index)
        {
            service->user[index] = value[index];
        }
        service->user[value_length] = '\0';
        return true;
    }
    if (Matches(key, key_length, "rights"))
    {
        if (service->has_rights || !ParseRights(value, value_length, &service->rights))
        {
            return false;
        }
        service->has_rights = true;
        return true;
    }
    if (Matches(key, key_length, "restart"))
    {
        if (service->keep || service->policy == Policy::Once || service->policy == Policy::Later ||
            !Matches(value, value_length, "keep"))
        {
            return false;
        }
        service->keep = true;
        return true;
    }
    if (Matches(key, key_length, "view"))
    {
        ViewText parsed;
        if (service->view[0] != '\0' || !ParseView(value, value_length, &parsed) ||
            parsed.count == 0 || parsed.count > MaximumServiceViewEntries)
        {
            return false;
        }
        for (uint64_t index = 0; index < value_length; ++index)
        {
            service->view[index] = value[index];
        }
        service->view[value_length] = '\0';
        return true;
    }
    return false;
}

// Moves *start past the key=value words before the command; false for one that is not valid.
bool ParseOptions(const char* line, uint64_t length, uint64_t* start, Service* service)
{
    while (*start < length)
    {
        uint64_t end = *start;
        uint64_t separator = 0;
        bool found = false;
        for (; end < length && line[end] != ' ' && line[end] != '\t'; ++end)
        {
            if (line[end] == '=' && !found)
            {
                separator = end;
                found = true;
            }
        }
        if (!found)
        {
            break;
        }
        if (!ParseOption(line + *start, separator - *start, line + separator + 1,
                         end - separator - 1, service))
        {
            return false;
        }
        *start = SkipBlanks(line, end, length);
    }
    return true;
}

} // namespace

bool Matches(const char* text, uint64_t length, const char* word)
{
    uint64_t index = 0;
    for (; index < length && word[index] != '\0'; ++index)
    {
        if (text[index] != word[index])
        {
            return false;
        }
    }
    return index == length && word[index] == '\0';
}

LineKind ParseLine(const char* line, uint64_t length, Service* service)
{
    uint64_t start = 0;
    while (start < length && (line[start] == ' ' || line[start] == '\t' || line[start] == '\r'))
    {
        ++start;
    }
    while (length > start &&
           (line[length - 1] == ' ' || line[length - 1] == '\t' || line[length - 1] == '\r'))
    {
        --length;
    }
    if (start == length || line[start] == '#')
    {
        return LineKind::Empty;
    }
    uint64_t word_end = start;
    while (word_end < length && line[word_end] != ' ' && line[word_end] != '\t')
    {
        ++word_end;
    }
    const char* word = line + start;
    const uint64_t word_length = word_end - start;
    *service = Service{};
    const bool variable = Matches(word, word_length, "env");
    if (variable)
    {
        service->policy = Policy::Once;
    }
    else if (Matches(word, word_length, "once"))
    {
        service->policy = Policy::Once;
    }
    else if (Matches(word, word_length, "later"))
    {
        service->policy = Policy::Later;
    }
    else if (Matches(word, word_length, "respawn"))
    {
        service->policy = Policy::Respawn;
    }
    else if (Matches(word, word_length, "console"))
    {
        service->policy = Policy::Console;
    }
    else if (Matches(word, word_length, "login"))
    {
        service->policy = Policy::Login;
    }
    else
    {
        return LineKind::Invalid;
    }
    uint64_t command_start = SkipBlanks(line, word_end, length);
    if (HoldsOwnTerminal(*service))
    {
        uint64_t terminal_end = command_start;
        while (terminal_end < length && line[terminal_end] != ' ' && line[terminal_end] != '\t')
        {
            ++terminal_end;
        }
        const uint64_t terminal_length = terminal_end - command_start;
        if (terminal_length == 0 || line[command_start] != '/' ||
            terminal_length >= MaximumTerminalPathLength)
        {
            return LineKind::Invalid;
        }
        for (uint64_t index = 0; index < terminal_length; ++index)
        {
            service->terminal[index] = line[command_start + index];
        }
        service->terminal[terminal_length] = '\0';
        command_start = SkipBlanks(line, terminal_end, length);
    }
    if (!variable && !ParseOptions(line, length, &command_start, service))
    {
        return LineKind::Invalid;
    }
    const uint64_t command_length = length - command_start;
    if (command_length == 0 || command_length >= MaximumConsoleLineLength)
    {
        return LineKind::Invalid;
    }
    if (variable)
    {
        // The name must be non-empty and the line a single NAME=value word.
        uint64_t separator = command_start;
        while (separator < length && line[separator] != '=' && line[separator] != ' ' &&
               line[separator] != '\t')
        {
            ++separator;
        }
        if (separator == command_start || separator == length || line[separator] != '=')
        {
            return LineKind::Invalid;
        }
        for (uint64_t index = separator; index < length; ++index)
        {
            if (line[index] == ' ' || line[index] == '\t')
            {
                return LineKind::Invalid;
            }
        }
    }
    for (uint64_t index = 0; index < command_length; ++index)
    {
        service->command[index] = line[command_start + index];
    }
    service->command[command_length] = '\0';
    return variable ? LineKind::Variable : LineKind::Service;
}

bool AppendVariable(char* block, uint64_t capacity, uint64_t* used, uint64_t* count,
                    const char* entry)
{
    uint64_t length = 0;
    while (entry[length] != '\0')
    {
        ++length;
    }
    if (*count == MaximumEnvironmentVariables || *used + length + 2 > capacity)
    {
        return false;
    }
    for (uint64_t index = 0; index <= length; ++index)
    {
        block[*used + index] = entry[index];
    }
    *used += length + 1;
    block[*used] = '\0';
    ++*count;
    return true;
}

bool SetVariable(char* block, uint64_t capacity, uint64_t* used, uint64_t* count, const char* entry)
{
    uint64_t name_length = 0;
    while (entry[name_length] != '\0' && entry[name_length] != '=')
    {
        ++name_length;
    }
    for (uint64_t offset = 0; block[offset] != '\0';)
    {
        const uint64_t size = Length(block + offset) + 1;
        bool same = true;
        for (uint64_t index = 0; same && index <= name_length; ++index)
        {
            same = block[offset + index] == entry[index];
        }
        if (same)
        {
            if (*used - size + Length(entry) + 2 > capacity)
            {
                return false;
            }
            for (uint64_t index = offset; index + size <= *used; ++index)
            {
                block[index] = block[index + size];
            }
            *used -= size;
            block[*used] = '\0';
            --*count;
            break;
        }
        offset += size;
    }
    return AppendVariable(block, capacity, used, count, entry);
}

void ProgramName(const Service& service, char* name, uint64_t capacity)
{
    uint64_t end = 0;
    while (service.command[end] != '\0' && service.command[end] != ' ' &&
           service.command[end] != '\t')
    {
        ++end;
    }
    uint64_t start = end;
    while (start != 0 && service.command[start - 1] != '/')
    {
        --start;
    }
    uint64_t length = end - start;
    if (length >= capacity)
    {
        length = capacity - 1;
    }
    for (uint64_t index = 0; index < length; ++index)
    {
        name[index] = service.command[start + index];
    }
    name[length] = '\0';
}

void ServiceName(const Service& service, char* name, uint64_t capacity)
{
    if (!HoldsOwnTerminal(service))
    {
        ProgramName(service, name, capacity);
        return;
    }
    uint64_t length = 0;
    while (service.terminal[length] != '\0' && length + 1 < capacity)
    {
        name[length] = service.terminal[length];
        ++length;
    }
    name[length] = '\0';
}

void AddBuiltIn(Configuration* config, const char* text, uint64_t length, const Reporter& reporter)
{
    uint64_t line_number = 0;
    uint64_t end = 0;
    for (uint64_t start = 0; NextLine(text, length, &start, &end); start = end + 1)
    {
        ++line_number;
        Service service;
        const LineKind kind = ParseLine(text + start, end - start, &service);
        bool added = kind == LineKind::Empty;
        if (kind == LineKind::Variable)
        {
            added =
                SetVariable(config->environment, sizeof(config->environment),
                            &config->environment_used, &config->environment_count, service.command);
        }
        else if (kind == LineKind::Service && config->service_count != MaximumServices &&
                 !(HoldsOwnTerminal(service) && HoldsTerminal(*config, service.terminal, true)))
        {
            service.built_in = true;
            config->services[config->service_count++] = service;
            added = true;
        }
        if (!added && reporter.ignored_line != nullptr)
        {
            reporter.ignored_line(reporter.context, line_number);
        }
    }
}

uint32_t DisableBuiltIns(Configuration* config, const char* text, uint64_t length,
                         const Reporter& reporter)
{
    uint32_t removed = 0;
    uint64_t end = 0;
    for (uint64_t start = 0; NextLine(text, length, &start, &end); start = end + 1)
    {
        uint64_t first = start;
        uint64_t last = end;
        while (first < last && (text[first] == ' ' || text[first] == '\t'))
        {
            ++first;
        }
        while (last > first &&
               (text[last - 1] == ' ' || text[last - 1] == '\t' || text[last - 1] == '\r'))
        {
            --last;
        }
        if (first == last || text[first] == '#' || last - first >= MaximumConsoleLineLength)
        {
            continue;
        }
        char name[MaximumConsoleLineLength];
        for (uint64_t index = first; index < last; ++index)
        {
            name[index - first] = text[index];
        }
        name[last - first] = '\0';
        for (uint32_t index = 0; index < config->service_count;)
        {
            if (config->services[index].built_in && Disables(config->services[index], name))
            {
                if (reporter.disabled != nullptr)
                {
                    reporter.disabled(reporter.context, config->services[index]);
                }
                RemoveService(config, index);
                ++removed;
            }
            else
            {
                ++index;
            }
        }
    }
    return removed;
}

bool HoldsConsole(const Configuration& config)
{
    for (uint32_t index = 0; index < config.service_count; ++index)
    {
        if (HoldsOwnTerminal(config.services[index]))
        {
            return true;
        }
    }
    return false;
}

bool EnsureConsole(Configuration* config, const Reporter& reporter)
{
    if (HoldsConsole(*config))
    {
        return false;
    }
    const uint32_t before = config->service_count;
    AddBuiltIn(config, FallbackConfig, sizeof(FallbackConfig) - 1, reporter);
    return config->service_count != before;
}

FileResult AddServiceFile(Configuration* config, const char* text, uint64_t length,
                          const Reporter& reporter)
{
    Configuration file{};
    FileResult result = FileResult::Merged;
    uint64_t line_number = 0;
    uint64_t end = 0;
    for (uint64_t start = 0; NextLine(text, length, &start, &end); start = end + 1)
    {
        ++line_number;
        Service service;
        const LineKind kind = ParseLine(text + start, end - start, &service);
        bool accepted = kind == LineKind::Empty;
        if (kind == LineKind::Variable)
        {
            accepted =
                SetVariable(file.environment, sizeof(file.environment), &file.environment_used,
                            &file.environment_count, service.command);
        }
        else if (kind == LineKind::Service && file.service_count != MaximumServices &&
                 !(HoldsOwnTerminal(service) && HoldsTerminal(file, service.terminal, false)))
        {
            file.services[file.service_count++] = service;
            accepted = true;
        }
        if (!accepted)
        {
            result = FileResult::Invalid;
            if (reporter.ignored_line != nullptr)
            {
                reporter.ignored_line(reporter.context, line_number);
            }
        }
    }
    if (result != FileResult::Merged)
    {
        return result;
    }

    char environment[MaximumEnvironmentSize];
    for (uint64_t index = 0; index < sizeof(environment); ++index)
    {
        environment[index] = config->environment[index];
    }
    uint64_t used = config->environment_used;
    uint64_t count = config->environment_count;
    for (uint64_t offset = 0; file.environment[offset] != '\0';
         offset += Length(file.environment + offset) + 1)
    {
        if (!SetVariable(environment, sizeof(environment), &used, &count,
                         file.environment + offset))
        {
            return FileResult::NoRoom;
        }
    }

    uint32_t replaced = 0;
    for (uint32_t index = 0; index < config->service_count; ++index)
    {
        bool replaces = false;
        for (uint32_t other = 0; other < file.service_count; ++other)
        {
            replaces = replaces || SameService(config->services[index], file.services[other]);
        }
        replaced += config->services[index].built_in && replaces ? 1 : 0;
    }
    for (uint32_t index = 0; index < file.service_count; ++index)
    {
        if (HoldsOwnTerminal(file.services[index]) &&
            HoldsTerminal(*config, file.services[index].terminal, false))
        {
            return FileResult::TerminalTaken;
        }
    }
    if (config->service_count - replaced + file.service_count > MaximumServices)
    {
        return FileResult::NoRoom;
    }

    for (uint32_t index = 0; index < config->service_count;)
    {
        bool replaces = false;
        for (uint32_t other = 0; other < file.service_count; ++other)
        {
            replaces = replaces || SameService(config->services[index], file.services[other]);
        }
        if (config->services[index].built_in && replaces)
        {
            RemoveService(config, index);
        }
        else
        {
            ++index;
        }
    }
    for (uint32_t index = 0; index < file.service_count; ++index)
    {
        config->services[config->service_count++] = file.services[index];
    }
    for (uint64_t index = 0; index <= used; ++index)
    {
        config->environment[index] = environment[index];
    }
    config->environment_used = used;
    config->environment_count = count;
    return FileResult::Merged;
}

Placement PlacementOf(const Service& service)
{
    const bool has_user = service.user[0] != '\0';
    switch (service.policy)
    {
    case Policy::Console:
        return {Grouping::Session, Stdio::Terminal, has_user};
    case Policy::Login:
        return {Grouping::OwnGroup, Stdio::Terminal, true};
    case Policy::Respawn:
        if (has_user)
        {
            return {Grouping::Session, Stdio::NullAndConsole, true};
        }
        return {Grouping::BackgroundGroup, Stdio::Inherit, false};
    case Policy::Once:
    case Policy::Later:
        break;
    }
    return {Grouping::Inherit, Stdio::Inherit, has_user};
}

bool AllowRestart(Service* service, uint64_t now)
{
    if (service->restarts == 0 || now - service->window_start >= RestartWindowMilliseconds)
    {
        service->window_start = now;
        service->restarts = 0;
    }
    return ++service->restarts <= MaximumRestarts;
}

Restart AfterExit(Service* service, uint64_t now)
{
    if (service->keep && service->throttled)
    {
        if (now - service->window_start < RestartWindowMilliseconds)
        {
            service->restart_at = service->window_start + RestartWindowMilliseconds;
            return Restart::Later;
        }
        service->throttled = false;
        service->restarts = 0;
    }
    if (AllowRestart(service, now))
    {
        return Restart::Now;
    }
    if (!service->keep)
    {
        return Restart::Never;
    }
    DelayRestart(service, now);
    return Restart::Later;
}

void DelayRestart(Service* service, uint64_t now)
{
    service->restart_at = now + RestartWindowMilliseconds;
}

bool TakeDueRestart(Service* service, uint64_t now)
{
    if (service->restart_at == 0 || now < service->restart_at)
    {
        return false;
    }
    service->restart_at = 0;
    service->window_start = now;
    service->throttled = true;
    return true;
}

} // namespace FeatherOS::User::Init
