func total(_ shapes: [any Shape]) -> Int {
    shapes.reduce(0) { $0 + $1.area() }
}

func largest(_ shapes: [any Shape]) -> String {
    shapes.max { $0.area() < $1.area() }?.name ?? "none"
}

func histogram(_ values: [Int]) -> [Int: Int] {
    var counts: [Int: Int] = [:]
    for value in values {
        counts[value % 3, default: 0] += 1
    }
    return counts
}
