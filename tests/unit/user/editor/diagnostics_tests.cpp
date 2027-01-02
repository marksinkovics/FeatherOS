#include <catch2/catch_test_macros.hpp>

#include "user/editor/builder.h"
#include "user/editor/diagnostics.h"

#include <map>
#include <set>
#include <string>

using namespace FeatherOS::Editor;

namespace
{

Diagnostic One(const std::string& line, const std::string& folder = "/p")
{
    Diagnostic diagnostic;
    REQUIRE(ParseDiagnostic(line, folder, &diagnostic));
    return diagnostic;
}

} // namespace

TEST_CASE("diagnostics: clang error with line and column", "[editor][diagnostics]")
{
    const Diagnostic d = One("main.c:5:12: error: expected ';' after expression");
    CHECK(d.file == "/p/main.c");
    CHECK(d.line == 5);
    CHECK(d.column == 12);
    CHECK(d.severity == Severity::Error);
    CHECK(d.message == "expected ';' after expression");
}

TEST_CASE("diagnostics: gcc warning, fatal error and absolute path", "[editor][diagnostics]")
{
    const Diagnostic w = One("/src/a.c:10:3: warning: unused variable 'x' [-Wunused-variable]");
    CHECK(w.file == "/src/a.c");
    CHECK(w.severity == Severity::Warning);
    CHECK(w.message == "unused variable 'x' [-Wunused-variable]");
    const Diagnostic f = One("src/a.c:1:10: fatal error: 'nope.h' file not found");
    CHECK(f.file == "/p/src/a.c");
    CHECK(f.severity == Severity::Error);
    CHECK(f.message == "'nope.h' file not found");
}

TEST_CASE("diagnostics: note, remark and a line without a column", "[editor][diagnostics]")
{
    CHECK(One("a.c:3:1: note: previous definition is here").severity == Severity::Note);
    CHECK(One("a.c:3:1: remark: inlined").severity == Severity::Note);
    const Diagnostic d = One("a.c:7: error: stray '#' in program");
    CHECK(d.line == 7);
    CHECK(d.column == 0);
}

TEST_CASE("diagnostics: paths with dots are resolved against the folder", "[editor][diagnostics]")
{
    CHECK(One("./a.c:1:1: error: x", "/w/proj").file == "/w/proj/a.c");
    CHECK(One("../lib/b.c:2:2: error: x", "/w/proj").file == "/w/lib/b.c");
    CHECK(One("sub/../c.c:2:2: error: x", "/w/proj").file == "/w/proj/c.c");
    CHECK(ResolvePath("/a", "/b//c/./d") == "/b/c/d");
    CHECK(ResolvePath("/a", "../../..") == "/");
}

TEST_CASE("diagnostics: swiftc error", "[editor][diagnostics]")
{
    const Diagnostic d = One("/p/Sources/main.swift:4:7: error: cannot find 'foo' in scope");
    CHECK(d.file == "/p/Sources/main.swift");
    CHECK(d.line == 4);
    CHECK(d.column == 7);
    CHECK(d.message == "cannot find 'foo' in scope");
}

TEST_CASE("diagnostics: tools that name no file", "[editor][diagnostics]")
{
    const Diagnostic l = One("ld.lld: error: undefined symbol: foo");
    CHECK(l.file.empty());
    CHECK(l.line == 0);
    CHECK(l.message == "undefined symbol: foo");
    CHECK(One("clang: error: no such file or directory: 'x.c'").file.empty());
    CHECK(One("ninja: error: loading 'build.ninja': No such file or directory").file.empty());
    CHECK(One("ld.lld: warning: cannot find entry symbol _start").severity == Severity::Warning);
}

TEST_CASE("diagnostics: lines that are not diagnostics", "[editor][diagnostics]")
{
    Diagnostic d;
    for (const char* line :
         {"", "[1/3] CC main.o", "FAILED: main.o", "error: no colon before",
          "In file included from a.c:2:", "    5 |   int x = ;", "      |           ^",
          ">>> referenced by main.c:5", "make: *** [Makefile:3: all] Error 1", "hello: world",
          ": error: x", "1 error generated."})
    {
        INFO(line);
        CHECK_FALSE(ParseDiagnostic(line, "/p", &d));
    }
}

