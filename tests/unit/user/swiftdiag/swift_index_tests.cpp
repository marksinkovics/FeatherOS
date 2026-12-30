#include <catch2/catch_test_macros.hpp>

#include "user/swiftdiag/swift_index.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace FeatherOS::SwiftDiag;

namespace
{

// Position of the n-th (0-based) occurrence of `needle`, as a 1-based line and column.
struct Spot
{
    uint32_t line = 0;
    uint32_t column = 0;
};

Spot Find(const std::string& text, const std::string& needle, int nth = 0, size_t inside = 0)
{
    size_t at = std::string::npos;
    size_t from = 0;
    for (int i = 0; i <= nth; i++)
    {
        at = text.find(needle, from);
        REQUIRE(at != std::string::npos);
        from = at + 1;
    }
    at += inside;
    Spot spot;
    spot.line = 1;
    size_t lineStart = 0;
    for (size_t i = 0; i < at; i++)
    {
        if (text[i] == '\n')
        {
            spot.line++;
            lineStart = i + 1;
        }
    }
    spot.column = static_cast<uint32_t>(at - lineStart + 1);
    return spot;
}

const Symbol* Named(const std::vector<Symbol>& symbols, const std::string& name, SymbolKind kind)
{
    for (const Symbol& symbol : symbols)
    {
        if (symbol.name == name && symbol.kind == kind)
        {
            return &symbol;
        }
    }
    return nullptr;
}

const std::string Shapes = R"swift(import Foundation

/// func inComment() {}
struct Point<T: Numeric>: Equatable where T: Hashable {
    var x: T
    var y: T = 0, z: T = 1
    static let origin = Point(x: 0, y: 0)

    init(x: T, y: T) {
        self.x = x
        self.y = y
    }

    func moved(by dx: T,
               dy: T = {
                   let unused = 1
                   return 0
               }()) -> Point<T> {
        let next = Point(x: x + dx, y: y + dy)
        return next
    }

    mutating func reset() { x = 0 }

    subscript(index: Int) -> T { index == 0 ? x : y }
    static func == (lhs: Point, rhs: Point) -> Bool { lhs.x == rhs.x }
}

enum Direction: Int, CaseIterable {
    case north = 1, south
    case east(Int), west(distance: Int, label: String)
    indirect case nested(Direction)

    var opposite: Direction {
        switch self {
        case .north: return .south
        case .south: return .north
        case let .east(n): return .west(distance: n, label: "w")
        default: return self
        }
    }
}

protocol Drawable: AnyObject {
    associatedtype Canvas
    var name: String { get }
    func draw(on canvas: Canvas)
}

class Base {
    var id = 1
    func hello() {}
}

final class Derived: Base, Drawable {
    typealias Canvas = Int
    @Published private(set) var title: String = "t"
    @State var count = 0
    let name = "derived"
    override func hello() { super.hello() }
    func draw(on canvas: Int) {
        for (index, item) in [1, 2].enumerated() {
            print(index, item, canvas)
        }
        let values = [1, 2, 3].map { value in value * 2 }
        let more = values.filter { $0 > 1 }
        print(more, "func fake() \(values.count)")
    }
}

extension Point {
    func norm() -> T { x }
}

extension Array where Element == Int {
    var total: Int { reduce(0, +) }
}

struct Outer {
    struct Inner {
        func deep() {}
    }
    func use(_ inner: Inner) { inner.deep() }
}

func free<A, B>(_ a: A, label b: B) -> (A, B) { (a, b) }
let globalValue = 3
var (left, right) = (1, 2)
infix operator +++: AdditionPrecedence
)swift";

} // namespace

