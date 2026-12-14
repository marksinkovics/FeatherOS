#ifndef FEATHEROS_USER_DESKTOP_SHELL_TOAST_LAYER_H
#define FEATHEROS_USER_DESKTOP_SHELL_TOAST_LAYER_H

#include "user/desktop/shell/notices.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/geometry.h"
#include "user/ui/glyph_ids.h"
#include "user/ui/toast.h"
#include "user/ui/window.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// A notice's glyph: the wire's number less one, the bell for none or a number past the table.
UI::GlyphId NoticeGlyph(uint32_t glyph);

// `text` cut after `lines` lines of `width` pixels in the body type, with "..." when it was cut.
// `width` is device pixels at `scale`.
std::string ClampLines(const std::string& text, int32_t width, size_t lines, int32_t scale = 1000);

// The toasts of NoticeModel::Toasts() as ToastView in one layer of `Notice`, as large as they are
// and closed while there are none (M42 1.9). Its box is the toasts' column, so a press that is on
// no toast reaches the window below; the 6 px between two toasts is part of the box.
class ToastLayer final
{
public:
    struct Hooks
    {
        // A layer of that placement and buffer size, or null.
        std::function<UI::Window*(const Wire::SetLayer& placement, UI::Size size)> open;
        // The same layer, taller or shorter.
        std::function<bool(UI::Window* window, const Wire::SetLayer& placement, UI::Size size)>
            resize;
        std::function<void(UI::Window* window)> close;
        // The close button and the body.
        std::function<void(uint64_t serial)> dismiss;
        std::function<void(uint64_t serial)> press;
        // The notice's button.
        std::function<void(uint64_t serial)> act;
        // "Details"; a toast of a notice with details has the button.
        std::function<void(uint64_t serial)> details;
    };

    explicit ToastLayer(Hooks hooks);
    ~ToastLayer();
    ToastLayer(const ToastLayer&) = delete;
    ToastLayer& operator=(const ToastLayer&) = delete;

    // Before the first toast.
    void SetScale(int32_t scale);
    // Shows the toasts the model has and sends away those it no longer has.
    void Sync(const NoticeModel& model);

    // The layer's window, or null while there is none.
    UI::Window* Surface() const;
    // The views, those on their way out included; oldest first.
    size_t Count() const;
    UI::ToastView* At(size_t index) const;
    uint64_t SerialAt(size_t index) const;
    // The placement and size the layer has now.
    const Wire::SetLayer& Placement() const;
    UI::Size BufferSize() const;

private:
    struct Entry
    {
        uint64_t serial = 0;
        UI::ToastView* view = nullptr;
        int32_t height = 0;
        bool leaving = false;
    };

    void Fit();
    void Remove(uint64_t serial);
    Wire::SetLayer PlacementFor(int32_t* width, int32_t* height) const;

    Hooks m_hooks;
    int32_t m_scale = 1000;
    UI::Window* m_window = nullptr;
    std::vector<Entry> m_entries;
    Wire::SetLayer m_placement = {};
    UI::Size m_size{0, 0};
};

} // namespace FeatherOS::Desktop::Shell

#endif