TEST_CASE("diagnostics: ninja progress and failure lines", "[editor][diagnostics]")
{
    size_t done = 0;
    size_t total = 0;
    REQUIRE(ParseProgress("[12/34] CC src/foo.o", &done, &total));
    CHECK(done == 12);
    CHECK(total == 34);
    CHECK_FALSE(ParseProgress("[x/3] y", &done, &total));
    CHECK_FALSE(ParseProgress("[1/3 y", &done, &total));
    CHECK_FALSE(ParseProgress("a [1/3]", &done, &total));
    CHECK(Classify("[1/2] CC a.o") == LineKind::Progress);
    CHECK(Classify("FAILED: a.o") == LineKind::Failed);
    CHECK(Classify("ninja: build stopped: subcommand failed.") == LineKind::Failed);
    CHECK(Classify("a.c:1:1: error: x") == LineKind::Error);
    CHECK(Classify("a.c:1:1: warning: x") == LineKind::Warning);
    CHECK(Classify("a.c:1:1: note: x") == LineKind::Note);
    CHECK(Classify("hello") == LineKind::Plain);
}

TEST_CASE("diagnostics: colour codes are ignored", "[editor][diagnostics]")
{
    const std::string coloured = "\x1b[1m\x1b[31mmain.c:2:3: error: \x1b[0mboom\x1b[0m\n";
    CHECK(StripAnsi(coloured) == "main.c:2:3: error: boom\n");
    const auto found = ParseOutput(coloured, "/p");
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "/p/main.c");
    CHECK(found[0].message == "boom");
    CHECK(StripAnsi("a\x1b") == "a");
    CHECK(StripAnsi("\x1b[") == "");
}

TEST_CASE("diagnostics: a whole ninja and clang output", "[editor][diagnostics]")
{
    const std::string text = "[1/3] CC main.o\r\n"
                             "FAILED: main.o\n"
                             "cc -c main.c -o main.o\n"
                             "main.c:5:12: error: expected ';' after expression\n"
                             "    5 |     return 0\n"
                             "      |             ^\n"
                             "      |             ;\n"
                             "main.c:3:9: warning: unused variable 'y' [-Wunused-variable]\n"
                             "main.c:2:1: note: declared here\n"
                             "2 warnings and 1 error generated.\n"
                             "ninja: build stopped: subcommand failed.\n";
    const auto found = ParseOutput(text, "/p");
    REQUIRE(found.size() == 3);
    CHECK(found[0].severity == Severity::Error);
    CHECK(found[1].severity == Severity::Warning);
    CHECK(found[2].severity == Severity::Note);
    CHECK(found[2].line == 2);
}

TEST_CASE("diagnostics: gcc, swiftc and lld samples", "[editor][diagnostics]")
{
    const std::string text = "In file included from a.c:1:\n"
                             "./b.h:4:2: error: unknown type name 'foo'\n"
                             "a.c: In function 'main':\n"
                             "a.c:9:5: warning: implicit declaration of function 'puts' "
                             "[-Wimplicit-function-declaration]\n"
                             "ld.lld: error: undefined symbol: Twice\n"
                             ">>> referenced by main.c:6\n"
                             "/p/s.swift:1:1: error: expected declaration\n"
                             "/p/s.swift:1:1: note: in a note\n";
    const auto found = ParseOutput(text, "/p");
    REQUIRE(found.size() == 5);
    CHECK(found[0].file == "/p/b.h");
    CHECK(found[1].line == 9);
    CHECK(found[2].file.empty());
    CHECK(found[3].file == "/p/s.swift");
}

