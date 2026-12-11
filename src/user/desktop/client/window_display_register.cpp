#include "user/desktop/client/socket_peer.h"
#include "user/desktop/client/window_display.h"

#include <memory>
#include <utility>

#ifndef FEATHEROS_DISPLAY_NAME
#error "FEATHEROS_DISPLAY_NAME names the program for its window"
#endif

namespace FeatherOS::Desktop
{

namespace
{

constexpr int ConnectTimeoutMs = 300;

Graphics::DisplayBackend* MakeBackend()
{
    auto peer = std::make_unique<SocketPeer>();
    if (!peer->Connect(nullptr, ConnectTimeoutMs))
    {
        return nullptr;
    }
    return new WindowDisplayBackend(std::move(peer), FEATHEROS_DISPLAY_NAME);
}

// Only a program that links this file has a factory, so every other Display stays on the
// framebuffer (D40).
[[maybe_unused]] const bool Registered = (Graphics::SetWindowBackendFactory(MakeBackend), true);

} // namespace

} // namespace FeatherOS::Desktop
