actor Counter {
    private var n = 0
    func bump() -> Int {
        n += 1
        return n
    }
}

func work(_ x: Int) async -> Int { x * 2 }

@main
struct Gaps {
    static func main() async {
        let line = "id=42 name=feather"
        var found: [String] = []
        for m in line.matches(of: /(\w+)=(\d+)/) {
            found.append("\(m.output.1):\(m.output.2)")
        }
        print("regex", found)
        if let m = line.firstMatch(of: #/name=(?<n>\w+)/#) {
            print("named", m.n)
        }
        print("replace", line.replacing(/\d+/, with: "#"))
        let counter = Counter()
        let task = Task { await counter.bump() + (await work(20)) }
        print("task", await task.value)
        async let a = work(1)
        async let b = work(2)
        let x = await a
        let y = await b
        print("asynclet", x + y)
        let sum = await withTaskGroup(of: Int.self) { group in
            for i in 1...4 { group.addTask { i * i } }
            return await group.reduce(0, +)
        }
        print("group", sum)
        print("swift-gaps-ok")
    }
}
