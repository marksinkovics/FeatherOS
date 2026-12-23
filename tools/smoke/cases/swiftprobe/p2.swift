import RegexBuilder

@main
struct Probe {
    static func main() {
        let line = "id=42 name=feather size=1024"
        let re = try! Regex("(\\w+)=(\\d+)")
        var pairs: [String] = []
        for m in line.matches(of: re) {
            pairs.append("\(m.output[1].substring ?? ""):\(m.output[2].substring ?? "")")
        }
        print(pairs)
        if let m = try? Regex("name=(\\w+)").firstMatch(in: line) { print(m.output[1].substring ?? "nil") }
        let digits = Regex { OneOrMore(.digit) }
        print(line.ranges(of: digits).count, line.replacing(digits, with: "#"))
        print("a,b;c".split(whereSeparator: { $0 == "," || $0 == ";" }))
        print("p2-ok")
    }
}
