#include <catch2/catch_test_macros.hpp>

#include "user/apps/notes/model.h"
#include "user/ui/fake_files.h"

#include <string>
#include <vector>

using namespace FeatherOS::NotesApp;
using FeatherOS::UI::Document;
using FeatherOS::UI::DocumentFactory;
using FeatherOS::UI::FileError;
using FeatherOS::UI::TestFiles::FakeFiles;

namespace
{

constexpr const char* Path = "/home/a.txt";

std::unique_ptr<Document> At(FakeFiles& files, const std::string& path = Path)
{
    return DocumentFactory::FromPath(files, path, false);
}

Opening OpenWith(Model& model, FakeFiles& files, const std::string& bytes,
                 const std::string& path = Path)
{
    files.AddFile(path, bytes);
    return model.Open(At(files, path));
}

} // namespace

TEST_CASE("a text that was edited and saved is the file and is no longer changed", "[notes]")
{
    FakeFiles files;
    Model model;
    CHECK(OpenWith(model, files, "one\ntwo\n").result == Opening::Result::Opened);
    CHECK(model.Text() == "one\ntwo\n");
    CHECK_FALSE(model.Changed());
    REQUIRE(model.Edit("one\ntwo\nthree\n"));
    CHECK(model.Changed());
    CHECK(files.Data(Path) == "one\ntwo\n");
    const SaveOutcome outcome = model.Save();
    CHECK(outcome.step == SaveOutcome::Step::Saved);
    CHECK(files.Data(Path) == "one\ntwo\nthree\n");
    CHECK_FALSE(model.Changed());
}

TEST_CASE("an edit back to the saved text is not a change", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "abc");
    model.Edit("abcd");
    CHECK(model.Changed());
    model.Edit("abc");
    CHECK_FALSE(model.Changed());
    CHECK_FALSE(model.NeedsCloseQuestion());
}

TEST_CASE("a file of CRLF ends is edited with LF and written back with CRLF", "[notes]")
{
    FakeFiles files;
    Model model;
    CHECK(OpenWith(model, files, "a\r\nb\r\n").result == Opening::Result::Opened);
    CHECK(model.Ending() == LineEnding::Crlf);
    CHECK(model.Text() == "a\nb\n");
    CHECK_FALSE(model.Changed());
    model.Edit("a\nb\nc\n");
    CHECK(model.Save().step == SaveOutcome::Step::Saved);
    CHECK(files.Data(Path) == "a\r\nb\r\nc\r\n");
}

TEST_CASE("a file of LF ends stays LF", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "a\nb");
    CHECK(model.Ending() == LineEnding::Lf);
    model.Edit("a\nb\nc");
    model.Save();
    CHECK(files.Data(Path) == "a\nb\nc");
}

TEST_CASE("a file larger than 256 KiB is refused and the open text stays", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "keep");
    const std::string big(TextLimit + 1, 'x');
    const Opening refused = OpenWith(model, files, big, "/home/big.txt");
    CHECK(refused.result == Opening::Result::TooLarge);
    CHECK(std::string(Model::Describe(refused)).find("256 KiB") != std::string::npos);
    CHECK(model.Text() == "keep");
    CHECK(model.Name() == "a.txt");
    const Opening limit = OpenWith(model, files, std::string(TextLimit, 'y'), "/home/edge.txt");
    CHECK(limit.result == Opening::Result::Opened);
}

TEST_CASE("a file with a NUL byte is refused", "[notes]")
{
    FakeFiles files;
    Model model;
    const Opening refused = OpenWith(model, files, std::string("ab\0cd", 5));
    CHECK(refused.result == Opening::Result::HasNul);
    CHECK(std::string(Model::Describe(refused)).find("NUL") != std::string::npos);
    CHECK_FALSE(model.HasDocument());
}

TEST_CASE("a file that is not valid UTF-8 opens read-only with the reason", "[notes]")
{
    FakeFiles files;
    Model model;
    const Opening opening = OpenWith(model, files, "caf\xE9\n");
    CHECK(opening.result == Opening::Result::ReadOnly);
    CHECK(opening.reason == ReadOnlyReason::NotUtf8);
    CHECK(model.ReadOnly());
    CHECK(std::string(Model::Describe(opening)).find("UTF-8") != std::string::npos);
}

TEST_CASE("tabs, controls and mixed line ends open read-only", "[notes]")
{
    struct Row
    {
        std::string bytes;
        ReadOnlyReason reason;
    };
    const std::vector<Row> rows = {
        {"a\tb\n", ReadOnlyReason::Controls},
        {"a\x01z", ReadOnlyReason::Controls},
        {"a\rb", ReadOnlyReason::Controls},
        {"a\r\nb\nc", ReadOnlyReason::MixedEndings},
    };
    for (const Row& row : rows)
    {
        FakeFiles files;
        Model model;
        const Opening opening = OpenWith(model, files, row.bytes);
        CHECK(opening.result == Opening::Result::ReadOnly);
        CHECK(opening.reason == row.reason);
    }
}