TEST_CASE("builder: backend detection order", "[editor][builder]")
{
    auto plan = [](std::set<std::string> files)
    {
        return DetectBackend("/p",
                             [files](const std::string& path) { return files.count(path) != 0; });
    };
    BuildPlan p = plan({"/p/build.ninja", "/p/Makefile", "/p/feather.build", "/p/CMakeLists.txt"});
    CHECK(p.backend == Backend::Ninja);
    CHECK(p.Chip() == "ninja . build.ninja");
    CHECK(p.argv == std::vector<std::string>{"ninja", "-C", "/p"});
    p = plan({"/p/Makefile", "/p/feather.build", "/p/CMakeLists.txt"});
    CHECK(p.backend == Backend::Make);
    CHECK(p.argv == std::vector<std::string>{"make", "-C", "/p"});
    p = plan({"/p/feather.build", "/p/CMakeLists.txt"});
    CHECK(p.backend == Backend::Feather);
    CHECK_FALSE(p.Runnable());
    p = plan({"/p/CMakeLists.txt"});
    CHECK(p.backend == Backend::CMake);
    CHECK(p.Runnable());
    CHECK(p.Chip() == "cmake . CMakeLists.txt");
    CHECK(p.prepare ==
          std::vector<std::string>{"cmake", "-G", "Ninja", "-S", "/p", "-B", "/p/build",
                                   "-DCMAKE_BUILD_TYPE=Debug",
                                   "-DCMAKE_C_FLAGS_DEBUG=-O0 -g -fno-omit-frame-pointer",
                                   "-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g "
                                   "-fno-omit-frame-pointer",
                                   "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"});
    CHECK(p.argv == std::vector<std::string>{"ninja", "-C", "/p/build"});
    CHECK(p.directory == "/p/build");
    CHECK(p.clean_path == "/p/build");
    p = plan({});
    CHECK(p.backend == Backend::None);
    CHECK(p.Chip() == "nothing to build in /p");
}

TEST_CASE("builder: cmake configures once and again when CMakeLists.txt is newer",
          "[editor][builder]")
{
    const std::set<std::string> files{"/p/CMakeLists.txt", "/p/build/build.ninja"};
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    bool newer = false;
    auto is_newer = [&](const std::string& path, const std::string& other)
    {
        CHECK(path == "/p/CMakeLists.txt");
        CHECK(other == "/p/build/build.ninja");
        return newer;
    };
    BuildPlan p = DetectBackend("/p", exists, is_newer);
    CHECK(p.prepare.empty());
    CHECK(p.argv == std::vector<std::string>{"ninja", "-C", "/p/build"});
    newer = true;
    p = DetectBackend("/p", exists, is_newer);
    CHECK_FALSE(p.prepare.empty());
    CHECK(DetectBackend("/p", exists).prepare.empty());
}

TEST_CASE("builder: cmake configures a debug build, also over an untyped cache",
          "[editor][builder]")
{
    std::set<std::string> files{"/p/CMakeLists.txt"};
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    std::string cache = "\nCMAKE_BUILD_TYPE:STRING=\n";
    auto read = [&](const std::string& path, std::string* text)
    {
        if (path != "/p/build/CMakeCache.txt")
        {
            return false;
        }
        *text = cache;
        return true;
    };
    const auto debug = [](const BuildPlan& p)
    {
        return std::find(p.prepare.begin(), p.prepare.end(), "-DCMAKE_BUILD_TYPE=Debug") !=
               p.prepare.end();
    };
    CHECK(debug(DetectBackend("/p", exists, {}, read)));
    files.insert("/p/build/build.ninja");
    CHECK(debug(DetectBackend("/p", exists, {}, read)));
    cache = "\nCMAKE_BUILD_TYPE:STRING=Debug\nCMAKE_CXX_FLAGS_DEBUG:STRING=-g\n";
    CHECK(debug(DetectBackend("/p", exists, {}, read)));
    cache = "\nCMAKE_BUILD_TYPE:STRING=Debug\nCMAKE_CXX_FLAGS_DEBUG:STRING=-O0 -g\n";
    CHECK(DetectBackend("/p", exists, {}, read).prepare.empty());
    cache = "\nCMAKE_BUILD_TYPE:STRING=Release\n";
    CHECK(debug(DetectBackend("/p", exists, {}, read)));
}

