import Shapes

func describe(_ shapes: [any Shape]) -> String {
    shapes.map { "\($0.name)=\($0.area())" }.joined(separator: ",")
}
