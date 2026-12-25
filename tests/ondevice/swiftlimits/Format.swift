func describe(_ shapes: [any Shape]) -> String {
    shapes.map { "\($0.name)=\($0.area())" }.joined(separator: ",")
}

func render(_ counts: [Int: Int]) -> String {
    counts.keys.sorted().map { "\($0):\(counts[$0]!)" }.joined(separator: " ")
}
