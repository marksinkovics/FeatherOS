#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "kernel/config.h"
#include "kernel/display/presenter.h"
#include "kernel/display/screen.h"
#include "user/text/font_data.h"

// Converts 0x00RRGGBB, as the hardware's masks say.
uint32_t PackColor(const PixelFormat& format, uint32_t color);
// Converts count colors into destination's pixels. Exact XRGB8888 is copied as it is, so the
// high byte of each color lands in the hardware's unused byte.
void PackRow(const PixelFormat& format, const uint32_t* source, uint8_t* destination,
             uint32_t count);

class Framebuffer
{
public:
    // back_buffer is the caller's, capacity bytes long, and must outlive the framebuffer, and so
    // must the screen's pixels. Fails for a mode RequiredBytes gives 0 for, or one whose
    // pitch * height exceeds capacity.
    bool init(const FeatherOS::Display::Screen& screen, uint8_t* back_buffer, size_t capacity);
    // Makes every copy to the screen's pixels followed by a Present of its rectangle on backend,
    // which must outlive the framebuffer. clock gives the time in milliseconds; it is only called
    // for a backend with a frame period. Null backend: copies only.
    // Shows another size on the same back buffer, which is cleared; the pixels of screen must
    // outlive the framebuffer. False, with nothing changed, when the mode does not fit init's
    // capacity. The backend stays attached.
    bool resize(const FeatherOS::Display::Screen& screen);
    size_t capacity() const;
    FeatherOS::Display::Backend* backend() const;
    void attachBackend(FeatherOS::Display::Backend* backend, uint64_t (*clock)());
    // Presents what a frame period still holds back, whatever the time. Takes no lock and
    // allocates nothing, so panic may call it.
    void flush();
    // pitch * height, or 0 for a mode init refuses whatever the capacity.
    static size_t RequiredBytes(const FeatherOS::Display::Screen& screen);
    void clear(uint32_t color = FeatherOS::Color::Black);
    void drawPixel(uint32_t x, uint32_t y, uint32_t color);
    // Copies the whole back buffer, or only rows [y, y + height), to the visible framebuffer.
    void draw();
    void draw(uint32_t y, uint32_t height);
    // Copies only columns [x, x + width) of rows [y, y + height), clipped to the screen.
    void draw(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
    void drawRectangle(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
    // Draws a glyph into the cell whose top-left pixel is (x, y), clipped to the cell and the
    // screen. palette holds the 16 packed pixels for coverage 0 to 15; a coverage of 0 leaves the
    // pixel as it is.
    void drawGlyph(const FeatherOS::Text::FontView& view, const FeatherOS::Text::Glyph& glyph,
                   uint32_t x, uint32_t y, const uint32_t* palette);
    // Moves back-buffer rows [y + distance, y + height) up by distance and fills the vacated rows.
    void scrollUp(uint32_t y, uint32_t height, uint32_t distance, uint32_t color);
    // Converts count colors into back-buffer row y from column x, which may be negative; only the
    // part inside the screen is written. It does not draw.
    void presentRow(int64_t x, uint32_t y, const uint32_t* pixels, uint32_t count);
    // The back-buffer bytes of count pixels at (x, y), for a caller that writes exact XRGB8888
    // there as presentRow would. Null for any other format or a span not wholly on the screen.
    uint8_t* directRow(uint32_t x, uint32_t y, uint32_t count);
    bool acceptsDirectRows() const;

    uint32_t GetHeight() const;
    uint32_t GetWidth() const;
    uint32_t packColor(uint32_t color) const;

private:
    void present(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
    void Apply(const FeatherOS::Display::Screen& screen);
    void writePixel(uint8_t* destination, uint32_t pixel) const;
    void fillSpan(uint8_t* destination, uint32_t count, uint32_t pixel) const;

    uint8_t* m_addr;
    uint32_t m_width;
    uint32_t m_height;
    uint32_t m_pitch;
    PixelFormat m_format;
    uint8_t* m_backbuffer;
    size_t m_backbuffer_capacity;
    uint32_t m_backbuffer_len;
    FeatherOS::Display::Presenter m_presenter;
    uint64_t (*m_clock)() = nullptr;
    FeatherOS::Display::Backend* m_backend = nullptr;
};

#endif