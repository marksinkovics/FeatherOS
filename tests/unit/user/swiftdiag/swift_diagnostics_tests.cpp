#include <catch2/catch_test_macros.hpp>

#include "user/swiftdiag/swift_diagnostics.h"

#include <string>

using namespace FeatherOS::SwiftDiag;

namespace
{

// Captured from swift-frontend -typecheck -diagnostic-style=llvm (Swift 6.x, host).
const std::string TwoFiles =
    R"swift(e.swift:3:1: error: expressions are not allowed at the top level
take(Box(v: "s"))
^
a.swift:4:17: error: cannot convert value of type 'Int' to specified type 'String'
let s: String = add(1, 2)
                ^~~~~~~~~
a.swift:5:9: error: cannot find 'undefinedName' in scope
let q = undefinedName + 1
        ^~~~~~~~~~~~~
a.swift:8:14: error: missing argument for parameter #2 in call
let r = add(1)
             ^
             , <#Int#>
a.swift:2:6: note: 'add' declared here
func add(_ a: Int, _ b: Int) -> Int { return a + b }
     ^
a.swift:10:18: error: value of optional type 'Int?' must be unwrapped to a value of type 'Int'
let t: Int = "a" as? Int
                 ^
a.swift:10:18: note: coalesce using '??' to provide a default when the optional value contains 'nil'
let t: Int = "a" as? Int
                 ^
                         ?? <#default value#>
a.swift:10:18: note: force-unwrap using '!' to abort execution if the optional value contains 'nil'
let t: Int = "a" as? Int
                 ^
             (          )!
a.swift:10:18: warning: cast from 'String' to unrelated type 'Int' always fails
let t: Int = "a" as? Int
             ~~~ ^   ~~~
a.swift:7:16: warning: initialization of immutable value 'z' was never used; consider replacing with assignment to '_' or removing it [#NoUsage]
func f() { let z = 3 }
           ~~~~^
           _
a.swift:9:22: error: cannot assign to property: 'p' is a 'let' constant
func g(p: Point) { p.x = 3 }
                   ~ ^
e.swift:3:13: error: cannot convert value of type 'String' to expected argument type 'Int'
take(Box(v: "s"))
            ^
e.swift:4:19: error: value of type 'Box<Int>' has no member 'missing'
let z = Box(v: 1).missing
        ~~~~~~~~~ ^~~~~~~
)swift";

const std::string Parse = R"swift(d.swift:9:1: error: expected expression after operator

^
d.swift:1:8: error: no such module 'NoSuchModule'
import NoSuchModule
       ^
<unknown>:0: note: did you forget to set an SDK using -sdk or SDKROOT?
<unknown>:0: note: use "xcrun swiftc" to select the default macOS SDK installed with Xcode
)swift";

const std::string Missing =
    R"swift(<unknown>:0: error: error opening input file 'nonexistent.swift' (No such file or directory)
)swift";

const std::string Conformance =
    R"swift(c.swift:10:7: error: type 'D' does not conform to protocol 'Hashable'
class D: Hashable {}
      ^
c.swift:10:7: note: automatic synthesis of 'Hashable' is not supported for class declarations
class D: Hashable {}
      ^
c.swift:10:7: error: type 'D' does not conform to protocol 'Equatable'
class D: Hashable {}
      ^
c.swift:10:7: note: automatic synthesis of 'Equatable' is not supported for class declarations
class D: Hashable {}
      ^
Swift.==:1:24: note: candidate would match if 'D' conformed to 'RawRepresentable'
@inlinable public func == <T>(lhs: T, rhs: T) -> Bool where T : RawRepresentable, T.RawValue : Equatable
                       ^
Swift.FloatingPoint.==:2:20: note: candidate would match if 'D' conformed to 'FloatingPoint'
public static func == (lhs: Self, rhs: Self) -> Bool}
                   ^
Swift.BinaryInteger.==:2:20: note: candidate would match if 'D' conformed to 'BinaryInteger'
public static func == <Other>(lhs: Self, rhs: Other) -> Bool where Other : BinaryInteger}
                   ^
