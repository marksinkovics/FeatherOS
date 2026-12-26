#include "klogger.h"

#include "kernel/arch/serial.h"
#include "kernel/framebuffer/term.h"
#include "kernel/log_ring.h"

namespace FeatherOS
{
namespace
{

constinit Term* boot_term = nullptr;

} // namespace

void BootStep(const char* message)
{
    KLogger logger;
    logger.AttachTerminal(boot_term);
    logger.Info(message);
}

void KLogger::Init(uint64_t hhdm_offset)
{
    Serial::Init(hhdm_offset);
}

void KLogger::AttachTerminal(Term* term)
{
    m_term = term;
    boot_term = term;
}

void KLogger::Debug(const char* message)
{
    Write("D", message);
}

void KLogger::Info(const char* message)
{
    Write("I", message);
}

void KLogger::Warning(const char* message)
{
    Write("W", message);
}

void KLogger::Error(const char* message)
{
    Write("E", message);
}

void KLogger::Write(const char* level, const char* message)
{
    if (message == nullptr)
    {
        return;
    }

    char line[257];
    uint32_t length = 0;
    const char* prefix = "KERN/";
    while (*prefix != '\0')
    {
        line[length++] = *prefix++;
    }
    while (*level != '\0')
    {
        line[length++] = *level++;
    }
    line[length++] = ':';
    line[length++] = ' ';

    while (*message != '\0' && length < sizeof(line) - 2)
    {
        line[length++] = *message++;
    }
    if (*message != '\0')
    {
        line[sizeof(line) - 5] = '.';
        line[sizeof(line) - 4] = '.';
        line[sizeof(line) - 3] = '.';
        length = sizeof(line) - 2;
    }
    line[length] = '\0';
    KernelLog::Append(line);
    line[length] = '\n';
    line[length + 1] = '\0';
    Serial::Write(line);
    if (m_term != nullptr)
    {
        line[length] = '\0';
        m_term->PrintLn(line);
    }
}

} // namespace FeatherOS