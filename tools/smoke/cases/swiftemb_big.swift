import FeatherLibC

protocol Shape {
    var name: String { get }
    var area: Int { get }
}

struct Square: Shape {
    let side: Int
    var name: String { "square" }
    var area: Int { side * side }
}

struct Rectangle: Shape {
    let width: Int
    let height: Int
    var name: String { "rectangle" }
    var area: Int { width * height }
}

struct Triangle: Shape {
    let base: Int
    let height: Int
    var name: String { "triangle" }
    var area: Int { base * height / 2 }
}

func largest<S: Shape>(_ shapes: [S]) -> S? {
    var best: S? = nil
    for shape in shapes {
        if let current = best {
            if shape.area > current.area { best = shape }
        } else {
            best = shape
        }
    }
    return best
}

func total<S: Shape>(_ shapes: [S]) -> Int {
    var sum = 0
    for shape in shapes { sum += shape.area }
    return sum
}

func map<T, U>(_ values: [T], _ transform: (T) -> U) -> [U] {
    var result: [U] = []
    result.reserveCapacity(values.count)
    for value in values { result.append(transform(value)) }
    return result
}

struct Stack<Element> {
    private var items: [Element] = []
    mutating func push(_ item: Element) { items.append(item) }
    mutating func pop() -> Element? { items.popLast() }
    var count: Int { items.count }
}

func fibonacci(_ count: Int) -> [Int] {
    var values = [0, 1]
    while values.count < count {
        values.append(values[values.count - 1] + values[values.count - 2])
    }
    return values
}

func sortedCopy(_ values: [Int]) -> [Int] {
    var items = values
    var index = 1
    while index < items.count {
        let key = items[index]
        var back = index - 1
        while back >= 0 && items[back] > key {
            items[back + 1] = items[back]
            back -= 1
        }
        items[back + 1] = key
        index += 1
    }
    return items
}

func put(_ text: StaticString) {
    print(text, terminator: "")
}

func put(_ value: Int) {
    if value < 0 {
        putchar(45)
        put(-value)
        return
    }
    if value >= 10 { put(value / 10) }
    putchar(Int32(48 + value % 10))
}

func line(_ label: StaticString, _ value: Int) {
    put(label)
    put(" ")
    put(value)
    putchar(10)
}

@main
struct Big {
    static func main() {
        let squares = [Square(side: 2), Square(side: 5), Square(side: 3)]
        let rectangles = [Rectangle(width: 2, height: 9), Rectangle(width: 4, height: 4)]
        let triangles = [Triangle(base: 6, height: 7)]
        line("squares", total(squares))
        line("largest-square", largest(squares)?.area ?? -1)
        line("rectangles", total(rectangles))
        print(largest(rectangles)!.name)
        line("triangles", total(triangles))
        var stack = Stack<Int>()
        for value in fibonacci(12) { stack.push(value) }
        var sum = 0
        while let value = stack.pop() { sum += value }
        line("fib-sum", sum)
        let doubled = map(sortedCopy([9, 4, 7, 1, 8])) { $0 * 2 }
        for value in doubled {
            put(value)
            put(" ")
        }
        putchar(10)
        print("swift-emb-big-ok")
    }
}
