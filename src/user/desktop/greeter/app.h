#ifndef FEATHEROS_USER_DESKTOP_GREETER_APP_H
#define FEATHEROS_USER_DESKTOP_GREETER_APP_H

#include "user/desktop/greeter/model.h"
#include "user/desktop/greeter/view.h"
#include "user/desktop/session/greeter_wire.h"
#include "user/ui/application.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>

namespace FeatherOS::Desktop
{
class Connection;
}

namespace FeatherOS::Desktop::Greeter
{

struct AppOptions
{
    // "YYYY-MM-DD HH:MM" in place of the clock, so that a picture can be reproduced.
    std::string clock;
    // The descriptor of desktop's end of the channel.
    int channel = 4;
};

// The greeter program (M43 1.6): the lock layers of one Show, the channel's frames and the
// password's way from the field into one Attempt. The password lives in the field and, for the
// length of one send, in `m_out`; both are wiped at the submit.
class GreeterApp final
{
public:
    GreeterApp(UI::Application& application, Desktop::Connection& connection, AppOptions options);
    ~GreeterApp();
    GreeterApp(const GreeterApp&) = delete;
    GreeterApp& operator=(const GreeterApp&) = delete;

    bool Start();

private:
    void Tick();
    void Receive();
    void Apply(const Session::GreeterMessage& message);
    void Rebuild();
    void CloseLayers();
    void OnSubmit();
    void Flush();
    void SendFrame(const uint8_t* frame, size_t size);
    void OpenDialog(uint32_t kind);
    void CloseDialog();
    void SyncCard(uint64_t now);
    void Replace();
    int64_t WallSeconds() const;
    int32_t Scale() const;
    int32_t OutputWidth() const;
    int32_t OutputHeight() const;
    UI::Window* Open(const LayerPlan& layer, UI::LayerHost** host);

    UI::Application& m_application;
    Desktop::Connection& m_connection;
    AppOptions m_options;
    Model m_model;
    std::unique_ptr<Session::GreeterDecoder> m_decoder;
    bool m_show_applied = false;
    bool m_ended = false;

    UI::Window* m_clock_window = nullptr;
    UI::Window* m_card_window = nullptr;
    UI::Window* m_foot_window = nullptr;
    UI::Window* m_ending_window = nullptr;
    UI::Window* m_dialog_window = nullptr;
    UI::LayerHost* m_card_host = nullptr;
    UI::LayerHost* m_clock_host = nullptr;
    ClockView* m_clock = nullptr;
    CardView* m_card = nullptr;
    int32_t m_clock_height = 0;
    int32_t m_shake = 0;
    std::string m_shown_time;

    uint8_t m_out[Session::MaxFrameSize] = {};
    size_t m_out_size = 0;
    size_t m_out_sent = 0;
};

} // namespace FeatherOS::Desktop::Greeter

#endif