TEST_CASE("swift index: declarations of every kind", "[swiftdiag]")
{
    SwiftIndex index;
    index.SetFile("/p/Shapes.swift", Shapes);
    const std::vector<Symbol> all = index.DocumentSymbols("/p/Shapes.swift");

    const Symbol* point = Named(all, "Point", SymbolKind::Struct);
    REQUIRE(point != nullptr);
    CHECK(point->line == 4);
    CHECK(point->column == 8);
    CHECK(point->scope == SymbolScope::File);
    CHECK(point->detail.find("Equatable") != std::string::npos);
    CHECK(point->endLine == 27);

    const Symbol* init = Named(all, "init", SymbolKind::Initializer);
    REQUIRE(init != nullptr);
    CHECK(init->container == "Point");
    CHECK(init->detail == "(x: T, y: T)");
    const Symbol* moved = Named(all, "moved", SymbolKind::Function);
    REQUIRE(moved != nullptr);
    CHECK(moved->line == 14);
    CHECK(moved->detail.find("-> Point<T>") != std::string::npos);
    CHECK(Named(all, "reset", SymbolKind::Function) != nullptr);
    CHECK(Named(all, "subscript", SymbolKind::Subscript) != nullptr);
    CHECK(Named(all, "==", SymbolKind::Function) != nullptr);

    const Symbol* x = Named(all, "x", SymbolKind::Variable);
    REQUIRE(x != nullptr);
    CHECK(x->container == "Point");
    CHECK(x->scope == SymbolScope::Member);
    CHECK(x->detail == ": T");
    CHECK(Named(all, "y", SymbolKind::Variable) != nullptr);
    CHECK(Named(all, "z", SymbolKind::Variable) != nullptr);
    CHECK(Named(all, "origin", SymbolKind::Variable)->isConstant);

    CHECK(Named(all, "unused", SymbolKind::Variable) == nullptr);
    CHECK(Named(all, "inComment", SymbolKind::Function) == nullptr);
    CHECK(Named(all, "fake", SymbolKind::Function) == nullptr);

    const Symbol* direction = Named(all, "Direction", SymbolKind::Enum);
    REQUIRE(direction != nullptr);
    for (const char* name : {"north", "south", "east", "west", "nested"})
    {
        const Symbol* found = Named(all, name, SymbolKind::EnumCase);
        REQUIRE(found != nullptr);
        CHECK(found->container == "Direction");
    }
    CHECK(Named(all, "west", SymbolKind::EnumCase)->detail == "(distance: Int, label: String)");
    CHECK(Named(all, "opposite", SymbolKind::Variable) != nullptr);

    CHECK(Named(all, "Drawable", SymbolKind::Protocol) != nullptr);
    CHECK(Named(all, "Canvas", SymbolKind::AssociatedType) != nullptr);
    CHECK(Named(all, "Canvas", SymbolKind::TypeAlias) != nullptr);
    CHECK(Named(all, "Derived", SymbolKind::Class) != nullptr);
    CHECK(Named(all, "title", SymbolKind::Variable)->container == "Derived");
    CHECK(Named(all, "count", SymbolKind::Variable)->container == "Derived");
    CHECK(Named(all, "total", SymbolKind::Variable)->container == "Array");

    const Symbol* inner = Named(all, "Inner", SymbolKind::Struct);
    REQUIRE(inner != nullptr);
    CHECK(inner->container == "Outer");
    CHECK(Named(all, "deep", SymbolKind::Function)->container == "Outer.Inner");
    CHECK(Named(all, "free", SymbolKind::Function)->scope == SymbolScope::File);
    CHECK(Named(all, "globalValue", SymbolKind::Variable)->isConstant);
    CHECK(Named(all, "left", SymbolKind::Variable) != nullptr);
    CHECK(Named(all, "right", SymbolKind::Variable) != nullptr);
    CHECK(Named(all, "+++", SymbolKind::Operator) != nullptr);

    int extensions = 0;
    for (const Symbol& symbol : all)
    {
        extensions += symbol.kind == SymbolKind::Extension ? 1 : 0;
    }
    CHECK(extensions == 2);
}

TEST_CASE("swift index: the outline nests members and leaves out locals", "[swiftdiag]")
{
    SwiftIndex index;
    index.SetFile("/p/Shapes.swift", Shapes);
    const OutlineNode root = index.Outline("/p/Shapes.swift");
    const OutlineNode* outer = nullptr;
    const OutlineNode* point = nullptr;
    for (const OutlineNode& node : root.children)
    {
        if (node.symbol.name == "Outer")
        {
            outer = &node;
        }
        if (node.symbol.name == "Point" && node.symbol.kind == SymbolKind::Struct)
        {
            point = &node;
        }
    }
    REQUIRE(outer != nullptr);
    REQUIRE(outer->children.size() == 2);
    CHECK(outer->children[0].symbol.name == "Inner");
    CHECK(outer->children[0].children.size() == 1);
    CHECK(outer->children[1].symbol.name == "use");
    CHECK(outer->children[1].children.empty());
    REQUIRE(point != nullptr);
    for (const OutlineNode& child : point->children)
    {
        CHECK(child.symbol.scope == SymbolScope::Member);
        CHECK(child.symbol.kind != SymbolKind::Parameter);
    }
    CHECK(point->children.size() >= 8);
}

