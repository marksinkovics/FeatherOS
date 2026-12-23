public protocol Shape {
    var name: String { get }
    func area() -> Int
}

public struct Rect: Shape {
    public let size: Vec2

    public init(_ size: Vec2) { self.size = size }

    public var name: String { "rect" }
    public func area() -> Int { size.x * size.y }
}

public struct Square: Shape {
    public let side: Int

    public init(_ side: Int) { self.side = side }

    public var name: String { "square" }
    public func area() -> Int { side * side }
}

public func totalArea(_ shapes: [any Shape]) -> Int {
    shapes.reduce(0) { $0 + $1.area() }
}
