#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/text/segment.h"
#include "user/text/utf8.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/text_buffer.h"
#include "user/ui/text_cache.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace Text = FeatherOS::Text;
namespace UI = FeatherOS::UI;

using UI::TextBuffer;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyA = 30;
constexpr uint8_t Control = UI::Mask(UI::Modifier::Control);

const char* const Pieces[] = {"a", "b", " ", "c", "\xC3\xA9", "\xE6\xBC\xA2", "ab", "x y"};

std::string RandomText(std::mt19937& random, size_t count)
{
    std::string text;
    for (size_t index = 0; index < count; ++index)
    {
        text += Pieces[random() % std::size(Pieces)];
    }
    return text;
}

// The boundaries of valid text, for offsets that may be a cursor.
std::vector<uint32_t> Boundaries(const std::string& text)
{
    std::vector<uint32_t> found{0};
    for (size_t at = 0; at < text.size();)
    {
        at = Text::NextCluster(text, at);
        found.push_back(static_cast<uint32_t>(at));
    }
    return found;
}

UI::Preedit RandomPreedit(std::mt19937& random, std::string& storage)
{
    storage = RandomText(random, 1 + random() % 4);
    const std::vector<uint32_t> at = Boundaries(storage);
    uint32_t cursor[2] = {at[random() % at.size()], at[random() % at.size()]};
    uint32_t segment[2] = {at[random() % at.size()], at[random() % at.size()]};
    std::sort(cursor, cursor + 2);
    std::sort(segment, segment + 2);
    return {storage, cursor[0], cursor[1], segment[0], segment[1]};
}

// The buffer under test and a reference that never sees a preedit: it is told the preedit's
// text at the moment the buffer must have made it text (I30).
struct Pair
{
    explicit Pair(size_t limit) : buffer(limit, false), reference(limit, false)
    {
    }

    TextBuffer buffer;
    TextBuffer reference;
    bool composing = false;
    std::string pending;
    UI::Preedit shown;

    void Settle()
    {
        if (composing)
        {
            REQUIRE(reference.Paste(pending));
            composing = false;
            pending.clear();
        }
    }
};

bool Rebuilds(const TextBuffer::Edit& edit, std::string from, const std::string& to)
{
    if (edit.begin + edit.removed > from.size() || edit.begin + edit.inserted > to.size())
    {
        return false;
    }
    from.replace(edit.begin, edit.removed, to.substr(edit.begin, edit.inserted));
    return from == to;
}

