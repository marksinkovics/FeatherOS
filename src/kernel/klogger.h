#ifndef KLOGGER_H
#define KLOGGER_H

#include <stdint.h>

namespace FeatherOS
{

class Term;

class KLogger
{
public:
    void Init(uint64_t hhdm_offset);
    void AttachTerminal(Term* term);
    void Debug(const char* message);
    void Info(const char* message);
    void Warning(const char* message);
    void Error(const char* message);

private:
    void Write(const char* level, const char* message);

    Term* m_term = nullptr;
};

// Logs to the boot console's screen from any file, so a hung boot names its last step.
void BootStep(const char* message);

} // namespace FeatherOS

#endif