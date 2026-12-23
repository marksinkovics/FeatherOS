protocol Shape {
    var name: String { get }
    func area() -> Double
    func describe() -> String
}

extension Shape {
    func describe() -> String { "\(name) with area \(Int(area()))" }
}

struct Rect: Shape {
    var w: Int
    var h: Int
    var name: String { "rect" }
    func area() -> Double { Double(w * h) }
}

struct Square: Shape {
    var side: Int
    var name: String { "square" }
    func area() -> Double { Double(side * side) }
    func describe() -> String { "SQUARE \(side)" }
}

enum Token: Equatable {
    case number(Int)
    case plus
    case times
    case word(String)
}

enum ParseError: Error {
    case badCharacter(Character)
    case empty
}

func tokenize(_ text: String) throws -> [Token] {
    if text.isEmpty { throw ParseError.empty }
    var tokens: [Token] = []
    var digits = ""
    var letters = ""
    func flush() {
        if !digits.isEmpty { tokens.append(.number(Int(digits)!)); digits = "" }
        if !letters.isEmpty { tokens.append(.word(letters)); letters = "" }
    }
    for c in text {
        if c.isNumber {
            digits.append(c)
        } else if c.isLetter {
            letters.append(c)
        } else if c == "+" {
            flush(); tokens.append(.plus)
        } else if c == "*" {
            flush(); tokens.append(.times)
        } else if c == " " {
            flush()
        } else {
            throw ParseError.badCharacter(c)
        }
    }
    flush()
    return tokens
}

struct Counter {
    private(set) var counts: [String: Int] = [:]
    mutating func add(_ key: String) { counts[key, default: 0] += 1 }
    mutating func merge(_ other: Counter) {
        for (k, v) in other.counts { counts[k, default: 0] += v }
    }
}

func largest<T: Comparable>(_ items: [T]) -> T? {
    var best: T? = nil
    for item in items {
        if let b = best { if item > b { best = item } } else { best = item }
    }
    return best
}

struct Stack<Element> {
    private var items: [Element] = []
    mutating func push(_ e: Element) { items.append(e) }
    mutating func pop() -> Element? { items.popLast() }
    var count: Int { items.count }
}

func divide(_ a: Int, _ b: Int) -> Result<Int, ParseError> {
    b == 0 ? .failure(.empty) : .success(a / b)
}

func fib() -> some Sequence<Int> {
    sequence(state: (0, 1)) { s -> Int? in
        let r = s.0
        s = (s.1, s.0 + s.1)
        return r
    }
}

@main
struct Big {
    static func main() {
        let shapes: [any Shape] = [Rect(w: 3, h: 4), Square(side: 5)]
        for s in shapes { print(s.describe()) }
        print("total area", shapes.map { $0.area() }.reduce(0, +))

        do {
            let t = try tokenize("12 + ab*7")
            print("tokens", t.count, t[0] == .number(12), t)
            _ = try tokenize("1 - 2")
        } catch ParseError.badCharacter(let c) {
            print("bad character", c)
        } catch {
            print("other", error)
        }
        do { _ = try tokenize("") } catch { print("caught", error) }

        var counter = Counter()
        for w in "the quick brown fox jumps over the lazy dog the end".split(separator: " ") {
            counter.add(String(w))
        }
        var extra = Counter()
        extra.add("fox"); extra.add("cat")
        counter.merge(extra)
        for key in counter.counts.keys.sorted() where counter.counts[key]! > 1 {
            print(key, counter.counts[key]!)
        }

        let set: Set<Int> = [1, 2, 3, 4]
        let other: Set<Int> = [3, 4, 5]
        print(set.intersection(other).sorted(), set.union(other).count, set.subtracting(other).sorted())

        print(largest([3, 9, 2]) ?? -1, largest(["pear", "apple", "zebra"]) ?? "none", largest([Int]()) ?? -1)
        var stack = Stack<String>()
        stack.push("a"); stack.push("b")
        print(stack.pop() ?? "?", stack.count)

        switch divide(10, 0) {
        case .success(let v): print("ok", v)
        case .failure(let e): print("failed", e)
        }
        print((try? divide(9, 3).get()) ?? -1)

        print(Array(fib().prefix(10)))
        let lazyEvens = (1...1000).lazy.filter { $0 % 2 == 0 }.map { $0 * $0 }
        print(Array(lazyEvens.prefix(4)))
        let words = ["swift", "on", "the", "device"]
        print(words.joined(separator: "-"), words.map { $0.uppercased() }, words.sorted { $0.count < $1.count })
        print("sum", (1...100).reduce(0, +), "zip", zip(words, 1...).map { "\($1)\($0)" })
        let text = "Hello, FeatherOS"
        print(text.reversed().map(String.init).joined(), text.count, text.hasPrefix("Hello"), text.lowercased())
        let grouped = Dictionary(grouping: [1, 2, 3, 4, 5, 6, 7], by: { $0 % 3 })
        print(grouped.keys.sorted(), grouped[1]!)
        let opt: Int? = Int("42")
        print(opt.map { $0 + 1 } ?? 0, Int("x") as Any, String(255, radix: 16), "swift-full-big-ok")
    }
}