// `base` is the text the last operation worked on, which is `before` unless a preedit was made
// text first.
void CheckAgainstReference(const Pair& pair, const std::string& before, const std::string& base,
                           bool text_may_change)
{
    const TextBuffer& buffer = pair.buffer;
    const TextBuffer& reference = pair.reference;
    REQUIRE(buffer.Text() == reference.Text());
    REQUIRE(buffer.Caret() == reference.Caret());
    REQUIRE(buffer.Anchor() == reference.Anchor());
    REQUIRE(buffer.Selected() == reference.Selected());
    REQUIRE(buffer.Size() == reference.Size());
    REQUIRE(buffer.Composing() == pair.composing);
    REQUIRE(Text::IsValidUtf8(buffer.Text().data(), buffer.Text().size()));
    REQUIRE(Text::IsValidUtf8(buffer.DisplayText().data(), buffer.DisplayText().size()));
    if (buffer.Text() != before)
    {
        REQUIRE(text_may_change);
        // The edit rebuilds the new text from the old one, so it holds no preedit.
        const TextBuffer::Edit& edit = buffer.LastEdit();
        REQUIRE(edit.begin == reference.LastEdit().begin);
        REQUIRE(edit.removed == reference.LastEdit().removed);
        REQUIRE(edit.inserted == reference.LastEdit().inserted);
        REQUIRE((Rebuilds(edit, before, buffer.Text()) || Rebuilds(edit, base, buffer.Text())));
    }
    std::string display = reference.Text();
    if (pair.composing)
    {
        display.insert(reference.Caret(), pair.pending);
        REQUIRE(buffer.DisplayCaret() == reference.Caret() + pair.shown.cursor_end);
        UI::Preedit preedit = pair.shown;
        Text::Decoration marks[2];
        buffer.Decorations(marks);
        REQUIRE(marks[0].kind == Text::DecorationKind::Preedit);
        REQUIRE(marks[0].begin == reference.Caret());
        REQUIRE(marks[0].end == reference.Caret() + pair.pending.size());
        if (preedit.segment_end > preedit.segment_begin)
        {
            REQUIRE(marks[1].kind == Text::DecorationKind::Segment);
            REQUIRE(marks[1].begin == reference.Caret() + preedit.segment_begin);
            REQUIRE(marks[1].end == reference.Caret() + preedit.segment_end);
        }
        else
        {
            REQUIRE(marks[1].kind == Text::DecorationKind::None);
        }
    }
    else
    {
        REQUIRE(buffer.DisplayCaret() == buffer.Caret());
        Text::Decoration marks[2];
        buffer.Decorations(marks);
        REQUIRE(marks[0].kind == Text::DecorationKind::None);
        REQUIRE(marks[1].kind == Text::DecorationKind::None);
    }
    REQUIRE(buffer.DisplayText() == display);
    REQUIRE(buffer.DisplayString() == display);
    const size_t preedit_size = pair.composing ? pair.pending.size() : 0;
    for (size_t offset = 0; offset <= buffer.Size(); ++offset)
    {
        REQUIRE(buffer.FromDisplay(buffer.ToDisplay(offset)) == offset);
    }
    for (size_t offset = 0; offset <= display.size(); ++offset)
    {
        const bool inside = offset > buffer.Caret() && offset <= buffer.Caret() + preedit_size;
        if (!inside)
        {
            REQUIRE(buffer.ToDisplay(buffer.FromDisplay(offset)) == offset);
        }
        else
        {
            REQUIRE(buffer.FromDisplay(offset) == buffer.Caret());
        }
    }
}

} // namespace

TEST_CASE("ui text buffer: random operations around a preedit match a buffer without one",
          "[ui][preedit]")
{
    std::mt19937 random(38);
    for (const size_t limit : {size_t{24}, size_t{1024}})
    {
        Pair pair(limit);
        std::string storage;
        for (size_t step = 0; step < 50000; ++step)
        {
            const std::string before = pair.buffer.Text();
            std::string base = before;
            const unsigned op = random() % 24;
            bool text_may_change = false;
            if (op < 6)
            {
                const UI::Preedit preedit = RandomPreedit(random, storage);
                const size_t removed =
                    pair.composing ? 0 : pair.reference.SelectionEnd() - pair.reference.SelectionBegin();
                const bool fits =
                    pair.buffer.Size() - removed + preedit.text.size() <= pair.buffer.Limit();
                REQUIRE(pair.buffer.SetPreedit(preedit) == fits);
                if (fits)
                {
                    if (!pair.composing)
                    {
                        pair.reference.DeleteSelection();
                        text_may_change = true;
                    }
                    pair.composing = true;
                    pair.pending = std::string(preedit.text);
                    pair.shown = preedit;
                    pair.shown.text = {};
                }
            }
            else if (op == 6)
            {
                pair.buffer.ClearPreedit();
                pair.composing = false;
                pair.pending.clear();
            }
            else if (op == 23)
            {
                // SetText drops a preedit instead of making it text; one that does not fit changes
                // nothing.
                const std::string text = RandomText(random, random() % 12);
                const bool accepted = pair.buffer.SetText(text);
                REQUIRE(accepted == pair.reference.SetText(text));
                if (accepted)
                {
                    pair.composing = false;
                    pair.pending.clear();
                }
                text_may_change = true;
            }
            else if (op == 7)
            {
                REQUIRE(pair.buffer.CommitPreedit() == pair.composing);
                pair.Settle();
                text_may_change = true;
            }
            else
            {
                pair.Settle();
                base = pair.reference.Text();
                text_may_change = true;
                TextBuffer& a = pair.buffer;
                TextBuffer& b = pair.reference;
                const bool extend = random() % 2 == 0;
                switch (op)
                {
                case 8:
                {
                    const char32_t code_point = U"aé漢\n"[random() % 4];
                    REQUIRE(a.Insert(code_point) == b.Insert(code_point));
                    break;
                }
                case 9:
                {
                    const std::string text = RandomText(random, 1 + random() % 3);
                    REQUIRE(a.Paste(text) == b.Paste(text));
                    break;
                }
                case 10:
                    REQUIRE(a.Backspace() == b.Backspace());
                    break;
                case 11:
                    REQUIRE(a.Delete() == b.Delete());
                    break;
                case 12:
                    REQUIRE(a.BackspaceWord() == b.BackspaceWord());
                    break;
                case 13:
                    REQUIRE(a.DeleteWord() == b.DeleteWord());
                    break;
                case 14:
                    a.MoveLeft(extend);
                    b.MoveLeft(extend);
                    break;
                case 15:
                    a.MoveRight(extend);
                    b.MoveRight(extend);
                    break;
                case 16:
                    a.MoveWordRight(extend);
                    b.MoveWordRight(extend);
                    break;
                case 17:
                    a.MoveHome(extend);
                    b.MoveHome(extend);
                    break;
                case 18:
                {
                    const size_t offset = random() % (b.Size() + 2);
                    a.MoveTo(offset, extend);
                    b.MoveTo(offset, extend);
                    break;
                }
                case 19:
                    a.SelectAll();
                    b.SelectAll();
                    break;
                case 20:
                {
                    const size_t offset = random() % (b.Size() + 1);
                    a.SelectWordAt(offset);
                    b.SelectWordAt(offset);
                    break;
                }
                case 21:
                    REQUIRE(a.DeleteSelection() == b.DeleteSelection());
                    break;
                case 22:
                    a.MoveEnd(extend);
                    b.MoveEnd(extend);
                    break;
                default:
                    a.MoveToEnd(extend);
                    b.MoveToEnd(extend);
                    break;
                }
            }
            CheckAgainstReference(pair, before, base, text_may_change);
        }
    }
}