TEST_CASE("swift index: go to definition picks the innermost scope first", "[swiftdiag]")
{
    const std::string source = "let value = 1\n"
                               "struct S {\n"
                               "    var value = 2\n"
                               "    func f(value: Int) -> Int {\n"
                               "        return value\n"
                               "    }\n"
                               "    func g() -> Int {\n"
                               "        let other = value\n"
                               "        return other\n"
                               "    }\n"
                               "}\n"
                               "func h() -> Int { value }\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);

    // the parameter beats the property and the global
    const Spot parameterUse = Find(source, "value\n", 0);
    std::vector<Symbol> found =
        index.Definition("/p/a.swift", parameterUse.line, parameterUse.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::Parameter);
    CHECK(found[0].line == 4);

    // in g the property wins over the global
    const Spot memberUse = Find(source, "value", 4);
    found = index.Definition("/p/a.swift", memberUse.line, memberUse.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::Variable);
    CHECK(found[0].line == 3);

    // a local declared in g
    const Spot otherUse = Find(source, "other", 1);
    found = index.Definition("/p/a.swift", otherUse.line, otherUse.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 8);

    // outside the type the global is found
    const Spot globalUse = Find(source, "value", 5);
    found = index.Definition("/p/a.swift", globalUse.line, globalUse.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 1);
    CHECK(found[0].scope == SymbolScope::File);
}

TEST_CASE("swift index: locals are not visible before or after their block", "[swiftdiag]")
{
    const std::string source = "func f() {\n"
                               "    print(late)\n"
                               "    let late = 1\n"
                               "    if true {\n"
                               "        let inner = late\n"
                               "        print(inner)\n"
                               "    }\n"
                               "    print(inner)\n"
                               "}\n"
                               "let late = 9\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    // before the local's declaration the global is meant
    Spot spot = Find(source, "late", 0);
    std::vector<Symbol> found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 10);
    // after, the local
    spot = Find(source, "late", 2);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 3);
    // the block's local is gone outside the block
    spot = Find(source, "inner", 2);
    CHECK(index.Definition("/p/a.swift", spot.line, spot.column).empty());
}

TEST_CASE("swift index: closure parameters, for loops and optional bindings", "[swiftdiag]")
{
    const std::string source =
        "func f(items: [Int?]) {\n"
        "    let doubled = items.map { item in item! * 2 }\n"
        "    let pairs = items.enumerated().map { (offset, element) in offset }\n"
        "    for (key, number) in pairs.enumerated() { print(key, number) }\n"
        "    if let first = items.first, let again = first { print(again) }\n"
        "    guard let last = items.last else { return }\n"
        "    print(last, doubled)\n"
        "}\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    const auto line = [&](const char* needle, int nth)
    {
        const Spot spot = Find(source, needle, nth);
        const std::vector<Symbol> found = index.Definition("/p/a.swift", spot.line, spot.column);
        REQUIRE(found.size() == 1);
        return found[0];
    };
    CHECK(line("item!", 0).kind == SymbolKind::Parameter);
    CHECK(line("item!", 0).line == 2);
    CHECK(line("offset }", 0).line == 3);
    CHECK(line("key, number)", 0).line == 4);
    CHECK(line("number)", 0).line == 4);
    CHECK(line("first {", 0).line == 5);
    CHECK(line("again)", 0).line == 5);
    CHECK(line("last, doubled", 0).line == 6);
    CHECK(line("doubled)", 0).line == 2);
    CHECK(line("items.first", 0).kind == SymbolKind::Parameter);
}

TEST_CASE("swift index: generic parameters and members of the enclosing type", "[swiftdiag]")
{
    const std::string source = "struct Stack<Element> {\n"
                               "    var items: [Element] = []\n"
                               "    mutating func push(_ item: Element) { items.append(item) }\n"
                               "    func peek() -> Element? { items.last }\n"
                               "}\n"
                               "extension Stack {\n"
                               "    var count: Int { items.count }\n"
                               "    func total() -> Int { count }\n"
                               "}\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    Spot spot = Find(source, "Element", 1);
    std::vector<Symbol> found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::GenericParameter);
    CHECK(found[0].line == 1);

    spot = Find(source, "items", 2);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 2);

    // the extension body sees the struct's property and its own
    spot = Find(source, "items", 3);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 2);
    spot = Find(source, "count }", 0);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 7);
}