Swift._Pointer.==:2:20: note: candidate would match if 'D' conformed to '_Pointer'
public static func == (lhs: Self, rhs: Self) -> Bool}
                   ^
Swift._Pointer.==:2:31: note: candidate would match if 'D' conformed to '_Pointer'
@inlinable public static func == <Other>(lhs: Self, rhs: Other) -> Bool where Other : _Pointer}
                              ^
Swift.Strideable.==:2:31: note: candidate would match if 'D' conformed to 'Strideable'
@inlinable public static func == (x: Self, y: Self) -> Bool}
                              ^
Swift.StringProtocol.==:2:31: note: candidate would match if 'D' conformed to 'StringProtocol'
@inlinable public static func == <RHS>(lhs: Self, rhs: RHS) -> Bool where RHS : StringProtocol}
                              ^
Swift.SIMD.==:2:20: note: candidate would match if 'D' conformed to 'SIMD'
public static func == (a: Self, b: Self) -> Bool}
                   ^
c.swift:10:7: note: add stubs for conformance
class D: Hashable {}
      ^
Swift.Equatable.==:2:13: note: protocol requires function '==' with type '(borrowing D, borrowing D) -> Bool'
static func == (lhs: borrowing Self, rhs: borrowing Self) -> Bool}
            ^
c.swift:12:14: error: missing argument for parameter #2 in call
let r = add(1)
             ^
             , <#Int#>
c.swift:11:6: note: 'add' declared here
func add(_ a: Int, _ b: Int) -> Int { return a + b }
     ^
c.swift:13:20: error: extra argument in call
let r2 = add(1, 2, 3)
            ~~~~~~~^~
c.swift:14:18: error: value of optional type 'Int?' must be unwrapped to a value of type 'Int'
let t: Int = "a" as? Int
                 ^
c.swift:14:18: note: coalesce using '??' to provide a default when the optional value contains 'nil'
let t: Int = "a" as? Int
                 ^
                         ?? <#default value#>
c.swift:14:18: note: force-unwrap using '!' to abort execution if the optional value contains 'nil'
let t: Int = "a" as? Int
                 ^
             (          )!
c.swift:14:18: warning: cast from 'String' to unrelated type 'Int' always fails
let t: Int = "a" as? Int
             ~~~ ^   ~~~
c.swift:5:11: error: value of optional type 'Int?' must be unwrapped to a value of type 'Int'
    print(o + 1)
          ^
c.swift:5:11: note: coalesce using '??' to provide a default when the optional value contains 'nil'
    print(o + 1)
          ^
          ( ?? <#default value#>)
c.swift:5:11: note: force-unwrap using '!' to abort execution if the optional value contains 'nil'
    print(o + 1)
          ^
           !
c.swift:7:7: error: value of type 'String' has no member 'foo'
    s.foo()
    ~ ^~~
)swift";

} // namespace

TEST_CASE("swift diagnostics: errors, warnings and notes of two files", "[swiftdiag]")
{
    const std::vector<SwiftDiagnostic> found = ParseSwiftDiagnostics(TwoFiles);
    REQUIRE(found.size() == 10);

    CHECK(found[0].file == "e.swift");
    CHECK(found[0].line == 3);
    CHECK(found[0].column == 1);
    CHECK(found[0].severity == Severity::Error);
    CHECK(found[0].message == "expressions are not allowed at the top level");
    CHECK(found[0].sourceLine == "take(Box(v: \"s\"))");

    CHECK(found[1].file == "a.swift");
    CHECK(found[1].line == 4);
    CHECK(found[1].column == 17);
    CHECK(found[1].length == 9);
    CHECK(found[1].message == "cannot convert value of type 'Int' to specified type 'String'");

    CHECK(found[3].message == "missing argument for parameter #2 in call");
    REQUIRE(found[3].fixits.size() == 1);
    CHECK(found[3].fixits[0].text == ", <#Int#>");
    CHECK(found[3].fixits[0].column == 14);
    REQUIRE(found[3].notes.size() == 1);
    CHECK(found[3].notes[0].line == 2);
    CHECK(found[3].notes[0].column == 6);
    CHECK(found[3].notes[0].message == "'add' declared here");

    CHECK(found[4].severity == Severity::Error);
    REQUIRE(found[4].notes.size() == 2);
    CHECK(found[4].notes[0].message.rfind("coalesce using", 0) == 0);
    REQUIRE(found[4].notes[0].fixits.size() == 1);
    CHECK(found[4].notes[0].fixits[0].text == "?? <#default value#>");
    CHECK(found[4].notes[1].message.rfind("force-unwrap using", 0) == 0);

    CHECK(found[5].severity == Severity::Warning);
    CHECK(found[5].notes.empty());
    CHECK(found[6].severity == Severity::Warning);
    CHECK(found[6].line == 7);
    REQUIRE(found[6].fixits.size() == 1);
    CHECK(found[6].fixits[0].text == "_");
    CHECK(found[8].file == "e.swift");
    CHECK(found[9].message == "value of type 'Box<Int>' has no member 'missing'");
}

