struct Vec {
    var x: Int
    var y: Int

    static func + (a: Vec, b: Vec) -> Vec { Vec(x: a.x + b.x, y: a.y + b.y) }
    func scaled(_ factor: Int) -> Vec { Vec(x: x * factor, y: y * factor) }
}
