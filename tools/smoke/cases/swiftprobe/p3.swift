@propertyWrapper
struct Clamped {
    var value: Int
    let range: ClosedRange<Int>
    init(wrappedValue: Int, _ range: ClosedRange<Int>) { self.range = range; value = min(max(wrappedValue, range.lowerBound), range.upperBound) }
    var wrappedValue: Int {
        get { value }
        set { value = min(max(newValue, range.lowerBound), range.upperBound) }
    }
}

struct Settings {
    @Clamped(0...10) var volume = 50
    var name = "s"
}

@resultBuilder
enum ListBuilder {
    static func buildBlock(_ parts: [String]...) -> [String] { parts.flatMap { $0 } }
    static func buildExpression(_ s: String) -> [String] { [s] }
    static func buildOptional(_ p: [String]?) -> [String] { p ?? [] }
}

func build(@ListBuilder _ body: () -> [String]) -> [String] { body() }

@dynamicMemberLookup
struct Bag {
    var items: [String: Int]
    subscript(dynamicMember key: String) -> Int { items[key] ?? 0 }
}

protocol Animal { func sound() -> String }
struct Dog: Animal { func sound() -> String { "woof" } }
struct Cat: Animal { func sound() -> String { "meow" } }

struct Point: CustomStringConvertible, Hashable, Comparable {
    var x: Int, y: Int
    var description: String { "(\(x), \(y))" }
    static func < (a: Point, b: Point) -> Bool { (a.x, a.y) < (b.x, b.y) }
}

@main
struct Probe {
    static func main() {
        var s = Settings()
        s.volume = 99
        print(s.volume)
        print(build { "a"; if s.volume > 5 { "b" }; "c" })
        print(Bag(items: ["x": 3]).x, Bag(items: [:]).y)
        let zoo: [any Animal] = [Dog(), Cat()]
        print(zoo.map { $0.sound() })
        let kp = \Point.x
        print(Point(x: 3, y: 4)[keyPath: kp], Set([Point(x: 1, y: 2), Point(x: 1, y: 2)]).count, [Point(x: 2, y: 0), Point(x: 1, y: 5)].sorted())
        print(Mirror(reflecting: Point(x: 1, y: 2)).children.map { $0.label ?? "?" })
        print(String(describing: Point(x: 0, y: 0)), "\(Optional(3))", [1.5, 2.5].map { $0 * 2 }, Double.pi.description.prefix(4))
        var rng = SystemRandomNumberGenerator()
        print((0..<5).map { _ in Int.random(in: 0...9, using: &rng) }.count)
        print("p3-ok")
    }
}