TEST_CASE("swift diagnostics: an empty source line and notes without a column", "[swiftdiag]")
{
    const std::vector<SwiftDiagnostic> found = ParseSwiftDiagnostics(Parse);
    REQUIRE(found.size() == 2);
    CHECK(found[0].file == "d.swift");
    CHECK(found[0].line == 9);
    CHECK(found[0].column == 1);
    CHECK(found[0].sourceLine.empty());
    CHECK(found[1].message == "no such module 'NoSuchModule'");
    CHECK(found[1].sourceLine == "import NoSuchModule");
    REQUIRE(found[1].notes.size() == 2);
    CHECK(found[1].notes[0].file == "<unknown>");
    CHECK(found[1].notes[0].line == 0);
    CHECK(found[1].notes[0].message == "did you forget to set an SDK using -sdk or SDKROOT?");
}

TEST_CASE("swift diagnostics: no position", "[swiftdiag]")
{
    const std::vector<SwiftDiagnostic> found = ParseSwiftDiagnostics(Missing);
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "<unknown>");
    CHECK(found[0].line == 0);
    CHECK(found[0].message ==
          "error opening input file 'nonexistent.swift' (No such file or directory)");

    const std::vector<SwiftDiagnostic> bare = ParseSwiftDiagnostics("error: unable to load\n");
    REQUIRE(bare.size() == 1);
    CHECK(bare[0].file.empty());
    CHECK(bare[0].message == "unable to load");
}

TEST_CASE("swift diagnostics: notes that name stdlib declarations stay attached", "[swiftdiag]")
{
    const std::vector<SwiftDiagnostic> found = ParseSwiftDiagnostics(Conformance);
    REQUIRE(!found.empty());
    CHECK(found[0].message == "type 'D' does not conform to protocol 'Hashable'");
    REQUIRE(found[0].notes.size() == 1);
    CHECK(found[1].message == "type 'D' does not conform to protocol 'Equatable'");
    bool library = false;
    for (const SwiftNote& note : found[1].notes)
    {
        library = library || note.file == "Swift.==";
    }
    CHECK(library);
    size_t errors = 0;
    for (const SwiftDiagnostic& diagnostic : found)
    {
        errors += diagnostic.severity == Severity::Error ? 1 : 0;
        CHECK(diagnostic.severity != Severity::Note);
    }
    CHECK(errors >= 6);
}

TEST_CASE("swift diagnostics: ignores other lines and handles CRLF", "[swiftdiag]")
{
    const std::string text = "[1/2] Compiling main.swift\r\n"
                             "main.swift:3:5: warning: variable 'x' was never mutated\r\n"
                             "var x = 1\r\n"
                             "    ^\r\n"
                             "ninja: build stopped\r\n";
    const std::vector<SwiftDiagnostic> found = ParseSwiftDiagnostics(text);
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "main.swift");
    CHECK(found[0].severity == Severity::Warning);
    CHECK(found[0].sourceLine == "var x = 1");
    CHECK(ParseSwiftDiagnostics("").empty());
}