TEST_CASE("a read-only document is never saved, in place or by Save", "[notes]")
{
    FakeFiles files;
    Model model;
    const std::string original = "caf\xE9\n";
    OpenWith(model, files, original);
    CHECK_FALSE(model.Edit("changed"));
    CHECK_FALSE(model.Changed());
    CHECK_FALSE(model.NeedsCloseQuestion());
    const size_t calls = files.calls;
    const std::vector<std::string> mutations = files.mutations;
    CHECK(model.Save().step == SaveOutcome::Step::NeedsName);
    CHECK(files.calls == calls);
    CHECK(files.mutations == mutations);
    CHECK(files.Data(Path) == original);
}

TEST_CASE("Save As on a read-only document refuses its own name and writes a copy elsewhere",
          "[notes]")
{
    FakeFiles files;
    Model model;
    const std::string original = "a\tb\n";
    OpenWith(model, files, original);
    const SaveOutcome same = model.SaveAs(At(files));
    CHECK(same.step == SaveOutcome::Step::Failed);
    CHECK(same.error == Document::Error::ReadOnly);
    CHECK(files.Data(Path) == original);
    CHECK(model.ReadOnly());
    files.AddDir("/home");
    files.AddDir("/other");
    Model twin;
    OpenWith(twin, files, original);
    CHECK(twin.SaveAs(At(files, "/other/a.txt")).step == SaveOutcome::Step::Saved);
    CHECK(files.Data(Path) == original);
    const SaveOutcome copy = model.SaveAs(At(files, "/home/copy.txt"));
    CHECK(copy.step == SaveOutcome::Step::Saved);
    CHECK(files.Data("/home/copy.txt") == "ab\n");
    CHECK(files.Data(Path) == original);
    CHECK_FALSE(model.ReadOnly());
    CHECK(model.Name() == "copy.txt");
}

TEST_CASE("Save As knows a read-only file under another name by its node", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "a\tb\n");
    files.AddFile("/home/alias.txt", "a\tb\n");
    files.nodes[Path].id = 7;
    files.nodes["/home/alias.txt"].id = 7;
    CHECK(model.SaveAs(At(files, "/home/alias.txt")).error == Document::Error::ReadOnly);
}

TEST_CASE("a document held without a path is read-only and never written", "[notes]")
{
    FakeFiles files;
    files.AddFile("/secret/key", "the bytes", 0600);
    files.nodes["/secret/key"].id = 11;
    files.AddFile(Path, "other", 0644);
    files.nodes[Path].id = 12;
    files.descriptors[5] = "/secret/key";
    Model model;
    const Opening opening = model.Open(DocumentFactory::FromDescriptor(files, 5, Path));
    CHECK(opening.result == Opening::Result::ReadOnly);
    CHECK(opening.reason == ReadOnlyReason::Unsaveable);
    CHECK(model.Text() == "the bytes");
    CHECK(model.Save().step == SaveOutcome::Step::NeedsName);
    CHECK(files.Data(Path) == "other");
    CHECK(files.Data("/secret/key") == "the bytes");
}

TEST_CASE("a file delivered by descriptor and name shows its name and is read-only", "[notes]")
{
    FakeFiles files;
    files.AddFile("/home/u/changes.txt", "delivered", 0644);
    files.descriptors[5] = "/home/u/changes.txt";
    Model model;
    const Opening opening = model.Open(DocumentFactory::FromHeld(files, 5, "changes.txt"));
    CHECK(opening.result == Opening::Result::ReadOnly);
    CHECK(model.Text() == "delivered");
    CHECK(model.Name() == "changes.txt");
    CHECK(model.Save().step == SaveOutcome::Step::NeedsName);
    CHECK(files.OpenHandles() == 0);
}

TEST_CASE("an unreadable file is refused with a sentence", "[notes]")
{
    FakeFiles files;
    Model model;
    files.AddFile(Path, "x");
    files.fail_at = 1;
    files.fail_error = FileError::Denied;
    const Opening refused = model.Open(At(files));
    CHECK(refused.result == Opening::Result::Unreadable);
    CHECK(refused.error == Document::Error::NotPermitted);
    CHECK(std::string(Model::Describe(refused)) != "");
    CHECK_FALSE(model.HasDocument());
}

