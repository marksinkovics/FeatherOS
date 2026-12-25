@main
struct Hello {
    static func main() {
        let words = ["hello", "from", "FeatherOS", "Swift"]
        print(words.joined(separator: " "))
        let squares = (1...10).map { $0 * $0 }
        print("sum of squares 1..10 = \(squares.reduce(0, +))")
    }
}