TEST_CASE("builder: the Release configuration builds apart from the Debug one",
          "[editor][builder]")
{
    std::set<std::string> files{"/p/CMakeLists.txt", "/p/build/build.ninja"};
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    std::string cache = "\nCMAKE_BUILD_TYPE:STRING=Debug\nCMAKE_CXX_FLAGS_DEBUG:STRING=-O0 -g\n";
    auto read = [&](const std::string& path, std::string* text)
    {
        if (path != "/p/build-release/CMakeCache.txt" && path != "/p/build/CMakeCache.txt")
        {
            return false;
        }
        *text = path == "/p/build/CMakeCache.txt" ? cache : "\nCMAKE_BUILD_TYPE:STRING=Release\n";
        return true;
    };
    BuildPlan release = DetectBackend("/p", exists, {}, read, BuildConfig::Release);
    CHECK(release.build_name == "build-release");
    CHECK(release.argv == std::vector<std::string>{"ninja", "-C", "/p/build-release"});
    CHECK(release.clean_path == "/p/build-release");
    const auto has = [&](const std::string& word)
    { return std::find(release.prepare.begin(), release.prepare.end(), word) != release.prepare.end(); };
    CHECK(has("-DCMAKE_BUILD_TYPE=Release"));
    CHECK(has("-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG"));
    CHECK_FALSE(has("-DCMAKE_BUILD_TYPE=Debug"));
    files.insert("/p/build-release/build.ninja");
    CHECK(DetectBackend("/p", exists, {}, read, BuildConfig::Release).prepare.empty());
    CHECK(DetectBackend("/p", exists, {}, read).prepare.empty());
    CHECK(DetectBackend("/p", exists, {}, read).build_name == "build");
    CHECK(release.ConfigLine() == "Configuration: Release (build-release/)");

    const std::set<std::string> ninja{"/p/build.ninja"};
    BuildPlan other = DetectBackend(
        "/p", [&](const std::string& path) { return ninja.count(path) != 0; }, {}, {},
        BuildConfig::Release);
    CHECK(other.build_name.empty());
    CHECK(other.ConfigLabel() == "Release (ninja builds as build.ninja says)");
    CHECK(DetectBackend("/p", [&](const std::string& path) { return ninja.count(path) != 0; })
              .ConfigLabel() == "Debug");
}

TEST_CASE("builder: config names", "[editor][builder]")
{
    CHECK(ParseConfig("Release\n") == BuildConfig::Release);
    CHECK(ParseConfig("  release ") == BuildConfig::Release);
    CHECK(ParseConfig("Debug") == BuildConfig::Debug);
    CHECK(ParseConfig("junk") == BuildConfig::Debug);
    CHECK(ParseConfig("") == BuildConfig::Debug);
    CHECK(std::string(ConfigName(BuildConfig::Release)) == "Release");
}

TEST_CASE("builder: the run target follows the configuration", "[editor][builder]")
{
    std::set<std::string> files{"/p/CMakeLists.txt", "/p/build-release/build.ninja"};
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    std::string run;
    auto read = [&](const std::string& path, std::string* text)
    {
        if (path == "/p/.code/run" && !run.empty())
        {
            *text = run;
            return true;
        }
        if (path == "/p/build-release/build.ninja")
        {
            *text = "build hello: CXX_EXECUTABLE_LINKER__hello_Release a.o\n";
            return true;
        }
        return false;
    };
    CHECK(ResolveRunTarget("/p", read, exists, BuildConfig::Release).argv ==
          std::vector<std::string>{"/p/build-release/hello"});
    CHECK(ResolveRunTarget("/p", read, exists).error == "no run target: create .code/run");
    run = "build/hello\n";
    CHECK(ResolveRunTarget("/p", read, exists, BuildConfig::Release).argv ==
          std::vector<std::string>{"/p/build-release/hello"});
    CHECK(ResolveRunTarget("/p", read, exists).argv == std::vector<std::string>{"/p/build/hello"});
    files.insert("/p/build.ninja");
    CHECK(ResolveRunTarget("/p", read, exists, BuildConfig::Release).argv ==
          std::vector<std::string>{"/p/build/hello"});
}