TEST_CASE("swift index: member access and supertypes across files", "[swiftdiag]")
{
    const std::string base = "class Animal {\n    func speak() {}\n    var legs = 4\n}\n";
    const std::string dog = "final class Dog: Animal {\n"
                            "    func fetch() { speak() }\n"
                            "    func self2() { self.fetch(); self.legs = 1 }\n"
                            "}\n"
                            "func run(d: Dog) {\n"
                            "    d.fetch()\n"
                            "    Dog().speak()\n"
                            "    Animal().speak()\n"
                            "}\n"
                            "enum Mode { case fast, slow }\n"
                            "let m: Mode = .fast\n"
                            "let n = Mode.slow\n";
    SwiftIndex index;
    index.SetFile("/p/Animal.swift", base);
    index.SetFile("/p/Dog.swift", dog);

    Spot spot = Find(dog, "speak()", 0);
    std::vector<Symbol> found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "/p/Animal.swift");
    CHECK(found[0].line == 2);

    spot = Find(dog, "legs", 0);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].name == "legs");

    spot = Find(dog, "fetch", 1);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "/p/Dog.swift");
    CHECK(found[0].line == 2);

    // a receiver that is not a type: every member with the name
    spot = Find(dog, "fetch", 2);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    CHECK(found.size() == 1);

    // the type name resolves across files
    spot = Find(dog, "Animal", 0);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].file == "/p/Animal.swift");
    CHECK(found[0].kind == SymbolKind::Class);

    // Dog().speak(): the receiver is a call, so every speak is a candidate
    spot = Find(dog, "speak()", 1);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    CHECK(!found.empty());

    // implicit member and qualified member
    spot = Find(dog, "fast", 1);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::EnumCase);
    spot = Find(dog, "slow", 1);
    found = index.Definition("/p/Dog.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].name == "slow");
}

TEST_CASE("swift index: references are tokens, not text", "[swiftdiag]")
{
    const std::string source = "func total() -> Int { 1 }\n"
                               "// total in a comment\n"
                               "let s = \"total in a string \\(total())\"\n"
                               "let t = total() + total()\n"
                               "struct S { func total() {} }\n"
                               "func f(total: Int) { print(total) }\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    Spot spot = Find(source, "total", 0);
    std::vector<Location> refs = index.References("/p/a.swift", spot.line, spot.column);
    // the global, the interpolation, two calls, the member and the parameter's name and use all
    // match by text for a global; the comment and the string text do not
    CHECK(refs.size() == 7);
    CHECK(std::count_if(refs.begin(), refs.end(),
                        [](const Location& l) { return l.isDeclaration; }) >= 1);
    refs = index.References("/p/a.swift", spot.line, spot.column, false);
    CHECK(refs.size() < 7);

    // a parameter is searched only inside its function
    spot = Find(source, "total: Int", 0);
    refs = index.References("/p/a.swift", spot.line, spot.column);
    REQUIRE(refs.size() == 2);
    CHECK(refs[0].line == 6);
    CHECK(refs[1].line == 6);
}

