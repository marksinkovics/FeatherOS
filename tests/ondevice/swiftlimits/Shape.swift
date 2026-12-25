protocol Shape {
    var name: String { get }
    func area() -> Int
}

struct Rect: Shape {
    var size: Vec
    var name: String { "rect" }
    func area() -> Int { size.x * size.y }
}

struct Square: Shape {
    var side: Int
    var name: String { "square" }
    func area() -> Int { side * side }
}