TEST_CASE("ui text buffer: a preedit is refused when it is not text or does not fit", "[ui][preedit]")
{
    TextBuffer buffer(8, false);
    REQUIRE(buffer.SetText("abc"));
    const auto refused = [&buffer](const UI::Preedit& preedit)
    {
        const std::string text = buffer.Text();
        const size_t caret = buffer.Caret();
        CHECK_FALSE(buffer.SetPreedit(preedit));
        CHECK_FALSE(buffer.Composing());
        CHECK(buffer.Text() == text);
        CHECK(buffer.Caret() == caret);
        CHECK(buffer.DisplayText() == text);
    };
    refused({"a\x01" "b", 0, 0, 0, 0});
    refused({"a\x7F", 0, 0, 0, 0});
    refused({"a\xC2\x85", 0, 0, 0, 0});
    refused({"\xFF", 0, 0, 0, 0});
    refused({"\xC3", 0, 0, 0, 0});
    refused({"a\nb", 0, 0, 0, 0});
    refused({"ab", 0, 3, 0, 0});
    refused({"ab", 2, 1, 0, 0});
    refused({"ab", 0, 0, 0, 3});
    refused({"ab", 0, 0, 2, 1});
    refused({"\xC3\xA9", 1, 1, 0, 0});
    refused({"\xE6\xBC\xA2", 0, 0, 0, 2});
    // 3 bytes of text and 6 of preedit pass the limit of 8.
    refused({"abcdef", 0, 0, 0, 0});
    CHECK(buffer.SetPreedit({"abcde", 5, 5, 0, 0}));
    CHECK(buffer.Composing());
    CHECK(buffer.DisplayText() == "abcabcde");
    // A longer replacement is refused and the one shown stays.
    CHECK_FALSE(buffer.SetPreedit({"abcdef", 0, 0, 0, 0}));
    CHECK(buffer.DisplayText() == "abcabcde");
    CHECK(buffer.SetPreedit({}));
    CHECK_FALSE(buffer.Composing());

    TextBuffer wide(TextBuffer::AreaLimit, true);
    const std::string longest(UI::PreeditLimit, 'a');
    CHECK(wide.SetPreedit({longest, 0, 0, 0, 0}));
    CHECK_FALSE(wide.SetPreedit({longest + "a", 0, 0, 0, 0}));
}

