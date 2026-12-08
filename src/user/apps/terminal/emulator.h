#ifndef FEATHEROS_APPS_TERMINAL_EMULATOR_H
#define FEATHEROS_APPS_TERMINAL_EMULATOR_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "user/vt/scrollback.h"
#include "user/vt/screen.h"

namespace FeatherOS::Apps::Terminal
{

// One window's screen with the storage it needs, its scrollback and what the screen says to its
// host: the replies to send back and the title.
class Emulator final : private Vt::Host
{
public:
    static constexpr uint32_t MaximumRows = 100;
    static constexpr uint32_t MaximumColumns = 320;

    // The size is cut to 1 x 1 up to the maximum.
    Emulator(uint32_t rows, uint32_t columns);
    Emulator(const Emulator&) = delete;
    Emulator& operator=(const Emulator&) = delete;

    void Resize(uint32_t rows, uint32_t columns);
    void Feed(const char* bytes, size_t length);

    Vt::Screen& Screen();
    const Vt::Screen& Screen() const;
    Vt::Scrollback& History();
    const Vt::Scrollback& History() const;
    uint32_t Rows() const;
    uint32_t Columns() const;
    const std::string& Title() const;
    // The replies since the last call, each at most 16 bytes, in order.
    std::string TakeReplies();

private:
    std::vector<Vt::Cell> m_main;
    std::vector<Vt::Cell> m_alternate;
    Vt::Screen m_screen;
    Vt::Scrollback m_history;
    std::string m_title;
    std::string m_replies;
    uint32_t m_rows = 0;
    uint32_t m_columns = 0;

    void ScrolledOut(const Vt::Cell* row, uint32_t columns) override;
    void Reply(const char* bytes, uint32_t length) override;
    void TitleChanged(const char* utf8, uint32_t length) override;
};

} // namespace FeatherOS::Apps::Terminal

#endif
