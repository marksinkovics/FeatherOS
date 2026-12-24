#include <catch2/catch_test_macros.hpp>

#include "user/editor/document.h"

#include <chrono>
#include <cstdint>
#include <random>
#include <string>

using FeatherOS::Editor::Document;

namespace
{

std::string ModelLine(const std::string& text, size_t line)
{
    size_t start = 0;
    for (size_t i = 0; i < line; ++i)
        start = text.find('\n', start) + 1;
    const size_t end = text.find('\n', start);
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

size_t ModelLines(const std::string& text)
{
    size_t lines = 1;
    for (char c : text)
        lines += c == '\n';
    return lines;
}

void CheckLines(const Document& doc, const std::string& model)
{
    REQUIRE(doc.Size() == model.size());
    REQUIRE(doc.LineCount() == ModelLines(model));
}

std::string Random(std::mt19937& rng, size_t length)
{
    static const char alphabet[] = "ab \n\xC3\xA9x";
    std::string out;
    for (size_t i = 0; i < length; ++i)
        out.push_back(alphabet[rng() % (sizeof(alphabet) - 1)]);
    return out;
}

} // namespace

TEST_CASE("document: load and read back", "[editor][document]")
{
    Document doc;
    doc.Load("one\ntwo\n\nfour");
    CHECK(doc.LineCount() == 4);
    CHECK(doc.LineText(0) == "one");
    CHECK(doc.LineText(2) == "");
    CHECK(doc.LineText(3) == "four");
    CHECK(doc.LineStart(1) == 4);
    CHECK(doc.LineEnd(1) == 7);
    CHECK(doc.LineOf(0) == 0);
    CHECK(doc.LineOf(3) == 0);
    CHECK(doc.LineOf(4) == 1);
    CHECK(doc.LineOf(doc.Size()) == 3);
    CHECK(doc.Lines(1, 2) == std::vector<std::string>{"two", ""});
    CHECK(doc.Lines(3, 10).size() == 1);
    CHECK_FALSE(doc.Dirty());
}

TEST_CASE("document: empty and trailing newline", "[editor][document]")
{
    Document doc;
    CHECK(doc.LineCount() == 1);
    CHECK(doc.Text().empty());
    doc.Load("a\n");
    CHECK(doc.LineCount() == 2);
    CHECK(doc.LineText(1).empty());
    CHECK_FALSE(doc.Insert(0, ""));
    CHECK_FALSE(doc.Erase(5, 1));
}

TEST_CASE("document: insert and erase across pieces", "[editor][document]")
{
    Document doc;
    doc.Load("hello world");
    doc.Insert(5, ",");
    doc.Insert(0, ">> ");
    doc.Erase(3, 2);
    CHECK(doc.Text() == ">> llo, world");
    doc.Erase(0, 100);
    CHECK(doc.Text().empty());
    CHECK(doc.LineCount() == 1);
}

TEST_CASE("document: line index follows edits", "[editor][document]")
{
    Document doc;
    doc.Load("a\nb\nc");
    doc.Insert(2, "x\ny\n");
    CHECK(doc.Text() == "a\nx\ny\nb\nc");
    CHECK(doc.LineCount() == 5);
    CHECK(doc.LineText(3) == "b");
    doc.Erase(1, 4);
    CHECK(doc.Text() == "a\nb\nc");
    CHECK(doc.LineCount() == 3);
    CHECK(doc.LineStart(2) == 4);
}

TEST_CASE("document: CRLF is detected, normalised and written back", "[editor][document]")
{
    Document doc;
    doc.Load("a\r\nb\r\nc\r\n");
    CHECK(doc.LineEnding() == Document::Eol::Crlf);
    CHECK_FALSE(doc.MixedLineEndings());
    CHECK(doc.Text() == "a\nb\nc\n");
    CHECK(doc.LineCount() == 4);
    doc.Insert(1, "!");
    CHECK(doc.Serialize() == "a!\r\nb\r\nc\r\n");
    doc.Insert(0, "x\r\ny");
    CHECK(doc.Text() == "x\nya!\nb\nc\n");

    doc.Load("a\nb\nc\r\n");
    CHECK(doc.LineEnding() == Document::Eol::Lf);
    CHECK(doc.MixedLineEndings());
    CHECK(doc.Serialize() == "a\nb\nc\n");

    doc.Load("a\rb\n");
    CHECK(doc.Text() == "a\rb\n");
    doc.SetLineEnding(Document::Eol::Crlf);
    CHECK(doc.Serialize() == "a\rb\r\n");
}

TEST_CASE("document: typing coalesces into one undo step", "[editor][document]")
{
    Document doc;
    doc.Load("");
    const char* word = "hello";
    for (size_t i = 0; i < 5; ++i)
        doc.Insert(i, std::string_view(word + i, 1), Document::Kind::Typing);
    CHECK(doc.Text() == "hello");
    CHECK(doc.Dirty());
    CHECK(doc.Undo() == 0);
    CHECK(doc.Text().empty());
    CHECK_FALSE(doc.Dirty());
    CHECK(doc.Redo() == 5);
    CHECK(doc.Text() == "hello");
}

TEST_CASE("document: a newline, a gap or a command ends coalescing", "[editor][document]")
{
    Document doc;
    doc.Load("");
    doc.Insert(0, "a", Document::Kind::Typing);
    doc.Insert(1, "b", Document::Kind::Typing);
    doc.Insert(2, "\n", Document::Kind::Typing);
    doc.Insert(3, "c", Document::Kind::Typing);
    doc.Insert(0, "Z", Document::Kind::Typing);
    doc.Insert(5, "d", Document::Kind::Typing);
    doc.Break();
    doc.Insert(6, "e", Document::Kind::Typing);
    CHECK(doc.Text() == "Zab\ncde");
    doc.Undo();
    CHECK(doc.Text() == "Zab\ncd");
    doc.Undo();
    CHECK(doc.Text() == "Zab\nc");
    doc.Undo();
    CHECK(doc.Text() == "ab\nc");
    doc.Undo();
    CHECK(doc.Text() == "ab\n");
    doc.Undo();
    CHECK(doc.Text() == "ab");
    doc.Undo();
    CHECK(doc.Text().empty());
    CHECK_FALSE(doc.CanUndo());
}

TEST_CASE("document: backspace and delete runs coalesce", "[editor][document]")
{
    Document doc;
    doc.Load("abcdef");
    doc.Erase(5, 1, Document::Kind::Typing);
    doc.Erase(4, 1, Document::Kind::Typing);
    doc.Erase(3, 1, Document::Kind::Typing);
    CHECK(doc.Text() == "abc");
    doc.Undo();
    CHECK(doc.Text() == "abcdef");
    doc.Break();
    doc.Erase(1, 1, Document::Kind::Typing);
    doc.Erase(1, 1, Document::Kind::Typing);
    CHECK(doc.Text() == "adef");
    doc.Undo();
    CHECK(doc.Text() == "abcdef");
}

TEST_CASE("document: groups undo as one and commands stay separate", "[editor][document]")
{
    Document doc;
    doc.Load("one two");
    doc.Replace(0, 3, "1");
    doc.Insert(0, "x");
    CHECK(doc.Text() == "x1 two");
    doc.BeginGroup();
    doc.Insert(0, "a");
    doc.Insert(0, "b");
    doc.Erase(0, 1);
    doc.EndGroup();
    CHECK(doc.Text() == "ax1 two");
    doc.Undo();
    CHECK(doc.Text() == "x1 two");
    doc.Undo();
    CHECK(doc.Text() == "1 two");
    CHECK(doc.Undo() == 3);
    CHECK(doc.Text() == "one two");
    doc.Redo();
    CHECK(doc.Text() == "1 two");
}

TEST_CASE("document: an edit after undo drops the redo history", "[editor][document]")
{
    Document doc;
    doc.Load("a");
    doc.Insert(1, "b");
    doc.Undo();
    CHECK(doc.CanRedo());
    doc.Insert(1, "c");
    CHECK_FALSE(doc.CanRedo());
    CHECK(doc.Text() == "ac");
}

TEST_CASE("document: dirty tracking follows the saved point", "[editor][document]")
{
    Document doc;
    doc.Load("a");
    CHECK_FALSE(doc.Dirty());
    doc.Insert(1, "b", Document::Kind::Typing);
    CHECK(doc.Dirty());
    doc.MarkSaved();
    CHECK_FALSE(doc.Dirty());
    doc.Insert(2, "c", Document::Kind::Typing);
    CHECK(doc.Dirty());
    doc.Undo();
    CHECK_FALSE(doc.Dirty());
    doc.Undo();
    CHECK(doc.Dirty());
    doc.Redo();
    CHECK_FALSE(doc.Dirty());
    doc.Undo();
    doc.Insert(0, "z");
    doc.Undo();
    CHECK(doc.Text() == "a");
    CHECK(doc.Dirty());
}

TEST_CASE("document: revision grows with every change", "[editor][document]")
{
    Document doc;
    const uint64_t first = doc.Revision();
    doc.Load("a");
    const uint64_t loaded = doc.Revision();
    doc.Insert(0, "b");
    const uint64_t edited = doc.Revision();
    doc.Undo();
    CHECK(first < loaded);
    CHECK(loaded < edited);
    CHECK(edited < doc.Revision());
}

TEST_CASE("document: columns count code points and tabs", "[editor][document]")
{
    using D = Document;
    const std::string line = "a\t\xC3\xA9z";
    CHECK(D::ColumnOf(line, 0, 4) == 0);
    CHECK(D::ColumnOf(line, 1, 4) == 1);
    CHECK(D::ColumnOf(line, 2, 4) == 4);
    CHECK(D::ColumnOf(line, 4, 4) == 5);
    CHECK(D::ColumnOf(line, line.size(), 4) == 6);
    CHECK(D::ByteAtColumn(line, 0, 4) == 0);
    CHECK(D::ByteAtColumn(line, 2, 4) == 1);
    CHECK(D::ByteAtColumn(line, 4, 4) == 2);
    CHECK(D::ByteAtColumn(line, 5, 4) == 4);
    CHECK(D::ByteAtColumn(line, 99, 4) == line.size());
    CHECK(D::NextBoundary(line, 2) == 4);
    CHECK(D::PrevBoundary(line, 4) == 2);
    CHECK(D::PrevBoundary(line, 0) == 0);
    CHECK(D::NextBoundary(line, line.size()) == line.size());
}

TEST_CASE("document: random edits match a string model", "[editor][document]")
{
    std::mt19937 rng(12345);
    Document doc;
    doc.Load("seed\ntext\n");
    std::string model = "seed\ntext\n";
    for (int step = 0; step < 100000; ++step)
    {
        const size_t pick = rng() % 10;
        if (pick < 5 || model.empty())
        {
            const size_t at = rng() % (model.size() + 1);
            const std::string text = Random(rng, rng() % 6 + 1);
            doc.Insert(at, text);
            model.insert(at, text);
        }
        else
        {
            const size_t at = rng() % model.size();
            const size_t length = rng() % 8 + 1;
            doc.Erase(at, length);
            model.erase(at, length);
        }
        if (step % 500 == 0)
        {
            CheckLines(doc, model);
            REQUIRE(doc.Text() == model);
            const size_t line = rng() % ModelLines(model);
            REQUIRE(doc.LineText(line) == ModelLine(model, line));
            const size_t probe = rng() % (model.size() + 1);
            size_t expected = 0;
            for (size_t i = 0; i < probe; ++i)
                expected += model[i] == '\n';
            REQUIRE(doc.LineOf(probe) == expected);
        }
    }
    CheckLines(doc, model);
    REQUIRE(doc.Text() == model);
    const size_t a = rng() % model.size();
    REQUIRE(doc.Substr(a, 50) == model.substr(a, 50));
}

TEST_CASE("document: undo and redo round trip a random history", "[editor][document]")
{
    std::mt19937 rng(777);
    Document doc;
    doc.Load("start\n");
    std::vector<std::string> states{doc.Text()};
    for (int step = 0; step < 2000; ++step)
    {
        const std::string before = doc.Text();
        const size_t pick = rng() % 4;
        if (pick == 0 || before.empty())
            doc.Insert(rng() % (before.size() + 1), Random(rng, rng() % 5 + 1));
        else if (pick == 1)
            doc.Erase(rng() % before.size(), rng() % 5 + 1);
        else if (pick == 2)
        {
            const size_t at = rng() % before.size();
            const size_t length = rng() % 4 + 1;
            const std::string text = Random(rng, 3);
            if (doc.Substr(at, length) != text)
                doc.Replace(at, length, text);
        }
        else
        {
            doc.BeginGroup();
            doc.Insert(0, "g");
            doc.Insert(doc.Size(), "h");
            doc.EndGroup();
        }
        if (doc.Text() != before)
            states.push_back(doc.Text());
    }
    CHECK(doc.Text() == states.back());
    size_t index = states.size() - 1;
    while (doc.CanUndo())
    {
        doc.Undo();
        REQUIRE(index > 0);
        --index;
        REQUIRE(doc.Text() == states[index]);
    }
    CHECK(index == 0);
    while (doc.CanRedo())
    {
        doc.Redo();
        ++index;
        REQUIRE(doc.Text() == states[index]);
    }
    CHECK(index == states.size() - 1);
}

TEST_CASE("document: large documents stay fast enough", "[editor][document][performance]")
{
    using Clock = std::chrono::steady_clock;
    for (const size_t megabytes : {size_t{1}, size_t{10}})
    {
        std::string text;
        const std::string line = "int value = compute(alpha, beta); // sample line of code\n";
        while (text.size() < megabytes * 1024 * 1024)
            text += line;
        const auto begin = Clock::now();
        Document doc;
        doc.Load(text);
        CHECK(doc.LineCount() == text.size() / line.size() + 1);
        std::mt19937 rng(1);
        for (int i = 0; i < 200; ++i)
        {
            const size_t at = rng() % doc.Size();
            doc.Insert(at, "xyz", Document::Kind::Typing);
            doc.Erase(rng() % doc.Size(), 5);
            const size_t l = rng() % doc.LineCount();
            REQUIRE(doc.LineOf(doc.LineStart(l)) == l);
        }
        for (int i = 0; i < 100; ++i)
            doc.Undo();
        const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
        CHECK(seconds < 30.0);
        CHECK(doc.Substr(0, line.size()) == line);
    }
}
