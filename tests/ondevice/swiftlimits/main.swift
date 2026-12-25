@main
struct App {
    static func main() {
        let shapes: [any Shape] = [Rect(size: Vec(x: 3, y: 4) + Vec(x: 0, y: 1)), Square(side: 5)]
        print("shapes", describe(shapes))
        print("total", total(shapes), "largest", largest(shapes))
        print("scaled", Vec(x: 2, y: 3).scaled(4))
        print("histogram", render(histogram(Array(1...20))))
        print("swift-limits-ok")
    }
}