TEST_CASE("swift index: multi-line signatures and attributes", "[swiftdiag]")
{
    const std::string source = "@available(macOS 12, *)\n"
                               "public func configure<\n"
                               "    Key: Hashable,\n"
                               "    Value\n"
                               ">(\n"
                               "    _ first: [Key: Value],\n"
                               "    with second: Dictionary<Key, [Value]> = [:],\n"
                               "    handler: @escaping (Key, Value) -> Void\n"
                               ") throws -> Int\n"
                               "where Value: Equatable {\n"
                               "    return first.count + second.count\n"
                               "}\n"
                               "@propertyWrapper struct Wrapped<T> { var wrappedValue: T }\n"
                               "struct Holder {\n"
                               "    @Wrapped var item: Int\n"
                               "    @Wrapped\n"
                               "    var other: Int\n"
                               "}\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    const std::vector<Symbol> all = index.DocumentSymbols("/p/a.swift");
    const Symbol* configure = Named(all, "configure", SymbolKind::Function);
    REQUIRE(configure != nullptr);
    CHECK(configure->line == 2);
    CHECK(configure->endLine == 12);
    CHECK(configure->detail.find("throws -> Int") != std::string::npos);
    CHECK(Named(all, "item", SymbolKind::Variable)->container == "Holder");
    CHECK(Named(all, "other", SymbolKind::Variable)->container == "Holder");
    CHECK(Named(all, "Wrapped", SymbolKind::Struct) != nullptr);

    // parameters of every line are visible in the body, generics too
    Spot spot = Find(source, "first.count", 0);
    std::vector<Symbol> found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 6);
    spot = Find(source, "second.count", 0);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].line == 7);
    CHECK(found[0].detail == "Dictionary<Key, [Value]>");
    spot = Find(source, "Value\n>", 0);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::GenericParameter);
    // "handler" is a parameter that is not used; Key resolves to the generic parameter
    spot = Find(source, "Key", 3);
    found = index.Definition("/p/a.swift", spot.line, spot.column);
    REQUIRE(found.size() == 1);
    CHECK(found[0].kind == SymbolKind::GenericParameter);
}

TEST_CASE("swift index: comments and strings never declare", "[swiftdiag]")
{
    const std::string source = "/* struct Ghost {\n"
                               "   func boo() {} */\n"
                               "let text = \"\"\"\n"
                               "struct StringGhost {\n"
                               "    func boo() {}\n"
                               "}\n"
                               "\"\"\"\n"
                               "let raw = #\"class RawGhost { var x = 1 }\"#\n"
                               "// func lineGhost() {}\n"
                               "struct Real { let a = 1 }\n";
    SwiftIndex index;
    index.SetFile("/p/a.swift", source);
    const std::vector<Symbol> all = index.DocumentSymbols("/p/a.swift");
    CHECK(Named(all, "Ghost", SymbolKind::Struct) == nullptr);
    CHECK(Named(all, "StringGhost", SymbolKind::Struct) == nullptr);
    CHECK(Named(all, "RawGhost", SymbolKind::Class) == nullptr);
    CHECK(Named(all, "boo", SymbolKind::Function) == nullptr);
    CHECK(Named(all, "lineGhost", SymbolKind::Function) == nullptr);
    CHECK(Named(all, "Real", SymbolKind::Struct) != nullptr);
    CHECK(Named(all, "a", SymbolKind::Variable)->container == "Real");
    CHECK(Named(all, "Real", SymbolKind::Struct)->line == 10);
}

TEST_CASE("swift index: files can be replaced and removed", "[swiftdiag]")
{
    SwiftIndex index;
    index.SetFile("/p/a.swift", "func one() {}\n");
    index.SetFile("/p/b.swift", "func two() { one() }\n");
    CHECK(index.FileCount() == 2);
    CHECK(index.Definition("/p/b.swift", 1, 14).size() == 1);
    index.SetFile("/p/a.swift", "func renamed() {}\n");
    CHECK(index.Definition("/p/b.swift", 1, 14).empty());
    CHECK(index.Search("renam").size() == 1);
    CHECK(index.Search("TWO").size() == 1);
    index.RemoveFile("/p/b.swift");
    CHECK(!index.HasFile("/p/b.swift"));
    CHECK(index.Definition("/p/b.swift", 1, 1).empty());
    CHECK(index.IdentifierAt("/p/a.swift", 1, 7) == "renamed");
    CHECK(index.IdentifierAt("/p/a.swift", 1, 1) == "func");
    CHECK(index.IdentifierAt("/p/a.swift", 1, 14).empty());
}

TEST_CASE("swift index: unbalanced and odd input does not crash", "[swiftdiag]")
{
    SwiftIndex index;
    for (const char* text : {"}}} func (", "struct {", "func f<", "enum E { case", "let (", "{ in",
                             "extension", "class", "subscript(", "init?(", "\"\\(", "@", "#if"})
    {
        index.SetFile("/p/x.swift", text);
        (void)index.DocumentSymbols("/p/x.swift");
        (void)index.Outline("/p/x.swift");
        (void)index.Definition("/p/x.swift", 1, 3);
        (void)index.References("/p/x.swift", 1, 3);
    }
    SUCCEED();
}