TEST_CASE("ui text buffer: a preedit takes a selection's place and commits as one edit",
          "[ui][preedit]")
{
    TextBuffer buffer(64, false);
    REQUIRE(buffer.SetText("hello world"));
    buffer.MoveTo(6, false);
    buffer.MoveTo(11, true);
    REQUIRE(buffer.SetPreedit({"ab", 1, 2, 0, 2}));
    CHECK(buffer.Text() == "hello ");
    CHECK(buffer.LastEdit().begin == 6);
    CHECK(buffer.LastEdit().removed == 5);
    CHECK(buffer.LastEdit().inserted == 0);
    CHECK(buffer.DisplayText() == "hello ab");
    CHECK(buffer.Size() == 6);
    CHECK(buffer.Selected().empty());
    CHECK(buffer.DisplayCaret() == 8);
    CHECK(buffer.CommitPreedit());
    CHECK(buffer.Text() == "hello ab");
    CHECK(buffer.LastEdit().begin == 6);
    CHECK(buffer.LastEdit().removed == 0);
    CHECK(buffer.LastEdit().inserted == 2);
    CHECK(buffer.Caret() == 8);
    CHECK_FALSE(buffer.Composing());
    CHECK_FALSE(buffer.CommitPreedit());
}

namespace
{

// Two windows of the same size, each with one focused field or area, to compare pictures.
struct Pane
{
    Pane() : host({200, 120}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
};

} // namespace

TEST_CASE("ui text field lays out its display text, so a preedit moves the caret and the text",
          "[ui][preedit]")
{
    Pane composing;
    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    holder->SetPadding({8, 8, 8, 8});
    auto field = std::make_unique<UI::TextField>(composing.window);
    UI::TextField* with = field.get();
    holder->Add(std::move(field));
    composing.window.GetRoot().SetContent(std::move(holder));
    composing.driver.Settle();
    REQUIRE(composing.window.SetFocus(with, UI::FocusSource::Keyboard));
    composing.driver.Settle();
    int changes = 0;
    with->SetOnChanged([&changes] { ++changes; });

    Pane typed;
    auto other_holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    other_holder->SetPadding({8, 8, 8, 8});
    auto other = std::make_unique<UI::TextField>(typed.window);
    UI::TextField* plain = other.get();
    other_holder->Add(std::move(other));
    typed.window.GetRoot().SetContent(std::move(other_holder));
    typed.driver.Settle();
    REQUIRE(typed.window.SetFocus(plain, UI::FocusSource::Keyboard));
    REQUIRE(plain->SetText("h\xC3\xA9llo"));
    typed.driver.Settle();

    composing.driver.Preedit("h\xC3\xA9llo", 6, 6);
    composing.driver.Settle();
    CHECK(with->Text().empty());
    CHECK(with->Buffer().Composing());
    CHECK(with->Buffer().DisplayText() == "h\xC3\xA9llo");
    CHECK(changes == 0);
    CHECK(with->CaretRectangle().x == plain->CaretRectangle().x);
    // The same pixels as the text typed, since decorations are not drawn yet.
    CHECK(composing.driver.Pixels() == typed.driver.Pixels());

    composing.driver.Commit("x");
    composing.driver.Settle();
    CHECK(with->Text() == "x");
    CHECK_FALSE(with->Buffer().Composing());
    CHECK(changes == 1);

    composing.driver.Preedit("ab", 2, 2);
    CHECK(with->Buffer().Composing());
    composing.driver.PreeditEnd();
    CHECK(with->Text() == "xab");
    CHECK_FALSE(with->Buffer().Composing());
    CHECK(changes == 2);

    composing.driver.Preedit("cd", 2, 2);
    composing.driver.Tap(KeyLeft);
    CHECK(with->Text() == "xabcd");
    CHECK(with->Buffer().Caret() == 4);
    CHECK(changes == 3);

    composing.driver.Preedit("e", 1, 1);
    composing.driver.Tap(KeyA, Control);
    CHECK(with->Text() == "xabced");
    CHECK(with->Buffer().HasSelection());

    with->SetCaret(with->Text().size());
    composing.driver.Preedit("f", 1, 1);
    composing.driver.KeyFocus(false);
    CHECK(with->Text() == "xabcedf");
    CHECK_FALSE(with->Buffer().Composing());

    with->SetReadOnly(true);
    composing.driver.KeyFocus(true);
    composing.driver.Commit("zzz");
    composing.driver.Preedit("zzz", 3, 3);
    CHECK(with->Text() == "xabcedf");
    CHECK_FALSE(with->Buffer().Composing());
}

TEST_CASE("ui text field tells the host about text input", "[ui][preedit]")
{
    Pane pane;
    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    holder->SetPadding({8, 12, 8, 8});
    auto field = std::make_unique<UI::TextField>(pane.window);
    UI::TextField* subject = field.get();
    holder->Add(std::move(field));
    auto button = std::make_unique<UI::Label>("plain");
    holder->Add(std::move(button));
    pane.window.GetRoot().SetContent(std::move(holder));
    pane.driver.Settle();
    CHECK(pane.host.TextInputState() == nullptr);

    REQUIRE(pane.window.SetFocus(subject, UI::FocusSource::Keyboard));
    REQUIRE(pane.host.TextInputState() != nullptr);
    CHECK(pane.host.TextInputState()->purpose == UI::PurposeNormal);
    const UI::Rectangle caret = subject->CaretRectangle();
    CHECK(pane.host.TextInputState()->caret.x == subject->Bounds().x + caret.x);
    CHECK(pane.host.TextInputState()->caret.y == subject->Bounds().y + caret.y);
    CHECK(pane.host.TextInputState()->caret.height == caret.height);

    const size_t calls = pane.host.TextInputCalls();
    pane.driver.Type("a");
    CHECK(pane.host.TextInputState()->caret.x == subject->Bounds().x + subject->CaretRectangle().x);
    CHECK(pane.host.TextInputCalls() == calls + 1);
    // Nothing changed: nothing is told again.
    pane.driver.Move(1, 1);
    CHECK(pane.host.TextInputCalls() == calls + 1);

    pane.driver.KeyFocus(false);
    CHECK(pane.host.TextInputState() == nullptr);
    pane.driver.KeyFocus(true);
    CHECK(pane.host.TextInputState() != nullptr);
    subject->SetReadOnly(true);
    pane.driver.Type("b");
    CHECK(pane.host.TextInputState() == nullptr);
    REQUIRE(pane.window.SetFocus(nullptr));
    CHECK(pane.host.TextInputState() == nullptr);
}

TEST_CASE("ui text area lays out its display text and takes commits", "[ui][preedit]")
{
    Pane composing;
    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    holder->SetPadding({8, 8, 8, 8});
    auto area = std::make_unique<UI::TextArea>(composing.window);
    UI::TextArea* with = area.get();
    holder->Add(std::move(area));
    composing.window.GetRoot().SetContent(std::move(holder));
    composing.driver.Settle();
    REQUIRE(composing.window.SetFocus(with, UI::FocusSource::Keyboard));
    composing.driver.Settle();
    int changes = 0;
    with->SetOnChanged([&changes] { ++changes; });

    Pane typed;
    auto other_holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    other_holder->SetPadding({8, 8, 8, 8});
    auto other = std::make_unique<UI::TextArea>(typed.window);
    UI::TextArea* plain = other.get();
    other_holder->Add(std::move(other));
    typed.window.GetRoot().SetContent(std::move(other_holder));
    typed.driver.Settle();
    REQUIRE(typed.window.SetFocus(plain, UI::FocusSource::Keyboard));
    REQUIRE(plain->SetText("one two three four five six seven eight nine ten"));
    plain->SetCaret(plain->Text().size());
    typed.driver.Settle();

    composing.driver.Preedit("one two three four five six seven eight nine ten", 48, 48);
    composing.driver.Settle();
    CHECK(with->Text().empty());
    CHECK(with->LineCount() == plain->LineCount());
    CHECK(with->LineCount() > 1);
    CHECK(with->CaretRectangle().x == plain->CaretRectangle().x);
    CHECK(with->CaretRectangle().y == plain->CaretRectangle().y);
    CHECK(composing.driver.Pixels() == typed.driver.Pixels());
    CHECK(changes == 0);

    composing.driver.Commit("\xC3\xA9");
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9");
    CHECK(with->LineCount() == 1);
    CHECK(changes == 1);

    composing.driver.Preedit("ab", 2, 2);
    composing.driver.Settle();
    CHECK(with->Buffer().DisplayText() == "\xC3\xA9" "ab");
    composing.driver.Tap(KeyLeft);
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9" "ab");
    CHECK(with->Buffer().Caret() == 3);
    CHECK(with->LineCount() == 1);
    CHECK(changes == 2);

    with->SetCaret(with->Text().size());
    composing.driver.Preedit("cd", 2, 2);
    composing.driver.Settle();
    composing.driver.Type("e");
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9" "abcde");
    CHECK(with->LineCount() == 1);

    composing.driver.Preedit("f", 1, 1);
    composing.driver.Settle();
    composing.driver.PreeditEnd();
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9" "abcdef");
    composing.driver.Type("g");
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9" "abcdefg");
    CHECK(with->LineCount() == 1);

    composing.driver.Preedit("hh", 2, 2);
    composing.driver.KeyFocus(false);
    composing.driver.Settle();
    CHECK(with->Text() == "\xC3\xA9" "abcdefghh");
    REQUIRE(composing.host.TextInputState() == nullptr);
    composing.driver.KeyFocus(true);
    REQUIRE(composing.host.TextInputState() != nullptr);
}

TEST_CASE("ui root text scale reaches the controls' styles and sizes", "[ui][preedit]")
{
    Pane pane;
    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    auto label = std::make_unique<UI::Label>("Scale");
    UI::Label* subject = label.get();
    holder->Add(std::move(label));
    CHECK(subject->TextScale() == 1000);
    pane.window.GetRoot().SetContent(std::move(holder));
    pane.driver.Settle();
    const int32_t line = UI::FontSetOf(UI::StyleOf(UI::TypeRole::Body, 1000)).LineHeight();
    CHECK(subject->Measure(UI::Unbounded).height == line);
    CHECK(pane.window.GetRoot().TextScale() == 1000);

    pane.window.GetRoot().SetTextScale(2000);
    CHECK(subject->TextScale() == 2000);
    CHECK(subject->TextStyle(UI::TypeRole::Body).line_px == 32);
    CHECK(subject->Measure(UI::Unbounded).height ==
          UI::FontSetOf(UI::StyleOf(UI::TypeRole::Body, 2000)).LineHeight());
    CHECK(subject->Measure(UI::Unbounded).height > line);
    pane.window.GetRoot().SetTextScale(0);
    CHECK(pane.window.GetRoot().TextScale() == 1000);
}

TEST_CASE("ui text cache lays a text out again only when something differs", "[ui][preedit]")
{
    UITest::UseSystemFonts();
    UI::TextCache cache;
    const Text::Style style = UI::StyleOf(UI::TypeRole::Body);
    const Text::Layout& first = cache.Lay("Hamburgefonstiv", style);
    const int32_t width = first.Extent().width;
    CHECK(width == UI::FontOf(UI::TypeRole::Body).MeasureText("Hamburgefonstiv"));
    CHECK(&cache.Lay("Hamburgefonstiv", style) == &first);
    CHECK(cache.Width("Hamburgefonstiv", style) == width);
    const Text::Layout& cut = cache.Line("Hamburgefonstiv", style, width / 2);
    CHECK(cut.Extent().width <= width / 2);
    CHECK(cache.Width("Hamburgefonstiv", style) == width);
    CHECK(cache.Width("", style) == 0);
}

namespace
{

struct Piece
{
    size_t begin;
    size_t end;
};

// Label's wrapping as it was written before the text library, kept as the oracle.
void OldWrapParagraph(const FeatherOS::Graphics::Font& font, const std::string& text, size_t begin,
                      size_t end, int32_t width, std::vector<Piece>& lines)
{
    const int32_t space = font.Advance(U' ');
    size_t line_begin = begin;
    size_t line_end = begin;
    int64_t used = 0;
    bool has_word = false;
    size_t offset = begin;
    while (true)
    {
        const size_t spaces_begin = offset;
        while (offset < end && text[offset] == ' ')
        {
            ++offset;
        }
        const int64_t gap = static_cast<int64_t>(offset - spaces_begin) * space;
        if (offset >= end)
        {
            break;
        }
        const size_t word_begin = offset;
        int64_t word_width = 0;
        while (offset < end && text[offset] != ' ')
        {
            size_t size = 0;
            word_width += font.Advance(Text::DecodeNext(text.data() + offset, end - offset, &size));
            offset += size;
        }
        if (!has_word)
        {
            used = gap;
        }
        else if (used + gap + word_width <= width)
        {
            used += gap + word_width;
            line_end = offset;
            continue;
        }
        else
        {
            lines.push_back({line_begin, line_end});
            line_begin = word_begin;
            used = 0;
        }
        has_word = true;
        if (used + word_width <= width)
        {
            used += word_width;
            line_end = offset;
            continue;
        }
        for (size_t at = word_begin; at < offset;)
        {
            size_t size = 0;
            const int32_t advance =
                font.Advance(Text::DecodeNext(text.data() + at, end - at, &size));
            if (used + advance > width && at > line_begin)
            {
                lines.push_back({line_begin, at});
                line_begin = at;
                used = 0;
            }
            used += advance;
            at += size;
        }
        line_end = offset;
    }
    lines.push_back({line_begin, has_word ? line_end : line_begin});
}

} // namespace

TEST_CASE("ui label wraps as it did before the text library, leading spaces included",
          "[ui][preedit]")
{
    UITest::UseSystemFonts();
    const FeatherOS::Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    static const char* const Parts[] = {"a",  "b",  "ab", " ",       "  ",   "word",
                                        "xx", "\n", "\xC3\xA9", "longerwordhere", "   "};
    std::mt19937 random(2026);
    for (size_t round = 0; round < 6000; ++round)
    {
        std::string text;
        const size_t count = 1 + random() % 9;
        for (size_t index = 0; index < count; ++index)
        {
            text += Parts[random() % std::size(Parts)];
        }
        const int32_t width = static_cast<int32_t>(random() % 120);
        UI::Label label(text);
        label.SetWrapping(true);
        std::vector<Piece> expected;
        for (size_t begin = 0;;)
        {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            OldWrapParagraph(font, text, begin, end, width, expected);
            if (end >= text.size())
            {
                break;
            }
            begin = end + 1;
        }
        // A line of spaces ahead of a first word that breaks used to keep them in its range; they
        // are left out here as at the end of every other line, and draw nothing either way. Its
        // width still counts in Measure.
        int32_t widest = 0;
        for (const Piece& piece : expected)
        {
            widest = std::max(
                widest, font.MeasureText(
                            text.substr(piece.begin, piece.end - piece.begin).c_str()));
        }
        for (Piece& piece : expected)
        {
            while (piece.end > piece.begin && text[piece.end - 1] == ' ')
            {
                --piece.end;
            }
        }
        const std::vector<UI::Label::Line> lines = label.Lines(width);
        INFO("text \"" << text << "\" width " << width);
        REQUIRE(lines.size() == expected.size());
        for (size_t index = 0; index < lines.size(); ++index)
        {
            REQUIRE(lines[index].begin == expected[index].begin);
            REQUIRE(lines[index].end == expected[index].end);
        }
        int32_t whole_widest = 0;
        int32_t paragraphs = 0;
        for (size_t begin = 0;; ++paragraphs)
        {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            whole_widest = std::max(
                whole_widest, font.MeasureText(text.substr(begin, end - begin).c_str()));
            if (end >= text.size())
            {
                ++paragraphs;
                break;
            }
            begin = end + 1;
        }
        const UI::Size whole = label.Measure(UI::Unbounded);
        REQUIRE(whole.width == whole_widest);
        REQUIRE(whole.height == paragraphs * font.LineHeight());
        const UI::Size size = label.Measure(width);
        REQUIRE(size.width == std::min(widest, width));
        REQUIRE(size.height == static_cast<int32_t>(expected.size()) * font.LineHeight());
    }
}