TEST_CASE("builder: run target of a cmake project", "[editor][builder]")
{
    std::map<std::string, std::string> files;
    auto read = [&](const std::string& path, std::string* text)
    {
        const auto it = files.find(path);
        if (it == files.end())
        {
            return false;
        }
        *text = it->second;
        return true;
    };
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    files["/p/build/build.ninja"] =
        "build libutil.a: CXX_STATIC_LIBRARY_LINKER__util_Debug util.o\n"
        "build tools/gen: CXX_EXECUTABLE_LINKER__gen_Debug gen.o\n"
        "build app: CXX_EXECUTABLE_LINKER__app_Debug main.o | libutil.a\n";
    CHECK(ResolveRunTarget("/p", read, exists).argv ==
          std::vector<std::string>{"/p/build/tools/gen"});
    files["/p/.code/run"] = "build/app\n";
    CHECK(ResolveRunTarget("/p", read, exists).argv == std::vector<std::string>{"/p/build/app"});
}

TEST_CASE("builder: run target", "[editor][builder]")
{
    std::map<std::string, std::string> files;
    auto read = [&](const std::string& path, std::string* text)
    {
        const auto it = files.find(path);
        if (it == files.end())
        {
            return false;
        }
        *text = it->second;
        return true;
    };
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    CHECK(ResolveRunTarget("/p", read, exists).error == "no run target: create .code/run");
    files["/p/.code/target"] = "app\n";
    CHECK(ResolveRunTarget("/p", read, exists).error == "no run target: create .code/run");
    files["/p/app"] = "";
    CHECK(ResolveRunTarget("/p", read, exists).argv == std::vector<std::string>{"/p/app"});
    files["/p/.code/run"] = "./app  -v  x\nignored\n";
    CHECK(ResolveRunTarget("/p", read, exists).argv ==
          std::vector<std::string>{"/p/app", "-v", "x"});
    files["/p/.code/run"] = "echo hi";
    CHECK(ResolveRunTarget("/p", read, exists).argv == std::vector<std::string>{"echo", "hi"});
}

TEST_CASE("builder: run target from a Makefile, build.ninja or hello", "[editor][builder]")
{
    std::map<std::string, std::string> files;
    auto read = [&](const std::string& path, std::string* text)
    {
        const auto it = files.find(path);
        if (it == files.end())
        {
            return false;
        }
        *text = it->second;
        return true;
    };
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    files["/p/hello"] = "";
    auto target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/hello"});
    CHECK(target.label == "hello");
    files["/p/build.ninja"] = "rule cxx\n  command = c++ $in -o $out\nbuild tool: cxx a.cpp\n";
    files["/p/tool"] = "";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/tool"});
    CHECK(target.label == "build.ninja: tool");
    files["/p/Makefile"] =
        "CXX = c++\nall: app\napp: a.cpp\n\t$(CXX) a.cpp -o app\nclean:\n\trm app\n";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/tool"});
    files["/p/app"] = "";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/app"});
    CHECK(target.label == "Makefile: app");
    files["/p/Makefile"] += "run: app\n\t./app\n";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"make", "run"});
    files["/p/.code/run"] = "./hello\n";
    CHECK(ResolveRunTarget("/p", read, exists).label == ".code/run");
}

TEST_CASE("builder: run target in a build folder", "[editor][builder]")
{
    std::map<std::string, std::string> files;
    auto read = [&](const std::string& path, std::string* text)
    {
        const auto it = files.find(path);
        if (it == files.end())
        {
            return false;
        }
        *text = it->second;
        return true;
    };
    auto exists = [&](const std::string& path) { return files.count(path) != 0; };
    files["/p/Makefile"] =
        "build/hello: main.cpp\n\tmkdir -p build\n\tc++ main.cpp -o build/hello\n"
        "clean:\n\trm -rf build/hello\n";
    CHECK_FALSE(ResolveRunTarget("/p", read, exists).error.empty());
    files["/p/build/hello"] = "";
    auto target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/build/hello"});
    CHECK(target.label == "Makefile: build/hello");
    files.erase("/p/Makefile");
    files["/p/build.ninja"] =
        "rule cxx\n  command = c++ $in -o $out\nbuild build/hello: cxx main.cpp\n";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/build/hello"});
    files["/p/.code/run"] = "build/hello\n";
    target = ResolveRunTarget("/p", read, exists);
    CHECK(target.argv == std::vector<std::string>{"/p/build/hello"});
    CHECK(target.label == ".code/run");
}