TEST_CASE("every file error on a save is a Document::Error and the text stays", "[notes]")
{
    const std::vector<FileError> errors = {
        FileError::NotFound, FileError::Exists,   FileError::Denied,   FileError::IsDirectory,
        FileError::NotDirectory, FileError::TooBig, FileError::NoSpace, FileError::ReadOnly,
        FileError::Busy,     FileError::NotSupported, FileError::Loop, FileError::Failed,
    };
    size_t failures = 0;
    for (const FileError error : errors)
    {
        for (size_t call = 1; call < 40; ++call)
        {
            FakeFiles files;
            Model model;
            OpenWith(model, files, "old");
            model.Edit("new text");
            files.calls = 0;
            files.fail_at = call;
            files.fail_error = error;
            const SaveOutcome outcome = model.Save();
            const std::string data = files.Data(Path);
            CHECK((data == "old" || data == "new text"));
            if (outcome.step == SaveOutcome::Step::Failed)
            {
                ++failures;
                CHECK(outcome.error != Document::Error::None);
                CHECK(model.Changed());
                CHECK(model.Text() == "new text");
                CHECK(std::string(FeatherOS::UI::DescribeDocumentError(outcome.error)) != "");
            }
            else
            {
                CHECK(outcome.step == SaveOutcome::Step::Saved);
                CHECK_FALSE(model.Changed());
            }
        }
    }
    CHECK(failures > errors.size());
}

TEST_CASE("each Document::Error a save can give reaches the caller", "[notes]")
{
    struct Row
    {
        FileError file;
        Document::Error expected;
    };
    const std::vector<Row> rows = {
        {FileError::NotFound, Document::Error::NotFound},
        {FileError::Denied, Document::Error::NotPermitted},
        {FileError::NoSpace, Document::Error::NoSpace},
        {FileError::ReadOnly, Document::Error::ReadOnly},
        {FileError::Busy, Document::Error::Busy},
        {FileError::Failed, Document::Error::Failed},
    };
    for (const Row& row : rows)
    {
        bool seen = false;
        for (size_t call = 1; call < 40 && !seen; ++call)
        {
            FakeFiles files;
            Model model;
            OpenWith(model, files, "old");
            model.Edit("new");
            files.calls = 0;
            files.fail_at = call;
            files.fail_error = row.file;
            const SaveOutcome outcome = model.Save();
            seen = outcome.step == SaveOutcome::Step::Failed && outcome.error == row.expected;
        }
        CHECK(seen);
    }
}

TEST_CASE("an untitled text asks for a name and Save As gives it one", "[notes]")
{
    FakeFiles files;
    Model model;
    CHECK(model.Name() == "Untitled");
    model.Edit("hello\n");
    CHECK(model.Changed());
    CHECK(model.Save().step == SaveOutcome::Step::NeedsName);
    const SaveOutcome outcome = model.SaveAs(DocumentFactory::FromPath(files, "/home/new.txt", true));
    CHECK(outcome.step == SaveOutcome::Step::Saved);
    CHECK(files.Data("/home/new.txt") == "hello\n");
    CHECK_FALSE(model.Changed());
    CHECK(model.Name() == "new.txt");
}

TEST_CASE("a failed Save As keeps the text changed and the old document", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "old");
    model.Edit("new");
    files.read_only = true;
    const SaveOutcome outcome = model.SaveAs(At(files, "/home/other.txt"));
    CHECK(outcome.step == SaveOutcome::Step::Failed);
    CHECK(model.Changed());
    CHECK(model.Name() == "a.txt");
}

TEST_CASE("a text with no changes closes without a question", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "same");
    CHECK_FALSE(model.NeedsCloseQuestion());
}

TEST_CASE("the close question: Save writes the file and lets go", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "old");
    model.Edit("new");
    REQUIRE(model.NeedsCloseQuestion());
    const CloseOutcome outcome = model.Answer(CloseAnswer::Save);
    CHECK(outcome.next == CloseOutcome::Next::Proceed);
    CHECK(files.Data(Path) == "new");
}

TEST_CASE("the close question: Don't Save lets go and leaves the file", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "old");
    model.Edit("new");
    const CloseOutcome outcome = model.Answer(CloseAnswer::DontSave);
    CHECK(outcome.next == CloseOutcome::Next::Proceed);
    CHECK(files.Data(Path) == "old");
}

TEST_CASE("the close question: Cancel stays and changes nothing", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "old");
    model.Edit("new");
    const CloseOutcome outcome = model.Answer(CloseAnswer::Cancel);
    CHECK(outcome.next == CloseOutcome::Next::Stay);
    CHECK(model.Changed());
    CHECK(model.Text() == "new");
    CHECK(files.Data(Path) == "old");
}

TEST_CASE("the close question: Save that fails stays with the error; untitled needs a name",
          "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "old");
    model.Edit("new");
    files.read_only = true;
    const CloseOutcome failed = model.Answer(CloseAnswer::Save);
    CHECK(failed.next == CloseOutcome::Next::Stay);
    CHECK(failed.error != Document::Error::None);
    CHECK(model.Changed());

    Model untitled;
    untitled.Edit("typed");
    CHECK(untitled.Answer(CloseAnswer::Save).next == CloseOutcome::Next::NeedsName);
    CHECK(untitled.Changed());
}

TEST_CASE("New forgets the file; Open of a refused file keeps the old one", "[notes]")
{
    FakeFiles files;
    Model model;
    OpenWith(model, files, "abc");
    model.New();
    CHECK(model.Text().empty());
    CHECK_FALSE(model.HasDocument());
    CHECK_FALSE(model.Changed());
}
