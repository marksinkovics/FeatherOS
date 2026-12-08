#include "user/auth/terminal_prompt.h"

#include "user/auth/sha256.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

namespace
{

struct termios saved_modes;
volatile sig_atomic_t modes_saved = 0;
volatile sig_atomic_t saved_terminal = 0;

void RestoreOnSignal(int)
{
    if (modes_saved != 0)
    {
        tcsetattr(saved_terminal, TCSANOW, &saved_modes);
    }
    _exit(1);
}

enum class Read
{
    Line,
    TooLong,
    Closed,
};

Read ReadInto(int input, char* buffer, size_t capacity, size_t* length)
{
    *length = 0;
    bool too_long = false;
    for (;;)
    {
        char byte;
        ssize_t count = 0;
        do
        {
            count = read(input, &byte, 1);
        } while (count < 0 && errno == EINTR);
        if (count <= 0)
        {
            return Read::Closed;
        }
        if (byte == '\n')
        {
            break;
        }
        if (*length + 1 < capacity)
        {
            buffer[(*length)++] = byte;
        }
        else
        {
            too_long = true;
        }
    }
    buffer[*length] = '\0';
    return too_long ? Read::TooLong : Read::Line;
}

void Show(int output, const char* text)
{
    // Nothing to do if the terminal takes no prompt: the read that follows tells.
    [[maybe_unused]] const ssize_t written = write(output, text, strlen(text));
}

} // namespace

Prompted PromptLine(const char* prompt, bool echo, char* buffer, size_t capacity, size_t* length)
{
    return PromptLineOn(0, 2, prompt, echo, buffer, capacity, length);
}

Prompted PromptLineOn(int input, int output, const char* prompt, bool echo, char* buffer,
                      size_t capacity, size_t* length)
{
    struct termios found;
    if (tcgetattr(input, &found) != 0)
    {
        return Prompted::Closed;
    }
    struct termios wanted = found;
    wanted.c_lflag |= ICANON | ISIG;
    wanted.c_lflag =
        echo ? (wanted.c_lflag | ECHO) : (wanted.c_lflag & ~static_cast<tcflag_t>(ECHO));
    saved_modes = found;
    saved_terminal = input;
    modes_saved = 1;
    struct sigaction handler = {};
    handler.sa_handler = RestoreOnSignal;
    struct sigaction old_interrupt;
    struct sigaction old_terminate;
    sigaction(SIGINT, &handler, &old_interrupt);
    sigaction(SIGTERM, &handler, &old_terminate);

    Prompted result = Prompted::Closed;
    if (tcsetattr(input, TCSANOW, &wanted) == 0)
    {
        Show(output, prompt);
        const Read got = ReadInto(input, buffer, capacity, length);
        result = got == Read::Line      ? Prompted::Done
                 : got == Read::TooLong ? Prompted::TooLong
                                        : Prompted::Closed;
        if (got == Read::TooLong)
        {
            SecureZero(buffer, capacity);
            *length = 0;
        }
        // What was typed ahead must not reach the next reader, the shell included.
        tcflush(input, TCIFLUSH);
        if (!echo)
        {
            tcsetattr(input, TCSANOW, &found);
            Show(output, "\n");
        }
    }
    modes_saved = 0;
    sigaction(SIGINT, &old_interrupt, nullptr);
    sigaction(SIGTERM, &old_terminate, nullptr);
    return result;
}

bool ReadInputLine(char* buffer, size_t capacity, size_t* length)
{
    if (ReadInto(0, buffer, capacity, length) == Read::Line)
    {
        return true;
    }
    SecureZero(buffer, capacity);
    *length = 0;
    return false;
}

} // namespace FeatherOS::User::Auth
